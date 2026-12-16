// ClipsEngine.cpp : CLIPS rules engine, rules editor window and CLIPS console.
// LOGGING: every engine message (AddLog) is also written to the log file; log rules file I/O, editor and
// console actions, and every failure as well (see the rules in Logger.h).

#include "framework.h"
#include "ClipsEngine.h"
#include "Logger.h"
#include "StatusWindow.h"
#include "WakeWord.h"

#include <shlobj.h>
#include <shellapi.h>
#include <commdlg.h>
#include <algorithm>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "clips/obstalk_bridge.h"
#include "third_party/nlohmann/json.hpp"

namespace ClipsEngine
{
namespace
{
	struct LogLine
	{
		SYSTEMTIME   time{};
		std::wstring text;
	};

	void*        g_env = nullptr;                       // live CLIPS environment (obstalk_bridge)
	std::wstring g_loadError = L"Rules not loaded yet.";
	std::string  g_errText;                             // text the live engine wrote to its error/warning routers
	std::string  g_outText;                             // partial line printed to t by the live engine's rules
	std::deque<LogLine> g_log;                          // recent engine messages for the live view
	std::map<std::wstring, std::vector<std::wstring>> g_stateFacts;  // relation -> facts kept by SetStateFacts
	std::function<bool(const std::string&, const std::string&)> g_obsRequest;
	std::function<bool(const std::string&)> g_appAction;
	std::function<bool(const std::string&, const std::string&, const std::string&)> g_videoAdjust;
	std::function<void(const std::vector<std::wstring>&)> g_onCommandPhrases;
	std::vector<std::wstring> g_commandPhrases;         // last phrases sent to g_onCommandPhrases

	// When DefaultRuleConstructs() changes (for example after an update), its fingerprint no longer
	// matches ClipsRules.json "defaultRulesHash" and the defaults are merged, saved and applied at start.
	constexpr char kDefaultRulesHashKey[] = "defaultRulesHash";

	HWND  g_editor = nullptr;
	bool  g_dirty = false;
	bool  g_loading = false;
	bool  g_livePaused = false;
	HFONT g_mono = nullptr;
	HFONT g_ui = nullptr;

	std::string ToUtf8(const std::wstring& w)
	{
		if (w.empty()) return {};
		int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
		std::string s(n, '\0');
		WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
		return s;
	}

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
		return w;
	}

	// CLIPS and the rules file use \n; edit controls need \r\n.
	std::wstring ToCrLf(const std::wstring& s)
	{
		std::wstring o;
		for (wchar_t c : s)
		{
			if (c == L'\r') continue;
			if (c == L'\n') o += L'\r';
			o += c;
		}
		return o;
	}

	std::wstring StripCr(std::wstring s)
	{
		s.erase(std::remove(s.begin(), s.end(), L'\r'), s.end());
		return s;
	}

	std::wstring GetText(HWND h)
	{
		int n = GetWindowTextLengthW(h);
		std::wstring s(n, L'\0');
		GetWindowTextW(h, s.data(), n + 1);
		return s;
	}

	// Engine messages for the live view; each one is also written to the log file and the Status window activity.
	void AddLog(const std::wstring& text, Logger::Level level = Logger::Level::Info)
	{
		Logger::Write(level, "ClipsEngine", text);
		StatusWindow::AddEvent(L"CLIPS", text);
		LogLine l;
		GetLocalTime(&l.time);
		l.text = text;
		g_log.push_back(l);
		while (g_log.size() > 50)
			g_log.pop_front();
	}

	// ---- CLIPS (through the C bridge) ---------------------------------------

	void AppendText(void* ctx, const char* text)
	{
		if (text) static_cast<std::string*>(ctx)->append(text);
	}

	// Lines the live engine's rules print to t become engine messages.
	void LiveOutput(void*, const char* text)
	{
		if (!text) return;
		g_outText += text;
		size_t nl;
		while ((nl = g_outText.find('\n')) != std::string::npos)
		{
			std::string line = g_outText.substr(0, nl);
			g_outText.erase(0, nl + 1);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			StatusWindow::SetValue(L"CLIPS", L"Last output", FromUtf8(line), true);
			AddLog(L"Output: " + FromUtf8(line));
		}
	}

	// Moves errors the live engine reported outside loading into the engine messages.
	void FlushErrors()
	{
		if (g_errText.empty()) return;
		std::wistringstream in(FromUtf8(g_errText));
		g_errText.clear();
		std::wstring line;
		while (std::getline(in, line))
		{
			if (!line.empty() && line.back() == L'\r') line.pop_back();
			if (line.find_first_not_of(L" \t") != std::wstring::npos)
				AddLog(L"CLIPS: " + line, Logger::Level::Warning);
		}
	}

	void* NewEnvironment(std::string* errSink, bool live)
	{
		return ot_create(AppendText, errSink, live ? LiveOutput : nullptr, nullptr);
	}

	// (obs-request ...) from a rule; see SetObsRequestHandler.
	int ObsRequest(void*, const char* requestType, const char* jsonData)
	{
		const std::string type = requestType ? requestType : "";
		const std::string data = jsonData ? jsonData : "";
		LOG_INFO("Rule requested OBS " + type + (data.empty() ? std::string() : " with " + data));
		const std::wstring call = L"(obs-request \"" + FromUtf8(type) + L"\"" +
								  (data.empty() ? std::wstring() : L" \"" + FromUtf8(data) + L"\"") + L")";
		if (!g_obsRequest)
		{
			LOG_WARN("obs-request " + type + " ignored: no OBS request handler");
			StatusWindow::AddEvent(L"CLIPS out", call + L" ignored: no OBS request handler");
			return 0;
		}
		bool sent = false;
		try
		{
			sent = g_obsRequest(type, data);
		}
		catch (const std::exception& e)
		{
			LOG_ERROR("obs-request " + type + " failed: " + e.what());
			StatusWindow::AddEvent(L"CLIPS out", call + L" failed: " + FromUtf8(e.what()));
			return 0;
		}
		StatusWindow::AddEvent(L"CLIPS out", call + (sent ? L" -> sent to OBS" : L" -> not sent"));
		return sent ? 1 : 0;
	}

	// (app-action "name") from a rule; see SetAppActionHandler.
	int AppAction(void*, const char* action)
	{
		const std::string name = action ? action : "";
		LOG_INFO("Rule requested the OBS-Talk action " + name);
		const std::wstring call = L"(app-action \"" + FromUtf8(name) + L"\")";
		if (!g_appAction)
		{
			LOG_WARN("app-action " + name + " ignored: no action handler");
			StatusWindow::AddEvent(L"CLIPS out", call + L" ignored: no action handler");
			return 0;
		}
		bool done = false;
		try
		{
			done = g_appAction(name);
		}
		catch (const std::exception& e)
		{
			LOG_ERROR("app-action " + name + " failed: " + e.what());
			StatusWindow::AddEvent(L"CLIPS out", call + L" failed: " + FromUtf8(e.what()));
			return 0;
		}
		StatusWindow::AddEvent(L"CLIPS out", call + (done ? L" -> done" : L" -> not done"));
		return done ? 1 : 0;
	}

	// (video-adjust "Source" setting action) from a rule; see SetVideoAdjustHandler.
	int VideoAdjust(void*, const char* source, const char* setting, const char* action)
	{
		const std::string sourceName = source ? source : "";
		const std::string settingName = setting ? setting : "";
		const std::string actionName = action ? action : "";
		LOG_INFO("Rule requested video-adjust \"" + sourceName + "\" " + settingName + " " + actionName);
		const std::wstring call = L"(video-adjust \"" + FromUtf8(sourceName) + L"\" " + FromUtf8(settingName) + L" " +
								  FromUtf8(actionName) + L")";
		if (!g_videoAdjust)
		{
			LOG_WARN("video-adjust ignored: no video handler");
			StatusWindow::AddEvent(L"CLIPS out", call + L" ignored: no video handler");
			return 0;
		}
		bool started = false;
		try
		{
			started = g_videoAdjust(sourceName, settingName, actionName);
		}
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("video-adjust failed: ") + e.what());
			StatusWindow::AddEvent(L"CLIPS out", call + L" failed: " + FromUtf8(e.what()));
			return 0;
		}
		StatusWindow::AddEvent(L"CLIPS out", call + (started ? L" -> started" : L" -> not started"));
		return started ? 1 : 0;
	}

	// Retracts every fact of the relation and asserts 'facts'; false when an assert failed.
	bool ApplyStateFact(const std::wstring& relation, const std::vector<std::wstring>& facts)
	{
		bool ok = ot_replace_fact(g_env, ToUtf8(relation).c_str(), facts.empty() ? "" : ToUtf8(facts[0]).c_str()) != 0;
		for (size_t i = 1; i < facts.size(); ++i)
			if (!ot_assert(g_env, ToUtf8(facts[i]).c_str()))
			{
				LOG_WARN(L"Could not assert the state fact " + facts[i]);
				ok = false;
			}
		return ok;
	}

	// Asserts the facts kept by SetStateFacts again (after a reset cleared working memory).
	void ApplyStateFacts()
	{
		if (!g_env) return;
		for (const auto& [relation, facts] : g_stateFacts)
			if (!ApplyStateFact(relation, facts))
				LOG_WARN(L"Could not assert all the state facts of " + relation);
	}

	// "Turn off  Recording." -> "turn off recording": lowercase letters, digits and apostrophes
	// separated by single spaces, so it can be compared with speech-command phrases.
	std::wstring NormalizeSpeech(const std::wstring& text)
	{
		std::wstring lower = text;
		if (!lower.empty())
			CharLowerBuffW(lower.data(), (DWORD)lower.size());
		std::wstring o;
		bool space = false;
		for (wchar_t c : lower)
		{
			if (iswalnum(c) || c == L'\'')
			{
				if (space && !o.empty()) o += L' ';
				o += c;
				space = false;
			}
			else
				space = true;
		}
		return o;
	}

	void AddCommandPhrase(void* ctx, const char* text)
	{
		if (!text) return;
		const std::wstring phrase = NormalizeSpeech(FromUtf8(text));
		if (!phrase.empty()) static_cast<std::set<std::wstring>*>(ctx)->insert(phrase);
	}

	// Sends the phrases of the (speech-command (phrase ...)), (scene-switch-phrase (phrase ...)),
	// (audio-mute-phrase (phrase ...)), (source-enable-phrase (phrase ...)), (media-control-phrase (phrase ...)) and
	// (video-adjust-phrase (phrase ...)) facts to the speech recognizer when they changed.
	void NotifyCommandPhrases()
	{
		if (!g_onCommandPhrases || !g_env) return;
		std::set<std::wstring> found;
		ot_fact_slot_strings(g_env, "speech-command", "phrase", AddCommandPhrase, &found);
		ot_fact_slot_strings(g_env, "scene-switch-phrase", "phrase", AddCommandPhrase, &found);
		ot_fact_slot_strings(g_env, "audio-mute-phrase", "phrase", AddCommandPhrase, &found);
		ot_fact_slot_strings(g_env, "source-enable-phrase", "phrase", AddCommandPhrase, &found);
		ot_fact_slot_strings(g_env, "media-control-phrase", "phrase", AddCommandPhrase, &found);
		ot_fact_slot_strings(g_env, "video-adjust-phrase", "phrase", AddCommandPhrase, &found);
		std::vector<std::wstring> phrases(found.begin(), found.end());
		StatusWindow::SetValue(L"Speech", L"Command phrases", std::to_wstring(phrases.size()));
		if (phrases == g_commandPhrases) return;
		g_commandPhrases = phrases;
		LOG_INFO(L"Speech command phrases changed: " + std::to_wstring(phrases.size()) + L" phrase(s)");
		g_onCommandPhrases(g_commandPhrases);
	}

	// Loads the rules text; false with CLIPS's messages.
	bool LoadRules(void* env, const std::string& rules, std::string& errSink, std::wstring& error)
	{
		errSink.clear();
		bool ok = ot_load(env, rules.c_str()) != 0;
		if (ok && errSink.find("rror") == std::string::npos)
			return true;
		error = FromUtf8(errSink);
		if (error.empty()) error = L"The rules could not be loaded.";
		return false;
	}

	std::string ReadRulesFile(const std::wstring& path, bool& found)
	{
		std::ifstream f(path, std::ios::binary);
		found = (bool)f;
		std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
			s.erase(0, 3);
		LOG_DEBUG(found ? L"Read " + std::to_wstring(s.size()) + L" bytes from " + path : L"Rules file not found: " + path);
		return s;
	}

	bool WriteRulesFile(const std::wstring& path, const std::wstring& text)
	{
		std::ofstream f(path, std::ios::binary | std::ios::trunc);
		if (!f)
		{
			LOG_ERROR(L"Could not open for writing: " + path);
			return false;
		}
		std::string s = ToUtf8(text);
		f.write(s.data(), (std::streamsize)s.size());
		if (!f)
		{
			LOG_ERROR(L"Could not write " + path);
			return false;
		}
		LOG_INFO(L"Wrote " + std::to_wstring(s.size()) + L" bytes to " + path);
		return true;
	}

	// ---- Settings (ClipsRules.json in the app data folder) -------------------

	// FNV-1a 64-bit of the UTF-8 text: stable across builds, unlike std::hash.
	std::string Fingerprint(const std::wstring& text)
	{
		uint64_t h = 1469598103934665603ULL;
		for (unsigned char c : ToUtf8(text))
		{
			h ^= c;
			h *= 1099511628211ULL;
		}
		char buf[17];
		snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
		return buf;
	}

	nlohmann::json LoadConfig()
	{
		std::ifstream f(ConfigPath(), std::ios::binary);
		if (!f) return nlohmann::json::object();
		nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
		if (!j.is_object())
			LOG_WARN(L"Window settings file is not valid JSON; using defaults: " + ConfigPath());
		return j.is_object() ? j : nlohmann::json::object();
	}

	void SaveConfig(const nlohmann::json& j)
	{
		std::string s;
		try { s = j.dump(2); }
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("Could not serialize the CLIPS window settings: ") + e.what());
			return;
		}
		std::ofstream f(ConfigPath(), std::ios::binary | std::ios::trunc);
		f.write(s.data(), (std::streamsize)s.size());
		if (!f.good())
			LOG_ERROR(L"Could not write " + ConfigPath());
		else
			LOG_DEBUG(L"Saved " + ConfigPath());
	}

	void SavePlacement(const char* key, HWND hWnd)
	{
		WINDOWPLACEMENT wp = { sizeof(wp) };
		if (!GetWindowPlacement(hWnd, &wp)) return;
		const RECT& r = wp.rcNormalPosition;
		nlohmann::json cfg = LoadConfig();
		cfg[key] = { { "left", r.left }, { "top", r.top }, { "right", r.right }, { "bottom", r.bottom },
					 { "maximized", wp.showCmd == SW_SHOWMAXIMIZED } };
		SaveConfig(cfg);
	}

	// Applies the saved size and position; false when there is none (or it is off screen).
	bool RestorePlacement(const char* key, HWND hWnd)
	{
		nlohmann::json cfg = LoadConfig();
		auto it = cfg.find(key);
		if (it == cfg.end() || !it->is_object()) return false;
		RECT r{};
		bool maximized = false;
		try
		{
			r = { it->at("left").get<int>(), it->at("top").get<int>(), it->at("right").get<int>(), it->at("bottom").get<int>() };
			maximized = it->value("maximized", false);
		}
		catch (...)
		{
			return false;
		}
		if (r.right - r.left < 200 || r.bottom - r.top < 150 || !MonitorFromRect(&r, MONITOR_DEFAULTTONULL))
			return false;
		WINDOWPLACEMENT wp = { sizeof(wp) };
		GetWindowPlacement(hWnd, &wp);
		wp.flags = 0;
		wp.rcNormalPosition = r;
		wp.showCmd = maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
		return SetWindowPlacement(hWnd, &wp) != FALSE;
	}

	HFONT UiFont()
	{
		if (!g_ui)
		{
			NONCLIENTMETRICSW ncm = { sizeof(ncm) };
			if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
				g_ui = CreateFontIndirectW(&ncm.lfMessageFont);
		}
		return g_ui ? g_ui : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
	}

	HFONT MonoFont()
	{
		if (!g_mono)
			g_mono = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
								 CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
		return g_mono;
	}
}

// ---- Public API ---------------------------------------------------------------

std::wstring DataFolder()
{
	PWSTR appData = nullptr;
	std::wstring path;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData)
	{
		path = appData;
		if (!path.empty() && path.back() != L'\\') path += L'\\';
		path += L"OBS-Talk";
		CreateDirectoryW(path.c_str(), nullptr);
	}
	if (appData) CoTaskMemFree(appData);
	return path;
}

std::wstring RulesPath()
{
	return DataFolder() + L"\\OBS-Talk Rules.clp";
}

std::wstring ConfigPath()
{
	return DataFolder() + L"\\ClipsRules.json";
}

