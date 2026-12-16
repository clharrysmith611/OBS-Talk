// StatusWindow.cpp : The View > Show Status window (see StatusWindow.h).
// LOGGING: log opening and closing the window, user actions in it and every failure (see the rules in Logger.h).
// Status values and events are not logged here: the code that reports them logs the event itself, and the
// window refreshes on a timer.

#include "framework.h"
#include "StatusWindow.h"
#include "ClipsEngine.h"
#include "Logger.h"

#include <commctrl.h>
#include <algorithm>
#include <deque>
#include <iterator>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace StatusWindow
{
namespace
{
	struct Row
	{
		std::wstring area, item, value;
	};

	struct Event
	{
		SYSTEMTIME   time{};
		std::wstring source, text;
	};

	// The status rows in display order, with the values shown before anything reports them.
	// Add the rows of a new feature here (see StatusWindow.h and "Status window" in ADDING-COMMANDS.md).
	const Row kDefaultRows[] = {
		{ L"OBS",    L"Connection",      L"Disconnected" },
		{ L"OBS",    L"Status",          L"Starting..." },
		{ L"OBS",    L"Recording",       L"Unknown (not connected)" },
		{ L"OBS",    L"Streaming",       L"Unknown (not connected)" },
		{ L"OBS",    L"Studio mode",     L"Unknown (not connected)" },
		{ L"OBS",    L"Last request",    L"(none)" },
		{ L"OBS",    L"Stop confirmation", L"(none)" },
		{ L"OBS",    L"Last error",      L"(none)" },
		{ L"Speech", L"Recognizer",      L"Not started" },
		{ L"Speech", L"Microphone",      L"" },
		{ L"Speech", L"Noise reduction", L"Off" },
		{ L"Speech", L"Command phrases", L"0" },
		{ L"Speech", L"Last heard",      L"(nothing yet)" },
		{ L"Speech", L"Last command",    L"(none)" },
		{ L"Scenes", L"OBS scenes",      L"Not scanned" },
		{ L"Scenes", L"OBS sources",     L"Not scanned" },
		{ L"Scenes", L"Current scene",   L"Unknown (not connected)" },
		{ L"Scenes", L"Spoken names",    L"" },
		{ L"Scenes", L"Switch by name",  L"Waiting for the scene list from OBS" },
		{ L"Audio",  L"Sources",         L"Unknown (not connected)" },
		{ L"Audio",  L"Mute by name",    L"Waiting for the audio sources from OBS" },
		{ L"Sources", L"In current scene", L"Unknown (not connected)" },
		{ L"Sources", L"Enable by name",  L"Waiting for the sources from OBS" },
		{ L"Media",  L"Sources",         L"Unknown (not connected)" },
		{ L"Media",  L"Play by name",    L"Waiting for the media sources from OBS" },
		{ L"Video",  L"Sources",         L"Unknown (not connected)" },
		{ L"Video",  L"Adjust by name",  L"Waiting for the video sources from OBS" },
		{ L"Video",  L"Last adjustment", L"(none)" },
		{ L"Browser", L"State",          L"Unknown (not connected)" },
		{ L"Browser", L"Last action",    L"(none)" },
		{ L"Toast",  L"Command toasts",  L"Off" },
		{ L"Toast",  L"Last toast",      L"(none)" },
		{ L"CLIPS",  L"Engine",          L"" },
		{ L"CLIPS",  L"Rules file",      L"" },
		{ L"CLIPS",  L"Load error",      L"" },
		{ L"CLIPS",  L"Last input",      L"(none)" },
		{ L"CLIPS",  L"Last output",     L"(none)" },
		{ L"CLIPS",  L"Last run",        L"(none)" },
	};

	enum : int { ID_LIST = 100, ID_ACTIVITY, ID_FACTS, ID_CLEAR, ID_LBL_STATUS, ID_LBL_ACTIVITY, ID_LBL_FACTS };

	constexpr wchar_t  kClassName[] = L"ObsTalkStatus";
	constexpr wchar_t  kTitle[] = L"OBS-Talk Status";
	constexpr UINT_PTR kRefreshTimer = 1;
	constexpr UINT     kRefreshMs = 1000;
	constexpr size_t   kMaxEvents = 500;
	constexpr int      kMaxActivityChars = 200000;   // the activity text is rebuilt from the kept events beyond this
	constexpr size_t   kSourceWidth = 10;

	std::deque<Event>     g_events;
	HWND                  g_wnd = nullptr;
	HFONT                 g_ui = nullptr;
	HFONT                 g_mono = nullptr;
	std::function<void()> g_onClosed;

	std::vector<Row>& Rows()
	{
		static std::vector<Row> rows(std::begin(kDefaultRows), std::end(kDefaultRows));
		return rows;
	}

	std::wstring TimeText(const SYSTEMTIME& t)
	{
		wchar_t s[16];
		swprintf_s(s, L"%02u:%02u:%02u", t.wHour, t.wMinute, t.wSecond);
		return s;
	}

	std::wstring OneLine(const std::wstring& s)
	{
		std::wstring o;
		o.reserve(s.size());
		for (wchar_t c : s)
		{
			if (c == L'\r') continue;
			o += (c == L'\n' || c == L'\t') ? L' ' : c;
		}
		return o;
	}

	std::wstring ToCrLf(const std::wstring& s)
	{
		std::wstring o;
		o.reserve(s.size() + s.size() / 16);
		for (wchar_t c : s)
		{
			if (c == L'\r') continue;
			if (c == L'\n') o += L'\r';
			o += c;
		}
		return o;
	}

	std::wstring GetText(HWND h)
	{
		const int n = GetWindowTextLengthW(h);
		std::wstring s(n, L'\0');
		GetWindowTextW(h, s.data(), n + 1);
		return s;
	}

	std::wstring EventLine(const Event& e)
	{
		std::wstring source = e.source;
		if (source.size() < kSourceWidth) source.append(kSourceWidth - source.size(), L' ');
		return TimeText(e.time) + L"  " + source + L"  " + e.text + L"\r\n";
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
			g_mono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
								 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
		return g_mono ? g_mono : (HFONT)GetStockObject(ANSI_FIXED_FONT);
	}

	HWND List()
	{
		return g_wnd ? GetDlgItem(g_wnd, ID_LIST) : nullptr;
	}

	// The area name is shown only on the first row of each area.
	std::wstring AreaLabel(size_t i)
	{
		const auto& rows = Rows();
		return i == 0 || rows[i - 1].area != rows[i].area ? rows[i].area : std::wstring();
	}

	void FillList()
	{
		HWND list = List();
		if (!list) return;
		auto& rows = Rows();
		SendMessageW(list, WM_SETREDRAW, FALSE, 0);
		ListView_DeleteAllItems(list);
		for (size_t i = 0; i < rows.size(); ++i)
		{
			std::wstring area = AreaLabel(i);
			LVITEMW it = {};
			it.mask = LVIF_TEXT;
			it.iItem = (int)i;
			it.pszText = area.data();
			const int index = ListView_InsertItem(list, &it);
			if (index < 0)
			{
				LOG_ERROR(L"Adding the status row " + rows[i].area + L" / " + rows[i].item + L" to the list failed");
				continue;
			}
			ListView_SetItemText(list, index, 1, rows[i].item.data());
			ListView_SetItemText(list, index, 2, rows[i].value.data());
		}
		SendMessageW(list, WM_SETREDRAW, TRUE, 0);
		InvalidateRect(list, nullptr, TRUE);
	}

	void ScrollToEnd(HWND edit)
	{
		const int n = GetWindowTextLengthW(edit);
		SendMessageW(edit, EM_SETSEL, n, n);
		SendMessageW(edit, EM_SCROLLCARET, 0, 0);
	}

	void FillActivity()
	{
		if (!g_wnd) return;
		std::wstring text;
		for (const auto& e : g_events)
			text += EventLine(e);
		HWND edit = GetDlgItem(g_wnd, ID_ACTIVITY);
		SetWindowTextW(edit, text.c_str());
		ScrollToEnd(edit);
	}

	void AppendActivity(const Event& e)
	{
		HWND edit = GetDlgItem(g_wnd, ID_ACTIVITY);
		if (GetWindowTextLengthW(edit) > kMaxActivityChars)
		{
			FillActivity();
			return;
		}
		ScrollToEnd(edit);
		SendMessageW(edit, EM_REPLACESEL, FALSE, (LPARAM)EventLine(e).c_str());
		SendMessageW(edit, EM_SCROLLCARET, 0, 0);
	}

	// Status that is read rather than reported; refreshed every kRefreshMs while the window is open.
	void RefreshPolled()
	{
		if (!g_wnd) return;
		std::wstring engine = ClipsEngine::EngineSummary();
		if (!engine.empty()) engine[0] = towupper(engine[0]);
		SetValue(L"CLIPS", L"Engine", engine);
		const std::wstring loadError = ClipsEngine::LoadError();
		SetValue(L"CLIPS", L"Load error", loadError.empty() ? L"(none)" : loadError);

		std::wstring facts = ClipsEngine::FactsText();
		facts = ToCrLf(facts.empty() ? L"(none)" : facts);
		HWND edit = GetDlgItem(g_wnd, ID_FACTS);
		if (GetText(edit) == facts) return;
		const int first = (int)SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0);
		SetWindowTextW(edit, facts.c_str());
		SendMessageW(edit, EM_LINESCROLL, 0, first);
	}

	void Layout(HWND hWnd)
	{
		RECT rc;
		GetClientRect(hWnd, &rc);
		const int w = rc.right, h = rc.bottom, m = 8, lh = 18, bh = 26, bw = 110;
		auto move = [hWnd](int id, int x, int y, int cx, int cy)
		{
			MoveWindow(GetDlgItem(hWnd, id), x, y, (std::max)(0, cx), (std::max)(0, cy), TRUE);
		};

		int y = m;
		const int listH = (std::max)(100, (h - 4 * m - 2 * lh - bh) * 45 / 100);
		move(ID_LBL_STATUS, m, y, w - 2 * m, lh);
		y += lh;
		move(ID_LIST, m, y, w - 2 * m, listH);
		y += listH + m;

		const int aw = (w - 3 * m) * 3 / 5, fx = 2 * m + aw, fw = w - fx - m;
		move(ID_LBL_ACTIVITY, m, y, aw, lh);
		move(ID_LBL_FACTS, fx, y, fw, lh);
		y += lh;
		const int eh = (std::max)(40, h - y - bh - 2 * m);
		move(ID_ACTIVITY, m, y, aw, eh);
		move(ID_FACTS, fx, y, fw, eh);
		move(ID_CLEAR, m, h - m - bh, bw, bh);

		// The value column fills the rest of the list.
		if (HWND list = GetDlgItem(hWnd, ID_LIST))
		{
			RECT lr;
			GetClientRect(list, &lr);
			const int areaW = ListView_GetColumnWidth(list, 0), itemW = ListView_GetColumnWidth(list, 1);
			ListView_SetColumnWidth(list, 2, (std::max)(120, (int)lr.right - areaW - itemW));
		}
	}

	HWND AddControl(HWND parent, DWORD exStyle, const wchar_t* cls, const wchar_t* text, DWORD style, int id, HFONT font)
	{
		HWND h = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
								 (HMENU)(UINT_PTR)id, GetModuleHandleW(nullptr), nullptr);
		if (!h)
			LOG_ERROR(std::wstring(L"Creating a ") + cls + L" control in the Status window failed: " +
					  Logger::Win32Error(GetLastError()));
		else
			SendMessageW(h, WM_SETFONT, (WPARAM)font, FALSE);
		return h;
	}

	void CreateControls(HWND hWnd)
	{
		AddControl(hWnd, 0, L"STATIC", L"Status:", SS_NOPREFIX, ID_LBL_STATUS, UiFont());
		HWND list = AddControl(hWnd, WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
							   WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
							   ID_LIST, UiFont());
		if (list)
		{
			ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
			struct { const wchar_t* title; int width; } columns[] = { { L"Area", 70 }, { L"Item", 130 }, { L"Value", 400 } };
			for (int i = 0; i < (int)std::size(columns); ++i)
			{
				LVCOLUMNW col = {};
				col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
				col.pszText = const_cast<LPWSTR>(columns[i].title);
				col.cx = columns[i].width;
				col.iSubItem = i;
				if (ListView_InsertColumn(list, i, &col) < 0)
					LOG_ERROR(std::wstring(L"Adding the ") + columns[i].title + L" column to the Status window failed");
			}
		}
		AddControl(hWnd, 0, L"STATIC", L"Activity (text heard, CLIPS input and output, OBS requests):", SS_NOPREFIX | SS_ENDELLIPSIS,
				   ID_LBL_ACTIVITY, UiFont());
		HWND activity = AddControl(hWnd, WS_EX_CLIENTEDGE, L"EDIT", L"",
								   WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
								   ID_ACTIVITY, MonoFont());
		if (activity) SendMessageW(activity, EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
		AddControl(hWnd, 0, L"STATIC", L"CLIPS facts (working memory):", SS_NOPREFIX | SS_ENDELLIPSIS, ID_LBL_FACTS, UiFont());
		HWND facts = AddControl(hWnd, WS_EX_CLIENTEDGE, L"EDIT", L"",
								WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
								ID_FACTS, MonoFont());
		if (facts) SendMessageW(facts, EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
		AddControl(hWnd, 0, L"BUTTON", L"Clear Activity", WS_TABSTOP | BS_PUSHBUTTON, ID_CLEAR, UiFont());
	}

	LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
			g_wnd = hWnd;
			CreateControls(hWnd);
			Layout(hWnd);
			SetValue(L"CLIPS", L"Rules file", ClipsEngine::RulesPath());
			FillList();
			FillActivity();
			RefreshPolled();
			if (!SetTimer(hWnd, kRefreshTimer, kRefreshMs, nullptr))
				LOG_ERROR(L"Starting the Status window refresh timer failed: " + Logger::Win32Error(GetLastError()));
			return 0;
		case WM_SIZE:
			Layout(hWnd);
			return 0;
		case WM_GETMINMAXINFO:
			((MINMAXINFO*)lParam)->ptMinTrackSize = { 560, 420 };
			return 0;
		case WM_TIMER:
			if (wParam == kRefreshTimer)
			{
				RefreshPolled();
				return 0;
			}
			break;
		case WM_COMMAND:
			if (LOWORD(wParam) == ID_CLEAR)
			{
				LOG_INFO(L"User cleared the activity list in the Status window");
				g_events.clear();
				SetDlgItemTextW(hWnd, ID_ACTIVITY, L"");
				return 0;
			}
			break;
		case WM_CLOSE:
			LOG_INFO(L"User closed the Status window");
			DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			KillTimer(hWnd, kRefreshTimer);
			g_wnd = nullptr;
			LOG_INFO(L"Status window closed");
			if (g_onClosed)
				g_onClosed();
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}
}

