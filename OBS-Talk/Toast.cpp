// Toast.cpp : The "toast" message shown after a successful command (see Toast.h).
// LOGGING: log every toast shown, the setting being read, changed and saved, and every failure (see the rules in Logger.h).

#include "framework.h"
#include "Toast.h"
#include "ClipsEngine.h"
#include "Logger.h"

#include <algorithm>
#include <fstream>
#include <utility>

#include "third_party/nlohmann/json.hpp"

namespace Toast
{
namespace
{
	constexpr wchar_t  kClassName[] = L"ObsTalkToast";
	constexpr UINT_PTR kCloseTimer = 1;
	constexpr int      kFontPoints = 32;
	constexpr int      kPadX = 36;
	constexpr int      kPadY = 20;
	constexpr DWORD    kStyle = WS_POPUP | WS_BORDER;
	constexpr DWORD    kExStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
	constexpr COLORREF kBackColor = RGB(32, 32, 32);
	constexpr COLORREF kTextColor = RGB(255, 255, 255);
	constexpr wchar_t  kCheckMark[] = L"\u2713 ";

	HWND         g_wnd = nullptr;
	HFONT        g_font = nullptr;
	HBRUSH       g_back = nullptr;
	bool         g_registered = false;
	bool         g_loaded = false;
	bool         g_enabled = false;
	std::wstring g_text;

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
		return w;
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
		const nlohmann::json j = LoadJson();
		auto it = j.find("toast");
		if (it != j.end() && it->is_object() && it->contains("successfulCommands") && (*it)["successfulCommands"].is_boolean())
			g_enabled = (*it)["successfulCommands"].get<bool>();
		LOG_INFO(std::wstring(L"Toast successful commands: ") + (g_enabled ? L"on" : L"off") + L" (from " + SettingsPath() + L")");
	}

	// Other sections of Settings.json are preserved.
	bool SaveSettings()
	{
		nlohmann::json j = LoadJson();
		j["toast"] = { { "successfulCommands", g_enabled } };
		std::string s;
		try { s = j.dump(2); }
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("Could not serialize the toast setting: ") + e.what());
			return false;
		}
		std::ofstream f(SettingsPath(), std::ios::binary | std::ios::trunc);
		f.write(s.data(), (std::streamsize)s.size());
		if (!f.good())
		{
			LOG_ERROR(L"Could not write the toast setting to " + SettingsPath());
			return false;
		}
		LOG_INFO(L"Saved the toast setting to " + SettingsPath());
		return true;
	}

	// "PauseRecord" -> "Pause Record"
	std::wstring SplitWords(const std::string& name)
	{
		std::wstring o;
		for (size_t i = 0; i < name.size(); ++i)
		{
			if (i > 0 && isupper((unsigned char)name[i]) && !isupper((unsigned char)name[i - 1]))
				o += L' ';
			o += (wchar_t)(unsigned char)name[i];
		}
		return o;
	}

	LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hWnd, &ps);
			RECT rc;
			GetClientRect(hWnd, &rc);
			FillRect(dc, &rc, g_back ? g_back : (HBRUSH)GetStockObject(BLACK_BRUSH));
			SetBkMode(dc, TRANSPARENT);
			SetTextColor(dc, kTextColor);
			HGDIOBJ old = g_font ? SelectObject(dc, g_font) : nullptr;
			InflateRect(&rc, -kPadX / 2, 0);
			DrawTextW(dc, g_text.c_str(), (int)g_text.size(), &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
			if (old) SelectObject(dc, old);
			EndPaint(hWnd, &ps);
			return 0;
		}
		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;
		case WM_LBUTTONUP:
			LOG_DEBUG(L"User clicked the toast; closing it");
			DestroyWindow(hWnd);
			return 0;
		case WM_TIMER:
			if (wParam == kCloseTimer)
			{
				KillTimer(hWnd, kCloseTimer);
				DestroyWindow(hWnd);
			}
			return 0;
		case WM_DESTROY:
			KillTimer(hWnd, kCloseTimer);
			if (g_wnd == hWnd)
				g_wnd = nullptr;
			return 0;
		}
		return DefWindowProcW(hWnd, message, wParam, lParam);
	}

	bool EnsureResources()
	{
		if (!g_registered)
		{
			WNDCLASSEXW wc = { sizeof(wc) };
			wc.lpfnWndProc = WndProc;
			wc.hInstance = GetModuleHandleW(nullptr);
			wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
			wc.lpszClassName = kClassName;
			if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			{
				LOG_ERROR(L"Registering the toast window class failed: " + Logger::Win32Error(GetLastError()));
				return false;
			}
			g_registered = true;
		}
		if (!g_font)
		{
			HDC screen = GetDC(nullptr);
			const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
			if (screen) ReleaseDC(nullptr, screen);
			g_font = CreateFontW(-MulDiv(kFontPoints, dpi, 72), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
				OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
			if (!g_font)
				LOG_WARN(L"Creating the toast font failed; using the system font");
		}
		if (!g_back)
			g_back = CreateSolidBrush(kBackColor);
		return true;
	}

	SIZE MeasureText(const std::wstring& text)
	{
		SIZE size = { 300, 60 };
		HDC screen = GetDC(nullptr);
		if (!screen)
			return size;
		HGDIOBJ old = g_font ? SelectObject(screen, g_font) : nullptr;
		RECT rc = { 0, 0, 0, 0 };
		if (DrawTextW(screen, text.c_str(), (int)text.size(), &rc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX))
			size = { rc.right - rc.left, rc.bottom - rc.top };
		if (old) SelectObject(screen, old);
		ReleaseDC(nullptr, screen);
		return size;
	}
}