std::wstring DefaultRulesText()
{
	return
		L"; OBS-Talk CLIPS rules\n"
		L";\n"
		L"; This file is loaded into the CLIPS 6.4 rules engine when OBS-Talk starts\n"
		L"; and whenever you choose Save & Apply in the CLIPS Rules window.\n"
		L"; Add deftemplate, deffacts, deffunction and defrule constructs below.\n"
		L"; Text after a semicolon is a comment.\n"
		L";\n"
		L"; The default speech commands, recording, streaming, studio mode, scene, audio, source, media and window rules are at the end of this file.\n"
		L"\n"
		L"; ============================================================================\n"
		L"; INSTRUCTIONS FOR AN AI ASSISTANT WRITING RULES FOR THIS FILE\n"
		L"; ============================================================================\n"
		L";\n"
		L"; Environment\n"
		L"; - The engine is CLIPS 6.4.2, embedded in OBS-Talk (a Windows app that\n"
		L";   controls OBS Studio over obs-websocket). Use CLIPS 6.4 syntax only.\n"
		L"; - This whole file is loaded as one unit. If any construct has an error,\n"
		L";   nothing is applied and the previous rules stay active, so every\n"
		L";   construct must be valid on its own.\n"
		L"; - After loading, OBS-Talk runs (reset), which asserts every deffacts.\n"
		L";   CLIPS 6.4 has no (initial-fact); do not match on it.\n"
		L"; - Rules fire when OBS-Talk runs the agenda (after every fact it asserts)\n"
		L";   or when the user types (run) in the CLIPS Console. Facts OBS-Talk asserts:\n"
		L";     (speech-heard \"words\")  each phrase the microphone hears that starts with\n"
		L";                             the wake word OBS, without the wake word:\n"
		L";                             \"OBS start recording\" -> \"start recording\".\n"
		L";                             Lowercase, no punctuation, single spaces.\n"
		L";     (obs-recording on|off)  OBS recording state; absent while not connected.\n"
		L";     (obs-streaming on|off)  OBS streaming state; absent while not connected.\n"
		L";     (obs-studio-mode on|off)  whether OBS is in studio mode; absent while not\n"
		L";                             connected. Turn it on or off with\n"
		L";                             (obs-request \"SetStudioModeEnabled\"\n"
		L";                             \"{\\\"studioModeEnabled\\\":true}\").\n"
		L";     (obs-current-scene \"Scene\")  the scene OBS is showing (program scene);\n"
		L";                             absent while not connected.\n"
		L";     (obs-scene \"Scene\" \"spoken name\")  one fact per spoken name of each\n"
		L";                             scene in OBS (Settings > Spoken Names; a scene\n"
		L";                             without spoken names uses its OBS name),\n"
		L";                             normalized like speech-heard.\n"
		L";     (obs-audio-source \"Source\" \"spoken name\")  one fact per spoken name of\n"
		L";                             each audio source in the current scene (and its\n"
		L";                             nested scenes and groups; Settings > Spoken Names,\n"
		L";                             or its OBS name when it has none) and each global\n"
		L";                             audio device (its OBS name); absent while not\n"
		L";                             connected.\n"
		L";     (obs-audio-mute \"Source\" on|off)  whether that audio source is muted.\n"
		L";     (obs-scene-item \"Scene or group\" id \"Source\" on|off)  each source in the\n"
		L";                             current scene and its groups: the scene or group\n"
		L";                             it is in, its sceneItemId there, and whether it\n"
		L";                             is enabled (shown); absent while not connected.\n"
		L";     (obs-scene-source \"Source\" \"spoken name\")  one fact per spoken name of\n"
		L";                             each of those sources (Settings > Spoken Names, or\n"
		L";                             its OBS name when it has none).\n"
		L";     (obs-media-source \"Source\" \"spoken name\")  one fact per spoken name of\n"
		L";                             each media source (Media Source, VLC Video\n"
		L";                             Source, Image Slide Show, ...) in the current\n"
		L";                             scene and its nested scenes and groups.\n"
		L";     (obs-media-state \"Source\" state)  its play state: playing, paused,\n"
		L";                             stopped, ended, opening, buffering, error or none.\n"
		L";     (obs-video-source \"Source\" \"spoken name\")  one fact per spoken name of\n"
		L";                             each source with video (camera, media file,\n"
		L";                             image, capture, ...) in the current scene and its\n"
		L";                             nested scenes and groups.\n"
		L";     (obs-video-control \"Source\" setting hardware|filter)  each video setting\n"
		L";                             OBS-Talk can change on that source: brightness,\n"
		L";                             contrast, hue, saturation, sharpness, gamma,\n"
		L";                             white-balance, backlight-compensation, gain,\n"
		L";                             exposure, focus, zoom, pan, tilt, roll, iris or\n"
		L";                             opacity; hardware = in the camera itself, filter\n"
		L";                             = with a filter OBS-Talk adds to the source.\n"
		L"; - (assert (switch-scene \"Scene\")) switches OBS to that scene (SCENES below).\n"
		L"; - (assert (mute-audio \"Source\")) / (assert (unmute-audio \"Source\")) mutes /\n"
		L";   unmutes an OBS audio source (AUDIO below).\n"
		L"; - (assert (enable-source \"Source\")) / (assert (disable-source \"Source\"))\n"
		L";   shows / hides a source in the current scene (SOURCES below).\n"
		L"; - (assert (play-media \"Source\")), (pause-media ...), (stop-media ...) and\n"
		L";   (restart-media ...) control a media source (MEDIA below).\n"
		L"; - (assert (adjust-video \"Source\" setting increase|decrease|reset)) changes a\n"
		L";   video setting of a source by 5% of its full range or restores its\n"
		L";   default; setting all with reset restores every setting (VIDEO below).\n"
		L";   It calls (video-adjust \"Source\" setting action), which returns TRUE\n"
		L";   when the change was started and FALSE when it cannot be done.\n"
		L"; - (obs-request \"RequestType\") sends an obs-websocket v5 request to OBS,\n"
		L";   such as \"StartRecord\". Pass requestData as a JSON string:\n"
		L";   (obs-request \"SetCurrentProgramScene\" \"{\\\"sceneName\\\":\\\"Game\\\"}\")\n"
		L";   It returns TRUE when sent and FALSE when OBS is not connected.\n"
		L"; - (app-action \"show-main-window\") restores the OBS-Talk main window,\n"
		L";   brings it to the front and gives it the keyboard focus. It returns\n"
		L";   TRUE when OBS-Talk accepted the action and FALSE for an unknown one.\n"
		L"; - (app-action \"open-browser\") adds the browser source \"OBS-Talk Browser\"\n"
		L";   (Google) to the current scene on top, fitted to the canvas, and opens\n"
		L";   its Interact window; if it is already open, it only shows that window.\n"
		L";   (app-action \"close-browser\") removes it. Both return TRUE when started\n"
		L";   and FALSE when OBS is not connected or one is still in progress.\n"
		L"; - Speech commands: add (speech-command (phrase \"words\") (command name))\n"
		L";   facts in a new deffacts, and a defrule that matches ?c <- (command name),\n"
		L";   retracts ?c and does the work. See the SPEECH COMMANDS section below.\n"
		L";   The recognizer listens for every speech-command phrase exactly, after\n"
		L";   the wake word, so list each wording as its own phrase, without \"obs\".\n"
		L"; - (printout t ...) lines appear as \"Output:\" messages in the live view of\n"
		L";   the CLIPS Rules window. (exit) is disabled.\n"
		L";\n"
		L"; What to return\n"
		L"; - Only CLIPS constructs and ; comments, ready to append to the end of this\n"
		L";   file. No Markdown code fences and no prose outside comments.\n"
		L"; - Start each new construct with a short ; comment saying what it does.\n"
		L"; - Use only ASCII. Balance every parenthesis and double quote.\n"
		L"; - Do not repeat or redefine constructs that already exist in this file\n"
		L";   unless asked to change them. Every defrule, deftemplate, deffunction\n"
		L";   and deffacts name must be unique; use lowercase-with-hyphens names.\n"
		L"; - Define a deftemplate before any rule or deffacts that uses it.\n"
		L";\n"
		L"; Construct syntax\n"
		L";   (deftemplate name \"comment\" (slot a) (slot b (default 0)) (multislot c))\n"
		L";   (deffacts name \"comment\" (fact one) (name (a 1) (b 2)))\n"
		L";   (deffunction name (?x ?y) \"comment\" (+ ?x ?y))\n"
		L";   (defrule name \"comment\"\n"
		L";      (declare (salience 0))        ; optional; higher fires first\n"
		L";      ?f <- (pattern ?var)          ; bind a fact address to retract it\n"
		L";      (test (> ?var 3))             ; optional extra condition\n"
		L";      (not (other ?var))            ; optional negated pattern\n"
		L";      =>\n"
		L";      (retract ?f)\n"
		L";      (assert (result ?var))\n"
		L";      (printout t \"Text \" ?var crlf))\n"
		L";\n"
		L"; Good practice\n"
		L"; - Avoid endless loops: a rule that asserts a fact it also matches, or that\n"
		L";   modifies the fact it matched, fires again. Retract the trigger fact or\n"
		L";   add a (not ...) guard.\n"
		L"; - Ordered facts look like (obs recording on); template facts look like\n"
		L";   (name (slot value)). Use a deftemplate when a fact has named fields.\n"
		L";\n"
		L"; Example (commented out; remove the leading semicolons to use it):\n"
		L";\n"
		L"; ; Greets once whenever a (hello ?who) fact is asserted.\n"
		L"; (defrule greet-hello \"Prints a greeting and removes the trigger fact.\"\n"
		L";    ?f <- (hello ?who)\n"
		L";    =>\n"
		L";    (retract ?f)\n"
		L";    (printout t \"Hello, \" ?who \"!\" crlf))\n"
		L";\n"
		L"; Test it in the CLIPS Console: (assert (hello world)) then (run).\n"
		L"; ============================================================================\n"
		+ DefaultRuleConstructs();
}

