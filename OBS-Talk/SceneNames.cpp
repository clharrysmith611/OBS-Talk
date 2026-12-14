// SceneNames.cpp : The Scenes > Name Scenes window and the "scenes" section of Settings.json.
// The window lists the scenes reported by OBS (GetSceneList) in a scrolling panel: the OBS scene name on the
// left and an edit box on the right for the spoken names, separated by commas.
// LOGGING: log scans, user actions, saved names, settings I/O and failures (see the rules in Logger.h).

#include "framework.h"
#include "SceneNames.h"
#include "Resource.h"
#include "ClipsEngine.h"
#include "Logger.h"
#include "StatusWindow.h"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <map>

#include "third_party/nlohmann/json.hpp"

namespace SceneNames
{
namespace
{
	struct Entry
	{
		std::wstring sceneName;
		std::wstring sceneUuid;
		std::vector<std::wstring> spokenNames;  // never empty; a scene without spoken names has no entry
	};

	struct Row
	{
		Scene        scene;
		HWND         label = nullptr;
		HWND         edit = nullptr;
		std::wstring initialText;  // the text the edit box had when filled; used to detect unsaved changes
	};

	constexpr wchar_t kClassName[] = L"ObsTalkSceneNames";
	constexpr wchar_t kPanelClassName[] = L"ObsTalkSceneNamesPanel";
	constexpr wchar_t kTitle[] = L"Name Scenes";
	constexpr int     kFirstEditId = 2000;
	constexpr int     kMargin = 15;
	constexpr int     kRowHeight = 32;
	constexpr int     kRowPad = 6;
	constexpr int     kLabelWidth = 210;
	constexpr int     kButtonWidth = 90;
	constexpr int     kButtonHeight = 28;
	constexpr int     kMaxRetries = 20;

	const wchar_t kInstructions[] =
		L"Give each OBS scene the name you will say to refer to it in voice commands. For example, the OBS scene "
		L"\"Scene 1\" could be called \"opening scene\" or \"first scene\".\r\n"
		L"\r\n"
		L"\u2022  Type one or more spoken names in the box next to a scene, separated by commas, for example:  "
		L"opening scene, first scene\r\n"
		L"\u2022  Use short, plain words that are easy to say; avoid symbols and punctuation.\r\n"
		L"\u2022  Each spoken name can belong to only one scene.\r\n"
		L"\u2022  Leave a box empty to use the scene's OBS name.\r\n"
		L"\u2022  After adding or renaming scenes in OBS, click Refresh. Click Save to keep your changes.";

	HWND               g_wnd = nullptr;
	HWND               g_panel = nullptr;
	HFONT              g_font = nullptr;
	HFONT              g_bold = nullptr;
	bool               g_loaded = false;
	std::vector<Entry> g_entries;          // saved spoken names
	std::vector<Scene> g_scenes;           // last scene list from OBS
	bool               g_scanned = false;  // g_scenes came from OBS at least once
	std::vector<Row>   g_rows;
	int                g_scrollY = 0;
	bool               g_connected = false;
	bool               g_scanning = false;
	std::wstring       g_scanError;
	std::function<bool()> g_requester;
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

