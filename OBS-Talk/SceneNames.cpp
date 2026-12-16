// SceneNames.cpp : The Settings > Spoken Names window and the "scenes" and "sources" sections of Settings.json.
// The window lists the scenes reported by OBS (GetSceneList) as a tree in a scrolling panel: an expand button, the
// OBS scene name and an edit box for its spoken names (separated by commas). Expanding a scene shows its sources
// (ObsWebSocket::OnSceneSources), indented, each with its own edit box.
// LOGGING: log scans, user actions, saved names, settings I/O and failures (see the rules in Logger.h).

#include "framework.h"
#include "SceneNames.h"
#include "Resource.h"
#include "ClipsEngine.h"
#include "Logger.h"
#include "StatusWindow.h"

#include <uxtheme.h>
#include <vssym32.h>

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <map>
#include <set>

#include "third_party/nlohmann/json.hpp"

#pragma comment(lib, "uxtheme.lib")

namespace SceneNames
{
namespace
{
	enum class Kind { Scene, Source };

	struct Entry
	{
		std::wstring name;  // OBS scene or source name
		std::wstring uuid;
		std::vector<std::wstring> spokenNames;  // never empty; a scene or source without spoken names has no entry
	};

	// One line of the tree: a scene, or a source shown below its scene while the scene is expanded.
	struct Row
	{
		Kind         kind = Kind::Scene;
		std::wstring name;           // OBS scene or source name
		std::wstring uuid;
		int          depth = 0;      // 0 for a scene, 1 for a source in it, 2 for a source inside a group in it
		bool         isGroup = false;
		size_t       sceneRow = 0;   // the row of the scene this row belongs to (its own index for a scene)
		HWND         expander = nullptr;  // scene rows with sources: the expand / collapse button
		HWND         label = nullptr;
		HWND         edit = nullptr;
		int          top = -1;       // y of the row in the panel's content; -1 while hidden in a collapsed scene
		std::wstring initialText;    // the text the edit box had when filled; used to detect unsaved changes
	};

	constexpr wchar_t kClassName[] = L"ObsTalkSceneNames";
	constexpr wchar_t kPanelClassName[] = L"ObsTalkSceneNamesPanel";
	constexpr wchar_t kTitle[] = L"Spoken Names";
	constexpr int     kFirstEditId = 2000;
	constexpr int     kMargin = 15;
	constexpr int     kRowHeight = 32;
	constexpr int     kRowPad = 6;
	constexpr int     kLabelWidth = 240;
	constexpr int     kExpanderSize = 18;
	constexpr int     kIndent = 18;
	constexpr int     kButtonWidth = 90;
	constexpr int     kButtonHeight = 28;
	constexpr int     kMaxRetries = 20;

	const wchar_t kInstructions[] =
		L"Give each OBS scene, and each source in it, the names you will say to refer to it in voice commands. For "
		L"example, the OBS scene \"Scene 1\" could be called \"opening scene\" or \"first scene\".\r\n"
		L"\r\n"
		L"\u2022  Type one or more spoken names in the box next to a scene or source, separated by commas, for example:  "
		L"opening scene, first scene\r\n"
		L"\u2022  Click the arrow next to a scene to show or hide its sources. A source in several scenes has the same "
		L"names in each. The audio commands use the source names, for example \"OBS mute voice\".\r\n"
		L"\u2022  Use short, plain words that are easy to say; avoid symbols and punctuation.\r\n"
		L"\u2022  A spoken name can belong to only one scene and to only one source.\r\n"
		L"\u2022  Leave a box empty to use the OBS name.\r\n"
		L"\u2022  After adding or renaming scenes or sources in OBS, click Refresh. Click Save to keep your changes.";

	HWND               g_wnd = nullptr;
	HWND               g_panel = nullptr;
	HFONT              g_font = nullptr;
	HFONT              g_bold = nullptr;
	HTHEME             g_treeTheme = nullptr;  // draws the expand / collapse arrows like Explorer's tree
	bool               g_loaded = false;
	std::vector<Entry> g_entries;          // saved spoken scene names
	std::vector<Entry> g_sourceEntries;    // saved spoken source names
	std::vector<Scene> g_scenes;           // last scene list from OBS
	bool               g_scanned = false;  // g_scenes came from OBS at least once
	std::map<std::wstring, std::vector<Source>> g_sceneSources;  // scene name -> its sources, from the last source scan
	bool               g_sourcesScanned = false;
	std::set<std::wstring> g_expanded;     // keys (Key()) of the scenes expanded in the window
	std::vector<Row>   g_rows;
	int                g_scrollY = 0;
	int                g_contentHeight = 0;
	bool               g_syncing = false;  // copying a source's text to its rows in other scenes
	bool               g_connected = false;
	bool               g_scanning = false;
	std::wstring       g_scanError;
	std::function<bool()> g_requester;
	std::function<void()> g_onSourceNamesChanged;
	UINT_PTR           g_retryTimer = 0;
	int                g_retries = 0;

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

	// Trims and collapses runs of white space to one space.
	std::wstring Tidy(const std::wstring& text)
	{
		std::wstring out;
		bool space = false;
		for (wchar_t c : text)
		{
			if (std::iswspace(c))
				space = !out.empty();
			else
			{
				if (space) out += L' ';
				space = false;
				out += c;
			}
		}
		return out;
	}

	// The form used to compare spoken names: tidied and lowercase.
	std::wstring Normalize(const std::wstring& text)
	{
		std::wstring s = Tidy(text);
		if (!s.empty())
			CharLowerBuffW(s.data(), (DWORD)s.size());
		return s;
	}

	// "opening scene, first scene" -> { "opening scene", "first scene" }; empty and repeated names are dropped.
	std::vector<std::wstring> ParseSpokenNames(const std::wstring& text)
	{
		std::vector<std::wstring> names, seen;
		size_t start = 0;
		while (start <= text.size())
		{
			size_t comma = text.find(L',', start);
			if (comma == std::wstring::npos) comma = text.size();
			std::wstring name = Tidy(text.substr(start, comma - start));
			const std::wstring key = Normalize(name);
			if (!name.empty() && std::find(seen.begin(), seen.end(), key) == seen.end())
			{
				seen.push_back(key);
				names.push_back(std::move(name));
			}
			start = comma + 1;
		}
		return names;
	}

	std::wstring JoinNames(const std::vector<std::wstring>& names)
	{
		std::wstring text;
		for (const std::wstring& n : names)
			text += (text.empty() ? L"" : L", ") + n;
		return text;
	}

	std::wstring SettingsPath()
	{
		return ClipsEngine::DataFolder() + L"\\Settings.json";
	}

	nlohmann::json LoadJson()
	{
		std::ifstream f(SettingsPath(), std::ios::binary);
		if (!f) return nlohmann::json::object();
		nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
		if (!j.is_object())
			LOG_WARN(L"Settings file is not valid JSON; using defaults: " + SettingsPath());
		return j.is_object() ? j : nlohmann::json::object();
	}