std::wstring DefaultRuleConstructs()
{
	return
		L"\n"
		L"; ============================================================================\n"
		L"; SPEECH COMMANDS\n"
		L"; ============================================================================\n"
		L"; speech-to-command turns a heard phrase listed in a speech-command fact into\n"
		L"; (command <name>). A rule for that command does the work and retracts it.\n"
		L"\n"
		L"; A spoken phrase and the command it runs.\n"
		L"(deftemplate speech-command \"A spoken phrase (lowercase, no punctuation) and the command it runs.\"\n"
		L"   (slot phrase (type STRING))\n"
		L"   (slot command (type SYMBOL)))\n"
		L"\n"
		L"; Turns a heard phrase into its command.\n"
		L"(defrule speech-to-command \"Turns a heard phrase listed in a speech-command fact into (command <name>).\"\n"
		L"   (declare (salience 10))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (speech-command (phrase ?text) (command ?command))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (command ?command))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": \" ?command crlf))\n"
		L"\n"
		L"; Removes heard phrases that are not speech commands.\n"
		L"(defrule speech-not-a-command \"Removes a heard phrase that matches no speech-command.\"\n"
		L"   (declare (salience -10))\n"
		L"   ?h <- (speech-heard ?)\n"
		L"   =>\n"
		L"   (retract ?h))\n"
		L"\n"
		L"; Removes commands that no rule handled.\n"
		L"(defrule command-not-handled \"Removes a (command ...) fact that no rule handled.\"\n"
		L"   (declare (salience -10))\n"
		L"   ?c <- (command ?command)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"No rule handles the command \" ?command crlf))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; RECORDING\n"
		L"; ============================================================================\n"
		L"\n"
		L"; Spoken phrases that start, stop or toggle recording.\n"
		L"(deffacts recording-speech-commands \"Spoken phrases that start, stop or toggle recording in OBS.\"\n"
		L"   (speech-command (phrase \"start recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"start the recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"start a recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"start recording now\") (command start-recording))\n"
		L"   (speech-command (phrase \"begin recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"begin the recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"turn on recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"turn on the recording\") (command start-recording))\n"
		L"   (speech-command (phrase \"turn recording on\") (command start-recording))\n"
		L"   (speech-command (phrase \"stop recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"stop the recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"stop recording now\") (command stop-recording))\n"
		L"   (speech-command (phrase \"end recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"end the recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"finish recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"turn off recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"turn off the recording\") (command stop-recording))\n"
		L"   (speech-command (phrase \"turn recording off\") (command stop-recording))\n"
		L"   (speech-command (phrase \"toggle recording\") (command toggle-recording))\n"
		L"   (speech-command (phrase \"toggle the recording\") (command toggle-recording))\n"
		L"   (speech-command (phrase \"toggle record\") (command toggle-recording)))\n"
		L"\n"
		L"; Starts recording unless OBS is already recording.\n"
		L"(defrule start-recording \"Starts recording in OBS unless it is already recording.\"\n"
		L"   ?c <- (command start-recording)\n"
		L"   (not (obs-recording on))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"StartRecord\")\n"
		L"      then (printout t \"Starting the recording\" crlf)\n"
		L"      else (printout t \"Cannot start recording: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to start recording while OBS is already recording.\n"
		L"(defrule start-recording-already-on \"Ignores start-recording while OBS is already recording.\"\n"
		L"   ?c <- (command start-recording)\n"
		L"   (obs-recording on)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"OBS is already recording\" crlf))\n"
		L"\n"
		L"; Stops recording unless OBS is known to be stopped.\n"
		L"(defrule stop-recording \"Stops recording in OBS unless it is already stopped.\"\n"
		L"   ?c <- (command stop-recording)\n"
		L"   (not (obs-recording off))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"StopRecord\")\n"
		L"      then (printout t \"Stopping the recording\" crlf)\n"
		L"      else (printout t \"Cannot stop recording: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to stop recording while OBS is not recording.\n"
		L"(defrule stop-recording-already-off \"Ignores stop-recording while OBS is not recording.\"\n"
		L"   ?c <- (command stop-recording)\n"
		L"   (obs-recording off)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"OBS is not recording\" crlf))\n"
		L"\n"
		L"; Starts recording when stopped, and stops it when recording.\n"
		L"(defrule toggle-recording \"Toggles recording in OBS.\"\n"
		L"   ?c <- (command toggle-recording)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"ToggleRecord\")\n"
		L"      then (printout t \"Toggling the recording\" crlf)\n"
		L"      else (printout t \"Cannot toggle recording: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; STREAMING\n"
		L"; ============================================================================\n"
		L"\n"
		L"; Spoken phrases that start, stop or toggle streaming.\n"
		L"(deffacts streaming-speech-commands \"Spoken phrases that start, stop or toggle streaming in OBS.\"\n"
		L"   (speech-command (phrase \"start streaming\") (command start-streaming))\n"
		L"   (speech-command (phrase \"start the stream\") (command start-streaming))\n"
		L"   (speech-command (phrase \"start a stream\") (command start-streaming))\n"
		L"   (speech-command (phrase \"start stream\") (command start-streaming))\n"
		L"   (speech-command (phrase \"start streaming now\") (command start-streaming))\n"
		L"   (speech-command (phrase \"begin streaming\") (command start-streaming))\n"
		L"   (speech-command (phrase \"begin the stream\") (command start-streaming))\n"
		L"   (speech-command (phrase \"turn on streaming\") (command start-streaming))\n"
		L"   (speech-command (phrase \"turn on the stream\") (command start-streaming))\n"
		L"   (speech-command (phrase \"turn streaming on\") (command start-streaming))\n"
		L"   (speech-command (phrase \"go live\") (command start-streaming))\n"
		L"   (speech-command (phrase \"stop streaming\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"stop the stream\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"stop stream\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"stop streaming now\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"end streaming\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"end the stream\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"end stream\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"finish streaming\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"turn off streaming\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"turn off the stream\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"turn streaming off\") (command stop-streaming))\n"
		L"   (speech-command (phrase \"toggle streaming\") (command toggle-streaming))\n"
		L"   (speech-command (phrase \"toggle the stream\") (command toggle-streaming))\n"
		L"   (speech-command (phrase \"toggle stream\") (command toggle-streaming)))\n"
		L"\n"
		L"; Starts streaming unless OBS is already streaming.\n"
		L"(defrule start-streaming \"Starts streaming in OBS unless it is already streaming.\"\n"
		L"   ?c <- (command start-streaming)\n"
		L"   (not (obs-streaming on))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"StartStream\")\n"
		L"      then (printout t \"Starting the stream\" crlf)\n"
		L"      else (printout t \"Cannot start streaming: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to start streaming while OBS is already streaming.\n"
		L"(defrule start-streaming-already-on \"Ignores start-streaming while OBS is already streaming.\"\n"
		L"   ?c <- (command start-streaming)\n"
		L"   (obs-streaming on)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"OBS is already streaming\" crlf))\n"
		L"\n"
		L"; Stops streaming unless OBS is known to be stopped.\n"
		L"(defrule stop-streaming \"Stops streaming in OBS unless it is already stopped.\"\n"
		L"   ?c <- (command stop-streaming)\n"
		L"   (not (obs-streaming off))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"StopStream\")\n"
		L"      then (printout t \"Stopping the stream\" crlf)\n"
		L"      else (printout t \"Cannot stop streaming: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to stop streaming while OBS is not streaming.\n"
		L"(defrule stop-streaming-already-off \"Ignores stop-streaming while OBS is not streaming.\"\n"
		L"   ?c <- (command stop-streaming)\n"
		L"   (obs-streaming off)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"OBS is not streaming\" crlf))\n"
		L"\n"
		L"; Starts streaming when stopped, and stops it when streaming.\n"
		L"(defrule toggle-streaming \"Toggles streaming in OBS.\"\n"
		L"   ?c <- (command toggle-streaming)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"ToggleStream\")\n"
		L"      then (printout t \"Toggling the stream\" crlf)\n"
		L"      else (printout t \"Cannot toggle streaming: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; STUDIO MODE\n"
		L"; ============================================================================\n"
		L"; OBS-Talk asserts (obs-studio-mode on|off) from OBS. obs-websocket has no\n"
		L"; toggle request, so toggle-studio-mode picks on or off from that fact.\n"
		L"\n"
		L"; Spoken phrases that turn studio mode on, off or toggle it.\n"
		L"(deffacts studio-mode-speech-commands \"Spoken phrases that turn studio mode in OBS on, off or toggle it.\"\n"
		L"   (speech-command (phrase \"turn on studio mode\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"turn on the studio mode\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"turn studio mode on\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"studio mode on\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"enable studio mode\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"start studio mode\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"enter studio mode\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"open studio mode\") (command enable-studio-mode))\n"
		L"   (speech-command (phrase \"turn off studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"turn off the studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"turn studio mode off\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"studio mode off\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"disable studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"stop studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"end studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"exit studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"leave studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"close studio mode\") (command disable-studio-mode))\n"
		L"   (speech-command (phrase \"toggle studio mode\") (command toggle-studio-mode))\n"
		L"   (speech-command (phrase \"toggle the studio mode\") (command toggle-studio-mode)))\n"
		L"\n"
		L"; Turns studio mode on unless it is already on.\n"
		L"(defrule enable-studio-mode \"Turns studio mode in OBS on unless it is already on.\"\n"
		L"   ?c <- (command enable-studio-mode)\n"
		L"   (not (obs-studio-mode on))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"SetStudioModeEnabled\" \"{\\\"studioModeEnabled\\\":true}\")\n"
		L"      then (printout t \"Turning studio mode on\" crlf)\n"
		L"      else (printout t \"Cannot turn studio mode on: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to turn studio mode on while it is already on.\n"
		L"(defrule enable-studio-mode-already-on \"Ignores enable-studio-mode while studio mode is already on.\"\n"
		L"   ?c <- (command enable-studio-mode)\n"
		L"   (obs-studio-mode on)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"OBS is already in studio mode\" crlf))\n"
		L"\n"
		L"; Turns studio mode off unless it is known to be off.\n"
		L"(defrule disable-studio-mode \"Turns studio mode in OBS off unless it is already off.\"\n"
		L"   ?c <- (command disable-studio-mode)\n"
		L"   (not (obs-studio-mode off))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"SetStudioModeEnabled\" \"{\\\"studioModeEnabled\\\":false}\")\n"
		L"      then (printout t \"Turning studio mode off\" crlf)\n"
		L"      else (printout t \"Cannot turn studio mode off: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to turn studio mode off while it is already off.\n"
		L"(defrule disable-studio-mode-already-off \"Ignores disable-studio-mode while studio mode is already off.\"\n"
		L"   ?c <- (command disable-studio-mode)\n"
		L"   (obs-studio-mode off)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"OBS is not in studio mode\" crlf))\n"
		L"\n"
		L"; Toggles studio mode: turns it on unless it is known to be on.\n"
		L"(defrule toggle-studio-mode-on \"Toggles studio mode in OBS on when it is off or unknown.\"\n"
		L"   ?c <- (command toggle-studio-mode)\n"
		L"   (not (obs-studio-mode on))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"SetStudioModeEnabled\" \"{\\\"studioModeEnabled\\\":true}\")\n"
		L"      then (printout t \"Toggling studio mode on\" crlf)\n"
		L"      else (printout t \"Cannot toggle studio mode: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Toggles studio mode off when it is on.\n"
		L"(defrule toggle-studio-mode-off \"Toggles studio mode in OBS off when it is on.\"\n"
		L"   ?c <- (command toggle-studio-mode)\n"
		L"   (obs-studio-mode on)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (obs-request \"SetStudioModeEnabled\" \"{\\\"studioModeEnabled\\\":false}\")\n"
		L"      then (printout t \"Toggling studio mode off\" crlf)\n"
		L"      else (printout t \"Cannot toggle studio mode: not connected to OBS\" crlf)))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; SCENES\n"
		L"; ============================================================================\n"
		L"; OBS-Talk asserts (obs-scene \"OBS scene name\" \"spoken name\") for every\n"
		L"; spoken name of every scene in OBS (Settings > Spoken Names; a scene without\n"
		L"; spoken names uses its OBS name) and (obs-current-scene \"OBS scene name\").\n"
		L"; Each scene-switch-prefix followed by a spoken name, e.g. \"switch to game\",\n"
		L"; becomes a scene-switch-phrase that the recognizer listens for. Saying it\n"
		L"; asserts (switch-scene \"OBS scene name\"), which switches OBS to the scene.\n"
		L"\n"
		L"; A spoken phrase and the OBS scene it switches to.\n"
		L"(deftemplate scene-switch-phrase \"A spoken phrase (lowercase, no punctuation) and the OBS scene it switches to.\"\n"
		L"   (slot phrase (type STRING))\n"
		L"   (slot scene (type STRING)))\n"
		L"\n"
		L"; Words said before a scene's spoken name to switch to that scene.\n"
		L"(deffacts scene-switch-prefixes \"Words said before a spoken scene name to switch OBS to that scene (lowercase, no punctuation).\"\n"
		L"   (scene-switch-prefix \"switch to\")\n"
		L"   (scene-switch-prefix \"switch to the\")\n"
		L"   (scene-switch-prefix \"switch to scene\")\n"
		L"   (scene-switch-prefix \"switch scene to\")\n"
		L"   (scene-switch-prefix \"change to\")\n"
		L"   (scene-switch-prefix \"change to the\")\n"
		L"   (scene-switch-prefix \"change scene to\")\n"
		L"   (scene-switch-prefix \"go to\")\n"
		L"   (scene-switch-prefix \"go to the\")\n"
		L"   (scene-switch-prefix \"go to scene\")\n"
		L"   (scene-switch-prefix \"cut to\")\n"
		L"   (scene-switch-prefix \"cut to the\")\n"
		L"   (scene-switch-prefix \"show\")\n"
		L"   (scene-switch-prefix \"show scene\"))\n"
		L"\n"
		L"; Makes a phrase for every spoken scene name and prefix; it goes away with the scene name.\n"
		L"(defrule make-scene-switch-phrases \"Makes a scene-switch-phrase for every spoken scene name and scene-switch-prefix.\"\n"
		L"   (logical (obs-scene ?scene ?spoken)\n"
		L"            (scene-switch-prefix ?prefix))\n"
		L"   =>\n"
		L"   (assert (scene-switch-phrase (phrase (str-cat ?prefix \" \" ?spoken)) (scene ?scene))))\n"
		L"\n"
		L"; Turns a heard scene phrase into (switch-scene \"OBS scene name\").\n"
		L"(defrule speech-to-scene-switch \"Turns a heard scene-switch-phrase into (switch-scene <OBS scene name>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (scene-switch-phrase (phrase ?text) (scene ?scene))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (switch-scene ?scene))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": switch to scene \" ?scene crlf))\n"
		L"\n"
		L"; Returns text as a JSON string: in double quotes, with backslashes and quotes escaped.\n"
		L"(deffunction obs-json-string (?text) \"Returns ?text as a JSON string literal.\"\n"
		L"   (str-cat \"\\\"\" (str-replace (str-replace ?text \"\\\\\" \"\\\\\\\\\") \"\\\"\" \"\\\\\\\"\") \"\\\"\"))\n"
		L"\n"
		L"; Switches OBS to a scene unless it is already showing it.\n"
		L"(defrule switch-scene \"Switches the OBS program scene to the scene in (switch-scene <OBS scene name>).\"\n"
		L"   ?s <- (switch-scene ?scene)\n"
		L"   (not (obs-current-scene ?scene))\n"
		L"   =>\n"
		L"   (retract ?s)\n"
		L"   (if (obs-request \"SetCurrentProgramScene\" (str-cat \"{\\\"sceneName\\\":\" (obs-json-string ?scene) \"}\"))\n"
		L"      then (printout t \"Switching to scene \" ?scene crlf)\n"
		L"      else (printout t \"Cannot switch to scene \" ?scene \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to switch to the scene OBS is already showing.\n"
		L"(defrule switch-scene-already-current \"Ignores switch-scene for the scene OBS is already showing.\"\n"
		L"   ?s <- (switch-scene ?scene)\n"
		L"   (obs-current-scene ?scene)\n"
		L"   =>\n"
		L"   (retract ?s)\n"
		L"   (printout t \"OBS is already showing scene \" ?scene crlf))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; AUDIO\n"
		L"; ============================================================================\n"
		L"; OBS-Talk asserts (obs-audio-source \"OBS source name\" \"spoken name\") for\n"
		L"; every audio source in the current scene (with its nested scenes and groups;\n"
		L"; its names from Settings > Spoken Names, or its OBS name when it has none)\n"
		L"; and every global audio device (OBS Settings > Audio; its OBS name), and\n"
		L"; (obs-audio-mute \"OBS source name\" on|off) with its mute state. Each\n"
		L"; audio-mute-wording around a spoken name, e.g. \"mute mic\", becomes an\n"
		L"; audio-mute-phrase that the recognizer listens for. Saying it asserts\n"
		L"; (mute-audio \"OBS source name\") or (unmute-audio \"OBS source name\").\n"
		L"\n"
		L"; A spoken phrase, the OBS audio source it names and whether it mutes or unmutes it.\n"
		L"(deftemplate audio-mute-phrase \"A spoken phrase (lowercase, no punctuation), the OBS audio source it names and whether it mutes or unmutes it.\"\n"
		L"   (slot phrase (type STRING))\n"
		L"   (slot source (type STRING))\n"
		L"   (slot action (type SYMBOL) (allowed-symbols mute unmute)))\n"
		L"\n"
		L"; Words said before and after an audio source's spoken name to mute or unmute it:\n"
		L"; (audio-mute-wording mute|unmute \"words before\" \"words after\"); \"\" for none.\n"
		L"(deffacts audio-mute-wordings \"Words said before and after a spoken audio source name to mute or unmute it (lowercase, no punctuation; an empty string for none).\"\n"
		L"   (audio-mute-wording mute \"mute\" \"\")\n"
		L"   (audio-mute-wording mute \"mute the\" \"\")\n"
		L"   (audio-mute-wording mute \"mute\" \"audio\")\n"
		L"   (audio-mute-wording mute \"mute the\" \"audio\")\n"
		L"   (audio-mute-wording mute \"silence\" \"\")\n"
		L"   (audio-mute-wording mute \"silence the\" \"\")\n"
		L"   (audio-mute-wording mute \"turn off\" \"\")\n"
		L"   (audio-mute-wording mute \"turn off the\" \"\")\n"
		L"   (audio-mute-wording mute \"turn off\" \"audio\")\n"
		L"   (audio-mute-wording mute \"turn off the\" \"audio\")\n"
		L"   (audio-mute-wording mute \"turn\" \"off\")\n"
		L"   (audio-mute-wording mute \"turn the\" \"off\")\n"
		L"   (audio-mute-wording unmute \"unmute\" \"\")\n"
		L"   (audio-mute-wording unmute \"unmute the\" \"\")\n"
		L"   (audio-mute-wording unmute \"unmute\" \"audio\")\n"
		L"   (audio-mute-wording unmute \"unmute the\" \"audio\")\n"
		L"   (audio-mute-wording unmute \"un mute\" \"\")\n"
		L"   (audio-mute-wording unmute \"un mute the\" \"\")\n"
		L"   (audio-mute-wording unmute \"un mute\" \"audio\")\n"
		L"   (audio-mute-wording unmute \"un mute the\" \"audio\")\n"
		L"   (audio-mute-wording unmute \"turn on\" \"\")\n"
		L"   (audio-mute-wording unmute \"turn on the\" \"\")\n"
		L"   (audio-mute-wording unmute \"turn on\" \"audio\")\n"
		L"   (audio-mute-wording unmute \"turn on the\" \"audio\")\n"
		L"   (audio-mute-wording unmute \"turn\" \"on\")\n"
		L"   (audio-mute-wording unmute \"turn the\" \"on\"))\n"
		L"\n"
		L"; Joins the words before a spoken name, the name and the words after it.\n"
		L"(deffunction audio-mute-phrase-text (?before ?spoken ?after) \"Returns ?before ?spoken ?after separated by single spaces (?after may be empty).\"\n"
		L"   (if (eq ?after \"\")\n"
		L"      then (str-cat ?before \" \" ?spoken)\n"
		L"      else (str-cat ?before \" \" ?spoken \" \" ?after)))\n"
		L"\n"
		L"; Makes a phrase for every spoken audio source name and wording; it goes away with the source.\n"
		L"(defrule make-audio-mute-phrases \"Makes an audio-mute-phrase for every spoken audio source name and audio-mute-wording.\"\n"
		L"   (logical (obs-audio-source ?source ?spoken)\n"
		L"            (audio-mute-wording ?action ?before ?after))\n"
		L"   =>\n"
		L"   (assert (audio-mute-phrase (phrase (audio-mute-phrase-text ?before ?spoken ?after)) (source ?source) (action ?action))))\n"
		L"\n"
		L"; Turns a heard mute phrase into (mute-audio \"OBS source name\").\n"
		L"(defrule speech-to-audio-mute \"Turns a heard audio-mute-phrase that mutes into (mute-audio <OBS source name>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (audio-mute-phrase (phrase ?text) (source ?source) (action mute))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (mute-audio ?source))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": mute \" ?source crlf))\n"
		L"\n"
		L"; Turns a heard unmute phrase into (unmute-audio \"OBS source name\").\n"
		L"(defrule speech-to-audio-unmute \"Turns a heard audio-mute-phrase that unmutes into (unmute-audio <OBS source name>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (audio-mute-phrase (phrase ?text) (source ?source) (action unmute))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (unmute-audio ?source))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": unmute \" ?source crlf))\n"
		L"\n"
		L"; Says so when \"mute ...\" or \"unmute ...\" names no audio source in the current scene.\n"
		L"(defrule audio-mute-source-not-found \"Says so when a heard phrase starts with a mute or unmute wording but names no audio source in the current scene.\"\n"
		L"   (declare (salience -5))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (audio-mute-wording ? ?before \"\")\n"
		L"   (test (and (neq (str-index \"turn\" ?before) 1)\n"
		L"              (eq (str-index (str-cat ?before \" \") ?text) 1)))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (printout t \"No audio source in the current scene matches \\\"\" ?text \"\\\"\" crlf))\n"
		L"\n"
		L"; Mutes an OBS audio source unless it is already muted.\n"
		L"(defrule mute-audio \"Mutes the OBS audio source in (mute-audio <OBS source name>) unless it is already muted.\"\n"
		L"   ?m <- (mute-audio ?source)\n"
		L"   (not (obs-audio-mute ?source on))\n"
		L"   =>\n"
		L"   (retract ?m)\n"
		L"   (if (obs-request \"SetInputMute\" (str-cat \"{\\\"inputName\\\":\" (obs-json-string ?source) \",\\\"inputMuted\\\":true}\"))\n"
		L"      then (printout t \"Muting \" ?source crlf)\n"
		L"      else (printout t \"Cannot mute \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to mute an audio source that is already muted.\n"
		L"(defrule mute-audio-already-muted \"Ignores mute-audio for an audio source that is already muted.\"\n"
		L"   ?m <- (mute-audio ?source)\n"
		L"   (obs-audio-mute ?source on)\n"
		L"   =>\n"
		L"   (retract ?m)\n"
		L"   (printout t ?source \" is already muted\" crlf))\n"
		L"\n"
		L"; Unmutes an OBS audio source unless it is already unmuted.\n"
		L"(defrule unmute-audio \"Unmutes the OBS audio source in (unmute-audio <OBS source name>) unless it is already unmuted.\"\n"
		L"   ?m <- (unmute-audio ?source)\n"
		L"   (not (obs-audio-mute ?source off))\n"
		L"   =>\n"
		L"   (retract ?m)\n"
		L"   (if (obs-request \"SetInputMute\" (str-cat \"{\\\"inputName\\\":\" (obs-json-string ?source) \",\\\"inputMuted\\\":false}\"))\n"
		L"      then (printout t \"Unmuting \" ?source crlf)\n"
		L"      else (printout t \"Cannot unmute \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to unmute an audio source that is not muted.\n"
		L"(defrule unmute-audio-already-unmuted \"Ignores unmute-audio for an audio source that is not muted.\"\n"
		L"   ?m <- (unmute-audio ?source)\n"
		L"   (obs-audio-mute ?source off)\n"
		L"   =>\n"
		L"   (retract ?m)\n"
		L"   (printout t ?source \" is not muted\" crlf))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; SOURCES\n"
		L"; ============================================================================\n"
		L"; OBS-Talk asserts (obs-scene-item \"scene or group\" id \"OBS source name\" on|off)\n"
		L"; for every source in the current scene and in the groups in it (on while it\n"
		L"; is shown; id is its sceneItemId in that scene or group), and\n"
		L"; (obs-scene-source \"OBS source name\" \"spoken name\") for each of its spoken\n"
		L"; names (Settings > Spoken Names, or its OBS name when it has none). Each\n"
		L"; source-enable-wording around a spoken name, e.g. \"hide camera\", becomes a\n"
		L"; source-enable-phrase that the recognizer listens for. Saying it asserts\n"
		L"; (enable-source \"OBS source name\") or (disable-source \"OBS source name\").\n"
		L"\n"
		L"; A spoken phrase, the OBS source it names and whether it enables or disables it.\n"
		L"(deftemplate source-enable-phrase \"A spoken phrase (lowercase, no punctuation), the OBS source it names and whether it enables or disables it.\"\n"
		L"   (slot phrase (type STRING))\n"
		L"   (slot source (type STRING))\n"
		L"   (slot action (type SYMBOL) (allowed-symbols enable disable)))\n"
		L"\n"
		L"; Words said before and after a source's spoken name to enable or disable it:\n"
		L"; (source-enable-wording enable|disable \"words before\" \"words after\"); \"\" for none.\n"
		L"(deffacts source-enable-wordings \"Words said before and after a spoken source name to enable (show) or disable (hide) it (lowercase, no punctuation; an empty string for none).\"\n"
		L"   (source-enable-wording enable \"enable\" \"\")\n"
		L"   (source-enable-wording enable \"enable the\" \"\")\n"
		L"   (source-enable-wording enable \"enable\" \"source\")\n"
		L"   (source-enable-wording enable \"enable the\" \"source\")\n"
		L"   (source-enable-wording enable \"unhide\" \"\")\n"
		L"   (source-enable-wording enable \"unhide the\" \"\")\n"
		L"   (source-enable-wording enable \"un hide\" \"\")\n"
		L"   (source-enable-wording enable \"un hide the\" \"\")\n"
		L"   (source-enable-wording enable \"make\" \"visible\")\n"
		L"   (source-enable-wording enable \"make the\" \"visible\")\n"
		L"   (source-enable-wording disable \"disable\" \"\")\n"
		L"   (source-enable-wording disable \"disable the\" \"\")\n"
		L"   (source-enable-wording disable \"disable\" \"source\")\n"
		L"   (source-enable-wording disable \"disable the\" \"source\")\n"
		L"   (source-enable-wording disable \"hide\" \"\")\n"
		L"   (source-enable-wording disable \"hide the\" \"\")\n"
		L"   (source-enable-wording disable \"make\" \"invisible\")\n"
		L"   (source-enable-wording disable \"make the\" \"invisible\"))\n"
		L"\n"
		L"; Makes a phrase for every spoken source name and wording; it goes away with the source.\n"
		L"(defrule make-source-enable-phrases \"Makes a source-enable-phrase for every spoken source name and source-enable-wording.\"\n"
		L"   (logical (obs-scene-source ?source ?spoken)\n"
		L"            (source-enable-wording ?action ?before ?after))\n"
		L"   =>\n"
		L"   (assert (source-enable-phrase (phrase (str-cat ?before \" \" ?spoken (if (eq ?after \"\") then \"\" else (str-cat \" \" ?after))))\n"
		L"                                 (source ?source) (action ?action))))\n"
		L"\n"
		L"; Turns a heard enable phrase into (enable-source \"OBS source name\").\n"
		L"(defrule speech-to-source-enable \"Turns a heard source-enable-phrase that enables into (enable-source <OBS source name>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (source-enable-phrase (phrase ?text) (source ?source) (action enable))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (enable-source ?source))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": enable \" ?source crlf))\n"
		L"\n"
		L"; Turns a heard disable phrase into (disable-source \"OBS source name\").\n"
		L"(defrule speech-to-source-disable \"Turns a heard source-enable-phrase that disables into (disable-source <OBS source name>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (source-enable-phrase (phrase ?text) (source ?source) (action disable))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (disable-source ?source))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": disable \" ?source crlf))\n"
		L"\n"
		L"; Says so when \"enable ...\", \"disable ...\", \"hide ...\" or \"unhide ...\" names no source in the current scene.\n"
		L"(defrule source-enable-source-not-found \"Says so when a heard phrase starts with an enable or disable wording but names no source in the current scene.\"\n"
		L"   (declare (salience -5))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (source-enable-wording ? ?before \"\")\n"
		L"   (test (eq (str-index (str-cat ?before \" \") ?text) 1))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (printout t \"No source in the current scene matches \\\"\" ?text \"\\\"\" crlf))\n"
		L"\n"
		L"; Enables (shows) each disabled item of the source in the current scene and its groups.\n"
		L"(defrule enable-source-item \"Sends SetSceneItemEnabled for each disabled scene item of the source in (enable-source <OBS source name>).\"\n"
		L"   (declare (salience 1))\n"
		L"   ?e <- (enable-source ?source)\n"
		L"   (obs-scene-item ?scene ?id ?source off)\n"
		L"   =>\n"
		L"   (if (not (obs-request \"SetSceneItemEnabled\" (str-cat \"{\\\"sceneName\\\":\" (obs-json-string ?scene) \",\\\"sceneItemId\\\":\" ?id \",\\\"sceneItemEnabled\\\":true}\")))\n"
		L"      then (retract ?e)\n"
		L"           (printout t \"Cannot enable \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Enables an OBS source of the current scene unless it is already enabled.\n"
		L"(defrule enable-source \"Enables (shows) the OBS source in (enable-source <OBS source name>) in the current scene unless it is already enabled.\"\n"
		L"   ?e <- (enable-source ?source)\n"
		L"   (exists (obs-scene-item ? ? ?source off))\n"
		L"   =>\n"
		L"   (retract ?e)\n"
		L"   (printout t \"Enabling \" ?source crlf))\n"
		L"\n"
		L"; Says so when asked to enable a source that is already enabled.\n"
		L"(defrule enable-source-already-enabled \"Ignores enable-source for a source that is already enabled in the current scene.\"\n"
		L"   ?e <- (enable-source ?source)\n"
		L"   (exists (obs-scene-item ? ? ?source on))\n"
		L"   (not (obs-scene-item ? ? ?source off))\n"
		L"   =>\n"
		L"   (retract ?e)\n"
		L"   (printout t ?source \" is already enabled\" crlf))\n"
		L"\n"
		L"; Says so when asked to enable a source that is not in the current scene.\n"
		L"(defrule enable-source-not-in-scene \"Ignores enable-source for a source that is not in the current scene.\"\n"
		L"   ?e <- (enable-source ?source)\n"
		L"   (not (obs-scene-item ? ? ?source ?))\n"
		L"   =>\n"
		L"   (retract ?e)\n"
		L"   (printout t \"Cannot enable \" ?source \": it is not a source in the current scene\" crlf))\n"
		L"\n"
		L"; Disables (hides) each enabled item of the source in the current scene and its groups.\n"
		L"(defrule disable-source-item \"Sends SetSceneItemEnabled for each enabled scene item of the source in (disable-source <OBS source name>).\"\n"
		L"   (declare (salience 1))\n"
		L"   ?d <- (disable-source ?source)\n"
		L"   (obs-scene-item ?scene ?id ?source on)\n"
		L"   =>\n"
		L"   (if (not (obs-request \"SetSceneItemEnabled\" (str-cat \"{\\\"sceneName\\\":\" (obs-json-string ?scene) \",\\\"sceneItemId\\\":\" ?id \",\\\"sceneItemEnabled\\\":false}\")))\n"
		L"      then (retract ?d)\n"
		L"           (printout t \"Cannot disable \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Disables an OBS source of the current scene unless it is already disabled.\n"
		L"(defrule disable-source \"Disables (hides) the OBS source in (disable-source <OBS source name>) in the current scene unless it is already disabled.\"\n"
		L"   ?d <- (disable-source ?source)\n"
		L"   (exists (obs-scene-item ? ? ?source on))\n"
		L"   =>\n"
		L"   (retract ?d)\n"
		L"   (printout t \"Disabling \" ?source crlf))\n"
		L"\n"
		L"; Says so when asked to disable a source that is already disabled.\n"
		L"(defrule disable-source-already-disabled \"Ignores disable-source for a source that is already disabled in the current scene.\"\n"
		L"   ?d <- (disable-source ?source)\n"
		L"   (exists (obs-scene-item ? ? ?source off))\n"
		L"   (not (obs-scene-item ? ? ?source on))\n"
		L"   =>\n"
		L"   (retract ?d)\n"
		L"   (printout t ?source \" is already disabled\" crlf))\n"
		L"\n"
		L"; Says so when asked to disable a source that is not in the current scene.\n"
		L"(defrule disable-source-not-in-scene \"Ignores disable-source for a source that is not in the current scene.\"\n"
		L"   ?d <- (disable-source ?source)\n"
		L"   (not (obs-scene-item ? ? ?source ?))\n"
		L"   =>\n"
		L"   (retract ?d)\n"
		L"   (printout t \"Cannot disable \" ?source \": it is not a source in the current scene\" crlf))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; MEDIA\n"
		L"; ============================================================================\n"
		L"; OBS-Talk asserts (obs-media-source \"OBS source name\" \"spoken name\") for\n"
		L"; every media source in the current scene (inputs OBS can play: Media Source,\n"
		L"; VLC Video Source, Image Slide Show, ...; with its nested scenes and groups;\n"
		L"; its names from Settings > Spoken Names, or its OBS name when it has none) and\n"
		L"; (obs-media-state \"OBS source name\" playing|paused|stopped|ended|opening|\n"
		L"; buffering|error|none). Each media-control-wording around a spoken name,\n"
		L"; e.g. \"play intro video\", becomes a media-control-phrase that the recognizer\n"
		L"; listens for. Saying it asserts (play-media \"OBS source name\"),\n"
		L"; (pause-media ...), (stop-media ...) or (restart-media ...).\n"
		L"\n"
		L"; A spoken phrase, the OBS media source it names and what it does to it.\n"
		L"(deftemplate media-control-phrase \"A spoken phrase (lowercase, no punctuation), the OBS media source it names and whether it plays, pauses, stops or restarts it.\"\n"
		L"   (slot phrase (type STRING))\n"
		L"   (slot source (type STRING))\n"
		L"   (slot action (type SYMBOL) (allowed-symbols play pause stop restart)))\n"
		L"\n"
		L"; Words said before and after a media source's spoken name to control it:\n"
		L"; (media-control-wording play|pause|stop|restart \"words before\" \"words after\"); \"\" for none.\n"
		L"(deffacts media-control-wordings \"Words said before and after a spoken media source name to play, pause, stop or restart it (lowercase, no punctuation; an empty string for none).\"\n"
		L"   (media-control-wording play \"play\" \"\")\n"
		L"   (media-control-wording play \"play the\" \"\")\n"
		L"   (media-control-wording play \"start\" \"\")\n"
		L"   (media-control-wording play \"start the\" \"\")\n"
		L"   (media-control-wording play \"start playing\" \"\")\n"
		L"   (media-control-wording play \"start playing the\" \"\")\n"
		L"   (media-control-wording play \"resume\" \"\")\n"
		L"   (media-control-wording play \"resume the\" \"\")\n"
		L"   (media-control-wording play \"unpause\" \"\")\n"
		L"   (media-control-wording play \"unpause the\" \"\")\n"
		L"   (media-control-wording play \"un pause\" \"\")\n"
		L"   (media-control-wording play \"un pause the\" \"\")\n"
		L"   (media-control-wording pause \"pause\" \"\")\n"
		L"   (media-control-wording pause \"pause the\" \"\")\n"
		L"   (media-control-wording stop \"stop\" \"\")\n"
		L"   (media-control-wording stop \"stop the\" \"\")\n"
		L"   (media-control-wording stop \"stop playing\" \"\")\n"
		L"   (media-control-wording stop \"stop playing the\" \"\")\n"
		L"   (media-control-wording stop \"end\" \"\")\n"
		L"   (media-control-wording stop \"end the\" \"\")\n"
		L"   (media-control-wording restart \"restart\" \"\")\n"
		L"   (media-control-wording restart \"restart the\" \"\")\n"
		L"   (media-control-wording restart \"replay\" \"\")\n"
		L"   (media-control-wording restart \"replay the\" \"\")\n"
		L"   (media-control-wording restart \"rewind\" \"\")\n"
		L"   (media-control-wording restart \"rewind the\" \"\")\n"
		L"   (media-control-wording restart \"play\" \"again\")\n"
		L"   (media-control-wording restart \"play the\" \"again\")\n"
		L"   (media-control-wording restart \"start\" \"over\")\n"
		L"   (media-control-wording restart \"start the\" \"over\"))\n"
		L"\n"
		L"; Makes a phrase for every spoken media source name and wording; it goes away with the source.\n"
		L"(defrule make-media-control-phrases \"Makes a media-control-phrase for every spoken media source name and media-control-wording.\"\n"
		L"   (logical (obs-media-source ?source ?spoken)\n"
		L"            (media-control-wording ?action ?before ?after))\n"
		L"   =>\n"
		L"   (assert (media-control-phrase (phrase (str-cat ?before \" \" ?spoken (if (eq ?after \"\") then \"\" else (str-cat \" \" ?after))))\n"
		L"                                 (source ?source) (action ?action))))\n"
		L"\n"
		L"; Turns a heard media phrase into (play-media|pause-media|stop-media|restart-media \"OBS source name\").\n"
		L"(defrule speech-to-media-control \"Turns a heard media-control-phrase into (play-media|pause-media|stop-media|restart-media <OBS source name>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (media-control-phrase (phrase ?text) (source ?source) (action ?action))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (switch ?action\n"
		L"      (case play then (assert (play-media ?source)))\n"
		L"      (case pause then (assert (pause-media ?source)))\n"
		L"      (case stop then (assert (stop-media ?source)))\n"
		L"      (case restart then (assert (restart-media ?source))))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": \" ?action \" \" ?source crlf))\n"
		L"\n"
		L"; Says so when \"play ...\", \"pause ...\", \"resume ...\", \"replay ...\" or \"restart ...\" names no media source in the current scene.\n"
		L"(defrule media-control-source-not-found \"Says so when a heard phrase starts with a play, pause, resume, replay or restart wording but names no media source in the current scene.\"\n"
		L"   (declare (salience -5))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (media-control-wording ? ?before \"\")\n"
		L"   (test (and (member$ ?before (create$ \"play\" \"play the\" \"pause\" \"pause the\" \"resume\" \"resume the\" \"replay\" \"replay the\" \"restart\" \"restart the\"))\n"
		L"              (eq (str-index (str-cat ?before \" \") ?text) 1)))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (printout t \"No media source in the current scene matches \\\"\" ?text \"\\\"\" crlf))\n"
		L"\n"
		L"; Returns the requestData of TriggerMediaInputAction for a source and an action.\n"
		L"(deffunction obs-media-action-json (?source ?action) \"Returns the TriggerMediaInputAction requestData for ?source and ?action (PLAY, PAUSE, STOP, RESTART, NEXT or PREVIOUS).\"\n"
		L"   (str-cat \"{\\\"inputName\\\":\" (obs-json-string ?source) \",\\\"mediaAction\\\":\\\"OBS_WEBSOCKET_MEDIA_INPUT_ACTION_\" ?action \"\\\"}\"))\n"
		L"\n"
		L"; Resumes a paused media source where it was paused.\n"
		L"(defrule play-media-resume \"Resumes the paused OBS media source in (play-media <OBS source name>).\"\n"
		L"   ?p <- (play-media ?source)\n"
		L"   (obs-media-state ?source paused)\n"
		L"   =>\n"
		L"   (retract ?p)\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"PLAY\"))\n"
		L"      then (printout t \"Resuming \" ?source crlf)\n"
		L"      else (printout t \"Cannot play \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Plays a stopped or ended media source from the beginning.\n"
		L"(defrule play-media \"Plays the OBS media source in (play-media <OBS source name>) from the beginning unless it is playing or paused.\"\n"
		L"   ?p <- (play-media ?source)\n"
		L"   (not (obs-media-state ?source playing|paused|opening|buffering))\n"
		L"   =>\n"
		L"   (retract ?p)\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"RESTART\"))\n"
		L"      then (printout t \"Playing \" ?source crlf)\n"
		L"      else (printout t \"Cannot play \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to play a media source that is already playing.\n"
		L"(defrule play-media-already-playing \"Ignores play-media for a media source that is already playing.\"\n"
		L"   ?p <- (play-media ?source)\n"
		L"   (obs-media-state ?source playing|opening|buffering)\n"
		L"   =>\n"
		L"   (retract ?p)\n"
		L"   (printout t ?source \" is already playing\" crlf))\n"
		L"\n"
		L"; Pauses a media source unless it is known not to be playing.\n"
		L"(defrule pause-media \"Pauses the OBS media source in (pause-media <OBS source name>) unless it is not playing.\"\n"
		L"   ?p <- (pause-media ?source)\n"
		L"   (not (obs-media-state ?source ~playing&~opening&~buffering))\n"
		L"   =>\n"
		L"   (retract ?p)\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"PAUSE\"))\n"
		L"      then (printout t \"Pausing \" ?source crlf)\n"
		L"      else (printout t \"Cannot pause \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to pause a media source that is already paused.\n"
		L"(defrule pause-media-already-paused \"Ignores pause-media for a media source that is already paused.\"\n"
		L"   ?p <- (pause-media ?source)\n"
		L"   (obs-media-state ?source paused)\n"
		L"   =>\n"
		L"   (retract ?p)\n"
		L"   (printout t ?source \" is already paused\" crlf))\n"
		L"\n"
		L"; Says so when asked to pause a media source that is not playing.\n"
		L"(defrule pause-media-not-playing \"Ignores pause-media for a media source that is stopped, ended or has nothing to play.\"\n"
		L"   ?p <- (pause-media ?source)\n"
		L"   (obs-media-state ?source stopped|ended|none|error)\n"
		L"   =>\n"
		L"   (retract ?p)\n"
		L"   (printout t ?source \" is not playing\" crlf))\n"
		L"\n"
		L"; Stops a media source unless it is already stopped.\n"
		L"(defrule stop-media \"Stops the OBS media source in (stop-media <OBS source name>) unless it is already stopped.\"\n"
		L"   ?s <- (stop-media ?source)\n"
		L"   (not (obs-media-state ?source stopped|ended|none))\n"
		L"   =>\n"
		L"   (retract ?s)\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"STOP\"))\n"
		L"      then (printout t \"Stopping \" ?source crlf)\n"
		L"      else (printout t \"Cannot stop \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Says so when asked to stop a media source that is not playing.\n"
		L"(defrule stop-media-not-playing \"Ignores stop-media for a media source that is already stopped or ended.\"\n"
		L"   ?s <- (stop-media ?source)\n"
		L"   (obs-media-state ?source stopped|ended|none)\n"
		L"   =>\n"
		L"   (retract ?s)\n"
		L"   (printout t ?source \" is not playing\" crlf))\n"
		L"\n"
		L"; Plays a media source again from the beginning.\n"
		L"(defrule restart-media \"Restarts the OBS media source in (restart-media <OBS source name>) from the beginning.\"\n"
		L"   ?r <- (restart-media ?source)\n"
		L"   =>\n"
		L"   (retract ?r)\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"RESTART\"))\n"
		L"      then (printout t \"Restarting \" ?source crlf)\n"
		L"      else (printout t \"Cannot restart \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Spoken phrases that stop or pause every media source in the current scene.\n"
		L"(deffacts media-speech-commands \"Spoken phrases that stop or pause all media sources in the current scene.\"\n"
		L"   (speech-command (phrase \"stop all media\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"stop all the media\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"stop media\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"stop the media\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"stop all playback\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"stop playback\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"stop all videos\") (command stop-all-media))\n"
		L"   (speech-command (phrase \"pause all media\") (command pause-all-media))\n"
		L"   (speech-command (phrase \"pause all the media\") (command pause-all-media))\n"
		L"   (speech-command (phrase \"pause media\") (command pause-all-media))\n"
		L"   (speech-command (phrase \"pause the media\") (command pause-all-media))\n"
		L"   (speech-command (phrase \"pause all playback\") (command pause-all-media))\n"
		L"   (speech-command (phrase \"pause playback\") (command pause-all-media))\n"
		L"   (speech-command (phrase \"pause all videos\") (command pause-all-media)))\n"
		L"\n"
		L"; Stops each media source of the current scene that is playing or paused.\n"
		L"(defrule stop-all-media-item \"Sends TriggerMediaInputAction STOP for each media source that is playing or paused while stop-all-media runs.\"\n"
		L"   (declare (salience 1))\n"
		L"   (command stop-all-media)\n"
		L"   (obs-media-state ?source playing|paused|opening|buffering)\n"
		L"   =>\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"STOP\"))\n"
		L"      then (printout t \"Stopping \" ?source crlf)\n"
		L"      else (printout t \"Cannot stop \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Finishes stop-all-media once every playing media source was asked to stop.\n"
		L"(defrule stop-all-media \"Stops every media source in the current scene that is playing or paused.\"\n"
		L"   ?c <- (command stop-all-media)\n"
		L"   (exists (obs-media-state ? playing|paused|opening|buffering))\n"
		L"   =>\n"
		L"   (retract ?c))\n"
		L"\n"
		L"; Says so when asked to stop all media while nothing is playing.\n"
		L"(defrule stop-all-media-nothing-playing \"Ignores stop-all-media while no media source in the current scene is playing or paused.\"\n"
		L"   ?c <- (command stop-all-media)\n"
		L"   (not (obs-media-state ? playing|paused|opening|buffering))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"No media is playing in the current scene\" crlf))\n"
		L"\n"
		L"; Pauses each media source of the current scene that is playing.\n"
		L"(defrule pause-all-media-item \"Sends TriggerMediaInputAction PAUSE for each media source that is playing while pause-all-media runs.\"\n"
		L"   (declare (salience 1))\n"
		L"   (command pause-all-media)\n"
		L"   (obs-media-state ?source playing)\n"
		L"   =>\n"
		L"   (if (obs-request \"TriggerMediaInputAction\" (obs-media-action-json ?source \"PAUSE\"))\n"
		L"      then (printout t \"Pausing \" ?source crlf)\n"
		L"      else (printout t \"Cannot pause \" ?source \": not connected to OBS\" crlf)))\n"
		L"\n"
		L"; Finishes pause-all-media once every playing media source was asked to pause.\n"
		L"(defrule pause-all-media \"Pauses every media source in the current scene that is playing.\"\n"
		L"   ?c <- (command pause-all-media)\n"
		L"   (exists (obs-media-state ? playing))\n"
		L"   =>\n"
		L"   (retract ?c))\n"
		L"\n"
		L"; Says so when asked to pause all media while nothing is playing.\n"
		L"(defrule pause-all-media-nothing-playing \"Ignores pause-all-media while no media source in the current scene is playing.\"\n"
		L"   ?c <- (command pause-all-media)\n"
		L"   (not (obs-media-state ? playing))\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (printout t \"No media is playing in the current scene\" crlf))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; VIDEO\n"
		L"; ============================================================================\n"
		L"; OBS-Talk asserts (obs-video-source \"OBS source name\" \"spoken name\") for\n"
		L"; every source with video in the current scene (cameras, media files such as\n"
		L"; MP4, images such as JPG, browser sources, captures, ...; with its nested\n"
		L"; scenes and groups) and (obs-video-control \"OBS source name\" setting\n"
		L"; hardware|filter) for every setting OBS-Talk can change on it: hardware\n"
		L"; settings in the camera itself (brightness, contrast, hue, saturation,\n"
		L"; sharpness, gamma, white-balance, backlight-compensation, gain, exposure,\n"
		L"; focus, zoom, pan, tilt, roll, iris; only those the camera supports),\n"
		L"; filter settings with the \"OBS-Talk Color Correction\" filter (brightness,\n"
		L"; contrast, hue, saturation, gamma, opacity) or the \"OBS-Talk Sharpen\" filter\n"
		L"; (sharpness) that OBS-Talk adds to the source. Each video-adjust-wording\n"
		L"; around a setting name and a spoken source name (\"increase brightness of\n"
		L"; camera\") and each video-reset-wording around a spoken source name (\"reset\n"
		L"; camera\") becomes a video-adjust-phrase that the recognizer listens for.\n"
		L"; Saying it asserts (adjust-video \"OBS source name\" setting action), and\n"
		L"; (video-adjust \"OBS source name\" setting increase|decrease|reset) changes the\n"
		L"; setting by 5% of its full range or restores its default (setting all with\n"
		L"; reset restores every setting of the source).\n"
		L"\n"
		L"; A spoken phrase, the OBS video source it names and what it does to which setting.\n"
		L"(deftemplate video-adjust-phrase \"A spoken phrase (lowercase, no punctuation), the OBS video source it names, the setting (or all) and whether it increases, decreases or resets it.\"\n"
		L"   (slot phrase (type STRING))\n"
		L"   (slot source (type STRING))\n"
		L"   (slot setting (type SYMBOL))\n"
		L"   (slot action (type SYMBOL) (allowed-symbols increase decrease reset)))\n"
		L"\n"
		L"; The words said for each video setting: (video-setting-name setting \"words\").\n"
		L"(deffacts video-setting-names \"The words said for each video setting (lowercase, no punctuation).\"\n"
		L"   (video-setting-name brightness \"brightness\")\n"
		L"   (video-setting-name contrast \"contrast\")\n"
		L"   (video-setting-name hue \"hue\")\n"
		L"   (video-setting-name hue \"tint\")\n"
		L"   (video-setting-name saturation \"saturation\")\n"
		L"   (video-setting-name saturation \"color saturation\")\n"
		L"   (video-setting-name saturation \"color\")\n"
		L"   (video-setting-name sharpness \"sharpness\")\n"
		L"   (video-setting-name gamma \"gamma\")\n"
		L"   (video-setting-name white-balance \"white balance\")\n"
		L"   (video-setting-name white-balance \"color temperature\")\n"
		L"   (video-setting-name backlight-compensation \"backlight compensation\")\n"
		L"   (video-setting-name backlight-compensation \"backlight\")\n"
		L"   (video-setting-name gain \"gain\")\n"
		L"   (video-setting-name exposure \"exposure\")\n"
		L"   (video-setting-name focus \"focus\")\n"
		L"   (video-setting-name zoom \"zoom\")\n"
		L"   (video-setting-name pan \"pan\")\n"
		L"   (video-setting-name tilt \"tilt\")\n"
		L"   (video-setting-name roll \"roll\")\n"
		L"   (video-setting-name iris \"iris\")\n"
		L"   (video-setting-name iris \"aperture\")\n"
		L"   (video-setting-name opacity \"opacity\"))\n"
		L"\n"
		L"; Words said around a setting name and a spoken video source name:\n"
		L"; (video-adjust-wording increase|decrease|reset setting-first|source-first \"before\" \"between\" \"after\").\n"
		L"; setting-first: before SETTING between NAME after, e.g. \"increase the brightness of camera\";\n"
		L"; source-first: before NAME between SETTING after, e.g. \"camera brightness up\". \"\" for none.\n"
		L"(deffacts video-adjust-wordings \"Words said around a video setting name and a spoken video source name to increase, decrease or reset the setting (lowercase, no punctuation; an empty string for none).\"\n"
		L"   (video-adjust-wording increase setting-first \"increase\" \"of\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"increase the\" \"of\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"increase the\" \"of the\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"raise\" \"of\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"raise the\" \"of\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"turn up\" \"of\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"turn up the\" \"of\" \"\")\n"
		L"   (video-adjust-wording increase setting-first \"turn up the\" \"of the\" \"\")\n"
		L"   (video-adjust-wording increase source-first \"increase\" \"\" \"\")\n"
		L"   (video-adjust-wording increase source-first \"turn up\" \"\" \"\")\n"
		L"   (video-adjust-wording increase source-first \"\" \"\" \"up\")\n"
		L"   (video-adjust-wording decrease setting-first \"decrease\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"decrease the\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"decrease the\" \"of the\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"lower\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"lower the\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"reduce\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"reduce the\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"turn down\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"turn down the\" \"of\" \"\")\n"
		L"   (video-adjust-wording decrease setting-first \"turn down the\" \"of the\" \"\")\n"
		L"   (video-adjust-wording decrease source-first \"decrease\" \"\" \"\")\n"
		L"   (video-adjust-wording decrease source-first \"lower\" \"\" \"\")\n"
		L"   (video-adjust-wording decrease source-first \"turn down\" \"\" \"\")\n"
		L"   (video-adjust-wording decrease source-first \"\" \"\" \"down\")\n"
		L"   (video-adjust-wording reset setting-first \"reset\" \"of\" \"\")\n"
		L"   (video-adjust-wording reset setting-first \"reset the\" \"of\" \"\")\n"
		L"   (video-adjust-wording reset setting-first \"reset the\" \"of the\" \"\")\n"
		L"   (video-adjust-wording reset setting-first \"restore\" \"of\" \"\")\n"
		L"   (video-adjust-wording reset setting-first \"restore the\" \"of\" \"\")\n"
		L"   (video-adjust-wording reset source-first \"reset\" \"\" \"\"))\n"
		L"\n"
		L"; Words said before and after a spoken video source name to reset all its video settings:\n"
		L"; (video-reset-wording \"words before\" \"words after\"); \"\" for none.\n"
		L"(deffacts video-reset-wordings \"Words said before and after a spoken video source name to restore all its video settings to their defaults (lowercase, no punctuation; an empty string for none).\"\n"
		L"   (video-reset-wording \"reset\" \"\")\n"
		L"   (video-reset-wording \"reset the\" \"\")\n"
		L"   (video-reset-wording \"reset\" \"settings\")\n"
		L"   (video-reset-wording \"reset the\" \"settings\")\n"
		L"   (video-reset-wording \"reset all\" \"settings\")\n"
		L"   (video-reset-wording \"reset\" \"to defaults\")\n"
		L"   (video-reset-wording \"restore\" \"defaults\")\n"
		L"   (video-reset-wording \"restore the\" \"defaults\"))\n"
		L"\n"
		L"; Joins words with single spaces, skipping empty strings.\n"
		L"(deffunction obs-join-words ($?words) \"Joins the non-empty strings in ?words with single spaces.\"\n"
		L"   (bind ?out \"\")\n"
		L"   (foreach ?w ?words\n"
		L"      (if (neq ?w \"\") then (bind ?out (if (eq ?out \"\") then ?w else (str-cat ?out \" \" ?w)))))\n"
		L"   ?out)\n"
		L"\n"
		L"; Makes a phrase for every spoken video source name, setting it has, name of that setting and wording; it goes away with the source.\n"
		L"(defrule make-video-adjust-phrases \"Makes a video-adjust-phrase for every spoken video source name, obs-video-control of the source, video-setting-name and video-adjust-wording.\"\n"
		L"   (logical (obs-video-source ?source ?spoken)\n"
		L"            (obs-video-control ?source ?setting ?)\n"
		L"            (video-setting-name ?setting ?name)\n"
		L"            (video-adjust-wording ?action ?order ?before ?between ?after))\n"
		L"   =>\n"
		L"   (assert (video-adjust-phrase (phrase (if (eq ?order source-first)\n"
		L"                                           then (obs-join-words ?before ?spoken ?between ?name ?after)\n"
		L"                                           else (obs-join-words ?before ?name ?between ?spoken ?after)))\n"
		L"                                (source ?source) (setting ?setting) (action ?action))))\n"
		L"\n"
		L"; Makes a reset-everything phrase for every spoken video source name and video-reset-wording.\n"
		L"(defrule make-video-reset-phrases \"Makes a video-adjust-phrase that resets every setting for each spoken video source name and video-reset-wording.\"\n"
		L"   (logical (obs-video-source ?source ?spoken)\n"
		L"            (video-reset-wording ?before ?after))\n"
		L"   =>\n"
		L"   (assert (video-adjust-phrase (phrase (obs-join-words ?before ?spoken ?after))\n"
		L"                                (source ?source) (setting all) (action reset))))\n"
		L"\n"
		L"; Turns a heard video phrase into (adjust-video \"OBS source name\" setting action).\n"
		L"(defrule speech-to-video-adjust \"Turns a heard video-adjust-phrase into (adjust-video <OBS source name> <setting> <action>).\"\n"
		L"   (declare (salience 9))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (video-adjust-phrase (phrase ?text) (source ?source) (setting ?setting) (action ?action))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (assert (adjust-video ?source ?setting ?action))\n"
		L"   (printout t \"Speech command \\\"\" ?text \"\\\": \" ?action \" \" ?setting \" of \" ?source crlf))\n"
		L"\n"
		L"; Whether a heard phrase starts like a video command.\n"
		L"(deffunction video-adjust-words-p (?text) \"Returns TRUE when ?text starts with an increase, decrease or reset word of the video commands.\"\n"
		L"   (foreach ?w (create$ \"increase \" \"decrease \" \"raise \" \"lower \" \"reduce \" \"turn up \" \"turn down \" \"reset \" \"restore \")\n"
		L"      (if (eq (str-index ?w ?text) 1) then (return TRUE)))\n"
		L"   FALSE)\n"
		L"\n"
		L"; Says so when an increase, decrease or reset phrase names no video source or setting of the current scene.\n"
		L"(defrule video-adjust-source-not-found \"Says so when a heard phrase starts with an increase, decrease or reset word but names no video source and setting in the current scene.\"\n"
		L"   (declare (salience -5))\n"
		L"   ?h <- (speech-heard ?text)\n"
		L"   (test (video-adjust-words-p ?text))\n"
		L"   =>\n"
		L"   (retract ?h)\n"
		L"   (printout t \"No video source and setting in the current scene matches \\\"\" ?text \"\\\"\" crlf))\n"
		L"\n"
		L"; A setting symbol as words: white-balance -> \"white balance\".\n"
		L"(deffunction video-setting-label (?setting) \"Returns the setting symbol ?setting as words (hyphens become spaces).\"\n"
		L"   (bind ?label (str-cat ?setting))\n"
		L"   (bind ?i (str-index \"-\" ?label))\n"
		L"   (while ?i do\n"
		L"      (bind ?label (str-cat (sub-string 1 (- ?i 1) ?label) \" \" (sub-string (+ ?i 1) (str-length ?label) ?label)))\n"
		L"      (bind ?i (str-index \"-\" ?label)))\n"
		L"   ?label)\n"
		L"\n"
		L"; Changes a video setting of a source: the change itself is done by OBS-Talk, which reports the result.\n"
		L"(defrule adjust-video \"Increases, decreases or resets the setting of the OBS video source in (adjust-video <OBS source name> <setting> <action>).\"\n"
		L"   ?a <- (adjust-video ?source ?setting ?action)\n"
		L"   =>\n"
		L"   (retract ?a)\n"
		L"   (bind ?what (if (eq ?setting all) then \"the video settings\" else (str-cat \"the \" (video-setting-label ?setting))))\n"
		L"   (if (video-adjust ?source ?setting ?action)\n"
		L"      then (printout t (switch ?action (case increase then \"Increasing \") (case decrease then \"Decreasing \") (default \"Resetting \"))\n"
		L"                     ?what \" of \" ?source crlf)\n"
		L"      else (printout t \"Cannot \" ?action \" \" ?what \" of \" ?source \": not connected to OBS, or the source does not have that setting\" crlf)))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; BROWSER\n"
		L"; ============================================================================\n"
		L"\n"
		L"; Spoken phrases that open and close the OBS-Talk browser (a browser source showing Google).\n"
		L"(deffacts browser-speech-commands \"Spoken phrases that open and close the OBS-Talk browser source.\"\n"
		L"   (speech-command (phrase \"open browser\") (command open-browser))\n"
		L"   (speech-command (phrase \"open the browser\") (command open-browser))\n"
		L"   (speech-command (phrase \"open google\") (command open-browser))\n"
		L"   (speech-command (phrase \"close browser\") (command close-browser))\n"
		L"   (speech-command (phrase \"close the browser\") (command close-browser))\n"
		L"   (speech-command (phrase \"close google\") (command close-browser)))\n"
		L"\n"
		L"; Adds the OBS-Talk browser to the current scene on top, fitted to the canvas, and opens its Interact window.\n"
		L"(defrule open-browser \"Opens the OBS-Talk browser (Google) on top of the current scene and its Interact window; only one at a time.\"\n"
		L"   ?c <- (command open-browser)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (app-action \"open-browser\")\n"
		L"      then (printout t \"Opening the browser\" crlf)\n"
		L"      else (printout t \"Cannot open the browser: not connected to OBS, or the browser is already being opened or closed\" crlf)))\n"
		L"\n"
		L"; Removes the OBS-Talk browser from OBS, which also closes its Interact window.\n"
		L"(defrule close-browser \"Closes the OBS-Talk browser: removes its browser source from OBS.\"\n"
		L"   ?c <- (command close-browser)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (app-action \"close-browser\")\n"
		L"      then (printout t \"Closing the browser\" crlf)\n"
		L"      else (printout t \"Cannot close the browser: not connected to OBS, or the browser is already being opened or closed\" crlf)))\n"
		L"\n"
		L"; ============================================================================\n"
		L"; OBS-TALK WINDOW\n"
		L"; ============================================================================\n"
		L"\n"
		L"; Spoken phrases that bring the OBS-Talk main window to the front.\n"
		L"(deffacts window-speech-commands \"Spoken phrases that restore the OBS-Talk main window and bring it to the front.\"\n"
		L"   (speech-command (phrase \"talk\") (command talk))\n"
		L"   (speech-command (phrase \"talk to me\") (command talk))\n"
		L"   (speech-command (phrase \"foreground\") (command talk))\n"
		L"   (speech-command (phrase \"to the foreground\") (command talk))\n"
		L"   (speech-command (phrase \"bring to foreground\") (command talk))\n"
		L"   (speech-command (phrase \"bring to the foreground\") (command talk))\n"
		L"   (speech-command (phrase \"bring to front\") (command talk))\n"
		L"   (speech-command (phrase \"bring to the front\") (command talk))\n"
		L"   (speech-command (phrase \"bring forward\") (command talk))\n"
		L"   (speech-command (phrase \"come to the front\") (command talk))\n"
		L"   (speech-command (phrase \"come forward\") (command talk))\n"
		L"   (speech-command (phrase \"on top\") (command talk))\n"
		L"   (speech-command (phrase \"bring to top\") (command talk))\n"
		L"   (speech-command (phrase \"bring to the top\") (command talk))\n"
		L"   (speech-command (phrase \"show yourself\") (command talk))\n"
		L"   (speech-command (phrase \"show window\") (command talk))\n"
		L"   (speech-command (phrase \"show the window\") (command talk))\n"
		L"   (speech-command (phrase \"show main window\") (command talk))\n"
		L"   (speech-command (phrase \"show the main window\") (command talk))\n"
		L"   (speech-command (phrase \"open window\") (command talk))\n"
		L"   (speech-command (phrase \"open the window\") (command talk))\n"
		L"   (speech-command (phrase \"restore window\") (command talk))\n"
		L"   (speech-command (phrase \"restore the window\") (command talk))\n"
		L"   (speech-command (phrase \"pop up\") (command talk))\n"
		L"   (speech-command (phrase \"wake up\") (command talk)))\n"
		L"\n"
		L"; Restores the OBS-Talk main window, brings it to the front and gives it the focus.\n"
		L"(defrule talk \"Restores the OBS-Talk main window, brings it to the front and gives it the keyboard focus.\"\n"
		L"   ?c <- (command talk)\n"
		L"   =>\n"
		L"   (retract ?c)\n"
		L"   (if (app-action \"show-main-window\")\n"
		L"      then (printout t \"Bringing OBS-Talk to the front\" crlf)\n"
		L"      else (printout t \"Cannot bring OBS-Talk to the front\" crlf)))\n";
}