	void EnsureLoaded()
	{
		if (g_loaded) return;
		g_loaded = true;
		nlohmann::json j = LoadJson();
		auto it = j.find("scenes");
		if (it == j.end() || !it->is_object() || !it->contains("spokenNames") || !(*it)["spokenNames"].is_array())
		{
			LOG_INFO(L"No saved spoken scene names; every scene uses its OBS name");
			return;
		}
		for (const nlohmann::json& e : (*it)["spokenNames"])
		{
			if (!e.is_object() || !e.contains("sceneName") || !e["sceneName"].is_string() ||
				!e.contains("spokenNames") || !e["spokenNames"].is_array())
			{
				LOG_WARN(L"Ignored an invalid spoken scene name entry in " + SettingsPath());
				continue;
			}
			Entry entry;
			entry.sceneName = FromUtf8(e["sceneName"].get<std::string>());
			if (e.contains("sceneUuid") && e["sceneUuid"].is_string())
				entry.sceneUuid = FromUtf8(e["sceneUuid"].get<std::string>());
			for (const nlohmann::json& n : e["spokenNames"])
			{
				if (!n.is_string()) continue;
				for (std::wstring& name : ParseSpokenNames(FromUtf8(n.get<std::string>())))
					entry.spokenNames.push_back(std::move(name));
			}
			if (entry.spokenNames.empty()) continue;
			LOG_DEBUG(L"Saved spoken names for scene \"" + entry.sceneName + L"\": " + JoinNames(entry.spokenNames));
			g_entries.push_back(std::move(entry));
		}
		LOG_INFO(L"Loaded spoken names for " + std::to_wstring(g_entries.size()) + L" scene(s) from " + SettingsPath());
	}