bool IsEnabled()
{
	EnsureLoaded();
	return g_enabled;
}

bool SetEnabled(bool enabled)
{
	EnsureLoaded();
	g_enabled = enabled;
	LOG_INFO(std::wstring(L"Toast successful commands turned ") + (enabled ? L"on" : L"off"));
	if (!enabled && g_wnd)
		DestroyWindow(g_wnd);
	return SaveSettings();
}

std::wstring CommandText(const std::string& requestType, const std::string& jsonData)
{
	static const std::pair<const char*, const wchar_t*> kKnown[] = {
		{ "StartRecord",  L"Recording Started" },
		{ "StopRecord",   L"Recording Stopped" },
		{ "ToggleRecord", L"Recording Toggled" },
		{ "PauseRecord",  L"Recording Paused" },
		{ "ResumeRecord", L"Recording Resumed" },
		{ "StartStream",  L"Stream Started" },
		{ "StopStream",   L"Stream Stopped" },
		{ "ToggleStream", L"Stream Toggled" },
	};
	for (const auto& k : kKnown)
		if (requestType == k.first)
			return kCheckMark + std::wstring(k.second);

	if (requestType == "SetCurrentProgramScene")
	{
		const nlohmann::json data = nlohmann::json::parse(jsonData, nullptr, false);
		if (data.is_object() && data.contains("sceneName") && data["sceneName"].is_string())
			return kCheckMark + (L"Scene: " + FromUtf8(data["sceneName"].get<std::string>()));
		return kCheckMark + std::wstring(L"Scene Changed");
	}
	if (requestType == "SetStudioModeEnabled")
	{
		const nlohmann::json data = nlohmann::json::parse(jsonData, nullptr, false);
		const bool enabled = data.is_object() && data.contains("studioModeEnabled") && data["studioModeEnabled"].is_boolean() &&
			data["studioModeEnabled"].get<bool>();
		return kCheckMark + std::wstring(enabled ? L"Studio Mode On" : L"Studio Mode Off");
	}
	if (requestType == "SetInputMute")
	{
		const nlohmann::json data = nlohmann::json::parse(jsonData, nullptr, false);
		const bool muted = data.is_object() && data.contains("inputMuted") && data["inputMuted"].is_boolean() &&
			data["inputMuted"].get<bool>();
		if (data.is_object() && data.contains("inputName") && data["inputName"].is_string())
			return kCheckMark + ((muted ? L"Muted: " : L"Unmuted: ") + FromUtf8(data["inputName"].get<std::string>()));
		return kCheckMark + std::wstring(muted ? L"Audio Muted" : L"Audio Unmuted");
	}
	if (requestType == "SetSceneItemEnabled")
	{
		const nlohmann::json data = nlohmann::json::parse(jsonData, nullptr, false);
		const bool enabled = data.is_object() && data.contains("sceneItemEnabled") && data["sceneItemEnabled"].is_boolean() &&
			data["sceneItemEnabled"].get<bool>();
		return kCheckMark + std::wstring(enabled ? L"Source Enabled" : L"Source Disabled");
	}
	if (requestType == "TriggerMediaInputAction")
	{
		static const std::pair<const char*, const wchar_t*> kActions[] = {
			{ "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_PLAY",     L"Playing" },
			{ "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_PAUSE",    L"Paused" },
			{ "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_STOP",     L"Stopped" },
			{ "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_RESTART",  L"Playing" },
			{ "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_NEXT",     L"Next" },
			{ "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_PREVIOUS", L"Previous" },
		};
		const nlohmann::json data = nlohmann::json::parse(jsonData, nullptr, false);
		const std::string action = data.is_object() && data.contains("mediaAction") && data["mediaAction"].is_string()
			? data["mediaAction"].get<std::string>() : std::string();
		std::wstring verb;
		for (const auto& a : kActions)
			if (action == a.first)
				verb = a.second;
		if (data.is_object() && data.contains("inputName") && data["inputName"].is_string())
			return kCheckMark + ((verb.empty() ? L"Media" : verb) + L": " + FromUtf8(data["inputName"].get<std::string>()));
		return kCheckMark + (L"Media " + (verb.empty() ? std::wstring(L"Action") : verb));
	}
	return kCheckMark + SplitWords(requestType);
}