	// Reads one section of Settings.json, e.g. "scenes": { "spokenNames": [ { "sceneName", "sceneUuid", "spokenNames" } ] }.
	std::vector<Entry> LoadEntries(const nlohmann::json& j, const char* section, const char* nameKey, const char* uuidKey,
								   const wchar_t* what)
	{
		std::vector<Entry> entries;
		auto it = j.find(section);
		if (it == j.end() || !it->is_object() || !it->contains("spokenNames") || !(*it)["spokenNames"].is_array())
		{
			LOG_INFO(std::wstring(L"No saved spoken ") + what + L" names; every " + what + L" uses its OBS name");
			return entries;
		}
		for (const nlohmann::json& e : (*it)["spokenNames"])
		{
			if (!e.is_object() || !e.contains(nameKey) || !e[nameKey].is_string() ||
				!e.contains("spokenNames") || !e["spokenNames"].is_array())
			{
				LOG_WARN(std::wstring(L"Ignored an invalid spoken ") + what + L" name entry in " + SettingsPath());
				continue;
			}
			Entry entry;
			entry.name = FromUtf8(e[nameKey].get<std::string>());
			if (e.contains(uuidKey) && e[uuidKey].is_string())
				entry.uuid = FromUtf8(e[uuidKey].get<std::string>());
			for (const nlohmann::json& n : e["spokenNames"])
			{
				if (!n.is_string()) continue;
				for (std::wstring& name : ParseSpokenNames(FromUtf8(n.get<std::string>())))
					entry.spokenNames.push_back(std::move(name));
			}
			if (entry.spokenNames.empty()) continue;
			LOG_DEBUG(std::wstring(L"Saved spoken names for ") + what + L" \"" + entry.name + L"\": " + JoinNames(entry.spokenNames));
			entries.push_back(std::move(entry));
		}
		LOG_INFO(std::wstring(L"Loaded spoken names for ") + std::to_wstring(entries.size()) + L" " + what + L"(s) from " + SettingsPath());
		return entries;
	}

	void EnsureLoaded()
	{
		if (g_loaded) return;
		g_loaded = true;
		const nlohmann::json j = LoadJson();
		g_entries = LoadEntries(j, "scenes", "sceneName", "sceneUuid", L"scene");
		g_sourceEntries = LoadEntries(j, "sources", "sourceName", "sourceUuid", L"source");
	}

	nlohmann::json EntriesJson(const std::vector<Entry>& entries, const char* nameKey, const char* uuidKey)
	{
		nlohmann::json list = nlohmann::json::array();
		for (const Entry& e : entries)
		{
			nlohmann::json names = nlohmann::json::array();
			for (const std::wstring& n : e.spokenNames)
				names.push_back(ToUtf8(n));
			list.push_back({ { nameKey, ToUtf8(e.name) }, { uuidKey, ToUtf8(e.uuid) }, { "spokenNames", names } });
		}
		return { { "spokenNames", list } };
	}