void SetValue(const std::wstring& area, const std::wstring& item, const std::wstring& value, bool stamp)
{
	std::wstring v = OneLine(value);
	if (stamp)
	{
		SYSTEMTIME t;
		GetLocalTime(&t);
		v += L"  (at " + TimeText(t) + L")";
	}
	auto& rows = Rows();
	auto it = std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return r.area == area && r.item == item; });
	if (it != rows.end())
	{
		if (it->value == v) return;
		it->value = std::move(v);
		if (HWND list = List())
			ListView_SetItemText(list, (int)(it - rows.begin()), 2, it->value.data());
		return;
	}
	auto last = std::find_if(rows.rbegin(), rows.rend(), [&](const Row& r) { return r.area == area; });
	rows.insert(last == rows.rend() ? rows.end() : last.base(), Row{ area, item, std::move(v) });
	FillList();
}

void AddEvent(const std::wstring& source, const std::wstring& text)
{
	Event e;
	GetLocalTime(&e.time);
	e.source = source;
	e.text = OneLine(text);
	g_events.push_back(e);
	while (g_events.size() > kMaxEvents)
		g_events.pop_front();
	if (g_wnd)
		AppendActivity(e);
}

void SetOnClosed(std::function<void()> handler)
{
	g_onClosed = std::move(handler);
}

