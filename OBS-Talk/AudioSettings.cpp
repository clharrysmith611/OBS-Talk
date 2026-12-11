// AudioSettings.cpp : Microphone selection window and the "audio" section of Settings.json.
// LOGGING: log device enumeration, microphone changes, settings I/O and failures (see the rules in Logger.h).

#include "framework.h"
#include "AudioSettings.h"
#include "Resource.h"
#include "ClipsEngine.h"
#include "Logger.h"

#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <fstream>
#include <vector>

#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>

#include "third_party/nlohmann/json.hpp"

using Microsoft::WRL::ComPtr;

namespace AudioSettings
{
namespace
{
	struct Device
	{
		std::wstring id;
		std::wstring name;
	};

	HWND                g_wnd = nullptr;
	HFONT               g_font = nullptr;
	bool                g_loaded = false;
	Device              g_selected;        // empty id = Windows default recording device
	std::vector<Device> g_comboDevices;    // combo items after the "Default" entry
	std::function<void(const std::wstring&)> g_onChanged;   // SetOnInputDeviceChanged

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
		auto it = j.find("audio");
		if (it == j.end() || !it->is_object())
		{
			LOG_INFO(L"No saved microphone; using the Windows default recording device");
			return;
		}
		const nlohmann::json& a = *it;
		if (a.contains("inputDeviceId") && a["inputDeviceId"].is_string())
			g_selected.id = FromUtf8(a["inputDeviceId"].get<std::string>());
		if (a.contains("inputDeviceName") && a["inputDeviceName"].is_string())
			g_selected.name = FromUtf8(a["inputDeviceName"].get<std::string>());
		LOG_INFO(g_selected.id.empty() ? std::wstring(L"Saved microphone: Windows default recording device")
									   : L"Saved microphone: " + g_selected.name + L" (" + g_selected.id + L")");
	}