void Initialize()
{
	LOG_INFO(L"Starting CLIPS " + FromUtf8(ot_version()));
	ot_set_request_handler(ObsRequest, nullptr);
	ot_set_action_handler(AppAction, nullptr);
	ot_set_video_handler(VideoAdjust, nullptr);
	const bool existed = GetFileAttributesW(RulesPath().c_str()) != INVALID_FILE_ATTRIBUTES;
	std::wstring err;
	Reload(err);

	nlohmann::json cfg = LoadConfig();
	const std::string hash = Fingerprint(DefaultRuleConstructs());
	std::string savedHash;
	if (auto it = cfg.find(kDefaultRulesHashKey); it != cfg.end() && it->is_string())
		savedHash = it->get<std::string>();
	if (savedHash == hash)
		return;
	if (existed)
	{
		if (!g_loadError.empty())
		{
			LOG_WARN(L"The default rules changed but were not merged: the rules file has errors. "
					 L"They will be merged at the next start.");
			return;
		}
		LOG_INFO(L"The default rules changed (" + FromUtf8(savedHash.empty() ? "none" : savedHash) + L" -> " +
				 FromUtf8(hash) + L"); merging, saving and applying them");
		int added = 0, skipped = 0;
		std::wstring mergeError;
		if (!AddRules(DefaultRuleConstructs(), added, mergeError, true, &skipped))
		{
			AddLog(L"Could not merge the updated default rules: " + mergeError, Logger::Level::Error);
			return;
		}
		AddLog(L"Default rules updated: added " + std::to_wstring(added) + L" new default rule(s); kept " +
			   std::to_wstring(skipped) + L" existing item(s).");
		if (!mergeError.empty())
			AddLog(L"Default rules merge warnings: " + mergeError, Logger::Level::Warning);
	}
	cfg = LoadConfig();
	cfg[kDefaultRulesHashKey] = hash;
	cfg.erase("defaultRulesVersion");
	SaveConfig(cfg);
}