	// Other sections of Settings.json are preserved.
	bool SaveSettings(const std::vector<Entry>& scenes, const std::vector<Entry>& sources)
	{
		nlohmann::json j = LoadJson();
		j["scenes"] = EntriesJson(scenes, "sceneName", "sceneUuid");
		j["sources"] = EntriesJson(sources, "sourceName", "sourceUuid");
		std::string s;
		try { s = j.dump(2); }
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("Could not serialize the spoken scene and source names: ") + e.what());
			return false;
		}
		std::ofstream f(SettingsPath(), std::ios::binary | std::ios::trunc);
		f.write(s.data(), (std::streamsize)s.size());
		if (!f.good())
		{
			LOG_ERROR(L"Could not write the spoken scene and source names to " + SettingsPath());
			return false;
		}
		LOG_INFO(L"Saved spoken names for " + std::to_wstring(scenes.size()) + L" scene(s) and " + std::to_wstring(sources.size()) +
				 L" source(s) to " + SettingsPath());
		return true;
	}

	// Identifies a scene or source across scans: its UUID, or its name when OBS does not report UUIDs.
	std::wstring Key(const std::wstring& name, const std::wstring& uuid)
	{
		return uuid.empty() ? L"name:" + name : L"uuid:" + uuid;
	}

	bool UuidInObs(Kind kind, const std::wstring& uuid)
	{
		if (kind == Kind::Scene)
			return std::any_of(g_scenes.begin(), g_scenes.end(), [&](const Scene& s) { return s.uuid == uuid; });
		for (const auto& [scene, sources] : g_sceneSources)
			for (const Source& s : sources)
				if (s.uuid == uuid)
					return true;
		return false;
	}

	// The entry for a scene or source: matched by UUID, otherwise by name unless the entry's UUID belongs to another
	// scene or source in OBS (one that was renamed, while a new one took its old name).
	int FindEntry(const std::vector<Entry>& entries, Kind kind, const std::wstring& name, const std::wstring& uuid)
	{
		if (!uuid.empty())
			for (size_t i = 0; i < entries.size(); ++i)
				if (entries[i].uuid == uuid)
					return (int)i;
		for (size_t i = 0; i < entries.size(); ++i)
		{
			const Entry& e = entries[i];
			if (e.name == name && (e.uuid.empty() || !UuidInObs(kind, e.uuid)))
				return (int)i;
		}
		return -1;
	}

	std::vector<std::wstring> SpokenNamesFor(const Scene& scene)
	{
		const int i = FindEntry(g_entries, Kind::Scene, scene.name, scene.uuid);
		return i >= 0 ? g_entries[i].spokenNames : std::vector<std::wstring>{ scene.name };
	}

	// The number of different sources in all scenes.
	size_t SourceCount()
	{
		std::set<std::wstring> keys;
		for (const auto& [scene, sources] : g_sceneSources)
			for (const Source& s : sources)
				keys.insert(Key(s.name, s.uuid));
		return keys.size();
	}

	void PublishSummary()
	{
		StatusWindow::SetValue(L"Scenes", L"Spoken names", Summary());
	}

	// 0 to 99 in words: 2 -> "two", 21 -> "twenty one".
	std::wstring NumberWords(int n)
	{
		static const wchar_t* const ones[] = { L"zero", L"one", L"two", L"three", L"four", L"five", L"six", L"seven",
			L"eight", L"nine", L"ten", L"eleven", L"twelve", L"thirteen", L"fourteen", L"fifteen", L"sixteen",
			L"seventeen", L"eighteen", L"nineteen" };
		static const wchar_t* const tens[] = { L"", L"", L"twenty", L"thirty", L"forty", L"fifty", L"sixty",
			L"seventy", L"eighty", L"ninety" };
		if (n < 20) return ones[n];
		return std::wstring(tens[n / 10]) + (n % 10 ? std::wstring(L" ") + ones[n % 10] : std::wstring());
	}

	// "scene 2" -> "scene two": a normalized phrase with its numbers from 0 to 99 in words, as the recognizer
	// writes them.
	std::wstring WithNumberWords(const std::wstring& phrase)
	{
		std::wstring out;
		size_t start = 0;
		while (start < phrase.size())
		{
			size_t end = phrase.find(L' ', start);
			if (end == std::wstring::npos) end = phrase.size();
			std::wstring word = phrase.substr(start, end - start);
			if (!word.empty() && word.size() <= 2 && std::all_of(word.begin(), word.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
				word = NumberWords(std::stoi(word));
			out += (out.empty() ? L"" : L" ") + word;
			start = end + 1;
		}
		return out;
	}

	// Gives the CLIPS rules one (obs-scene "OBS scene name" "spoken name") fact per spoken name of each scene in OBS,
	// so the scene-switch rules can switch scenes by name. Spoken names are normalized like heard speech, and a name
	// with numbers is also given with the numbers in words. A name used by two scenes belongs to the first one.
	void PublishSceneFacts()
	{
		if (!g_scanned) return;
		std::vector<std::wstring> facts;
		std::map<std::wstring, std::wstring> owners;  // spoken name -> OBS scene name
		for (const Scene& s : g_scenes)
			for (const std::wstring& name : SpokenNamesFor(s))
			{
				const std::wstring spoken = ClipsEngine::NormalizePhrase(name);
				if (spoken.empty())
				{
					LOG_WARN(L"The spoken name \"" + name + L"\" of scene \"" + s.name + L"\" has no letters or digits; it cannot be said");
					continue;
				}
				for (const std::wstring& variant : { spoken, WithNumberWords(spoken) })
				{
					const auto [it, added] = owners.emplace(variant, s.name);
					if (!added)
					{
						if (it->second != s.name)
							LOG_WARN(L"The spoken name \"" + variant + L"\" of scene \"" + s.name + L"\" is also a name of scene \"" +
									 it->second + L"\"; saying it switches to \"" + it->second + L"\"");
						continue;
					}
					facts.push_back(L"(obs-scene " + ClipsEngine::StringLiteral(s.name) + L" " + ClipsEngine::StringLiteral(variant) + L")");
				}
			}
		LOG_INFO(L"Giving the rules " + std::to_wstring(facts.size()) + L" spoken name(s) for " + std::to_wstring(g_scenes.size()) +
				 L" scene(s) to switch scenes by name");
		StatusWindow::SetValue(L"Scenes", L"Switch by name", std::to_wstring(facts.size()) + L" spoken name(s) for " +
							   std::to_wstring(g_scenes.size()) + L" scene(s)", true);
		ClipsEngine::SetStateFacts(L"obs-scene", facts);
	}

	HFONT UiFont()
	{
		if (!g_font)
		{
			NONCLIENTMETRICSW ncm = { sizeof(ncm) };
			if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
				g_font = CreateFontIndirectW(&ncm.lfMessageFont);
		}
		return g_font ? g_font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
	}

	HFONT BoldFont()
	{
		if (!g_bold)
		{
			LOGFONTW lf = {};
			if (GetObjectW(UiFont(), sizeof(lf), &lf))
			{
				lf.lfWeight = FW_BOLD;
				g_bold = CreateFontIndirectW(&lf);
			}
		}
		return g_bold ? g_bold : UiFont();
	}

	// ---------------------------------------------------------------------------------------------------
	// Window
	// ---------------------------------------------------------------------------------------------------

	std::wstring StatusText()
	{
		if (!g_connected)
			return g_rows.empty() ? L"Not connected to OBS. The scenes are listed once OBS-Talk connects to OBS."
								  : L"Not connected to OBS; showing the scenes found last time.";
		if (g_scanning)
			return L"Scanning OBS for scenes...";
		if (!g_scanError.empty())
			return L"Could not get the scenes from OBS: " + g_scanError;
		if (g_rows.empty())
			return L"OBS has no scenes.";
		const size_t scenes = (size_t)std::count_if(g_rows.begin(), g_rows.end(), [](const Row& r) { return r.kind == Kind::Scene; });
		std::wstring text = std::to_wstring(scenes) + (scenes == 1 ? L" scene" : L" scenes");
		if (g_sourcesScanned)
		{
			const size_t sources = SourceCount();
			text += L" and " + std::to_wstring(sources) + (sources == 1 ? L" source" : L" sources");
		}
		return text + L" found in OBS.";
	}

	void UpdateStatus()
	{
		if (!g_wnd) return;
		SetDlgItemTextW(g_wnd, IDC_SCENE_STATUS, StatusText().c_str());
		if (g_panel && g_rows.empty())
			InvalidateRect(g_panel, nullptr, TRUE);
	}

	bool RequestScenes()
	{
		if (g_retryTimer)
		{
			KillTimer(nullptr, g_retryTimer);
			g_retryTimer = 0;
		}
		g_scanError.clear();
		const bool sent = g_requester && g_requester();
		g_scanning = sent;
		if (sent)
			LOG_DEBUG(L"Asked OBS for the scene list");
		else
			LOG_INFO(L"Cannot ask OBS for the scene list: not connected to OBS");
		UpdateStatus();
		return sent;
	}

	void CALLBACK RetryTimerProc(HWND, UINT, UINT_PTR id, DWORD)
	{
		KillTimer(nullptr, id);
		if (id != g_retryTimer) return;
		g_retryTimer = 0;
		LOG_DEBUG(L"Asking OBS for the scene list again (attempt " + std::to_wstring(g_retries + 1) + L")");
		RequestScenes();
	}

	bool IsExpanded(const Row& sceneRow)
	{
		return g_expanded.count(Key(sceneRow.name, sceneRow.uuid)) != 0;
	}

	// Gives every visible row its y in the panel's content: every scene, and the sources of expanded scenes.
	void ComputeRowTops()
	{
		int y = kRowPad;
		for (Row& r : g_rows)
		{
			const bool visible = r.kind == Kind::Scene || IsExpanded(g_rows[r.sceneRow]);
			r.top = visible ? y : -1;
			if (visible)
				y += kRowHeight;
		}
		g_contentHeight = y + kRowPad;
	}

	int ContentHeight()
	{
		return g_contentHeight;
	}

	void LayoutRows()
	{
		if (!g_panel || g_rows.empty()) return;
		RECT rc;
		GetClientRect(g_panel, &rc);
		const int editX = 8 + kLabelWidth + 10;
		const int editW = (std::max)(60, (int)rc.right - editX - 8);
		const UINT hide = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW;
		const UINT show = SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW;
		HDWP dwp = BeginDeferWindowPos((int)g_rows.size() * 3);
		for (const Row& r : g_rows)
		{
			if (r.top < 0)
			{
				for (HWND h : { r.expander, r.label, r.edit })
					if (h && dwp) dwp = DeferWindowPos(dwp, h, nullptr, 0, 0, 0, 0, hide);
				continue;
			}
			const int y = r.top - g_scrollY;
			const int labelX = 8 + kExpanderSize + 4 + r.depth * kIndent;
			if (r.expander && dwp)
				dwp = DeferWindowPos(dwp, r.expander, nullptr, 8, y + (kRowHeight - kExpanderSize) / 2, kExpanderSize, kExpanderSize, show);
			if (dwp) dwp = DeferWindowPos(dwp, r.label, nullptr, labelX, y + 7, (std::max)(20, 8 + kLabelWidth - labelX), 20, show);
			if (dwp) dwp = DeferWindowPos(dwp, r.edit, nullptr, editX, y + 3, editW, 25, show);
		}
		if (dwp) EndDeferWindowPos(dwp);
	}

	void UpdateScrollBar()
	{
		if (!g_panel) return;
		ComputeRowTops();
		RECT rc;
		GetClientRect(g_panel, &rc);
		const int content = ContentHeight();
		g_scrollY = std::clamp(g_scrollY, 0, (std::max)(0, content - (int)rc.bottom));
		SCROLLINFO si = { sizeof(si), SIF_ALL | SIF_DISABLENOSCROLL };
		si.nMin = 0;
		si.nMax = content - 1;
		si.nPage = (UINT)(std::max)(0L, rc.bottom);
		si.nPos = g_scrollY;
		SetScrollInfo(g_panel, SB_VERT, &si, TRUE);
		LayoutRows();
	}

	void ScrollTo(int y)
	{
		RECT rc;
		GetClientRect(g_panel, &rc);
		y = std::clamp(y, 0, (std::max)(0, ContentHeight() - (int)rc.bottom));
		if (y == g_scrollY) return;
		g_scrollY = y;
		SetScrollPos(g_panel, SB_VERT, g_scrollY, TRUE);
		LayoutRows();
		InvalidateRect(g_panel, nullptr, TRUE);
	}

	// Scrolls so the row is fully visible, e.g. when the user tabs to an edit box below the visible area.
	void EnsureRowVisible(size_t row)
	{
		if (row >= g_rows.size() || g_rows[row].top < 0) return;
		RECT rc;
		GetClientRect(g_panel, &rc);
		const int top = g_rows[row].top;
		if (top - kRowPad < g_scrollY)
			ScrollTo(top - kRowPad);
		else if (top + kRowHeight + kRowPad > g_scrollY + rc.bottom)
			ScrollTo(top + kRowHeight + kRowPad - rc.bottom);
	}

	std::wstring EditText(HWND edit)
	{
		const int n = GetWindowTextLengthW(edit);
		std::wstring text(n, L'\0');
		if (n) text.resize(GetWindowTextW(edit, text.data(), n + 1));
		return text;
	}

	bool HasChanges()
	{
		return std::any_of(g_rows.begin(), g_rows.end(), [](const Row& r) { return EditText(r.edit) != r.initialText; });
	}

	// The window with the keyboard focus on this thread. (The CLIPS sources define their own GetFocus
	// function, which clashes with the Win32 GetFocus at link time.)
	HWND FocusedWindow()
	{
		GUITHREADINFO gti = { sizeof(gti) };
		return GetGUIThreadInfo(GetCurrentThreadId(), &gti) ? gti.hwndFocus : nullptr;
	}

	std::wstring ExpanderText(const Row& sceneRow, bool expanded)
	{
		return (expanded ? L"Hide the sources of " : L"Show the sources of ") + sceneRow.name;
	}

	// Adds a row with its controls (hidden until LayoutRows shows it). The edit box shows the text in 'typed' for the
	// row's key, or the saved spoken names, or the OBS name.
	bool AddRow(Kind kind, const std::wstring& name, const std::wstring& uuid, int depth, bool isGroup, size_t sceneRow,
				bool expandable, const std::map<std::wstring, std::wstring>& typed)
	{
		HINSTANCE hi = GetModuleHandleW(nullptr);
		Row row;
		row.kind = kind;
		row.name = name;
		row.uuid = uuid;
		row.depth = depth;
		row.isGroup = isGroup;
		row.sceneRow = sceneRow;
		const std::vector<Entry>& entries = kind == Kind::Scene ? g_entries : g_sourceEntries;
		const int entry = FindEntry(entries, kind, name, uuid);
		row.initialText = entry >= 0 ? JoinNames(entries[entry].spokenNames) : name;
		const auto t = typed.find(Key(name, uuid));
		const std::wstring text = t != typed.end() ? t->second : row.initialText;
		const std::wstring labelText = isGroup ? name + L" (group)" : name;
		const int id = kFirstEditId + (int)g_rows.size() * 2;

		if (expandable)
			row.expander = CreateWindowExW(0, L"BUTTON", ExpanderText(row, IsExpanded(row)).c_str(),
										   WS_CHILD | WS_TABSTOP | BS_OWNERDRAW | BS_NOTIFY,
										   0, 0, 0, 0, g_panel, (HMENU)(INT_PTR)(id + 1), hi, nullptr);
		row.label = CreateWindowExW(0, L"STATIC", labelText.c_str(),
									WS_CHILD | SS_NOPREFIX | SS_ENDELLIPSIS | (expandable ? SS_NOTIFY : 0),
									0, 0, 0, 0, g_panel, (HMENU)(INT_PTR)IDC_STATIC, hi, nullptr);
		row.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text.c_str(), WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
								   0, 0, 0, 0, g_panel, (HMENU)(INT_PTR)id, hi, nullptr);
		if (!row.label || !row.edit || (expandable && !row.expander))
		{
			LOG_ERROR(std::wstring(L"Creating the controls for ") + (kind == Kind::Scene ? L"scene" : L"source") + L" \"" + name +
					  L"\" failed: " + Logger::Win32Error(GetLastError()));
			for (HWND h : { row.expander, row.label, row.edit })
				if (h) DestroyWindow(h);
			return false;
		}
		SendMessageW(row.label, WM_SETFONT, (WPARAM)UiFont(), FALSE);
		SendMessageW(row.edit, WM_SETFONT, (WPARAM)UiFont(), FALSE);
		SendMessageW(row.edit, EM_LIMITTEXT, 1000, 0);
		g_rows.push_back(std::move(row));
		return true;
	}

	// Fills the panel from g_scenes and g_sceneSources. Text the user typed but did not save is kept for scenes and
	// sources still in OBS, and so are the scroll position and the focused box.
	void BuildRows()
	{
		if (!g_panel) return;
		std::map<std::wstring, std::wstring> typedScenes, typedSources;  // key -> text typed but not saved
		for (const Row& r : g_rows)
		{
			std::wstring text = EditText(r.edit);
			if (text != r.initialText)
				(r.kind == Kind::Scene ? typedScenes : typedSources).emplace(Key(r.name, r.uuid), std::move(text));
		}
		const HWND oldFocus = FocusedWindow();
		const bool hadFocus = IsChild(g_panel, oldFocus) != FALSE;
		std::wstring focusScene, focusKey;  // the focused row: the key of its scene and its own key
		bool focusOnExpander = false;
		for (const Row& r : g_rows)
			if (oldFocus && (oldFocus == r.edit || oldFocus == r.expander))
			{
				focusScene = Key(g_rows[r.sceneRow].name, g_rows[r.sceneRow].uuid);
				focusKey = Key(r.name, r.uuid);
				focusOnExpander = oldFocus == r.expander;
				break;
			}
		const int oldScrollY = g_scrollY;
		for (const Row& r : g_rows)
			for (HWND h : { r.expander, r.label, r.edit })
				if (h) DestroyWindow(h);
		g_rows.clear();

		for (const Scene& scene : g_scenes)
		{
			const size_t sceneRow = g_rows.size();
			const auto sources = g_sceneSources.find(scene.name);
			const bool hasSources = sources != g_sceneSources.end() && !sources->second.empty();
			if (!AddRow(Kind::Scene, scene.name, scene.uuid, 0, false, sceneRow, hasSources, typedScenes) || !hasSources)
				continue;
			for (const Source& s : sources->second)
				AddRow(Kind::Source, s.name, s.uuid, s.depth + 1, s.isGroup, sceneRow, false, typedSources);
		}
		g_scrollY = oldScrollY;
		UpdateScrollBar();
		InvalidateRect(g_panel, nullptr, TRUE);
		EnableWindow(GetDlgItem(g_wnd, IDOK), !g_rows.empty());

		HWND restore = nullptr;
		for (size_t i = 0; i < g_rows.size() && !focusKey.empty(); ++i)
		{
			const Row& r = g_rows[i];
			if (r.top >= 0 && Key(r.name, r.uuid) == focusKey && Key(g_rows[r.sceneRow].name, g_rows[r.sceneRow].uuid) == focusScene)
			{
				restore = focusOnExpander && r.expander ? r.expander : r.edit;
				break;
			}
		}
		const HWND focus = FocusedWindow();
		if (restore)
			SetFocus(restore);
		else if (!g_rows.empty() && (hadFocus || focus == g_wnd || (GetActiveWindow() == g_wnd && !focus)))
		{
			SetFocus(g_rows[0].edit);
			SendMessageW(g_rows[0].edit, EM_SETSEL, 0, -1);
		}
		UpdateStatus();
	}

	// Shows or hides the sources of a scene.
	void ToggleExpanded(size_t sceneRow)
	{
		if (sceneRow >= g_rows.size() || !g_rows[sceneRow].expander) return;
		const Row& scene = g_rows[sceneRow];
		const std::wstring key = Key(scene.name, scene.uuid);
		const bool expand = !g_expanded.count(key);
		if (expand)
			g_expanded.insert(key);
		else
			g_expanded.erase(key);
		LOG_INFO(std::wstring(L"User ") + (expand ? L"expanded" : L"collapsed") + L" scene \"" + scene.name + L"\" in the Spoken Names window");
		SetWindowTextW(scene.expander, ExpanderText(scene, expand).c_str());

		// A hidden window keeps the focus, so move it out of the rows being hidden first.
		size_t lastRow = sceneRow;
		const HWND focus = FocusedWindow();
		for (size_t i = sceneRow + 1; i < g_rows.size() && g_rows[i].kind == Kind::Source && g_rows[i].sceneRow == sceneRow; ++i)
		{
			lastRow = i;
			if (!expand && focus && focus == g_rows[i].edit)
				SetFocus(scene.expander);
		}
		UpdateScrollBar();
		InvalidateRect(scene.expander, nullptr, FALSE);
		InvalidateRect(g_panel, nullptr, TRUE);
		if (expand)
		{
			EnsureRowVisible(lastRow);
			EnsureRowVisible(sceneRow);
		}
	}

	// A source in several scenes has a row in each; they share the same spoken names, so typing in one box changes
	// the others too.
	void SyncSourceText(size_t row)
	{
		if (g_syncing || row >= g_rows.size() || g_rows[row].kind != Kind::Source) return;
		g_syncing = true;
		const std::wstring key = Key(g_rows[row].name, g_rows[row].uuid);
		const std::wstring text = EditText(g_rows[row].edit);
		for (size_t i = 0; i < g_rows.size(); ++i)
			if (i != row && g_rows[i].kind == Kind::Source && Key(g_rows[i].name, g_rows[i].uuid) == key && EditText(g_rows[i].edit) != text)
				SetWindowTextW(g_rows[i].edit, text.c_str());
		g_syncing = false;
	}

	void DrawExpander(const DRAWITEMSTRUCT& dis, bool expanded)
	{
		FillRect(dis.hDC, &dis.rcItem, GetSysColorBrush(COLOR_WINDOW));
		if (!g_treeTheme)
		{
			g_treeTheme = OpenThemeData(g_panel, L"Explorer::TreeView");
			if (!g_treeTheme)
				g_treeTheme = OpenThemeData(g_panel, L"TreeView");
		}
		const RECT& rc = dis.rcItem;
		bool drawn = false;
		if (g_treeTheme)
		{
			const int state = expanded ? GLPS_OPENED : GLPS_CLOSED;
			SIZE size = { 16, 16 };
			GetThemePartSize(g_treeTheme, dis.hDC, TVP_GLYPH, state, nullptr, TS_DRAW, &size);
			const int x = rc.left + (rc.right - rc.left - size.cx) / 2;
			const int y = rc.top + (rc.bottom - rc.top - size.cy) / 2;
			const RECT glyph = { x, y, x + size.cx, y + size.cy };
			drawn = SUCCEEDED(DrawThemeBackground(g_treeTheme, dis.hDC, TVP_GLYPH, state, &glyph, nullptr));
		}
		if (!drawn)
		{
			const int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
			const POINT open[3] = { { cx - 4, cy - 2 }, { cx + 4, cy - 2 }, { cx, cy + 2 } };
			const POINT closed[3] = { { cx - 2, cy - 4 }, { cx + 2, cy }, { cx - 2, cy + 4 } };
			HGDIOBJ oldBrush = SelectObject(dis.hDC, GetStockObject(DC_BRUSH));
			HGDIOBJ oldPen = SelectObject(dis.hDC, GetStockObject(DC_PEN));
			SetDCBrushColor(dis.hDC, GetSysColor(COLOR_WINDOWTEXT));
			SetDCPenColor(dis.hDC, GetSysColor(COLOR_WINDOWTEXT));
			Polygon(dis.hDC, expanded ? open : closed, 3);
			SelectObject(dis.hDC, oldPen);
			SelectObject(dis.hDC, oldBrush);
		}
		if ((dis.itemState & ODS_FOCUS) && !(dis.itemState & ODS_NOFOCUSRECT))
			DrawFocusRect(dis.hDC, &dis.rcItem);
	}

	// A scene or source in the window (once, even when a source is in several scenes) and the names typed for it.
	struct Named
	{
		std::wstring name;
		std::wstring uuid;
		size_t row = 0;
		std::vector<std::wstring> parsed;
	};

	std::vector<Named> NamedItems(Kind kind)
	{
		std::vector<Named> items;
		std::set<std::wstring> seen;
		for (size_t i = 0; i < g_rows.size(); ++i)
		{
			const Row& r = g_rows[i];
			if (r.kind == kind && seen.insert(Key(r.name, r.uuid)).second)
				items.push_back(Named{ r.name, r.uuid, i, ParseSpokenNames(EditText(r.edit)) });
		}
		return items;
	}

	// Lists the spoken names (including the OBS name of an item left empty) used by more than one item; firstConflict
	// receives the lowest row of an item that repeats a name.
	std::wstring Conflicts(const std::vector<Named>& items, const wchar_t* nouns, size_t& firstConflict)
	{
		std::map<std::wstring, std::vector<size_t>> owners;
		for (size_t i = 0; i < items.size(); ++i)
			for (const std::wstring& name : items[i].parsed.empty() ? std::vector<std::wstring>{ items[i].name } : items[i].parsed)
				owners[Normalize(name)].push_back(i);
		std::wstring conflicts;
		for (const auto& [name, users] : owners)
		{
			if (users.size() < 2) continue;
			conflicts += L"\u2022  \"" + name + L"\" is used by the " + nouns + L":";
			for (size_t i = 0; i < users.size(); ++i)
				conflicts += (i ? L", \"" : L" \"") + items[users[i]].name + L"\"";
			conflicts += L"\r\n";
			firstConflict = (std::min)(firstConflict, items[users[1]].row);
		}
		return conflicts;
	}

	// The saved entries updated with the typed names. Entries of items that are not in OBS now (e.g. in another scene
	// collection) are kept. 'changes' receives a line per item whose names changed.
	std::vector<Entry> UpdatedEntries(std::vector<Entry> entries, Kind kind, const std::vector<Named>& items, std::wstring& changes)
	{
		for (const Named& item : items)
		{
			const int index = FindEntry(entries, kind, item.name, item.uuid);
			const std::wstring before = index >= 0 ? JoinNames(entries[index].spokenNames) : std::wstring();
			const bool isDefault = item.parsed.empty() || (item.parsed.size() == 1 && Normalize(item.parsed[0]) == Normalize(item.name));
			if (isDefault)
			{
				if (index >= 0)
					entries.erase(entries.begin() + index);
			}
			else if (index >= 0)
				entries[index] = Entry{ item.name, item.uuid, item.parsed };
			else
				entries.push_back(Entry{ item.name, item.uuid, item.parsed });
			const std::wstring after = isDefault ? std::wstring() : JoinNames(item.parsed);
			if (before != after)
				changes += std::wstring(L"\n") + (kind == Kind::Scene ? L"Scene \"" : L"Source \"") + item.name + L"\": " +
						   (after.empty() ? L"(OBS name)" : after) + L" (was " + (before.empty() ? L"(OBS name)" : before) + L")";
		}
		return entries;
	}

	// Saves the edit boxes. Returns false (and leaves the window open) when a spoken name is used by two scenes or
	// two sources, or the file cannot be written.
	bool SaveFromWindow()
	{
		const std::vector<Named> scenes = NamedItems(Kind::Scene);
		const std::vector<Named> sources = NamedItems(Kind::Source);
		size_t firstConflict = g_rows.size();
		const std::wstring conflicts = Conflicts(scenes, L"scenes", firstConflict) + Conflicts(sources, L"sources", firstConflict);
		if (!conflicts.empty())
		{
			// The rows can be rebuilt while the message box is open (OBS reports a change), so remember the row by key.
			std::wstring conflictScene, conflictKey;
			Kind conflictKind = Kind::Scene;
			if (firstConflict < g_rows.size())
			{
				const Row& r = g_rows[firstConflict];
				conflictScene = Key(g_rows[r.sceneRow].name, g_rows[r.sceneRow].uuid);
				conflictKey = Key(r.name, r.uuid);
				conflictKind = r.kind;
			}
			LOG_WARN(L"Spoken names not saved: a spoken name belongs to more than one scene or source:\n" + conflicts);
			MessageBoxW(g_wnd, (L"A spoken name can belong to only one scene and to only one source, so OBS-Talk knows which "
								L"one you mean.\r\n\r\n" + conflicts + L"\r\nChange the names and save again.").c_str(),
						kTitle, MB_OK | MB_ICONWARNING);
			for (size_t i = 0; g_wnd && !conflictKey.empty() && i < g_rows.size(); ++i)
			{
				const Row& r = g_rows[i];
				if (r.kind != conflictKind || Key(r.name, r.uuid) != conflictKey ||
					Key(g_rows[r.sceneRow].name, g_rows[r.sceneRow].uuid) != conflictScene)
					continue;
				if (r.top < 0)
					ToggleExpanded(r.sceneRow);
				EnsureRowVisible(i);
				SetFocus(g_rows[i].edit);
				SendMessageW(g_rows[i].edit, EM_SETSEL, 0, -1);
				break;
			}
			return false;
		}

		std::wstring sceneChanges, sourceChanges;
		std::vector<Entry> updatedScenes = UpdatedEntries(g_entries, Kind::Scene, scenes, sceneChanges);
		std::vector<Entry> updatedSources = UpdatedEntries(g_sourceEntries, Kind::Source, sources, sourceChanges);
		const std::wstring changes = sceneChanges + sourceChanges;
		LOG_INFO(L"User saved the spoken names" + (changes.empty() ? std::wstring(L"; nothing changed") : L":" + changes));
		if (!SaveSettings(updatedScenes, updatedSources))
		{
			MessageBoxW(g_wnd, (L"Could not save the spoken names to\n" + SettingsPath()).c_str(), kTitle, MB_OK | MB_ICONERROR);
			return false;
		}
		g_entries = std::move(updatedScenes);
		g_sourceEntries = std::move(updatedSources);
		for (Row& r : g_rows)
			r.initialText = EditText(r.edit);
		PublishSummary();
		StatusWindow::AddEvent(L"Scenes", L"Spoken names saved: " + Summary());
		PublishSceneFacts();
		if (!sourceChanges.empty() && g_onSourceNamesChanged)
			g_onSourceNamesChanged();
		return true;
	}

	// Asks to save unsaved changes. Returns false if the user cancels.
	bool ConfirmDiscard()
	{
		if (!g_wnd || !HasChanges()) return true;
		const int answer = MessageBoxW(g_wnd, L"Save your changes to the spoken names?", kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
		if (answer == IDYES)
			return SaveFromWindow();
		if (answer == IDNO)
		{
			LOG_INFO(L"User closed the Spoken Names window without saving the changes");
			return true;
		}
		LOG_INFO(L"User cancelled closing the Spoken Names window");
		return false;
	}

	int TextHeight(HWND ctl, const wchar_t* text, int width)
	{
		HDC dc = GetDC(ctl);
		if (!dc) return 120;
		HGDIOBJ old = SelectObject(dc, UiFont());
		RECT r = { 0, 0, width, 0 };
		DrawTextW(dc, text, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX);
		SelectObject(dc, old);
		ReleaseDC(ctl, dc);
		return r.bottom;
	}

	void Layout(HWND hWnd)
	{
		RECT rc;
		GetClientRect(hWnd, &rc);
		const int w = rc.right, h = rc.bottom;
		const int innerW = (std::max)(100, w - 2 * kMargin);

		HWND instructions = GetDlgItem(hWnd, IDC_SCENE_INSTRUCTIONS);
		const int instrH = TextHeight(instructions, kInstructions, innerW);
		MoveWindow(instructions, kMargin, 12, innerW, instrH, TRUE);

		const int headerY = 12 + instrH + 14;
		const int border = GetSystemMetrics(SM_CXEDGE);
		MoveWindow(GetDlgItem(hWnd, IDC_SCENE_HEADER_NAME), kMargin + border + 8, headerY, kLabelWidth, 20, TRUE);
		MoveWindow(GetDlgItem(hWnd, IDC_SCENE_HEADER_SPOKEN), kMargin + border + 8 + kLabelWidth + 10, headerY,
				   (std::max)(60, innerW - border - 8 - kLabelWidth - 10), 20, TRUE);

		const int buttonsY = h - kMargin - kButtonHeight;
		const int panelY = headerY + 24;
		MoveWindow(g_panel, kMargin, panelY, innerW, (std::max)(kRowHeight, buttonsY - 12 - panelY), TRUE);

		const int cancelX = w - kMargin - kButtonWidth;
		const int saveX = cancelX - 10 - kButtonWidth;
		MoveWindow(GetDlgItem(hWnd, IDC_SCENE_REFRESH), kMargin, buttonsY, kButtonWidth, kButtonHeight, TRUE);
		MoveWindow(GetDlgItem(hWnd, IDC_SCENE_STATUS), kMargin + kButtonWidth + 12, buttonsY + 5,
				   (std::max)(0, saveX - 12 - (kMargin + kButtonWidth + 12)), 20, TRUE);
		MoveWindow(GetDlgItem(hWnd, IDOK), saveX, buttonsY, kButtonWidth, kButtonHeight, TRUE);
		MoveWindow(GetDlgItem(hWnd, IDCANCEL), cancelX, buttonsY, kButtonWidth, kButtonHeight, TRUE);
		UpdateScrollBar();
	}

	LRESULT CALLBACK PanelProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_SIZE:
			UpdateScrollBar();
			return 0;
		case WM_VSCROLL:
		{
			RECT rc;
			GetClientRect(hWnd, &rc);
			SCROLLINFO si = { sizeof(si), SIF_TRACKPOS };
			GetScrollInfo(hWnd, SB_VERT, &si);
			int y = g_scrollY;
			switch (LOWORD(wParam))
			{
			case SB_LINEUP:        y -= kRowHeight; break;
			case SB_LINEDOWN:      y += kRowHeight; break;
			case SB_PAGEUP:        y -= rc.bottom; break;
			case SB_PAGEDOWN:      y += rc.bottom; break;
			case SB_TOP:           y = 0; break;
			case SB_BOTTOM:        y = ContentHeight(); break;
			case SB_THUMBTRACK:
			case SB_THUMBPOSITION: y = si.nTrackPos; break;
			}
			ScrollTo(y);
			return 0;
		}
		case WM_MOUSEWHEEL:
			ScrollTo(g_scrollY - MulDiv(GET_WHEEL_DELTA_WPARAM(wParam), kRowHeight * 2, WHEEL_DELTA));
			return 0;
		case WM_COMMAND:
		{
			const HWND ctl = (HWND)lParam;
			const WORD code = HIWORD(wParam);
			for (size_t i = 0; ctl && i < g_rows.size(); ++i)
			{
				const Row& r = g_rows[i];
				if (ctl == r.edit)
				{
					if (code == EN_SETFOCUS)
						EnsureRowVisible(i);
					else if (code == EN_CHANGE)
						SyncSourceText(i);
					break;
				}
				if (r.expander && ctl == r.expander)
				{
					if (code == BN_CLICKED || code == BN_DOUBLECLICKED)
						ToggleExpanded(i);
					else if (code == BN_SETFOCUS || code == BN_KILLFOCUS)
					{
						if (code == BN_SETFOCUS)
							EnsureRowVisible(i);
						InvalidateRect(r.expander, nullptr, FALSE);
					}
					break;
				}
				if (ctl == r.label)
				{
					// Double-clicking a scene's name shows or hides its sources, like a tree.
					if (code == STN_DBLCLK && r.expander)
						ToggleExpanded(i);
					break;
				}
			}
			return 0;
		}
		case WM_DRAWITEM:
		{
			const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
			for (const Row& r : g_rows)
				if (r.expander && dis->hwndItem == r.expander)
				{
					DrawExpander(*dis, IsExpanded(r));
					return TRUE;
				}
			break;
		}
		case WM_THEMECHANGED:
			if (g_treeTheme)
			{
				CloseThemeData(g_treeTheme);
				g_treeTheme = nullptr;
			}
			InvalidateRect(hWnd, nullptr, TRUE);
			break;
		case WM_DESTROY:
			if (g_treeTheme)
			{
				CloseThemeData(g_treeTheme);
				g_treeTheme = nullptr;
			}
			break;
		case WM_CTLCOLORSTATIC:
			SetBkColor((HDC)wParam, GetSysColor(COLOR_WINDOW));
			SetTextColor((HDC)wParam, GetSysColor(COLOR_WINDOWTEXT));
			return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hWnd, &ps);
			if (g_rows.empty())
			{
				RECT rc;
				GetClientRect(hWnd, &rc);
				InflateRect(&rc, -12, -12);
				HGDIOBJ old = SelectObject(dc, UiFont());
				SetBkMode(dc, TRANSPARENT);
				SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
				const std::wstring text = StatusText();
				DrawTextW(dc, text.c_str(), -1, &rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
				SelectObject(dc, old);
			}
			EndPaint(hWnd, &ps);
			return 0;
		}
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	void CreateControls(HWND hWnd)
	{
		HINSTANCE hi = GetModuleHandleW(nullptr);
		auto add = [&](LPCWSTR cls, LPCWSTR text, DWORD style, DWORD exStyle, int id, HFONT font)
		{
			HWND ctl = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hWnd, (HMENU)(INT_PTR)id, hi, nullptr);
			if (!ctl)
				LOG_ERROR(std::wstring(L"Creating a ") + cls + L" control in the Spoken Names window failed: " + Logger::Win32Error(GetLastError()));
			else
				SendMessageW(ctl, WM_SETFONT, (WPARAM)font, FALSE);
			return ctl;
		};
		add(L"STATIC", kInstructions, SS_LEFT | SS_NOPREFIX, 0, IDC_SCENE_INSTRUCTIONS, UiFont());
		add(L"STATIC", L"OBS scene / source", SS_NOPREFIX, 0, IDC_SCENE_HEADER_NAME, BoldFont());
		add(L"STATIC", L"Spoken names (separate with commas)", SS_NOPREFIX, 0, IDC_SCENE_HEADER_SPOKEN, BoldFont());
		g_panel = add(kPanelClassName, L"", WS_VSCROLL | WS_CLIPCHILDREN, WS_EX_CLIENTEDGE | WS_EX_CONTROLPARENT, IDC_SCENE_PANEL, UiFont());
		add(L"BUTTON", L"&Refresh", WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_SCENE_REFRESH, UiFont());
		add(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS, 0, IDC_SCENE_STATUS, UiFont());
		add(L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDOK, UiFont());
		add(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 0, IDCANCEL, UiFont());
	}

	LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
			g_wnd = hWnd;
			CreateControls(hWnd);
			Layout(hWnd);
			return 0;
		case WM_SIZE:
			if (wParam != SIZE_MINIMIZED)
			{
				Layout(hWnd);
				InvalidateRect(hWnd, nullptr, TRUE);
			}
			return 0;
		case WM_GETMINMAXINFO:
		{
			auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
			mmi->ptMinTrackSize.x = 560;
			mmi->ptMinTrackSize.y = 420;
			return 0;
		}
		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case IDOK:
				if (SaveFromWindow())
					DestroyWindow(hWnd);
				return 0;
			case IDCANCEL:
				LOG_INFO(L"User chose Cancel in the Spoken Names window");
				if (!HasChanges() || MessageBoxW(hWnd, L"Discard your changes to the spoken names?", kTitle,
												 MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
				{
					LOG_INFO(L"Spoken Names window closed without saving");
					DestroyWindow(hWnd);
				}
				else
					LOG_INFO(L"User kept editing the spoken names");
				return 0;
			case IDC_SCENE_REFRESH:
				if (HIWORD(wParam) == BN_CLICKED)
				{
					LOG_INFO(L"User clicked Refresh in the Spoken Names window");
					g_retries = 0;
					RequestScenes();
				}
				return 0;
			}
			break;
		case WM_CLOSE:
			LOG_INFO(L"User closed the Spoken Names window");
			if (ConfirmDiscard())
				DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			g_rows.clear();
			g_scrollY = 0;
			g_contentHeight = 0;
			g_panel = nullptr;
			g_wnd = nullptr;
			LOG_INFO(L"Spoken Names window closed");
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	bool RegisterClasses(HWND owner)
	{
		static bool registered = false;
		if (registered) return true;
		HINSTANCE hi = GetModuleHandleW(nullptr);
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = WndProc;
		wc.hInstance = hi;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
		wc.hIcon = (HICON)SendMessageW(owner, WM_GETICON, ICON_BIG, 0);
		wc.hIconSm = (HICON)SendMessageW(owner, WM_GETICON, ICON_SMALL, 0);
		wc.lpszClassName = kClassName;
		if (!RegisterClassExW(&wc))
		{
			LOG_ERROR(L"Registering the Spoken Names window class failed: " + Logger::Win32Error(GetLastError()));
			return false;
		}
		WNDCLASSEXW pc = { sizeof(pc) };
		pc.lpfnWndProc = PanelProc;
		pc.hInstance = hi;
		pc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		pc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
		pc.lpszClassName = kPanelClassName;
		if (!RegisterClassExW(&pc))
		{
			LOG_ERROR(L"Registering the Spoken Names panel class failed: " + Logger::Win32Error(GetLastError()));
			UnregisterClassW(kClassName, hi);
			return false;
		}
		registered = true;
		return true;
	}
}