	// Other sections of Settings.json are preserved.
	bool SaveSettings()
	{
		nlohmann::json j = LoadJson();
		j["audio"] = {
			{ "inputDeviceId", ToUtf8(g_selected.id) },
			{ "inputDeviceName", ToUtf8(g_selected.name) },
		};
		std::string s;
		try { s = j.dump(2); }
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("Could not serialize the microphone settings: ") + e.what());
			return false;
		}
		std::ofstream f(SettingsPath(), std::ios::binary | std::ios::trunc);
		f.write(s.data(), (std::streamsize)s.size());
		if (!f.good())
		{
			LOG_ERROR(L"Could not write the microphone settings to " + SettingsPath());
			return false;
		}
		LOG_INFO(L"Saved the microphone settings to " + SettingsPath());
		return true;
	}

	std::vector<Device> ActiveCaptureDevices()
	{
		std::vector<Device> devices;
		const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		{
			ComPtr<IMMDeviceEnumerator> enumerator;
			ComPtr<IMMDeviceCollection> collection;
			UINT count = 0;
			HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
			if (SUCCEEDED(hr)) hr = enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
			if (SUCCEEDED(hr)) hr = collection->GetCount(&count);
			if (FAILED(hr))
				LOG_ERROR(L"Listing the microphones failed: " + Logger::HResult(hr));
			else
			{
				for (UINT i = 0; i < count; ++i)
				{
					ComPtr<IMMDevice> device;
					LPWSTR id = nullptr;
					if (FAILED(collection->Item(i, &device)) || FAILED(device->GetId(&id)) || !id) continue;
					Device d;
					d.id = id;
					CoTaskMemFree(id);

					ComPtr<IPropertyStore> props;
					PROPVARIANT name;
					PropVariantInit(&name);
					if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) &&
						SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
						d.name = name.pwszVal;
					PropVariantClear(&name);
					if (d.name.empty()) d.name = d.id;
					LOG_DEBUG(L"Microphone found: " + d.name + L" (" + d.id + L")");
					devices.push_back(std::move(d));
				}
				LOG_INFO(L"Found " + std::to_wstring(devices.size()) + L" active microphone(s)");
			}
		}
		if (SUCCEEDED(init)) CoUninitialize();
		return devices;
	}

	void FillDeviceCombo(HWND hWnd)
	{
		HWND combo = GetDlgItem(hWnd, IDC_MIC_COMBO);
		SendMessageW(combo, CB_RESETCONTENT, 0, 0);
		SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Default Windows recording device");

		g_comboDevices = ActiveCaptureDevices();
		bool found = g_selected.id.empty();
		int selection = 0;
		for (size_t i = 0; i < g_comboDevices.size(); ++i)
		{
			SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)g_comboDevices[i].name.c_str());
			if (!found && _wcsicmp(g_comboDevices[i].id.c_str(), g_selected.id.c_str()) == 0)
			{
				found = true;
				selection = (int)i + 1;
			}
		}
		// Keep a saved device that is unplugged or disabled selectable, so it is not lost by accident.
		if (!found)
		{
			LOG_WARN(L"The saved microphone is not connected: " + g_selected.name + L" (" + g_selected.id + L")");
			g_comboDevices.push_back(g_selected);
			const std::wstring text = (g_selected.name.empty() ? g_selected.id : g_selected.name) + L" (not connected)";
			SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)text.c_str());
			selection = (int)g_comboDevices.size();
		}
		SendMessageW(combo, CB_SETCURSEL, selection, 0);
	}

	bool SaveFromWindow(HWND hWnd)
	{
		const int index = (int)SendDlgItemMessageW(hWnd, IDC_MIC_COMBO, CB_GETCURSEL, 0, 0);
		if (index == CB_ERR) return false;
		const Device previous = g_selected;
		g_selected = index == 0 || index > (int)g_comboDevices.size() ? Device{} : g_comboDevices[index - 1];
		auto describe = [](const Device& d) { return d.id.empty() ? std::wstring(L"Windows default") : d.name + L" (" + d.id + L")"; };
		LOG_INFO(L"User saved microphone: " + describe(g_selected) + L"; previous: " + describe(previous));
		if (SaveSettings())
		{
			if (g_onChanged && g_selected.id != previous.id)
				g_onChanged(g_selected.id);
			return true;
		}
		g_selected = previous;
		MessageBoxW(hWnd, (L"Could not save the microphone setting to\n" + SettingsPath()).c_str(),
					L"Microphone", MB_OK | MB_ICONERROR);
		return false;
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

	void CreateControls(HWND hWnd)
	{
		HINSTANCE hi = GetModuleHandleW(nullptr);
		auto add = [&](LPCWSTR cls, LPCWSTR text, DWORD style, DWORD exStyle, int x, int y, int w, int h, int id)
		{
			HWND ctl = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
									   x, y, w, h, hWnd, (HMENU)(INT_PTR)id, hi, nullptr);
			SendMessageW(ctl, WM_SETFONT, (WPARAM)UiFont(), FALSE);
			return ctl;
		};
		add(L"STATIC", L"Microphone:", 0, 0, 15, 19, 80, 20, IDC_STATIC);
		add(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 100, 15, 325, 300, IDC_MIC_COMBO);
		add(L"STATIC", L"The microphone is opened in shared mode, so OBS and other apps can keep using it at the same time.",
			SS_LEFT | SS_NOPREFIX, 0, 15, 52, 410, 36, IDC_STATIC);
		add(L"BUTTON", L"Refresh", WS_TABSTOP | BS_PUSHBUTTON, 0, 15, 98, 90, 28, IDC_MIC_REFRESH);
		add(L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 245, 98, 85, 28, IDOK);
		add(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 0, 340, 98, 85, 28, IDCANCEL);
		FillDeviceCombo(hWnd);
	}

	LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
			CreateControls(hWnd);
			return 0;
		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case IDOK:
				if (SaveFromWindow(hWnd))
					DestroyWindow(hWnd);
				return 0;
			case IDCANCEL:
				DestroyWindow(hWnd);
				return 0;
			case IDC_MIC_REFRESH:
				if (HIWORD(wParam) == BN_CLICKED)
				{
					LOG_INFO(L"User refreshed the microphone list");
					FillDeviceCombo(hWnd);
				}
				return 0;
			}
			break;
		case WM_CLOSE:
			DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			g_wnd = nullptr;
			g_comboDevices.clear();
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}
}

std::wstring InputDeviceId()
{
	EnsureLoaded();
	return g_selected.id;
}

void SetOnInputDeviceChanged(std::function<void(const std::wstring& endpointId)> handler)
{
	g_onChanged = std::move(handler);
}

HWND Window()
{
	return g_wnd;
}

void Shutdown()
{
	if (g_font) DeleteObject(g_font);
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
		wc.lpszClassName = L"ObsTalkMicrophone";
		registered = RegisterClassExW(&wc) != 0;
	}
	const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
	RECT rc = { 0, 0, 440, 140 };
	AdjustWindowRect(&rc, style, FALSE);
	const int w = rc.right - rc.left, h = rc.bottom - rc.top;
	RECT ro;
	GetWindowRect(owner, &ro);
	g_wnd = CreateWindowExW(0, L"ObsTalkMicrophone", L"Microphone", style,
							ro.left + 40, ro.top + 40, w, h, owner, nullptr, hi, nullptr);
	if (!g_wnd)
	{
		LOG_ERROR(L"Creating the Microphone window failed: " + Logger::Win32Error(GetLastError()));
		return;
	}
	ShowWindow(g_wnd, SW_SHOWNORMAL);
	SetFocus(GetDlgItem(g_wnd, IDC_MIC_COMBO));
}
}