	// Other sections of Settings.json are preserved.
	bool SaveSettings(const std::vector<Entry>& entries)
	{
		nlohmann::json list = nlohmann::json::array();
		for (const Entry& e : entries)
		{
			nlohmann::json names = nlohmann::json::array();
			for (const std::wstring& n : e.spokenNames)
				names.push_back(ToUtf8(n));
			list.push_back({ { "sceneName", ToUtf8(e.sceneName) }, { "sceneUuid", ToUtf8(e.sceneUuid) }, { "spokenNames", names } });
		}
		nlohmann::json j = LoadJson();
		j["scenes"] = { { "spokenNames", list } };
		std::string s;
		try { s = j.dump(2); }
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("Could not serialize the spoken scene names: ") + e.what());
			return false;
		}
		std::ofstream f(SettingsPath(), std::ios::binary | std::ios::trunc);
		f.write(s.data(), (std::streamsize)s.size());
		if (!f.good())
		{
			LOG_ERROR(L"Could not write the spoken scene names to " + SettingsPath());
			return false;
		}
		LOG_INFO(L"Saved spoken names for " + std::to_wstring(entries.size()) + L" scene(s) to " + SettingsPath());
		return true;
	}

	// The entry for a scene: matched by UUID, otherwise by name unless the entry's UUID belongs to another
	// scene in OBS (a scene that was renamed, while a new scene took its old name).
	int FindEntry(const std::vector<Entry>& entries, const Scene& scene)
	{
		if (!scene.uuid.empty())
			for (size_t i = 0; i < entries.size(); ++i)
				if (entries[i].sceneUuid == scene.uuid)
					return (int)i;
		for (size_t i = 0; i < entries.size(); ++i)
		{
			const Entry& e = entries[i];
			if (e.sceneName != scene.name) continue;
			const bool uuidInUse = !e.sceneUuid.empty() &&
				std::any_of(g_scenes.begin(), g_scenes.end(), [&](const Scene& s) { return s.uuid == e.sceneUuid; });
			if (!uuidInUse)
				return (int)i;
		}
		return -1;
	}

	std::vector<std::wstring> SpokenNamesFor(const Scene& scene)
	{
		const int i = FindEntry(g_entries, scene);
		return i >= 0 ? g_entries[i].spokenNames : std::vector<std::wstring>{ scene.name };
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
		return std::to_wstring(g_rows.size()) + (g_rows.size() == 1 ? L" scene found in OBS." : L" scenes found in OBS.");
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

	int ContentHeight()
	{
		return kRowPad * 2 + (int)g_rows.size() * kRowHeight;
	}

	void LayoutRows()
	{
		if (!g_panel || g_rows.empty()) return;
		RECT rc;
		GetClientRect(g_panel, &rc);
		const int editX = 8 + kLabelWidth + 10;
		const int editW = (std::max)(60, (int)rc.right - editX - 8);
		HDWP dwp = BeginDeferWindowPos((int)g_rows.size() * 2);
		for (size_t i = 0; i < g_rows.size(); ++i)
		{
			const int y = kRowPad + (int)i * kRowHeight - g_scrollY;
			if (dwp) dwp = DeferWindowPos(dwp, g_rows[i].label, nullptr, 8, y + 7, kLabelWidth, 20, SWP_NOZORDER | SWP_NOACTIVATE);
			if (dwp) dwp = DeferWindowPos(dwp, g_rows[i].edit, nullptr, editX, y + 3, editW, 25, SWP_NOZORDER | SWP_NOACTIVATE);
		}
		if (dwp) EndDeferWindowPos(dwp);
	}

	void UpdateScrollBar()
	{
		if (!g_panel) return;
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
		RECT rc;
		GetClientRect(g_panel, &rc);
		const int top = kRowPad + (int)row * kRowHeight;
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

	// Fills the panel from g_scenes. Text the user typed but did not save is kept for scenes still in OBS.
	void BuildRows()
	{
		if (!g_panel) return;
		std::vector<std::pair<Scene, std::wstring>> typed;
		for (const Row& r : g_rows)
		{
			std::wstring text = EditText(r.edit);
			if (text != r.initialText)
				typed.emplace_back(r.scene, std::move(text));
		}
		const bool hadFocus = IsChild(g_panel, FocusedWindow()) != FALSE;
		for (const Row& r : g_rows)
		{
			DestroyWindow(r.label);
			DestroyWindow(r.edit);
		}
		g_rows.clear();
		g_scrollY = 0;

		HINSTANCE hi = GetModuleHandleW(nullptr);
		for (size_t i = 0; i < g_scenes.size(); ++i)
		{
			Row row;
			row.scene = g_scenes[i];
			const int entry = FindEntry(g_entries, row.scene);
			row.initialText = entry >= 0 ? JoinNames(g_entries[entry].spokenNames) : row.scene.name;
			std::wstring text = row.initialText;
			for (const auto& t : typed)
				if ((!t.first.uuid.empty() && t.first.uuid == row.scene.uuid) || (t.first.uuid.empty() && t.first.name == row.scene.name))
					text = t.second;

			row.label = CreateWindowExW(0, L"STATIC", row.scene.name.c_str(), WS_CHILD | WS_VISIBLE | SS_NOPREFIX | SS_ENDELLIPSIS,
										0, 0, 0, 0, g_panel, (HMENU)(INT_PTR)IDC_STATIC, hi, nullptr);
			row.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
									   0, 0, 0, 0, g_panel, (HMENU)(INT_PTR)(kFirstEditId + i), hi, nullptr);
			if (!row.label || !row.edit)
			{
				LOG_ERROR(L"Creating the controls for scene \"" + row.scene.name + L"\" failed: " + Logger::Win32Error(GetLastError()));
				if (row.label) DestroyWindow(row.label);
				if (row.edit) DestroyWindow(row.edit);
				continue;
			}
			SendMessageW(row.label, WM_SETFONT, (WPARAM)UiFont(), FALSE);
			SendMessageW(row.edit, WM_SETFONT, (WPARAM)UiFont(), FALSE);
			SendMessageW(row.edit, EM_LIMITTEXT, 1000, 0);
			g_rows.push_back(std::move(row));
		}
		UpdateScrollBar();
		InvalidateRect(g_panel, nullptr, TRUE);
		EnableWindow(GetDlgItem(g_wnd, IDOK), !g_rows.empty());
		const HWND focus = FocusedWindow();
		if (!g_rows.empty() && (hadFocus || focus == g_wnd || (GetActiveWindow() == g_wnd && !focus)))
		{
			SetFocus(g_rows[0].edit);
			SendMessageW(g_rows[0].edit, EM_SETSEL, 0, -1);
		}
		UpdateStatus();
	}

	// Saves the edit boxes. Returns false (and leaves the window open) when a spoken name is used by two
	// scenes or the file cannot be written.
	bool SaveFromWindow()
	{
		// Every scene's effective names, including the OBS name of a scene left empty, must be unique.
		std::map<std::wstring, std::vector<size_t>> owners;
		std::vector<std::vector<std::wstring>> parsed(g_rows.size());
		for (size_t i = 0; i < g_rows.size(); ++i)
		{
			parsed[i] = ParseSpokenNames(EditText(g_rows[i].edit));
			const std::vector<std::wstring> effective = parsed[i].empty() ? std::vector<std::wstring>{ g_rows[i].scene.name } : parsed[i];
			for (const std::wstring& name : effective)
				owners[Normalize(name)].push_back(i);
		}
		std::wstring conflicts;
		size_t firstConflict = g_rows.size();
		for (const auto& [name, rows] : owners)
		{
			if (rows.size() < 2) continue;
			conflicts += L"\u2022  \"" + name + L"\" is used by:";
			for (size_t i = 0; i < rows.size(); ++i)
				conflicts += (i ? L", \"" : L" \"") + g_rows[rows[i]].scene.name + L"\"";
			conflicts += L"\r\n";
			firstConflict = (std::min)(firstConflict, rows[1]);
		}
		if (!conflicts.empty())
		{
			LOG_WARN(L"Spoken scene names not saved: a spoken name belongs to more than one scene:\n" + conflicts);
			MessageBoxW(g_wnd, (L"Each spoken name can belong to only one scene, so OBS-Talk knows which scene you mean.\r\n\r\n" +
								conflicts + L"\r\nChange the names (or give the scene a different spoken name) and save again.").c_str(),
						kTitle, MB_OK | MB_ICONWARNING);
			if (firstConflict < g_rows.size())
			{
				EnsureRowVisible(firstConflict);
				SetFocus(g_rows[firstConflict].edit);
				SendMessageW(g_rows[firstConflict].edit, EM_SETSEL, 0, -1);
			}
			return false;
		}

		// Entries of scenes that are not in OBS now (e.g. another scene collection) are kept.
		std::vector<Entry> updated = g_entries;
		std::wstring changes;
		for (size_t i = 0; i < g_rows.size(); ++i)
		{
			const Scene& scene = g_rows[i].scene;
			const int index = FindEntry(updated, scene);
			const std::wstring before = index >= 0 ? JoinNames(updated[index].spokenNames) : std::wstring();
			const bool isDefault = parsed[i].empty() || (parsed[i].size() == 1 && Normalize(parsed[i][0]) == Normalize(scene.name));
			if (isDefault)
			{
				if (index >= 0)
					updated.erase(updated.begin() + index);
			}
			else if (index >= 0)
				updated[index] = Entry{ scene.name, scene.uuid, parsed[i] };
			else
				updated.push_back(Entry{ scene.name, scene.uuid, parsed[i] });
			const std::wstring after = isDefault ? std::wstring() : JoinNames(parsed[i]);
			if (before != after)
				changes += L"\n\"" + scene.name + L"\": " + (after.empty() ? L"(OBS name)" : after) +
						   L" (was " + (before.empty() ? L"(OBS name)" : before) + L")";
		}
		LOG_INFO(L"User saved the spoken scene names" + (changes.empty() ? std::wstring(L"; nothing changed") : L":" + changes));
		if (!SaveSettings(updated))
		{
			MessageBoxW(g_wnd, (L"Could not save the spoken scene names to\n" + SettingsPath()).c_str(), kTitle, MB_OK | MB_ICONERROR);
			return false;
		}
		g_entries = std::move(updated);
		for (size_t i = 0; i < g_rows.size(); ++i)
			g_rows[i].initialText = EditText(g_rows[i].edit);
		PublishSummary();
		StatusWindow::AddEvent(L"Scenes", L"Spoken scene names saved: " + Summary());
		PublishSceneFacts();
		return true;
	}

	// Asks to save unsaved changes. Returns false if the user cancels.
	bool ConfirmDiscard()
	{
		if (!g_wnd || !HasChanges()) return true;
		const int answer = MessageBoxW(g_wnd, L"Save your changes to the spoken scene names?", kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
		if (answer == IDYES)
			return SaveFromWindow();
		if (answer == IDNO)
		{
			LOG_INFO(L"User closed the Name Scenes window without saving the changes");
			return true;
		}
		LOG_INFO(L"User cancelled closing the Name Scenes window");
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
			if (HIWORD(wParam) == EN_SETFOCUS)
			{
				for (size_t i = 0; i < g_rows.size(); ++i)
					if ((HWND)lParam == g_rows[i].edit)
					{
						EnsureRowVisible(i);
						break;
					}
			}
			return 0;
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
				LOG_ERROR(std::wstring(L"Creating a ") + cls + L" control in the Name Scenes window failed: " + Logger::Win32Error(GetLastError()));
			else
				SendMessageW(ctl, WM_SETFONT, (WPARAM)font, FALSE);
			return ctl;
		};
		add(L"STATIC", kInstructions, SS_LEFT | SS_NOPREFIX, 0, IDC_SCENE_INSTRUCTIONS, UiFont());
		add(L"STATIC", L"OBS scene", SS_NOPREFIX, 0, IDC_SCENE_HEADER_NAME, BoldFont());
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
				LOG_INFO(L"User chose Cancel in the Name Scenes window");
				if (!HasChanges() || MessageBoxW(hWnd, L"Discard your changes to the spoken scene names?", kTitle,
												 MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
				{
					LOG_INFO(L"Name Scenes window closed without saving");
					DestroyWindow(hWnd);
				}
				else
					LOG_INFO(L"User kept editing the spoken scene names");
				return 0;
			case IDC_SCENE_REFRESH:
				if (HIWORD(wParam) == BN_CLICKED)
				{
					LOG_INFO(L"User clicked Refresh in the Name Scenes window");
					g_retries = 0;
					RequestScenes();
				}
				return 0;
			}
			break;
		case WM_CLOSE:
			LOG_INFO(L"User closed the Name Scenes window");
			if (ConfirmDiscard())
				DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			g_rows.clear();
			g_scrollY = 0;
			g_panel = nullptr;
			g_wnd = nullptr;
			LOG_INFO(L"Name Scenes window closed");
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
			LOG_ERROR(L"Registering the Name Scenes window class failed: " + Logger::Win32Error(GetLastError()));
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
			LOG_ERROR(L"Registering the Name Scenes panel class failed: " + Logger::Win32Error(GetLastError()));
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
				return e.sceneName;
	return {};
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
	if (g_entries.empty())
		return L"None set; every scene uses its OBS name";
	return std::to_wstring(g_entries.size()) + (g_entries.size() == 1 ? L" scene has" : L" scenes have") + L" spoken names";
}

void SetSceneListRequester(std::function<bool()> request)
{
	g_requester = std::move(request);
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
		LOG_DEBUG(L"Showing " + std::to_wstring(scenes.size()) + L" scene(s) in the Name Scenes window");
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
		MessageBoxW(owner, L"OBS-Talk could not open the Name Scenes window.", kTitle, MB_OK | MB_ICONERROR);
		return;
	}
	const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX;
	RECT rc = { 0, 0, 640, 560 };
	AdjustWindowRect(&rc, style, FALSE);
	RECT ro;
	GetWindowRect(owner, &ro);
	HWND wnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClassName, kTitle, style, ro.left + 40, ro.top + 40,
							   rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!wnd)
	{
		LOG_ERROR(L"Creating the Name Scenes window failed: " + Logger::Win32Error(GetLastError()));
		MessageBoxW(owner, L"OBS-Talk could not open the Name Scenes window.", kTitle, MB_OK | MB_ICONERROR);
		return;
	}
	LOG_INFO(L"Name Scenes window opened");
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