void Shutdown()
{
	LOG_INFO(L"Shutting down the CLIPS engine");
	if (g_env) ot_destroy(g_env);
	g_env = nullptr;
	if (g_mono) DeleteObject(g_mono);
	if (g_ui) DeleteObject(g_ui);
	g_mono = g_ui = nullptr;
}

bool Reload(std::wstring& error)
{
	FlushErrors();
	const std::wstring path = RulesPath();
	bool found = false;
	std::string text = ReadRulesFile(path, found);
	if (!found)
	{
		LOG_INFO(L"Rules file not found; creating it with the default rules: " + path);
		if (WriteRulesFile(path, DefaultRulesText()))
			AddLog(L"Created " + path);
		text = ToUtf8(DefaultRulesText());
	}

	void* env = NewEnvironment(&g_errText, true);
	if (!env)
	{
		error = L"CLIPS could not start.";
		g_loadError = error;
		AddLog(error, Logger::Level::Critical);
		return false;
	}
	if (!LoadRules(env, text, g_errText, error))
	{
		ot_destroy(env);
		g_errText.clear();
		g_loadError = error;
		AddLog(L"Rules failed to load from " + path + L" (see the CLIPS Rules window).", Logger::Level::Error);
		LOG_ERROR(L"CLIPS load errors (the previous rules stay active):\n" + error);
		return false;
	}
	if (g_env) ot_destroy(g_env);
	g_env = env;
	g_outText.clear();
	ot_reset(g_env);
	ApplyStateFacts();
	g_loadError.clear();
	AddLog(L"Rules loaded from " + path);
	// Rules that derive facts from deffacts and state facts (e.g. the scene-switch phrases) fire now, and the
	// recognizer gets the command phrases (Run calls NotifyCommandPhrases).
	Run();
	FlushErrors();
	return true;
}

bool Validate(const std::wstring& text, std::wstring& error)
{
	std::string errSink;
	void* env = NewEnvironment(&errSink, false);
	if (!env)
	{
		error = L"CLIPS could not start.";
		LOG_ERROR(L"Validation failed: " + error);
		return false;
	}
	bool ok = LoadRules(env, ToUtf8(StripCr(text)), errSink, error);
	ot_destroy(env);
	if (ok)
		LOG_DEBUG(L"Rules text is valid (" + std::to_wstring(text.size()) + L" characters)");
	else
		LOG_DEBUG(L"Rules text has errors:\n" + error);
	return ok;
}

std::wstring LoadError() { return g_loadError; }

std::wstring CurrentRulesText()
{
	bool found = false;
	std::string current = ReadRulesFile(RulesPath(), found);
	return StripCr(found ? FromUtf8(current) : DefaultRulesText());
}

void Reset()
{
	LOG_DEBUG(L"Reset working memory");
	if (g_env)
	{
		StatusWindow::AddEvent(L"CLIPS in", L"(reset)");
		ot_reset(g_env);
		ApplyStateFacts();
		Run();
		FlushErrors();
	}
	else LOG_WARN(L"Reset ignored: the rules engine is not loaded");
}

bool Assert(const std::wstring& fact)
{
	const bool ok = g_env && ot_assert(g_env, ToUtf8(fact).c_str()) != 0;
	if (ok)
		LOG_DEBUG(L"Asserted " + fact);
	else
		LOG_WARN(L"Could not assert " + fact + (g_env ? L"" : L" (the rules engine is not loaded)"));
	StatusWindow::AddEvent(L"CLIPS in", L"(assert " + fact + L")" + (ok ? L"" : L" failed"));
	StatusWindow::SetValue(L"CLIPS", L"Last input", fact + (ok ? L"" : L" (failed)"), true);
	return ok;
}

long long Run(long long limit)
{
	if (!g_env)
	{
		LOG_WARN(L"Run ignored: the rules engine is not loaded");
		return 0;
	}
	const long long fired = ot_run(g_env, limit);
	LOG_DEBUG(L"Run fired " + std::to_wstring(fired) + L" rule(s) (limit " + std::to_wstring(limit) + L")");
	StatusWindow::SetValue(L"CLIPS", L"Last run", std::to_wstring(fired) + L" rule(s) fired", true);
	NotifyCommandPhrases();
	return fired;
}

void SetStateFact(const std::wstring& relation, const std::wstring& fact)
{
	SetStateFacts(relation, fact.empty() ? std::vector<std::wstring>{} : std::vector<std::wstring>{ fact });
}