std::vector<std::wstring> SpokenNames(const std::wstring& sceneName)
{
	EnsureLoaded();
	for (const Scene& s : g_scenes)
		if (s.name == sceneName)
			return SpokenNamesFor(s);
	return SpokenNamesFor(Scene{ sceneName, L"" });
}

std::wstring SceneForSpokenName(const std::wstring& spokenName)
{
	EnsureLoaded();
	const std::wstring key = Normalize(spokenName);
	if (key.empty()) return {};
	if (g_scanned)
	{
		for (const Scene& s : g_scenes)
			for (const std::wstring& name : SpokenNamesFor(s))
				if (Normalize(name) == key)
					return s.name;
		return {};
	}
	for (const Entry& e : g_entries)
		for (const std::wstring& name : e.spokenNames)
			if (Normalize(name) == key)
				return e.name;
	return {};
}

std::vector<std::wstring> SourceSpokenNames(const std::wstring& sourceName)
{
	EnsureLoaded();
	std::wstring uuid;
	for (const auto& [scene, sources] : g_sceneSources)
		for (const Source& s : sources)
			if (s.name == sourceName && !s.uuid.empty())
			{
				uuid = s.uuid;
				break;
			}
	const int index = FindEntry(g_sourceEntries, Kind::Source, sourceName, uuid);
	if (index >= 0)
		return g_sourceEntries[index].spokenNames;
	return { sourceName };
}