void Open(HWND owner)
{
	if (g_wnd)
	{
		ShowWindow(g_wnd, SW_RESTORE);
		SetForegroundWindow(g_wnd);
		return;
	}
	INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
	if (!InitCommonControlsEx(&icc))
		LOG_WARN(L"InitCommonControlsEx(ICC_LISTVIEW_CLASSES) failed; the status list may be missing");

	static bool registered = false;
	HINSTANCE hi = GetModuleHandleW(nullptr);
	if (!registered)
	{
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = WndProc;
		wc.hInstance = hi;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
		wc.hIcon = (HICON)SendMessageW(owner, WM_GETICON, ICON_BIG, 0);
		wc.hIconSm = (HICON)SendMessageW(owner, WM_GETICON, ICON_SMALL, 0);
		wc.lpszClassName = kClassName;
		registered = RegisterClassExW(&wc) != 0;
		if (!registered)
		{
			LOG_ERROR(L"Registering the Status window class failed: " + Logger::Win32Error(GetLastError()));
			return;
		}
	}

	// Next to the main window, kept inside the work area of its monitor.
	int w = 860, h = 620, x = CW_USEDEFAULT, y = CW_USEDEFAULT;
	RECT ro;
	if (owner && GetWindowRect(owner, &ro))
	{
		x = ro.right + 8;
		y = ro.top;
		MONITORINFO mi = { sizeof(mi) };
		if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi))
		{
			const RECT& wa = mi.rcWork;
			w = (std::min)(w, (int)(wa.right - wa.left));
			h = (std::min)(h, (int)(wa.bottom - wa.top));
			if (x + w > wa.right) x = (std::max)((int)wa.left, (int)wa.right - w);
			if (y + h > wa.bottom) y = (std::max)((int)wa.top, (int)wa.bottom - h);
			if (y < wa.top) y = wa.top;
		}
	}

	HWND wnd = CreateWindowExW(WS_EX_TOPMOST, kClassName, kTitle, WS_OVERLAPPEDWINDOW,
							   x, y, w, h, owner, nullptr, hi, nullptr);
	if (!wnd)
	{
		LOG_ERROR(L"Creating the Status window failed: " + Logger::Win32Error(GetLastError()));
		g_wnd = nullptr;
		return;
	}
	ShowWindow(wnd, SW_SHOWNORMAL);
	LOG_INFO(L"Status window opened (always on top)");
}

void Close()
{
	if (!g_wnd) return;
	LOG_INFO(L"Closing the Status window");
	DestroyWindow(g_wnd);
}

bool IsOpen()
{
	return g_wnd != nullptr;
}

void Shutdown()
{
	g_onClosed = nullptr;
	if (g_wnd) DestroyWindow(g_wnd);
	g_wnd = nullptr;
	if (g_ui) DeleteObject(g_ui);
	if (g_mono) DeleteObject(g_mono);
	g_ui = g_mono = nullptr;
}
}