void SetStateFacts(const std::wstring& relation, const std::vector<std::wstring>& facts)
{
	auto it = g_stateFacts.find(relation);
	if (facts.empty() ? it == g_stateFacts.end() : it != g_stateFacts.end() && it->second == facts)
		return;
	if (facts.empty()) g_stateFacts.erase(it);
	else g_stateFacts[relation] = facts;
	std::wstring input;
	if (facts.empty())
		input = L"state fact removed: " + relation;
	else if (facts.size() == 1)
		input = L"state fact " + facts[0];
	else
		input = std::to_wstring(facts.size()) + L" state facts " + relation;
	LOG_INFO(facts.empty() ? L"State fact removed: " + relation : facts.size() == 1 ? L"State fact: " + facts[0] :
			 std::to_wstring(facts.size()) + L" state facts: " + relation);
	if (facts.size() > 1)
	{
		std::wstring list;
		for (const std::wstring& f : facts)
			list += L"\n" + f;
		LOG_DEBUG(L"State facts of " + relation + L":" + list);
	}
	StatusWindow::AddEvent(L"CLIPS in", input);
	StatusWindow::SetValue(L"CLIPS", L"Last input", input, true);
	if (!g_env)
	{
		LOG_WARN(L"State fact not applied: the rules engine is not loaded");
		return;
	}
	if (!ApplyStateFact(relation, facts))
		LOG_WARN(L"Could not assert the state fact(s) of " + relation);
	Run();
	FlushErrors();
}

std::wstring NormalizePhrase(const std::wstring& text)
{
	return NormalizeSpeech(text);
}

std::wstring StringLiteral(const std::wstring& text)
{
	std::wstring o = L"\"";
	for (wchar_t c : text)
	{
		if (c == L'\\' || c == L'"') o += L'\\';
		o += c;
	}
	return o + L"\"";
}

void Heard(const std::wstring& text)
{
	std::wstring phrase = NormalizeSpeech(text);
	if (phrase.empty())
	{
		LOG_DEBUG(L"Ignored a recognized phrase with no words: \"" + text + L"\"");
		return;
	}
	const std::wstring spoken = phrase;
	if (!WakeWord::Strip(phrase))
	{
		StatusWindow::SetValue(L"Speech", L"Last command", L"Ignored \"" + spoken + L"\" (no wake word \"" +
							   std::wstring(WakeWord::Name) + L"\")", true);
		AddLog(L"Ignored: \"" + spoken + L"\" (commands start with \"" + WakeWord::Name + L"\")");
		return;
	}
	StatusWindow::SetValue(L"Speech", L"Last command", L"\"" + phrase + L"\" (sent to CLIPS)", true);
	AddLog(L"Heard: \"" + spoken + L"\" -> \"" + phrase + L"\"");
	if (!Assert(L"(speech-heard \"" + phrase + L"\")"))
		return;
	const long long fired = Run();
	FlushErrors();
	LOG_INFO(L"Heard \"" + phrase + L"\"; " + std::to_wstring(fired) + L" rule(s) fired");
}

void SetObsRequestHandler(std::function<bool(const std::string& requestType, const std::string& jsonData)> handler)
{
	g_obsRequest = std::move(handler);
}

void SetAppActionHandler(std::function<bool(const std::string& action)> handler)
{
	g_appAction = std::move(handler);
}

void SetVideoAdjustHandler(std::function<bool(const std::string& source, const std::string& setting, const std::string& action)> handler)
{
	g_videoAdjust = std::move(handler);
}

void SetCommandPhrasesHandler(std::function<void(const std::vector<std::wstring>& phrases)> handler)
{
	g_onCommandPhrases = std::move(handler);
	g_commandPhrases.clear();
	if (g_onCommandPhrases)
	{
		if (g_env) NotifyCommandPhrases();
		else g_onCommandPhrases(g_commandPhrases);
	}
}

std::wstring EngineSummary()
{
	if (!g_env)
		return L"not running. " + g_loadError;
	long long rules = 0, facts = 0;
	ot_eval_int(g_env, "(length$ (get-defrule-list *))", &rules);
	ot_eval_int(g_env, "(length$ (get-fact-list *))", &facts);
	std::wstring o = L"CLIPS " + FromUtf8(ot_version()) + L" running with " + std::to_wstring(rules) + L" rule(s) and " +
					 std::to_wstring(facts) + L" fact(s).";
	if (!g_loadError.empty()) o += L" The rules file has an error, so the previous rules are still active.";
	return o;
}

std::wstring FactsText()
{
	if (!g_env) return {};
	std::string f;
	ot_command(g_env, "(facts)", AppendText, &f);
	std::wistringstream in(FromUtf8(f));
	std::wstring line, o;
	while (std::getline(in, line))
	{
		if (!line.empty() && line.back() == L'\r') line.pop_back();
		if (line.empty()) continue;
		o += line + L"\n";
	}
	return o;
}

bool Query(const std::wstring& expression, std::wstring& output)
{
	output.clear();
	if (!g_env) return false;
	std::string out;
	const bool ok = ot_command(g_env, ToUtf8(expression).c_str(), AppendText, &out) != 0;
	output = FromUtf8(out);
	if (!ok)
		LOG_DEBUG(L"CLIPS query failed (expected when a template is missing): " + expression);
	return ok;
}

std::wstring LiveView()
{
	FlushErrors();
	std::wstring o = L"Engine: " + EngineSummary();
	if (!g_env)
		o += L"\n";
	else
	{
		o += L"\n\nFacts:\n";
		std::wistringstream in(FactsText());
		std::wstring line;
		bool any = false;
		while (std::getline(in, line))
		{
			o += L"  " + line + L"\n";
			any = true;
		}
		if (!any) o += L"  (none)\n";
	}
	o += L"\nRecent engine messages:\n";
	if (g_log.empty()) o += L"  (none)\n";
	for (const auto& l : g_log)
	{
		wchar_t t[16];
		swprintf_s(t, L"%02u:%02u:%02u", l.time.wHour, l.time.wMinute, l.time.wSecond);
		o += L"  " + std::wstring(t) + L"  " + l.text + L"\n";
	}
	return ToCrLf(o);
}

// ---- Rules editor -------------------------------------------------------------

namespace
{
	enum : int
	{
		ID_TEXT = 100, ID_VALIDATE, ID_SAVE, ID_REVERT, ID_DEFAULTS, ID_FOLDER, ID_STATUS, ID_LIVE, ID_CONSOLE,
		ID_IMPORT, ID_EXPORT, ID_MERGE, ID_SEARCH, ID_PAUSE, ID_MERGE_DEFAULTS
	};
	const UINT_PTR kLiveTimer = 1;
	const wchar_t kEditorTitle[] = L"CLIPS Rules";

	void SetStatus(HWND hWnd, const std::wstring& s)
	{
		SetDlgItemTextW(hWnd, ID_STATUS, s.c_str());
	}

	void SetTitle(HWND hWnd)
	{
		std::wstring t = std::wstring(kEditorTitle) + (g_dirty ? L" *" : L"");
		SetWindowTextW(hWnd, t.c_str());
	}

	// ---- Report dialog ----

	struct ReportState
	{
		std::wstring text;
		bool done = false;
	};