const std::vector<Scene>& Scenes()
{
	return g_scenes;
}

std::wstring NumbersInWords(const std::wstring& phrase)
{
	return WithNumberWords(phrase);
}

std::wstring Summary()
{
	EnsureLoaded();
	const size_t scenes = g_entries.size(), sources = g_sourceEntries.size();
	if (scenes == 0 && sources == 0)
		return L"None set; every scene and source uses its OBS name";
	std::wstring text;
	if (scenes)
		text = std::to_wstring(scenes) + (scenes == 1 ? L" scene" : L" scenes");
	if (sources)
		text += (text.empty() ? L"" : L" and ") + std::to_wstring(sources) + (sources == 1 ? L" source" : L" sources");
	return text + (scenes + sources == 1 ? L" has" : L" have") + L" spoken names";
}

void SetSceneListRequester(std::function<bool()> request)
{
	g_requester = std::move(request);
}

void SetOnSourceNamesChanged(std::function<void()> changed)
{
	g_onSourceNamesChanged = std::move(changed);
}

void OnSceneSources(const std::map<std::wstring, std::vector<Source>>& sources)
{
	EnsureLoaded();
	g_sceneSources = sources;
	g_sourcesScanned = true;
	const size_t count = SourceCount();
	StatusWindow::SetValue(L"Scenes", L"OBS sources", std::to_wstring(count) + L" found in " + std::to_wstring(sources.size()) +
						   (sources.size() == 1 ? L" scene" : L" scenes"), true);
	if (g_onSourceNamesChanged)
		g_onSourceNamesChanged();
	if (g_wnd)
	{
		LOG_DEBUG(L"Showing " + std::to_wstring(count) + L" source(s) in the Spoken Names window");
		BuildRows();
	}
}

