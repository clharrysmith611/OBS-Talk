// AudioSettings.cpp : Microphone selection window and the "audio" section of Settings.json.
// The window has a level (VU) meter that opens the device selected in the combo in shared mode,
// so the user can test the microphone before saving it, and the noise reduction choice (see NoiseReduction.h)
// with an explanation of every method and an "After reduction" meter that runs the selected method.
// LOGGING: log device enumeration, microphone changes, settings I/O and failures (see the rules in Logger.h).

#include "framework.h"
#include "AudioSettings.h"
#include "Resource.h"
#include "ClipsEngine.h"
#include "Logger.h"

#include <mmdeviceapi.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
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
	bool                g_saved = false;   // Settings.json has a saved microphone (IsInputDeviceSaved)
	Device              g_selected;        // empty id = Windows default recording device
	std::vector<Device> g_comboDevices;    // combo items after the "Default" entry
	std::function<void(const std::wstring&)> g_onChanged;   // SetOnInputDeviceChanged
	NoiseReduction::Method   g_noiseMethod = NoiseReduction::Method::Off;
	NoiseReduction::Strength g_noiseStrength = NoiseReduction::Strength::Medium;
	std::function<void(NoiseReduction::Method, NoiseReduction::Strength)> g_onNoiseChanged;  // SetOnNoiseReductionChanged
	HRESULT             g_comInit = E_FAIL; // CoInitializeEx result while the window is open

	constexpr UINT_PTR kMeterTimer = 1;
	constexpr UINT     kMeterIntervalMs = 33;
	constexpr float    kMeterRangeDb = 60.0f;      // the bar spans -60 dB .. 0 dBFS
	constexpr float    kMeterYellow = 1.0f - 18.0f / kMeterRangeDb;
	constexpr float    kMeterRed = 1.0f - 6.0f / kMeterRangeDb;
	constexpr float    kMeterDecayPerTick = 0.025f;
	constexpr ULONGLONG kPeakHoldMs = 1500;

	// What a meter control shows.
	struct MeterDisplay
	{
		bool         active = false;   // false: 'message' is shown instead of the bar
		std::wstring message;
		float        level = 0.0f;     // displayed level, 0..1
		float        hold = 0.0f;      // peak-hold marker, 0..1
		ULONGLONG    holdTime = 0;
	};

	// A shared-mode capture stream is kept open on the tested device, because a capture endpoint's
	// meter only reports a level while a stream is running on it.
	struct LevelMeter
	{
		ComPtr<IAudioClient>            client;
		ComPtr<IAudioCaptureClient>     capture;
		ComPtr<IAudioMeterInformation>  meter;
		std::wstring deviceName;
		MeterDisplay display;
	};
	LevelMeter g_meter;

	// The "After reduction" meter runs the method, strength and device selected in the window.
	NoiseReduction::Processor g_afterProcessor;
	MeterDisplay              g_after;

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
		{
			g_saved = true;
			g_selected.id = FromUtf8(a["inputDeviceId"].get<std::string>());
		}
		if (a.contains("inputDeviceName") && a["inputDeviceName"].is_string())
			g_selected.name = FromUtf8(a["inputDeviceName"].get<std::string>());
		if (a.contains("noiseReduction") && a["noiseReduction"].is_string())
			g_noiseMethod = NoiseReduction::MethodFromKey(a["noiseReduction"].get<std::string>());
		if (a.contains("noiseStrength") && a["noiseStrength"].is_string())
			g_noiseStrength = NoiseReduction::StrengthFromKey(a["noiseStrength"].get<std::string>());
		LOG_INFO(!g_saved ? std::wstring(L"No saved microphone; using the Windows default recording device")
			   : g_selected.id.empty() ? std::wstring(L"Saved microphone: Windows default recording device")
									   : L"Saved microphone: " + g_selected.name + L" (" + g_selected.id + L")");
		LOG_INFO(L"Saved noise reduction: " + NoiseReduction::Describe(g_noiseMethod, g_noiseStrength));
	}

	// Other sections of Settings.json are preserved.
	bool SaveSettings()
	{
		nlohmann::json j = LoadJson();
		j["audio"] = {
			{ "inputDeviceId", ToUtf8(g_selected.id) },
			{ "inputDeviceName", ToUtf8(g_selected.name) },
			{ "noiseReduction", NoiseReduction::Key(g_noiseMethod) },
			{ "noiseStrength", NoiseReduction::Key(g_noiseStrength) },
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

	// The endpoint ID selected in the device combo (not necessarily the saved one); empty = Windows default.
	std::wstring ComboDeviceId(HWND hWnd)
	{
		const int index = (int)SendDlgItemMessageW(hWnd, IDC_MIC_COMBO, CB_GETCURSEL, 0, 0);
		return index <= 0 || index > (int)g_comboDevices.size() ? std::wstring() : g_comboDevices[index - 1].id;
	}

	NoiseReduction::Method ComboMethod(HWND hWnd)
	{
		const LRESULT index = SendDlgItemMessageW(hWnd, IDC_MIC_NR_COMBO, CB_GETCURSEL, 0, 0);
		return index >= 0 && index < (LRESULT)std::size(NoiseReduction::kMethods) ? NoiseReduction::kMethods[index]
																				  : NoiseReduction::Method::Off;
	}

	NoiseReduction::Strength ComboStrength(HWND hWnd)
	{
		const LRESULT index = SendDlgItemMessageW(hWnd, IDC_MIC_NR_STRENGTH, CB_GETCURSEL, 0, 0);
		return index >= 0 && index < (LRESULT)std::size(NoiseReduction::kStrengths) ? NoiseReduction::kStrengths[index]
																						: NoiseReduction::Strength::Medium;
	}

	// Shows the selected method's advantages and disadvantages and the "try first" advice, and enables Strength
	// only for methods that have one.
	void ShowMethodInfo(HWND hWnd)
	{
		const NoiseReduction::Method method = ComboMethod(hWnd);
		const std::wstring text = NoiseReduction::Description(method) + L"\r\n\r\n" + NoiseReduction::TryFirstText();
		SetDlgItemTextW(hWnd, IDC_MIC_NR_TEXT, text.c_str());
		EnableWindow(GetDlgItem(hWnd, IDC_MIC_NR_STRENGTH), NoiseReduction::HasStrength(method));
	}

	bool SaveFromWindow(HWND hWnd)
	{
		const int index = (int)SendDlgItemMessageW(hWnd, IDC_MIC_COMBO, CB_GETCURSEL, 0, 0);
		if (index == CB_ERR) return false;
		const Device previous = g_selected;
		const NoiseReduction::Method previousMethod = g_noiseMethod;
		const NoiseReduction::Strength previousStrength = g_noiseStrength;
		g_selected = index == 0 || index > (int)g_comboDevices.size() ? Device{} : g_comboDevices[index - 1];
		g_noiseMethod = ComboMethod(hWnd);
		g_noiseStrength = ComboStrength(hWnd);
		auto describe = [](const Device& d) { return d.id.empty() ? std::wstring(L"Windows default") : d.name + L" (" + d.id + L")"; };
		LOG_INFO(L"User saved microphone: " + describe(g_selected) + L"; previous: " + describe(previous));
		LOG_INFO(L"User saved noise reduction: " + NoiseReduction::Describe(g_noiseMethod, g_noiseStrength) +
				 L"; previous: " + NoiseReduction::Describe(previousMethod, previousStrength));
		if (SaveSettings())
		{
			g_saved = true;
			if (g_onChanged && g_selected.id != previous.id)
				g_onChanged(g_selected.id);
			if (g_onNoiseChanged && (g_noiseMethod != previousMethod || g_noiseStrength != previousStrength))
				g_onNoiseChanged(g_noiseMethod, g_noiseStrength);
			return true;
		}
		g_selected = previous;
		g_noiseMethod = previousMethod;
		g_noiseStrength = previousStrength;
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

	void InvalidateMeter(HWND hWnd, int id = IDC_MIC_METER)
	{
		if (HWND ctl = GetDlgItem(hWnd, id))
			InvalidateRect(ctl, nullptr, FALSE);
	}

	void StopMeter()
	{
		if (g_meter.client)
		{
			g_meter.client->Stop();
			LOG_DEBUG(L"Level meter stopped for " + g_meter.deviceName);
		}
		g_meter = LevelMeter{};
	}

	void StopAfterMeter()
	{
		g_afterProcessor.Stop();
		g_after = MeterDisplay{};
	}

	// Runs the method, strength and device selected in the window (not necessarily the saved ones) for the
	// "After reduction" meter.
	void StartAfterMeter(HWND hWnd)
	{
		StopAfterMeter();
		const NoiseReduction::Method method = ComboMethod(hWnd);
		if (method == NoiseReduction::Method::Off)
			g_after.message = L"Noise reduction is off";
		else if (method == NoiseReduction::Method::ExternalApp)
			g_after.message = L"Done by the app: choose its microphone above";
		else
		{
			std::wstring error;
			if (g_afterProcessor.Start(method, ComboStrength(hWnd), ComboDeviceId(hWnd), error))
				g_after.active = true;
			else
				g_after.message = L"Not available: " + error;
		}
		InvalidateMeter(hWnd, IDC_MIC_NR_METER);
	}

	// Moves a meter toward 'peak' (0..1 linear) on the dB scale, with decay and peak hold. Returns whether it changed.
	bool StepMeter(MeterDisplay& m, float peak)
	{
		const float db = peak > 0.0f ? 20.0f * std::log10(peak) : -kMeterRangeDb;
		const float target = std::clamp((db + kMeterRangeDb) / kMeterRangeDb, 0.0f, 1.0f);
		const float oldLevel = m.level, oldHold = m.hold;
		m.level = (std::max)(target, m.level - kMeterDecayPerTick);
		const ULONGLONG now = GetTickCount64();
		if (m.level >= m.hold)
		{
			m.hold = m.level;
			m.holdTime = now;
		}
		else if (now - m.holdTime > kPeakHoldMs)
			m.hold = (std::max)(m.level, m.hold - kMeterDecayPerTick);
		return m.level != oldLevel || m.hold != oldHold;
	}

	void UpdateAfterMeter(HWND hWnd)
	{
		if (!g_after.active) return;
		const std::wstring error = g_afterProcessor.Error();
		if (!error.empty())
		{
			StopAfterMeter();
			g_after.message = L"Stopped: " + error;
			InvalidateMeter(hWnd, IDC_MIC_NR_METER);
			return;
		}
		if (StepMeter(g_after, g_afterProcessor.TakePeak()))
			InvalidateMeter(hWnd, IDC_MIC_NR_METER);
	}

	// Opens the device currently selected in the combo (not necessarily the saved one) for the meter.
	void StartMeter(HWND hWnd)
	{
		StopMeter();
		const int index = (int)SendDlgItemMessageW(hWnd, IDC_MIC_COMBO, CB_GETCURSEL, 0, 0);
		const bool useDefault = index <= 0 || index > (int)g_comboDevices.size();
		const std::wstring id = useDefault ? std::wstring() : g_comboDevices[index - 1].id;
		const std::wstring name = useDefault ? std::wstring(L"the Windows default recording device")
											 : g_comboDevices[index - 1].name + L" (" + id + L")";

		ComPtr<IMMDeviceEnumerator> enumerator;
		ComPtr<IMMDevice> device;
		ComPtr<IAudioMeterInformation> meter;
		ComPtr<IAudioClient> client;
		ComPtr<IAudioCaptureClient> capture;
		WAVEFORMATEX* format = nullptr;
		HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
		if (SUCCEEDED(hr))
			hr = useDefault ? enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device)
							: enumerator->GetDevice(id.c_str(), &device);
		if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, (void**)meter.GetAddressOf());
		if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client.GetAddressOf());
		if (SUCCEEDED(hr)) hr = client->GetMixFormat(&format);
		if (SUCCEEDED(hr)) hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, format, nullptr);
		CoTaskMemFree(format);
		if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&capture));
		if (SUCCEEDED(hr)) hr = client->Start();
		if (FAILED(hr))
		{
			LOG_WARN(L"Could not open " + name + L" for the level meter: " + Logger::HResult(hr));
			g_meter.display.message = L"Microphone not available";
			InvalidateMeter(hWnd);
			return;
		}
		g_meter.client = client;
		g_meter.capture = capture;
		g_meter.meter = meter;
		g_meter.deviceName = name;
		g_meter.display.active = true;
		LOG_INFO(L"Level meter started for " + name);
		InvalidateMeter(hWnd);
	}

	void UpdateMeter(HWND hWnd)
	{
		if (!g_meter.meter) return;

		// Captured audio is discarded; only the endpoint meter is used.
		HRESULT hr;
		UINT32 packet = 0;
		while (SUCCEEDED(hr = g_meter.capture->GetNextPacketSize(&packet)) && packet)
		{
			BYTE* data = nullptr;
			UINT32 frames = 0;
			DWORD flags = 0;
			if (FAILED(hr = g_meter.capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
			g_meter.capture->ReleaseBuffer(frames);
		}
		float peak = 0.0f;
		if (SUCCEEDED(hr)) hr = g_meter.meter->GetPeakValue(&peak);
		if (FAILED(hr))
		{
			LOG_WARN(L"The level meter lost " + g_meter.deviceName + L": " + Logger::HResult(hr));
			StopMeter();
			g_meter.display.message = L"Microphone not available";
			InvalidateMeter(hWnd);
			return;
		}
		if (StepMeter(g_meter.display, peak))
			InvalidateMeter(hWnd);
	}

	void FillSolid(HDC dc, const RECT& rc, COLORREF color)
	{
		SetBkColor(dc, color);
		ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
	}

	COLORREF MeterColor(float position, bool lit)
	{
		if (position > kMeterRed)    return lit ? RGB(235, 55, 45) : RGB(70, 22, 18);
		if (position > kMeterYellow) return lit ? RGB(240, 200, 40) : RGB(72, 62, 16);
		return lit ? RGB(45, 205, 75) : RGB(20, 62, 30);
	}

	void DrawMeter(const DRAWITEMSTRUCT* dis, const MeterDisplay& meter)
	{
		const int w = dis->rcItem.right - dis->rcItem.left, h = dis->rcItem.bottom - dis->rcItem.top;
		if (w <= 0 || h <= 0) return;
		HDC mem = CreateCompatibleDC(dis->hDC);
		HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
		if (!mem || !bmp)
		{
			if (bmp) DeleteObject(bmp);
			if (mem) DeleteDC(mem);
			return;
		}
		HGDIOBJ oldBmp = SelectObject(mem, bmp);

		const RECT all = { 0, 0, w, h };
		FillSolid(mem, all, RGB(110, 110, 110));
		const RECT back = { 1, 1, w - 1, h - 1 };
		FillSolid(mem, back, RGB(22, 22, 22));
		const RECT inner = { 3, 3, w - 3, h - 3 };
		const int innerW = inner.right - inner.left;

		if (meter.active && innerW > 0)
		{
			const int segW = 4, gap = 1;
			const int litW = (int)std::lround(meter.level * innerW);
			for (int x = inner.left; x < inner.right; x += segW + gap)
			{
				const RECT seg = { x, inner.top, (std::min)(x + segW, (int)inner.right), inner.bottom };
				const float position = (float)(x - inner.left) / innerW;
				FillSolid(mem, seg, MeterColor(position, x - inner.left < litW));
			}
			if (meter.hold > 0.01f)
			{
				const int x = inner.left + std::clamp((int)std::lround(meter.hold * innerW), 2, innerW) - 2;
				const RECT mark = { x, inner.top, x + 2, inner.bottom };
				FillSolid(mem, mark, MeterColor(meter.hold, true));
			}
		}
		else
		{
			RECT text = { 4, 0, w - 4, h };
			HGDIOBJ oldFont = SelectObject(mem, UiFont());
			SetBkMode(mem, TRANSPARENT);
			SetTextColor(mem, RGB(170, 170, 170));
			DrawTextW(mem, meter.message.c_str(), -1, &text,
					  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
			SelectObject(mem, oldFont);
		}

		BitBlt(dis->hDC, dis->rcItem.left, dis->rcItem.top, w, h, mem, 0, 0, SRCCOPY);
		SelectObject(mem, oldBmp);
		DeleteObject(bmp);
		DeleteDC(mem);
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
		add(L"STATIC", L"Microphone:", 0, 0, 15, 19, 105, 20, IDC_STATIC);
		add(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 125, 15, 400, 300, IDC_MIC_COMBO);
		add(L"STATIC", L"The microphone is opened in shared mode, so OBS and other apps can keep using it at the same time.",
			SS_LEFT | SS_NOPREFIX, 0, 15, 46, 510, 32, IDC_STATIC);

		add(L"STATIC", L"Noise reduction:", 0, 0, 15, 88, 105, 20, IDC_STATIC);
		HWND method = add(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 125, 84, 265, 300, IDC_MIC_NR_COMBO);
		for (NoiseReduction::Method m : NoiseReduction::kMethods)
		{
			const LRESULT index = SendMessageW(method, CB_ADDSTRING, 0, (LPARAM)NoiseReduction::Name(m));
			if (m == g_noiseMethod) SendMessageW(method, CB_SETCURSEL, index, 0);
		}
		add(L"STATIC", L"Strength:", 0, 0, 402, 88, 55, 20, IDC_STATIC);
		HWND strength = add(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 457, 84, 68, 200, IDC_MIC_NR_STRENGTH);
		for (NoiseReduction::Strength s : NoiseReduction::kStrengths)
		{
			const LRESULT index = SendMessageW(strength, CB_ADDSTRING, 0, (LPARAM)NoiseReduction::Name(s));
			if (s == g_noiseStrength) SendMessageW(strength, CB_SETCURSEL, index, 0);
		}
		add(L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE,
			15, 118, 510, 214, IDC_MIC_NR_TEXT);

		add(L"STATIC", L"Input level:", 0, 0, 15, 346, 105, 20, IDC_STATIC);
		add(L"STATIC", L"", SS_OWNERDRAW, 0, 125, 344, 400, 20, IDC_MIC_METER);
		add(L"STATIC", L"After reduction:", 0, 0, 15, 374, 105, 20, IDC_STATIC);
		add(L"STATIC", L"", SS_OWNERDRAW, 0, 125, 372, 400, 20, IDC_MIC_NR_METER);

		add(L"BUTTON", L"Refresh", WS_TABSTOP | BS_PUSHBUTTON, 0, 15, 410, 90, 28, IDC_MIC_REFRESH);
		add(L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 345, 410, 85, 28, IDOK);
		add(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 0, 440, 410, 85, 28, IDCANCEL);
		FillDeviceCombo(hWnd);
		ShowMethodInfo(hWnd);
		StartMeter(hWnd);
		StartAfterMeter(hWnd);
		SetTimer(hWnd, kMeterTimer, kMeterIntervalMs, nullptr);
	}

	LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
			g_comInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			if (FAILED(g_comInit) && g_comInit != RPC_E_CHANGED_MODE)
				LOG_ERROR(L"CoInitializeEx failed for the Microphone window: " + Logger::HResult(g_comInit));
			CreateControls(hWnd);
			return 0;
		case WM_TIMER:
			if (wParam == kMeterTimer)
			{
				UpdateMeter(hWnd);
				UpdateAfterMeter(hWnd);
				return 0;
			}
			break;
		case WM_DRAWITEM:
			if (wParam == IDC_MIC_METER || wParam == IDC_MIC_NR_METER)
			{
				DrawMeter(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), wParam == IDC_MIC_METER ? g_meter.display : g_after);
				return TRUE;
			}
			break;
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
					StartMeter(hWnd);
					StartAfterMeter(hWnd);
				}
				return 0;
			case IDC_MIC_COMBO:
				if (HIWORD(wParam) == CBN_SELCHANGE)
				{
					StartMeter(hWnd);
					StartAfterMeter(hWnd);
				}
				return 0;
			case IDC_MIC_NR_COMBO:
				if (HIWORD(wParam) == CBN_SELCHANGE)
				{
					LOG_DEBUG(std::wstring(L"User is trying noise reduction ") + NoiseReduction::Name(ComboMethod(hWnd)));
					ShowMethodInfo(hWnd);
					StartAfterMeter(hWnd);
				}
				return 0;
			case IDC_MIC_NR_STRENGTH:
				if (HIWORD(wParam) == CBN_SELCHANGE)
					StartAfterMeter(hWnd);
				return 0;
			}
			break;
		case WM_CLOSE:
			DestroyWindow(hWnd);
			return 0;
		case WM_DESTROY:
			KillTimer(hWnd, kMeterTimer);
			StopMeter();
			StopAfterMeter();
			if (SUCCEEDED(g_comInit)) CoUninitialize();
			g_comInit = E_FAIL;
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

bool IsInputDeviceSaved()
{
	EnsureLoaded();
	return g_saved;
}

std::wstring InputDeviceName()
{
	EnsureLoaded();
	if (g_selected.id.empty()) return L"Windows default recording device";
	return g_selected.name.empty() ? g_selected.id : g_selected.name;
}

void SetOnInputDeviceChanged(std::function<void(const std::wstring& endpointId)> handler)
{
	g_onChanged = std::move(handler);
}

NoiseReduction::Method NoiseReductionMethod()
{
	EnsureLoaded();
	return g_noiseMethod;
}

NoiseReduction::Strength NoiseReductionStrength()
{
	EnsureLoaded();
	return g_noiseStrength;
}

void SetOnNoiseReductionChanged(std::function<void(NoiseReduction::Method, NoiseReduction::Strength)> handler)
{
	g_onNoiseChanged = std::move(handler);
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
	RECT rc = { 0, 0, 540, 452 };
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