	LRESULT CALLBACK ReportProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		ReportState* st = (ReportState*)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
		switch (msg)
		{
		case WM_CREATE:
		{
			st = (ReportState*)((CREATESTRUCTW*)lParam)->lpCreateParams;
			SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)st);
			HINSTANCE hi = GetModuleHandleW(nullptr);
			HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", ToCrLf(st->text).c_str(),
				WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
				10, 10, 600, 360, hWnd, (HMENU)(UINT_PTR)100, hi, nullptr);
			SendMessageW(h, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			h = CreateWindowW(L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
				510, 380, 100, 26, hWnd, (HMENU)(UINT_PTR)IDOK, hi, nullptr);
			SendMessageW(h, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			SetFocus(GetDlgItem(hWnd, 100));
			return 0;
		}
		case WM_COMMAND:
			if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
				DestroyWindow(hWnd);
			return 0;
		case WM_CLOSE:
			DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			if (st) st->done = true;
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	// Modal read-only report in a scrolling text box, for results too long for a message box.
	void ShowReport(HWND owner, const wchar_t* title, const std::wstring& text)
	{
		static bool registered = false;
		HINSTANCE hi = GetModuleHandleW(nullptr);
		if (!registered)
		{
			WNDCLASSEXW wc = { sizeof(wc) };
			wc.lpfnWndProc = ReportProc;
			wc.hInstance = hi;
			wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
			wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
			wc.lpszClassName = L"ObsTalkClipsReport";
			registered = RegisterClassExW(&wc) != 0;
		}
		ReportState st;
		st.text = text;
		RECT rw = { 0, 0, 620, 416 };
		const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
		AdjustWindowRectEx(&rw, style, FALSE, WS_EX_DLGMODALFRAME);
		RECT ro;
		GetWindowRect(owner, &ro);
		const int ww = rw.right - rw.left, wh = rw.bottom - rw.top;
		HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"ObsTalkClipsReport", title, style,
			ro.left + ((ro.right - ro.left) - ww) / 2, ro.top + 60, ww, wh, owner, nullptr, hi, &st);
		if (!hDlg) return;
		EnableWindow(owner, FALSE);
		ShowWindow(hDlg, SW_SHOW);
		MSG m;
		while (!st.done && GetMessageW(&m, nullptr, 0, 0) > 0)
		{
			if (IsDialogMessageW(hDlg, &m)) continue;
			TranslateMessage(&m);
			DispatchMessageW(&m);
		}
		EnableWindow(owner, TRUE);
		SetForegroundWindow(owner);
		if (m.message == WM_QUIT) PostQuitMessage((int)m.wParam);
	}

	// ---- Search overlay -------------------------------------------------------

	enum : int
	{
		ID_SR_TEXT = 300, ID_SR_CAT, ID_SR_CASE, ID_SR_WORD, ID_SR_WRAP, ID_SR_NEXT, ID_SR_PREV, ID_SR_COUNT,
		ID_SR_CLOSE, ID_SR_INFO
	};
	HWND    g_search = nullptr;
	WNDPROC g_searchEditProc = nullptr;
	const wchar_t* const kSearchCats[] = {
		L"All text", L"Rule names (defrule)", L"Template names (deftemplate)", L"Function names (deffunction)",
		L"Fact set names (deffacts)", L"Comments", L"Strings", L"Code (no comments)" };

	struct TextRange { size_t b, e; };

	// Text ranges that belong to a search category (index into kSearchCats, > 0).
	std::vector<TextRange> SearchRanges(const std::wstring& t, int cat)
	{
		std::vector<TextRange> r;
		const wchar_t* kw = cat == 1 ? L"defrule" : cat == 2 ? L"deftemplate" : cat == 3 ? L"deffunction" :
							cat == 4 ? L"deffacts" : nullptr;
		size_t codeStart = 0;
		for (size_t i = 0; i < t.size(); ++i)
		{
			wchar_t c = t[i];
			if (c == L';')
			{
				size_t e = t.find(L'\n', i);
				if (e == std::wstring::npos) e = t.size();
				if (cat == 5) r.push_back({ i, e });
				if (cat == 7) r.push_back({ codeStart, i });
				codeStart = e;
				i = e;
				continue;
			}
			if (c == L'"')
			{
				size_t j = i + 1;
				while (j < t.size() && t[j] != L'"')
				{
					if (t[j] == L'\\' && j + 1 < t.size()) ++j;
					++j;
				}
				if (cat == 6) r.push_back({ i + 1, (std::min)(j, t.size()) });
				i = j;
				continue;
			}
			if (kw && c == L'(')
			{
				size_t n = wcslen(kw);
				if (t.compare(i + 1, n, kw) == 0 && i + 1 + n < t.size() && iswspace(t[i + 1 + n]))
				{
					size_t s = i + 1 + n;
					while (s < t.size() && iswspace(t[s])) ++s;
					size_t e = s;
					while (e < t.size() && !iswspace(t[e]) && t[e] != L'(' && t[e] != L')') ++e;
					r.push_back({ s, e });
				}
			}
		}
		if (cat == 7) r.push_back({ codeStart, t.size() });
		return r;
	}

	// Finds a query in the rules text. The words of a multi-word query match with any run of
	// spaces, line breaks, hyphens or punctuation between them, so "greet new person" finds
	// greet-new-person. When the words never appear together, lines holding all of them in
	// any order match instead and 'anyOrder' is set.
	std::vector<TextRange> FindMatches(const std::wstring& text, const std::wstring& query, int cat, bool matchCase,
									   bool wholeWord, bool& anyOrder)
	{
		const size_t npos = std::wstring::npos;
		anyOrder = false;
		std::vector<TextRange> out;
		std::vector<std::wstring> words;
		{
			std::wistringstream in(query);
			std::wstring w;
			while (in >> w) words.push_back(w);
		}
		if (words.empty()) return out;
		std::wstring t = text;
		if (!matchCase)
		{
			for (auto& ch : t) ch = towlower(ch);
			for (auto& w : words)
				for (auto& ch : w) ch = towlower(ch);
		}
		auto isWord = [](wchar_t ch) { return iswalnum(ch) || ch == L'_' || ch == L'-'; };
		auto isGap = [](wchar_t ch) { return !iswalnum(ch); };
		std::vector<TextRange> ranges;
		if (cat > 0) ranges = SearchRanges(text, cat);
		auto accept = [&](size_t b, size_t e) {
			if (wholeWord && ((b > 0 && isWord(t[b - 1])) || (e < t.size() && isWord(t[e])))) return false;
			if (cat == 0) return true;
			for (const auto& r : ranges)
				if (b >= r.b && e <= r.e) return true;
			return false;
		};
		// End of the whole phrase starting at p, or npos.
		auto phraseEnd = [&](size_t p) -> size_t {
			size_t e = p;
			for (size_t i = 0; i < words.size(); ++i)
			{
				if (i > 0)
				{
					if (e >= t.size() || !isGap(t[e])) return npos;
					size_t g = e + 1;
					while (g < t.size() && t.compare(g, words[i].size(), words[i]) != 0 && isGap(t[g])) ++g;
					e = g;
				}
				if (t.compare(e, words[i].size(), words[i]) != 0) return npos;
				e += words[i].size();
			}
			return e;
		};
		for (size_t p = t.find(words[0]); p != npos; p = t.find(words[0], p + 1))
		{
			size_t e = phraseEnd(p);
			if (e != npos && accept(p, e)) out.push_back({ p, e });
		}
		if (!out.empty() || words.size() < 2) return out;

		// Fallback: every word somewhere on the same line, in any order.
		std::vector<std::vector<size_t>> hits(words.size());
		for (size_t i = 0; i < words.size(); ++i)
			for (size_t p = t.find(words[i]); p != npos; p = t.find(words[i], p + 1))
				if (accept(p, p + words[i].size())) hits[i].push_back(p);
		for (const auto& h : hits)
			if (h.empty()) return out;
		for (size_t ls = 0; ls < t.size();)
		{
			size_t le = t.find(L'\n', ls);
			if (le == npos) le = t.size();
			size_t b = npos, e = 0;
			bool all = true;
			for (size_t i = 0; i < words.size() && all; ++i)
			{
				auto it = std::lower_bound(hits[i].begin(), hits[i].end(), ls);
				if (it == hits[i].end() || *it + words[i].size() > le) { all = false; break; }
				b = (std::min)(b, *it);
				e = (std::max)(e, *it + words[i].size());
			}
			if (all) out.push_back({ b, e });
			ls = le + 1;
		}
		anyOrder = !out.empty();
		return out;
	}

	void SearchInfo(const std::wstring& s)
	{
		if (g_search) SetDlgItemTextW(g_search, ID_SR_INFO, s.c_str());
	}

	// dir: 1 = next, -1 = previous, 0 = count only.
	void DoSearch(int dir)
	{
		if (!g_editor || !g_search) return;
		HWND ht = GetDlgItem(g_editor, ID_TEXT);
		std::wstring q = GetText(GetDlgItem(g_search, ID_SR_TEXT));
		if (q.empty()) { SearchInfo(L"Type the text to find."); return; }
		int cat = (int)SendDlgItemMessageW(g_search, ID_SR_CAT, CB_GETCURSEL, 0, 0);
		if (cat < 0) cat = 0;
		const bool mc = IsDlgButtonChecked(g_search, ID_SR_CASE) == BST_CHECKED;
		const bool ww = IsDlgButtonChecked(g_search, ID_SR_WORD) == BST_CHECKED;
		const bool wrap = IsDlgButtonChecked(g_search, ID_SR_WRAP) == BST_CHECKED;
		bool anyOrder = false;
		std::vector<TextRange> m = FindMatches(GetText(ht), q, cat, mc, ww, anyOrder);
		if (m.empty()) { SearchInfo(L"Not found."); MessageBeep(MB_ICONASTERISK); return; }
		const std::wstring how = anyOrder ? L" (all words on a line)" : L"";
		if (dir == 0) { SearchInfo(std::to_wstring(m.size()) + (m.size() == 1 ? L" match" : L" matches") + how + L"."); return; }
		DWORD s = 0, e = 0;
		SendMessageW(ht, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
		int idx = -1;
		bool wrapped = false;
		if (dir > 0)
		{
			size_t from = s == e ? s : s + 1;
			for (size_t i = 0; i < m.size(); ++i)
				if (m[i].b >= from) { idx = (int)i; break; }
			if (idx < 0 && wrap) { idx = 0; wrapped = true; }
		}
		else
		{
			for (size_t i = m.size(); i-- > 0;)
				if (m[i].b < s) { idx = (int)i; break; }
			if (idx < 0 && wrap) { idx = (int)m.size() - 1; wrapped = true; }
		}
		if (idx < 0)
		{
			SearchInfo(dir > 0 ? L"No more matches below." : L"No more matches above.");
			MessageBeep(MB_ICONASTERISK);
			return;
		}
		SendMessageW(ht, EM_SETSEL, m[idx].b, m[idx].e);
		SendMessageW(ht, EM_SCROLLCARET, 0, 0);
		SearchInfo(std::to_wstring(idx + 1) + L" of " + std::to_wstring(m.size()) + how + (wrapped ? L" (wrapped)" : L""));
	}

	void PositionSearch()
	{
		if (!g_search || !g_editor) return;
		RECT rt, rs;
		GetWindowRect(GetDlgItem(g_editor, ID_TEXT), &rt);
		GetWindowRect(g_search, &rs);
		SetWindowPos(g_search, nullptr, rt.right - (rs.right - rs.left) - 24, rt.top + 4, 0, 0,
					 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	}

	LRESULT CALLBACK SearchEditProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		if (msg == WM_KEYDOWN)
		{
			if (wParam == VK_RETURN || wParam == VK_F3)
			{
				DoSearch(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
				return 0;
			}
			if (wParam == VK_ESCAPE)
			{
				DestroyWindow(GetParent(hWnd));
				return 0;
			}
		}
		if (msg == WM_CHAR && (wParam == L'\r' || wParam == 27))
			return 0;
		return CallWindowProcW(g_searchEditProc, hWnd, msg, wParam, lParam);
	}

	LRESULT CALLBACK SearchProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
		{
			HINSTANCE hi = GetModuleHandleW(nullptr);
			HFONT ui = UiFont();
			auto make = [&](DWORD ex, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
				HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hWnd,
										 (HMENU)(INT_PTR)id, hi, nullptr);
				SendMessageW(c, WM_SETFONT, (WPARAM)ui, TRUE);
				return c;
			};
			make(0, L"STATIC", L"Find:", 0, 8, 11, 40, 18, -1);
			HWND he = make(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 50, 8, 220, 22, ID_SR_TEXT);
			g_searchEditProc = (WNDPROC)SetWindowLongPtrW(he, GWLP_WNDPROC, (LONG_PTR)SearchEditProc);
			make(0, L"BUTTON", L"Next", WS_TABSTOP | BS_DEFPUSHBUTTON, 278, 7, 72, 24, ID_SR_NEXT);
			make(0, L"STATIC", L"In:", 0, 8, 40, 40, 18, -1);
			HWND hc = make(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 50, 36, 220, 220, ID_SR_CAT);
			for (const wchar_t* c : kSearchCats)
				SendMessageW(hc, CB_ADDSTRING, 0, (LPARAM)c);
			SendMessageW(hc, CB_SETCURSEL, 0, 0);
			make(0, L"BUTTON", L"Prev", WS_TABSTOP | BS_PUSHBUTTON, 278, 35, 72, 24, ID_SR_PREV);
			make(0, L"BUTTON", L"Match case", WS_TABSTOP | BS_AUTOCHECKBOX, 8, 66, 84, 20, ID_SR_CASE);
			make(0, L"BUTTON", L"Whole word", WS_TABSTOP | BS_AUTOCHECKBOX, 96, 66, 84, 20, ID_SR_WORD);
			HWND hw = make(0, L"BUTTON", L"Wrap around", WS_TABSTOP | BS_AUTOCHECKBOX, 184, 66, 90, 20, ID_SR_WRAP);
			SendMessageW(hw, BM_SETCHECK, BST_CHECKED, 0);
			make(0, L"BUTTON", L"Count", WS_TABSTOP | BS_PUSHBUTTON, 278, 63, 72, 24, ID_SR_COUNT);
			make(0, L"STATIC", L"", SS_ENDELLIPSIS | SS_NOPREFIX, 8, 96, 262, 18, ID_SR_INFO);
			make(0, L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, 278, 91, 72, 24, ID_SR_CLOSE);
			return 0;
		}
		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case ID_SR_NEXT:  DoSearch(1);  return 0;
			case ID_SR_PREV:  DoSearch(-1); return 0;
			case ID_SR_COUNT: DoSearch(0);  return 0;
			case ID_SR_CLOSE: DestroyWindow(hWnd); return 0;
			case ID_SR_TEXT:
				if (HIWORD(wParam) == EN_CHANGE) SearchInfo(L"");
				return 0;
			case ID_SR_CAT:
				if (HIWORD(wParam) == CBN_SELCHANGE) SearchInfo(L"");
				return 0;
			}
			break;
		case WM_CLOSE:
			DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			g_search = nullptr;
			if (g_editor) SetFocus(GetDlgItem(g_editor, ID_TEXT));
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	void OpenSearch(HWND editor)
	{
		if (!g_search)
		{
			static bool registered = false;
			HINSTANCE hi = GetModuleHandleW(nullptr);
			if (!registered)
			{
				WNDCLASSEXW wc = { sizeof(wc) };
				wc.lpfnWndProc = SearchProc;
				wc.hInstance = hi;
				wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
				wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
				wc.lpszClassName = L"ObsTalkClipsRulesSearch";
				registered = RegisterClassExW(&wc) != 0;
			}
			const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
			const DWORD ex = WS_EX_TOOLWINDOW;
			RECT r = { 0, 0, 358, 122 };
			AdjustWindowRectEx(&r, style, FALSE, ex);
			g_search = CreateWindowExW(ex, L"ObsTalkClipsRulesSearch", L"Search Rules", style,
									   0, 0, r.right - r.left, r.bottom - r.top, editor, nullptr, hi, nullptr);
			if (!g_search) return;
			PositionSearch();
			ShowWindow(g_search, SW_SHOW);
		}
		HWND ht = GetDlgItem(editor, ID_TEXT);
		DWORD s = 0, e = 0;
		SendMessageW(ht, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
		HWND he = GetDlgItem(g_search, ID_SR_TEXT);
		if (e > s && e - s < 200)
		{
			std::wstring sel = GetText(ht).substr(s, e - s);
			if (sel.find_first_of(L"\r\n") == std::wstring::npos)
				SetWindowTextW(he, sel.c_str());
		}
		SetForegroundWindow(g_search);
		SetFocus(he);
		SendMessageW(he, EM_SETSEL, 0, -1);
	}

	// Ctrl+F and F3 open the search overlay. Pastes clipboard text with its line
	// endings (LF, CR or CR/LF) converted to the CR/LF the edit control needs.
	WNDPROC g_textProc = nullptr;
	LRESULT CALLBACK RulesTextProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		if (msg == WM_KEYDOWN)
		{
			if (wParam == 'F' && GetKeyState(VK_CONTROL) < 0)
			{
				OpenSearch(GetParent(hWnd));
				return 0;
			}
			if (wParam == VK_F3)
			{
				if (g_search) DoSearch(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
				else OpenSearch(GetParent(hWnd));
				return 0;
			}
		}
		if (msg == WM_CHAR && wParam == 6)   // Ctrl+F
			return 0;
		if (msg == WM_PASTE)
		{
			std::wstring clip;
			if (IsClipboardFormatAvailable(CF_UNICODETEXT) && OpenClipboard(hWnd))
			{
				if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
				{
					if (const wchar_t* p = (const wchar_t*)GlobalLock(h))
					{
						clip = p;
						GlobalUnlock(h);
					}
				}
				CloseClipboard();
			}
			std::wstring o;
			for (size_t i = 0; i < clip.size(); i++)
			{
				wchar_t c = clip[i];
				if (c == L'\r')
				{
					if (i + 1 < clip.size() && clip[i + 1] == L'\n') i++;
					o += L"\r\n";
				}
				else if (c == L'\n')
					o += L"\r\n";
				else
					o += c;
			}
			if (!o.empty())
				SendMessageW(hWnd, EM_REPLACESEL, TRUE, (LPARAM)o.c_str());
			return 0;
		}
		return CallWindowProcW(g_textProc, hWnd, msg, wParam, lParam);
	}

	void LoadIntoEditor(HWND hWnd)
	{
		bool found = false;
		std::string text = ReadRulesFile(RulesPath(), found);
		g_loading = true;
		SetDlgItemTextW(hWnd, ID_TEXT, ToCrLf(found ? FromUtf8(text) : DefaultRulesText()).c_str());
		g_loading = false;
		g_dirty = false;
		SetTitle(hWnd);
		SetStatus(hWnd, LoadError().empty() ? L"Loaded " + RulesPath() : L"Active rules have an error: " + LoadError());
	}

	// Asks about unsaved edits; false = cancel.
	bool ConfirmDiscard(HWND hWnd)
	{
		if (!g_dirty) return true;
		int r = MessageBoxW(hWnd, L"Save changes to the CLIPS rules?", kEditorTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
		if (r == IDCANCEL) return false;
		if (r == IDNO) return true;
		SendMessageW(hWnd, WM_COMMAND, ID_SAVE, 0);
		return !g_dirty;
	}

	void Layout(HWND hWnd)
	{
		RECT rc;
		GetClientRect(hWnd, &rc);
		const int w = rc.right, h = rc.bottom, m = 8, bh = 26, sh = 20, liveH = (std::max)(120, h / 4);
		int x = m;
		for (int id : { ID_VALIDATE, ID_SAVE, ID_REVERT, ID_DEFAULTS, ID_FOLDER, ID_PAUSE })
		{
			MoveWindow(GetDlgItem(hWnd, id), x, m, 160, bh, TRUE);
			x += 166;
		}
		x = m;
		const int row2 = m + bh + 6;
		for (int id : { ID_IMPORT, ID_EXPORT, ID_MERGE, ID_MERGE_DEFAULTS, ID_CONSOLE, ID_SEARCH })
		{
			MoveWindow(GetDlgItem(hWnd, id), x, row2, 160, bh, TRUE);
			x += 166;
		}
		const int statusTop = row2 + bh + 6;
		MoveWindow(GetDlgItem(hWnd, ID_STATUS), m, statusTop, (std::max)(50, w - 2 * m), sh, TRUE);
		const int textTop = statusTop + sh + 4;
		const int textH = (std::max)(50, h - textTop - liveH - 2 * m);
		MoveWindow(GetDlgItem(hWnd, ID_TEXT), m, textTop, w - 2 * m, textH, TRUE);
		MoveWindow(GetDlgItem(hWnd, ID_LIVE), m, textTop + textH + m, w - 2 * m, liveH, TRUE);
		PositionSearch();
	}

	// Import, export or merge a rules file chosen by the user.
	void ImportExportMerge(HWND hWnd, int id)
	{
		std::wstring folder = DataFolder();
		wchar_t szFile[MAX_PATH] = {};
		if (id == ID_EXPORT)
			wcsncpy_s(szFile, L"OBS-Talk Rules.clp", _TRUNCATE);
		OPENFILENAMEW ofn = {};
		ofn.lStructSize     = sizeof(ofn);
		ofn.hwndOwner       = hWnd;
		ofn.lpstrFile       = szFile;
		ofn.nMaxFile        = MAX_PATH;
		ofn.lpstrFilter     = L"CLIPS Rules (*.clp)\0*.clp\0All Files\0*.*\0";
		ofn.lpstrInitialDir = folder.c_str();
		ofn.lpstrDefExt     = L"clp";
		const wchar_t* title = id == ID_IMPORT ? L"Import CLIPS Rules" : id == ID_EXPORT ? L"Export CLIPS Rules" : L"Merge CLIPS Rules";
		ofn.lpstrTitle      = id == ID_IMPORT ? L"Import CLIPS Rules File" : id == ID_EXPORT ? L"Export CLIPS Rules File" : L"Merge CLIPS Rules from File";
		if (id == ID_EXPORT)
		{
			ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
			if (!GetSaveFileNameW(&ofn)) return;
			LOG_INFO(std::wstring(L"User exporting the editor rules to ") + szFile);
			if (!WriteRulesFile(szFile, StripCr(GetText(GetDlgItem(hWnd, ID_TEXT)))))
			{
				MessageBoxW(hWnd, (L"Could not write " + std::wstring(szFile)).c_str(), title, MB_OK | MB_ICONERROR);
				return;
			}
			SetStatus(hWnd, L"Exported the editor rules to " + std::wstring(szFile));
			return;
		}
		if (id == ID_MERGE && !ConfirmDiscard(hWnd)) return;
		if (id == ID_IMPORT && g_dirty &&
			MessageBoxW(hWnd, L"Replace your unsaved edits with the imported file?", title, MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
			return;
		ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&ofn)) return;
		LOG_INFO(std::wstring(id == ID_IMPORT ? L"User importing rules from " : L"User merging rules from ") + szFile);
		bool found = false;
		std::wstring text = StripCr(FromUtf8(ReadRulesFile(szFile, found)));
		if (!found)
		{
			LOG_ERROR(std::wstring(L"Could not open ") + szFile);
			MessageBoxW(hWnd, L"Could not open the selected file.", title, MB_OK | MB_ICONERROR);
			return;
		}
		if (text.empty())
		{
			LOG_WARN(std::wstring(L"The selected rules file is empty: ") + szFile);
			MessageBoxW(hWnd, L"The selected file is empty.", title, MB_OK | MB_ICONWARNING);
			return;
		}
		if (id == ID_IMPORT)
		{
			SetDlgItemTextW(hWnd, ID_TEXT, ToCrLf(text).c_str());
			g_dirty = true;
			SetTitle(hWnd);
			std::wstring err;
			SetStatus(hWnd, Validate(text, err) ? L"Imported " + std::wstring(szFile) + L" (not saved yet)."
												 : L"Imported " + std::wstring(szFile) + L" (not saved yet); the rules have errors.");
			return;
		}
		int added = 0;
		std::wstring mergeError;
		bool ok = AddRules(text, added, mergeError);
		LoadIntoEditor(hWnd);
		std::wstring msgText = L"Merged " + std::to_wstring(added) + L" rule(s) into the current CLIPS rules.";
		SetStatus(hWnd, msgText);
		if (!mergeError.empty())
			msgText += L"\n\n" + mergeError;
		if (!ok) msgText = L"Merge failed.\n\n" + msgText;
		else if (!mergeError.empty()) msgText = L"Merge finished with warnings.\n\n" + msgText;
		ShowReport(hWnd, title, msgText);
	}

	LRESULT CALLBACK EditorProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
		{
			HINSTANCE hi = GetModuleHandleW(nullptr);
			struct { int id; const wchar_t* text; } buttons[] = {
				{ ID_VALIDATE, L"Check Rules" }, { ID_SAVE, L"Save && Apply" }, { ID_REVERT, L"Reload From File" },
				{ ID_DEFAULTS, L"Restore Defaults" }, { ID_FOLDER, L"Open Rules Folder" }, { ID_PAUSE, L"Pause Live View" },
				{ ID_IMPORT, L"Import Rules File..." }, { ID_EXPORT, L"Export Rules File..." },
				{ ID_MERGE, L"Merge Rules From File..." }, { ID_MERGE_DEFAULTS, L"Merge Defaults" },
				{ ID_CONSOLE, L"CLIPS Console..." }, { ID_SEARCH, L"Search..." } };
			g_livePaused = false;
			for (auto& b : buttons)
			{
				HWND hb = CreateWindowW(L"BUTTON", b.text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
										0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)b.id, hi, nullptr);
				SendMessageW(hb, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			}
			HWND hs = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS | SS_NOPREFIX,
									0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_STATUS, hi, nullptr);
			SendMessageW(hs, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			HWND ht = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
									  WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL |
									  ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
									  0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_TEXT, hi, nullptr);
			SendMessageW(ht, WM_SETFONT, (WPARAM)MonoFont(), TRUE);
			SendMessageW(ht, EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
			g_textProc = (WNDPROC)SetWindowLongPtrW(ht, GWLP_WNDPROC, (LONG_PTR)RulesTextProc);
			HWND hl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
									  WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
									  0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_LIVE, hi, nullptr);
			SendMessageW(hl, WM_SETFONT, (WPARAM)MonoFont(), TRUE);
			Layout(hWnd);
			LoadIntoEditor(hWnd);
			SetTimer(hWnd, kLiveTimer, 1000, nullptr);
			PostMessageW(hWnd, WM_TIMER, kLiveTimer, 0);
			return 0;
		}
		case WM_SIZE:
			Layout(hWnd);
			return 0;
		case WM_MOVE:
			PositionSearch();
			return 0;
		case WM_SETFOCUS:
			SetFocus(GetDlgItem(hWnd, ID_TEXT));
			return 0;
		case WM_GETMINMAXINFO:
			((MINMAXINFO*)lParam)->ptMinTrackSize = { 1030, 400 };
			return 0;
		case WM_TIMER:
			if (wParam == kLiveTimer && !g_livePaused)
			{
				HWND hl = GetDlgItem(hWnd, ID_LIVE);
				std::wstring v = LiveView();
				if (v != GetText(hl))
				{
					SetWindowTextW(hl, v.c_str());
					int n = GetWindowTextLengthW(hl);
					SendMessageW(hl, EM_SETSEL, n, n);
					SendMessageW(hl, EM_SCROLLCARET, 0, 0);
				}
			}
			return 0;
		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case ID_SEARCH:
				OpenSearch(hWnd);
				return 0;
			case ID_PAUSE:
				g_livePaused = !g_livePaused;
				SetDlgItemTextW(hWnd, ID_PAUSE, g_livePaused ? L"Resume Live View" : L"Pause Live View");
				SetStatus(hWnd, g_livePaused ? L"Live view paused. Choose Resume Live View to update it."
											 : L"Live view resumed.");
				if (!g_livePaused) PostMessageW(hWnd, WM_TIMER, kLiveTimer, 0);
				return 0;
			case ID_TEXT:
				if (HIWORD(wParam) == EN_CHANGE && !g_loading && !g_dirty)
				{
					g_dirty = true;
					SetTitle(hWnd);
				}
				return 0;
			case ID_VALIDATE:
			{
				std::wstring err;
				LOG_INFO(L"User clicked Check Rules");
				if (Validate(GetText(GetDlgItem(hWnd, ID_TEXT)), err))
					SetStatus(hWnd, L"The rules are valid.");
				else
				{
					LOG_WARN(L"Check Rules found errors:\n" + err);
					SetStatus(hWnd, L"The rules have errors.");
					MessageBoxW(hWnd, err.c_str(), L"CLIPS Rules - errors", MB_OK | MB_ICONWARNING);
				}
				return 0;
			}
			case ID_SAVE:
			{
				std::wstring text = StripCr(GetText(GetDlgItem(hWnd, ID_TEXT))), err;
				LOG_INFO(L"User clicked Save & Apply");
				if (!Validate(text, err))
				{
					LOG_WARN(L"Rules not saved because CLIPS reported errors:\n" + err);
					SetStatus(hWnd, L"Not saved: the rules have errors.");
					MessageBoxW(hWnd, (L"The rules were not saved because CLIPS reported errors:\n\n" + err).c_str(),
								L"CLIPS Rules - errors", MB_OK | MB_ICONWARNING);
					return 0;
				}
				if (!WriteRulesFile(RulesPath(), text))
				{
					MessageBoxW(hWnd, (L"Could not write " + RulesPath()).c_str(), kEditorTitle, MB_OK | MB_ICONERROR);
					return 0;
				}
				g_dirty = false;
				SetTitle(hWnd);
				SetStatus(hWnd, Reload(err) ? L"Saved and applied: " + RulesPath() : L"Saved, but loading failed: " + err);
				PostMessageW(hWnd, WM_TIMER, kLiveTimer, 0);
				return 0;
			}
			case ID_REVERT:
				if (g_dirty && MessageBoxW(hWnd, L"Discard your edits and reload the rules file?", kEditorTitle,
										   MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
					return 0;
				LOG_INFO(L"User reloaded the rules from the file into the editor");
				LoadIntoEditor(hWnd);
				return 0;
			case ID_DEFAULTS:
				if (MessageBoxW(hWnd, L"Replace the editor text with the default rules?\nNothing is saved until you choose Save & Apply.",
								kEditorTitle, MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
					return 0;
				LOG_INFO(L"User restored the default rules in the editor (not saved yet)");
				SetDlgItemTextW(hWnd, ID_TEXT, ToCrLf(DefaultRulesText()).c_str());
				g_dirty = true;
				SetTitle(hWnd);
				SetStatus(hWnd, L"Default rules restored in the editor (not saved yet).");
				return 0;
			case ID_MERGE_DEFAULTS:
			{
				const wchar_t* title = L"Merge Default Rules";
				if (MessageBoxW(hWnd, L"Add the default rules that are missing from the current rules?\n\n"
									  L"Rules, templates, functions, fact sets and globals you already have are kept as they are. "
									  L"The merged rules are saved and applied at once.",
								title, MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
					return 0;
				if (!ConfirmDiscard(hWnd)) return 0;
				LOG_INFO(L"User merging the default rules into the current rules");
				int added = 0, skipped = 0;
				std::wstring mergeError;
				bool ok = AddRules(DefaultRuleConstructs(), added, mergeError, true, &skipped);
				LoadIntoEditor(hWnd);
				std::wstring msgText = L"Merged " + std::to_wstring(added) + L" default rule(s) into the current CLIPS rules. "
									   + std::to_wstring(skipped) + L" item(s) you already have were kept unchanged.";
				SetStatus(hWnd, msgText);
				if (!mergeError.empty())
					msgText += L"\n\n" + mergeError;
				if (!ok) msgText = L"Merge failed.\n\n" + msgText;
				else if (!mergeError.empty()) msgText = L"Merge finished with warnings.\n\n" + msgText;
				ShowReport(hWnd, title, msgText);
				return 0;
			}
			case ID_FOLDER:
				LOG_INFO(L"User opened the rules folder " + DataFolder());
				ShellExecuteW(hWnd, L"open", DataFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
				return 0;
			case ID_CONSOLE:
				LOG_INFO(L"User opened the CLIPS Console");
				OpenConsole(hWnd);
				return 0;
			case ID_IMPORT:
			case ID_EXPORT:
			case ID_MERGE:
				ImportExportMerge(hWnd, LOWORD(wParam));
				return 0;
			}
			break;
		case WM_CLOSE:
			if (ConfirmDiscard(hWnd))
				DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			KillTimer(hWnd, kLiveTimer);
			SavePlacement("editor", hWnd);
			g_editor = nullptr;
			g_dirty = false;
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}
}

namespace
{
	// Splits CLIPS text into top-level constructs, keeping any comment lines in front of each.
	std::vector<std::wstring> SplitConstructs(const std::wstring& text)
	{
		std::vector<std::wstring> constructs;
		size_t chunkStart = 0;
		int depth = 0;
		bool inStr = false;
		for (size_t i = 0; i < text.size(); ++i)
		{
			wchar_t c = text[i];
			if (inStr)
			{
				if (c == L'\\' && i + 1 < text.size()) ++i;
				else if (c == L'"') inStr = false;
				continue;
			}
			if (c == L';')
			{
				while (i < text.size() && text[i] != L'\n') ++i;
				continue;
			}
			if (c == L'"') inStr = true;
			else if (c == L'(') ++depth;
			else if (c == L')' && depth > 0 && --depth == 0)
			{
				std::wstring chunk = text.substr(chunkStart, i + 1 - chunkStart);
				size_t b = chunk.find_first_not_of(L" \t\n");
				if (b != std::wstring::npos) constructs.push_back(chunk.substr(b));
				chunkStart = i + 1;
			}
		}
		return constructs;
	}

	// Names a construct defines, such as "deffunction greet" or "defglobal ?*limit*".
	std::vector<std::wstring> ConstructKeys(const std::wstring& construct)
	{
		// Top-level (depth 1) tokens, ignoring comments, strings and nested lists.
		std::vector<std::wstring> tokens;
		std::wstring tok;
		int depth = 0;
		auto flush = [&]() { if (!tok.empty()) { if (depth == 1) tokens.push_back(tok); tok.clear(); } };
		for (size_t i = 0; i < construct.size(); ++i)
		{
			wchar_t c = construct[i];
			if (c == L';')
			{
				flush();
				while (i < construct.size() && construct[i] != L'\n') ++i;
				continue;
			}
			if (c == L'"')
			{
				flush();
				for (++i; i < construct.size() && construct[i] != L'"'; ++i)
					if (construct[i] == L'\\') ++i;
				continue;
			}
			if (c == L'(' || c == L')' || iswspace(c))
			{
				flush();
				if (c == L'(') ++depth;
				else if (c == L')' && --depth <= 0) break;
				continue;
			}
			tok += c;
		}
		std::vector<std::wstring> keys;
		if (tokens.size() < 2) return keys;
		const std::wstring& type = tokens[0];
		if (type == L"defglobal")
		{
			for (size_t i = 1; i + 1 < tokens.size(); ++i)
				if (tokens[i].size() > 3 && tokens[i].compare(0, 2, L"?*") == 0 && tokens[i + 1] == L"=")
					keys.push_back(type + L" " + tokens[i]);
		}
		else if (type == L"defrule" || type == L"deftemplate" || type == L"deffunction" || type == L"deffacts" ||
				 type == L"defgeneric" || type == L"defclass" || type == L"definstances" || type == L"defmodule")
			keys.push_back(type + L" " + tokens[1]);
		return keys;
	}
}

bool AddRules(const std::wstring& rulesText, int& added, std::wstring& error, bool skipExisting, int* skipped)
{
	added = 0;
	if (skipped) *skipped = 0;
	error.clear();
	std::vector<std::wstring> constructs = SplitConstructs(StripCr(rulesText));
	std::wstring current = CurrentRulesText();

	std::set<std::wstring> existing;
	if (skipExisting)
		for (const auto& c : SplitConstructs(current))
			for (auto& k : ConstructKeys(c))
				existing.insert(k);

	std::wstring appended;
	for (const auto& c : constructs)
	{
		std::vector<std::wstring> keys;
		if (skipExisting)
		{
			keys = ConstructKeys(c);
			if (std::any_of(keys.begin(), keys.end(), [&](const std::wstring& k) { return existing.count(k) > 0; }))
			{
				if (skipped) ++*skipped;
				continue;
			}
		}
		size_t p = c.find(L"(defrule");
		if (p != std::wstring::npos)
		{
			std::wistringstream ns(c.substr(p + 8));
			std::wstring name;
			ns >> name;
			if (name.empty()) continue;
			std::wstring all = current + appended;
			bool dup = false;
			for (size_t at = all.find(L"(defrule " + name); at != std::wstring::npos; at = all.find(L"(defrule " + name, at + 1))
			{
				size_t e = at + 9 + name.size();
				if (e >= all.size() || iswspace(all[e])) { dup = true; break; }
			}
			if (dup) { error += L"Skipped duplicate rule " + name + L".\n"; continue; }
		}
		std::wstring err;
		if (!Validate(current + appended + L"\n\n" + c + L"\n", err))
		{
			error += L"Skipped a rule with CLIPS errors: " + err + L"\n";
			continue;
		}
		appended += L"\n\n" + c;
		existing.insert(keys.begin(), keys.end());
		if (p != std::wstring::npos) ++added;
	}
	if (appended.empty())
	{
		LOG_INFO(L"Merge added nothing (" + std::to_wstring(skipped ? *skipped : 0) + L" existing item(s) kept)" +
				 (error.empty() ? L"" : L":\n" + error));
		return true;
	}
	appended += L"\n";
	if (!WriteRulesFile(RulesPath(), current + appended))
	{
		added = 0;
		error += L"Could not write " + RulesPath() + L".\n";
		LOG_ERROR(L"Merge failed:\n" + error);
		return false;
	}
	LOG_INFO(L"Merged " + std::to_wstring(added) + L" rule(s) into " + RulesPath() + L" (" +
			 std::to_wstring(skipped ? *skipped : 0) + L" existing item(s) kept)" + (error.empty() ? L"" : L":\n" + error));
	std::wstring err;
	if (!Reload(err))
		error += L"Rules were saved, but loading failed: " + err + L"\n";
	if (g_editor)
	{
		if (!g_dirty)
			LoadIntoEditor(g_editor);
		else
		{
			HWND ht = GetDlgItem(g_editor, ID_TEXT);
			int n = GetWindowTextLengthW(ht);
			SendMessageW(ht, EM_SETSEL, n, n);
			std::wstring ins = ToCrLf(appended);
			SendMessageW(ht, EM_REPLACESEL, FALSE, (LPARAM)ins.c_str());
		}
	}
	return true;
}

// ---- CLIPS console ---------------------------------------------------------------

namespace
{
	enum : int { ID_CON_OUT = 200, ID_CON_IN, ID_CON_RUN, ID_CON_CLEAR, ID_CON_LIVE };
	const UINT_PTR kConLiveTimer = 1;
	const UINT     kConLiveMs = 1000;
	const size_t   kConHistoryMax = 50;   // commands kept in ClipsRules.json

	HWND                      g_console = nullptr;
	std::wstring              g_conLiveCmd;
	WNDPROC                   g_conInProc = nullptr;
	std::vector<std::wstring> g_conHistory;
	size_t                    g_conHistPos = 0;
	bool                      g_conHistoryLoaded = false;

	std::wstring ConsoleIntro()
	{
		return
			L"CLIPS " + FromUtf8(ot_version()) + L" console for the live OBS-Talk rules engine. Type a command and press Enter.\n"
			L"Up and Down recall earlier commands.\n"
			L"\n"
			L"Useful commands:\n"
			L"  (facts)                 facts in working memory\n"
			L"  (rules)                 names of the loaded rules\n"
			L"  (ppdefrule name)        show one rule\n"
			L"  (agenda)                rules waiting to fire\n"
			L"  (matches name)          what a rule is matching\n"
			L"  (list-deftemplates)     fact templates\n"
			L"  (assert (hello world))  add a fact, then (run) to test rules\n"
			L"  (reset)                 remove all facts and assert the deffacts\n"
			L"  (run)                   fire the rules on the agenda\n"
			L"  (+ 2 3)                 any CLIPS function\n"
			L"\n"
			L"Rules typed here (defrule ...) stay until the rules file is reloaded; save them in the\n"
			L"CLIPS Rules window to keep them.\n"
			L"Disabled for safety: exit (it would close OBS-Talk at once).\n\n";
	}

	void ConsoleAppend(HWND hWnd, const std::wstring& s)
	{
		HWND ho = GetDlgItem(hWnd, ID_CON_OUT);
		int n = GetWindowTextLengthW(ho);
		SendMessageW(ho, EM_SETSEL, n, n);
		SendMessageW(ho, EM_REPLACESEL, FALSE, (LPARAM)ToCrLf(s).c_str());
		SendMessageW(ho, EM_SCROLLCARET, 0, 0);
	}

	std::wstring ConsoleExec(const std::wstring& cmd)
	{
		std::string out;
		if (!g_env)
			out = "The rules engine is not loaded. Fix the rules in the CLIPS Rules window first.\n";
		else
		{
			ot_command(g_env, ToUtf8(cmd).c_str(), AppendText, &out);
			NotifyCommandPhrases();
		}
		if (!out.empty() && out.back() != '\n') out += '\n';
		return FromUtf8(out);
	}

	void ConsoleRun(HWND hWnd)
	{
		HWND hi = GetDlgItem(hWnd, ID_CON_IN);
		std::wstring cmd = GetText(hi);
		size_t b = cmd.find_first_not_of(L" \t"), e = cmd.find_last_not_of(L" \t");
		if (b == std::wstring::npos) return;
		cmd = cmd.substr(b, e - b + 1);
		if (g_conHistory.empty() || g_conHistory.back() != cmd)
			g_conHistory.push_back(cmd);
		g_conHistPos = g_conHistory.size();
		SetWindowTextW(hi, L"");

		g_conLiveCmd = cmd;
		LOG_INFO(L"Console command: " + cmd);
		StatusWindow::AddEvent(L"CLIPS in", L"console: " + cmd);
		ConsoleAppend(hWnd, L"CLIPS> " + cmd + L"\n");
		ConsoleAppend(hWnd, ConsoleExec(cmd));
	}

	// Live mode: re-run the last command and replace the output with the fresh result.
	void ConsoleLiveTick(HWND hWnd)
	{
		if (g_conLiveCmd.empty()) return;
		const std::wstring text = ToCrLf(L"CLIPS> " + g_conLiveCmd + L"    (live)\n" + ConsoleExec(g_conLiveCmd));
		HWND ho = GetDlgItem(hWnd, ID_CON_OUT);
		if (GetText(ho) == text) return;
		const int first = (int)SendMessageW(ho, EM_GETFIRSTVISIBLELINE, 0, 0);
		SetWindowTextW(ho, text.c_str());
		SendMessageW(ho, EM_LINESCROLL, 0, first);
	}

	void LoadConsoleHistory()
	{
		if (g_conHistoryLoaded) return;
		g_conHistoryLoaded = true;
		nlohmann::json cfg = LoadConfig();
		auto it = cfg.find("consoleHistory");
		if (it == cfg.end() || !it->is_array()) return;
		for (const auto& v : *it)
			if (v.is_string())
				g_conHistory.push_back(FromUtf8(v.get<std::string>()));
		g_conHistPos = g_conHistory.size();
	}

	void SaveConsoleHistory()
	{
		nlohmann::json list = nlohmann::json::array();
		size_t start = g_conHistory.size() > kConHistoryMax ? g_conHistory.size() - kConHistoryMax : 0;
		for (size_t i = start; i < g_conHistory.size(); ++i)
			list.push_back(ToUtf8(g_conHistory[i]));
		nlohmann::json cfg = LoadConfig();
		cfg["consoleHistory"] = list;
		SaveConfig(cfg);
	}

	LRESULT CALLBACK ConsoleInputProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		if (msg == WM_KEYDOWN)
		{
			if (wParam == VK_RETURN)
			{
				ConsoleRun(GetParent(h));
				return 0;
			}
			if ((wParam == VK_UP || wParam == VK_DOWN) && !g_conHistory.empty())
			{
				if (wParam == VK_UP && g_conHistPos > 0) --g_conHistPos;
				else if (wParam == VK_DOWN && g_conHistPos < g_conHistory.size()) ++g_conHistPos;
				const std::wstring t = g_conHistPos < g_conHistory.size() ? g_conHistory[g_conHistPos] : L"";
				SetWindowTextW(h, t.c_str());
				SendMessageW(h, EM_SETSEL, t.size(), t.size());
				return 0;
			}
		}
		if (msg == WM_CHAR && (wParam == L'\r' || wParam == L'\n'))
			return 0;   // no beep on Enter
		return CallWindowProcW(g_conInProc, h, msg, wParam, lParam);
	}

	void ConsoleLayout(HWND hWnd)
	{
		RECT rc;
		GetClientRect(hWnd, &rc);
		const int w = rc.right, h = rc.bottom, m = 8, bh = 26, bw = 80, lw = 60;
		MoveWindow(GetDlgItem(hWnd, ID_CON_OUT), m, m, w - 2 * m, (std::max)(40, h - bh - 3 * m), TRUE);
		const int y = h - bh - m;
		MoveWindow(GetDlgItem(hWnd, ID_CON_IN), m, y, (std::max)(50, w - 2 * bw - lw - 5 * m), bh, TRUE);
		MoveWindow(GetDlgItem(hWnd, ID_CON_LIVE), w - 2 * bw - lw - 3 * m, y, lw, bh, TRUE);
		MoveWindow(GetDlgItem(hWnd, ID_CON_RUN), w - 2 * bw - 2 * m, y, bw, bh, TRUE);
		MoveWindow(GetDlgItem(hWnd, ID_CON_CLEAR), w - bw - m, y, bw, bh, TRUE);
	}

	LRESULT CALLBACK ConsoleProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
		{
			HINSTANCE hi = GetModuleHandleW(nullptr);
			HWND ho = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
									  WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
									  ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
									  0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_CON_OUT, hi, nullptr);
			SendMessageW(ho, WM_SETFONT, (WPARAM)MonoFont(), TRUE);
			SendMessageW(ho, EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
			HWND hin = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
									   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
									   0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_CON_IN, hi, nullptr);
			SendMessageW(hin, WM_SETFONT, (WPARAM)MonoFont(), TRUE);
			g_conInProc = (WNDPROC)SetWindowLongPtrW(hin, GWLP_WNDPROC, (LONG_PTR)ConsoleInputProc);
			HWND hb = CreateWindowW(L"BUTTON", L"Run", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
									0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_CON_RUN, hi, nullptr);
			SendMessageW(hb, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			hb = CreateWindowW(L"BUTTON", L"Clear", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
							   0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_CON_CLEAR, hi, nullptr);
			SendMessageW(hb, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			hb = CreateWindowW(L"BUTTON", L"Live", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
							   0, 0, 0, 0, hWnd, (HMENU)(UINT_PTR)ID_CON_LIVE, hi, nullptr);
			SendMessageW(hb, WM_SETFONT, (WPARAM)UiFont(), TRUE);
			LoadConsoleHistory();
			ConsoleLayout(hWnd);
			ConsoleAppend(hWnd, ConsoleIntro());
			SetFocus(hin);
			return 0;
		}
		case WM_SIZE:
			ConsoleLayout(hWnd);
			return 0;
		case WM_SETFOCUS:
			SetFocus(GetDlgItem(hWnd, ID_CON_IN));
			return 0;
		case WM_GETMINMAXINFO:
			((MINMAXINFO*)lParam)->ptMinTrackSize = { 500, 300 };
			return 0;
		case WM_COMMAND:
			if (LOWORD(wParam) == ID_CON_RUN)
			{
				ConsoleRun(hWnd);
				SetFocus(GetDlgItem(hWnd, ID_CON_IN));
				return 0;
			}
			if (LOWORD(wParam) == ID_CON_CLEAR)
			{
				SetDlgItemTextW(hWnd, ID_CON_OUT, L"");
				SetFocus(GetDlgItem(hWnd, ID_CON_IN));
				return 0;
			}
			if (LOWORD(wParam) == ID_CON_LIVE)
			{
				LOG_INFO(std::wstring(L"User turned console Live mode ") +
						 (IsDlgButtonChecked(hWnd, ID_CON_LIVE) == BST_CHECKED ? L"on" : L"off"));
				if (IsDlgButtonChecked(hWnd, ID_CON_LIVE) == BST_CHECKED)
				{
					SetTimer(hWnd, kConLiveTimer, kConLiveMs, nullptr);
					ConsoleLiveTick(hWnd);
				}
				else
					KillTimer(hWnd, kConLiveTimer);
				SetFocus(GetDlgItem(hWnd, ID_CON_IN));
				return 0;
			}
			break;
		case WM_TIMER:
			if (wParam == kConLiveTimer)
			{
				ConsoleLiveTick(hWnd);
				return 0;
			}
			break;
		case WM_DESTROY:
			KillTimer(hWnd, kConLiveTimer);
			SavePlacement("console", hWnd);
			SaveConsoleHistory();
			g_console = nullptr;
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}
}

void OpenConsole(HWND owner)
{
	if (g_console)
	{
		ShowWindow(g_console, SW_RESTORE);
		SetForegroundWindow(g_console);
		return;
	}
	static bool registered = false;
	HINSTANCE hi = GetModuleHandleW(nullptr);
	if (!registered)
	{
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = ConsoleProc;
		wc.hInstance = hi;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
		wc.lpszClassName = L"ObsTalkClipsConsole";
		registered = RegisterClassExW(&wc) != 0;
	}
	g_console = CreateWindowExW(0, L"ObsTalkClipsConsole", L"CLIPS Console", WS_OVERLAPPEDWINDOW,
								CW_USEDEFAULT, CW_USEDEFAULT, 820, 600, owner, nullptr, hi, nullptr);
	if (!g_console)
	{
		LOG_ERROR(L"Creating the CLIPS Console window failed: " + Logger::Win32Error(GetLastError()));
		return;
	}
	if (!RestorePlacement("console", g_console))
		ShowWindow(g_console, SW_SHOWNORMAL);
}

void OpenEditor(HWND owner)
{
	if (g_editor)
	{
		ShowWindow(g_editor, SW_RESTORE);
		SetForegroundWindow(g_editor);
		return;
	}
	static bool registered = false;
	HINSTANCE hi = GetModuleHandleW(nullptr);
	if (!registered)
	{
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = EditorProc;
		wc.hInstance = hi;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
		wc.hIcon = (HICON)SendMessageW(owner, WM_GETICON, ICON_BIG, 0);
		wc.lpszClassName = L"ObsTalkClipsRules";
		registered = RegisterClassExW(&wc) != 0;
	}
	g_editor = CreateWindowExW(0, L"ObsTalkClipsRules", kEditorTitle, WS_OVERLAPPEDWINDOW,
							   CW_USEDEFAULT, CW_USEDEFAULT, 1120, 760, owner, nullptr, hi, nullptr);
	if (!g_editor)
	{
		LOG_ERROR(L"Creating the CLIPS Rules window failed: " + Logger::Win32Error(GetLastError()));
		return;
	}
	if (!RestorePlacement("editor", g_editor))
		ShowWindow(g_editor, SW_SHOWNORMAL);
}

bool ConfirmClose()
{
	if (!g_editor || !g_dirty) return true;
	ShowWindow(g_editor, SW_RESTORE);
	SetForegroundWindow(g_editor);
	return ConfirmDiscard(g_editor);
}
}