void OnSceneList(const std::vector<Scene>& scenes)
{
	EnsureLoaded();
	g_scenes = scenes;
	g_scanned = true;
	g_scanning = false;
	g_scanError.clear();
	g_retries = 0;
	StatusWindow::SetValue(L"Scenes", L"OBS scenes", std::to_wstring(scenes.size()) + L" found", true);
	StatusWindow::AddEvent(L"Scenes", L"Found " + std::to_wstring(scenes.size()) + L" scene(s) in OBS");
	PublishSceneFacts();
	if (g_wnd)
	{
		LOG_DEBUG(L"Showing " + std::to_wstring(scenes.size()) + L" scene(s) in the Spoken Names window");
		BuildRows();
	}
}

void OnSceneListFailed(const std::wstring& error)
{
	g_scanning = false;
	// OBS accepts connections before it finishes starting; ask again until it is ready.
	if (error.find(L"(code 207)") != std::wstring::npos && g_retries < kMaxRetries)
	{
		++g_retries;
		LOG_INFO(L"OBS is still starting (code 207); asking for the scene list again in 1 second");
		g_scanning = true;
		g_retryTimer = SetTimer(nullptr, 0, 1000, RetryTimerProc);
		if (!g_retryTimer)
		{
			LOG_ERROR(L"Could not start the scene list retry timer: " + Logger::Win32Error(GetLastError()));
			g_scanning = false;
			g_scanError = error;
		}
	}
	else
	{
		LOG_WARN(L"Getting the scene list from OBS failed: " + error);
		g_scanError = error;
	}
	UpdateStatus();
}