void Show(const std::wstring& text)
{
	if (!EnsureResources())
		return;
	g_text = text;

	// Center on the monitor the user is working on (e.g. OBS), not necessarily the one with OBS-Talk.
	HWND fg = GetForegroundWindow();
	HMONITOR monitor = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
	MONITORINFO mi = { sizeof(mi) };
	if (!GetMonitorInfoW(monitor, &mi))
		SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
	const RECT& work = mi.rcWork;

	const SIZE textSize = MeasureText(text);
	RECT wr = { 0, 0, textSize.cx + 2 * kPadX, textSize.cy + 2 * kPadY };
	AdjustWindowRectEx(&wr, kStyle, FALSE, kExStyle);
	const int w = (std::min)((int)(wr.right - wr.left), (int)(work.right - work.left));
	const int h = wr.bottom - wr.top;
	const int x = work.left + ((work.right - work.left) - w) / 2;
	const int y = work.top + ((work.bottom - work.top) - h) / 2;

	if (!g_wnd)
	{
		// No owner, so the toast still shows while the main window is minimized.
		g_wnd = CreateWindowExW(kExStyle, kClassName, L"OBS-Talk", kStyle, x, y, w, h,
			nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		if (!g_wnd)
		{
			LOG_ERROR(L"Creating the toast window failed: " + Logger::Win32Error(GetLastError()));
			return;
		}
	}
	else
	{
		SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
		InvalidateRect(g_wnd, nullptr, TRUE);
	}
	ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
	UpdateWindow(g_wnd);
	if (!SetTimer(g_wnd, kCloseTimer, kDurationMs, nullptr))
	{
		LOG_ERROR(L"Starting the toast close timer failed: " + Logger::Win32Error(GetLastError()));
		DestroyWindow(g_wnd);
		return;
	}
	if (!MessageBeep(MB_ICONEXCLAMATION))
		LOG_WARN(L"Playing the toast sound failed: " + Logger::Win32Error(GetLastError()));
	LOG_INFO(L"Toast shown: \"" + text + L"\"");
}

void Shutdown()
{
	if (g_wnd)
		DestroyWindow(g_wnd);
	if (g_font)
	{
		DeleteObject(g_font);
		g_font = nullptr;
	}
	if (g_back)
	{
		DeleteObject(g_back);
		g_back = nullptr;
	}
}
}