void OnConnectionChanged(bool connected)
{
	if (connected == g_connected) return;
	g_connected = connected;
	if (connected)
	{
		LOG_DEBUG(L"Connected to OBS; scanning its scenes");
		g_retries = 0;
		RequestScenes();
	}
	else
	{
		if (g_retryTimer)
		{
			KillTimer(nullptr, g_retryTimer);
			g_retryTimer = 0;
		}
		g_scanning = false;
		StatusWindow::SetValue(L"Scenes", L"OBS scenes", L"Unknown (not connected)");
		StatusWindow::SetValue(L"Scenes", L"OBS sources", L"Unknown (not connected)");
		UpdateStatus();
	}
}

HWND Window()
{
	return g_wnd;
}

bool ConfirmClose()
{
	return ConfirmDiscard();
}

void Shutdown()
{
	if (g_retryTimer)
	{
		KillTimer(nullptr, g_retryTimer);
		g_retryTimer = 0;
	}
	if (g_wnd)
		DestroyWindow(g_wnd);
	if (g_bold) DeleteObject(g_bold);
	if (g_font) DeleteObject(g_font);
	g_bold = nullptr;
	g_font = nullptr;
}

void OpenWindow(HWND owner)
{
	EnsureLoaded();
	if (g_wnd)
	{
		ShowWindow(g_wnd, SW_RESTORE);
		SetForegroundWindow(g_wnd);
		return;
	}
	if (!RegisterClasses(owner))
	{
		MessageBoxW(owner, L"OBS-Talk could not open the Spoken Names window.", kTitle, MB_OK | MB_ICONERROR);
		return;
	}
	const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX;
	RECT rc = { 0, 0, 680, 640 };
	AdjustWindowRect(&rc, style, FALSE);
	RECT ro;
	GetWindowRect(owner, &ro);
	HWND wnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClassName, kTitle, style, ro.left + 40, ro.top + 40,
							   rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!wnd)
	{
		LOG_ERROR(L"Creating the Spoken Names window failed: " + Logger::Win32Error(GetLastError()));
		MessageBoxW(owner, L"OBS-Talk could not open the Spoken Names window.", kTitle, MB_OK | MB_ICONERROR);
		return;
	}
	LOG_INFO(L"Spoken Names window opened");
	// Show the last scan right away (or the "not connected" message), then scan OBS again.
	BuildRows();
	ShowWindow(wnd, SW_SHOWNORMAL);
	if (g_rows.empty())
		SetFocus(GetDlgItem(wnd, IDC_SCENE_REFRESH));
	else
	{
		SetFocus(g_rows[0].edit);
		SendMessageW(g_rows[0].edit, EM_SETSEL, 0, -1);
	}
	g_retries = 0;
	if (g_connected)
		RequestScenes();
	else
		UpdateStatus();
}
}
