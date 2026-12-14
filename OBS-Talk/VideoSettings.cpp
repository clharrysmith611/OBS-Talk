// VideoSettings.cpp : video and image settings of the sources of the current scene (see VideoSettings.h).
// LOGGING: log every adjustment, its result, camera probes and every failure (see the rules in Logger.h).

#include "framework.h"
#include "VideoSettings.h"
#include "ClipsEngine.h"
#include "Logger.h"
#include "SceneNames.h"
#include "StatusWindow.h"
#include "Toast.h"

#include <dshow.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

using Microsoft::WRL::ComPtr;
using nlohmann::json;

namespace VideoSettings
{
namespace
{
	enum class Hardware { None, ProcAmp, Camera };
	enum class Filter { None, Color, Sharpen };
	enum class Action { Increase, Decrease, Reset };

	// A setting that can be changed by voice: in the camera (DirectShow property) and/or with an OBS-Talk filter.
	struct Setting
	{
		const char*    symbol;      // the setting symbol in the rules
		const wchar_t* label;       // as said and shown
		Hardware       hardware;
		long           property;    // VideoProcAmpProperty or CameraControlProperty
		Filter         filter;
		const char*    key;         // the filter setting
		double         min, max, def;
	};

	const Setting kSettings[] = {
		{ "brightness",             L"brightness",             Hardware::ProcAmp, VideoProcAmp_Brightness,            Filter::Color,   "brightness", -1.0, 1.0, 0.0 },
		{ "contrast",               L"contrast",               Hardware::ProcAmp, VideoProcAmp_Contrast,              Filter::Color,   "contrast",   -4.0, 4.0, 0.0 },
		{ "hue",                    L"hue",                    Hardware::ProcAmp, VideoProcAmp_Hue,                   Filter::Color,   "hue_shift",  -180.0, 180.0, 0.0 },
		{ "saturation",             L"saturation",             Hardware::ProcAmp, VideoProcAmp_Saturation,            Filter::Color,   "saturation", -1.0, 5.0, 0.0 },
		{ "sharpness",              L"sharpness",              Hardware::ProcAmp, VideoProcAmp_Sharpness,             Filter::Sharpen, "sharpness",  0.0, 1.0, 0.08 },
		{ "gamma",                  L"gamma",                  Hardware::ProcAmp, VideoProcAmp_Gamma,                 Filter::Color,   "gamma",      -3.0, 3.0, 0.0 },
		{ "white-balance",          L"white balance",          Hardware::ProcAmp, VideoProcAmp_WhiteBalance,          Filter::None,    nullptr, 0, 0, 0 },
		{ "backlight-compensation", L"backlight compensation", Hardware::ProcAmp, VideoProcAmp_BacklightCompensation, Filter::None,    nullptr, 0, 0, 0 },
		{ "gain",                   L"gain",                   Hardware::ProcAmp, VideoProcAmp_Gain,                  Filter::None,    nullptr, 0, 0, 0 },
		{ "exposure",               L"exposure",               Hardware::Camera,  CameraControl_Exposure,             Filter::None,    nullptr, 0, 0, 0 },
		{ "focus",                  L"focus",                  Hardware::Camera,  CameraControl_Focus,                Filter::None,    nullptr, 0, 0, 0 },
		{ "zoom",                   L"zoom",                   Hardware::Camera,  CameraControl_Zoom,                 Filter::None,    nullptr, 0, 0, 0 },
		{ "pan",                    L"pan",                    Hardware::Camera,  CameraControl_Pan,                  Filter::None,    nullptr, 0, 0, 0 },
		{ "tilt",                   L"tilt",                   Hardware::Camera,  CameraControl_Tilt,                 Filter::None,    nullptr, 0, 0, 0 },
		{ "roll",                   L"roll",                   Hardware::Camera,  CameraControl_Roll,                 Filter::None,    nullptr, 0, 0, 0 },
		{ "iris",                   L"iris",                   Hardware::Camera,  CameraControl_Iris,                 Filter::None,    nullptr, 0, 0, 0 },
		{ "opacity",                L"opacity",                Hardware::None,    0,                                  Filter::Color,   "opacity",    0.0, 1.0, 1.0 },
	};

	constexpr double kStepFraction = 0.05;  // increase and decrease change a setting by 5% of its full range
	constexpr int kResourceNotFound = 600;  // obs-websocket RequestStatus::ResourceNotFound
	constexpr char kColorFilterName[] = "OBS-Talk Color Correction";
	constexpr char kColorFilterKind[] = "color_filter_v2";
	constexpr char kSharpenFilterName[] = "OBS-Talk Sharpen";
	constexpr char kSharpenFilterKind[] = "sharpness_filter_v2";

	// The range of a camera property from GetRange.
	struct Range
	{
		long min = 0, max = 0, step = 1, def = 0, caps = 0;
	};

	struct Source
	{
		std::wstring name;
		std::wstring kind;
		bool camera = false;                 // a Video Capture Device (dshow_input)
		uint64_t probe = 0;                  // number of the latest camera probe started for it
		std::wstring device;                 // the camera found by the latest probe ("" when none)
		std::map<std::string, Range> ranges; // the settings the camera supports itself
	};

	// The result of a camera probe or a camera change, from the DirectShow worker.
	struct ProbeResult
	{
		std::wstring device;  // the camera's name; "" when it was not found
		std::wstring error;
		std::map<std::string, Range> ranges;
	};

	HWND g_window = nullptr;
	std::atomic<HWND> g_postWindow{ nullptr };
	ObsWebSocket* g_obs = nullptr;
	bool g_initialized = false;
	std::wstring g_scene;
	std::vector<Source> g_sources;
	uint64_t g_nextProbe = 1;

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring out(len, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len);
		return out;
	}

	std::string ToUtf8(const std::wstring& s)
	{
		if (s.empty()) return {};
		const int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
		std::string out(len, '\0');
		WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len, nullptr, nullptr);
		return out;
	}

	const Setting* FindSetting(const std::string& symbol)
	{
		for (const Setting& s : kSettings)
			if (symbol == s.symbol)
				return &s;
		return nullptr;
	}

	Source* FindSource(const std::wstring& name)
	{
		const auto it = std::find_if(g_sources.begin(), g_sources.end(), [&](const Source& s) { return s.name == name; });
		return it == g_sources.end() ? nullptr : &*it;
	}

	bool IsCameraKind(const std::wstring& kind)
	{
		return kind == L"dshow_input";
	}

	const wchar_t* ActionVerb(Action action)
	{
		return action == Action::Increase ? L"increase" : action == Action::Decrease ? L"decrease" : L"reset";
	}

	int Percent(double value, double min, double max)
	{
		return max > min ? (int)std::lround((value - min) * 100.0 / (max - min)) : 0;
	}

	// Runs a function on the UI thread (through the main window), from any thread.
	void Post(std::function<void()> task)
	{
		const HWND window = g_postWindow.load();
		if (!window)
			return;
		auto payload = new std::function<void()>(std::move(task));
		if (!PostMessageW(window, WM_APP_VIDEO_TASK, 0, (LPARAM)payload))
		{
			LOG_WARN(L"Posting a video settings result to the main window failed: " + Logger::Win32Error(GetLastError()));
			delete payload;
		}
	}

	// Shows the result of an adjustment (on the UI thread): the Status window, the log and, when it worked, a toast.
	void Report(bool ok, const std::wstring& text, bool toast)
	{
		if (!g_initialized) return;
		if (ok) LOG_INFO(L"Video: " + text);
		else LOG_WARN(L"Video: " + text);
		StatusWindow::SetValue(L"Video", L"Last adjustment", text, true);
		StatusWindow::AddEvent(L"Video", text);
		if (ok && toast && Toast::IsEnabled())
		{
			const std::wstring shown = L"\u2713 " + text;
			Toast::Show(shown);
			StatusWindow::SetValue(L"Toast", L"Last toast", L"\"" + shown + L"\"", true);
			StatusWindow::AddEvent(L"Toast", L"Showed \"" + shown + L"\"");
		}
	}

	void PostReport(bool ok, const std::wstring& text, bool toast)
	{
		Post([ok, text, toast] { Report(ok, text, toast); });
	}

	// ------------------------------------------------------------------------------------------------------------
	// DirectShow worker: every camera operation runs on this thread, which has its own COM apartment.
	// ------------------------------------------------------------------------------------------------------------
	class DirectShowWorker
	{
	public:
		void Start()
		{
			std::lock_guard<std::mutex> lock(m_lock);
			if (m_thread.joinable()) return;
			m_stop = false;
			m_thread = std::thread(&DirectShowWorker::Run, this);
		}

		void Stop()
		{
			{
				std::lock_guard<std::mutex> lock(m_lock);
				m_stop = true;
				if (!m_tasks.empty())
					LOG_DEBUG(L"Dropped " + std::to_wstring(m_tasks.size()) + L" camera task(s) still waiting");
				m_tasks.clear();
			}
			m_wake.notify_all();
			if (m_thread.joinable())
				m_thread.join();
		}

		void Queue(std::function<void()> task)
		{
			{
				std::lock_guard<std::mutex> lock(m_lock);
				if (m_stop || !m_thread.joinable()) return;
				m_tasks.push_back(std::move(task));
			}
			m_wake.notify_one();
		}

	private:
		void Run()
		{
			LOG_DEBUG(L"Camera settings thread started");
			const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			if (FAILED(hrCom))
				LOG_ERROR(L"Starting COM for the camera settings failed: " + Logger::HResult(hrCom));
			for (;;)
			{
				std::function<void()> task;
				{
					std::unique_lock<std::mutex> lock(m_lock);
					m_wake.wait(lock, [this] { return m_stop || !m_tasks.empty(); });
					if (m_stop) break;
					task = std::move(m_tasks.front());
					m_tasks.pop_front();
				}
				try
				{
					task();
				}
				catch (const std::exception& e)
				{
					LOG_ERROR(std::string("A camera settings task failed: ") + e.what());
				}
			}
			if (SUCCEEDED(hrCom))
				CoUninitialize();
			LOG_DEBUG(L"Camera settings thread ended");
		}

		std::thread m_thread;
		std::mutex m_lock;
		std::condition_variable m_wake;
		std::deque<std::function<void()>> m_tasks;
		bool m_stop = false;
	};

	DirectShowWorker g_worker;

	// OBS's video_device_id: name + ":" + device path, each with "#" written as "#22" and ":" as "#3A".
	std::wstring DecodeDevicePart(const std::wstring& text)
	{
		std::wstring out;
		for (size_t i = 0; i < text.size(); ++i)
		{
			if (text[i] == L'#' && i + 2 < text.size())
			{
				const std::wstring code = text.substr(i + 1, 2);
				if (code == L"3A" || code == L"3a") { out += L':'; i += 2; continue; }
				if (code == L"22") { out += L'#'; i += 2; continue; }
			}
			out += text[i];
		}
		return out;
	}

	struct DeviceId
	{
		std::wstring name;
		std::wstring path;
	};

	DeviceId DecodeDeviceId(const std::wstring& id)
	{
		const size_t colon = id.find(L':');
		DeviceId device;
		device.name = DecodeDevicePart(id.substr(0, colon));
		if (colon != std::wstring::npos)
			device.path = DecodeDevicePart(id.substr(colon + 1));
		return device;
	}

	std::wstring ReadDeviceProperty(IPropertyBag* bag, const wchar_t* name)
	{
		VARIANT value;
		VariantInit(&value);
		std::wstring text;
		if (SUCCEEDED(bag->Read(name, &value, nullptr)) && value.vt == VT_BSTR && value.bstrVal)
			text = value.bstrVal;
		VariantClear(&value);
		return text;
	}

	// Opens the camera OBS uses: the video capture device with the same device path, or else the same name.
	HRESULT OpenCamera(const DeviceId& id, ComPtr<IBaseFilter>& camera, std::wstring& found)
	{
		ComPtr<ICreateDevEnum> devices;
		HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices));
		if (FAILED(hr)) return hr;
		ComPtr<IEnumMoniker> list;
		hr = devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &list, 0);
		if (FAILED(hr)) return hr;
		if (hr != S_OK || !list) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);  // no video capture devices at all

		ComPtr<IMoniker> chosen, byName;
		std::wstring chosenName, byNameName;
		ComPtr<IMoniker> moniker;
		while (list->Next(1, moniker.ReleaseAndGetAddressOf(), nullptr) == S_OK)
		{
			ComPtr<IPropertyBag> bag;
			if (FAILED(moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag))))
				continue;
			const std::wstring name = ReadDeviceProperty(bag.Get(), L"FriendlyName");
			const std::wstring path = ReadDeviceProperty(bag.Get(), L"DevicePath");
			if (!id.path.empty() && !path.empty() && _wcsicmp(path.c_str(), id.path.c_str()) == 0)
			{
				chosen = moniker;
				chosenName = name;
				break;
			}
			if (!byName && !id.name.empty() && name == id.name)
			{
				byName = moniker;
				byNameName = name;
			}
		}
		if (!chosen)
		{
			chosen = byName;
			chosenName = byNameName;
		}
		if (!chosen) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
		hr = chosen->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&camera));
		if (SUCCEEDED(hr)) found = chosenName.empty() ? id.name : chosenName;
		return hr;
	}

	HRESULT GetRange(IBaseFilter* camera, const Setting& s, Range& range)
	{
		if (s.hardware == Hardware::ProcAmp)
		{
			ComPtr<IAMVideoProcAmp> procAmp;
			HRESULT hr = camera->QueryInterface(IID_PPV_ARGS(&procAmp));
			if (FAILED(hr)) return hr;
			return procAmp->GetRange(s.property, &range.min, &range.max, &range.step, &range.def, &range.caps);
		}
		if (s.hardware == Hardware::Camera)
		{
			ComPtr<IAMCameraControl> control;
			HRESULT hr = camera->QueryInterface(IID_PPV_ARGS(&control));
			if (FAILED(hr)) return hr;
			return control->GetRange(s.property, &range.min, &range.max, &range.step, &range.def, &range.caps);
		}
		return E_NOTIMPL;
	}

	HRESULT GetValue(IBaseFilter* camera, const Setting& s, long& value)
	{
		long flags = 0;
		ComPtr<IAMVideoProcAmp> procAmp;
		ComPtr<IAMCameraControl> control;
		if (s.hardware == Hardware::ProcAmp && SUCCEEDED(camera->QueryInterface(IID_PPV_ARGS(&procAmp))))
			return procAmp->Get(s.property, &value, &flags);
		if (s.hardware == Hardware::Camera && SUCCEEDED(camera->QueryInterface(IID_PPV_ARGS(&control))))
			return control->Get(s.property, &value, &flags);
		return E_NOINTERFACE;
	}

	// flags: 1 = automatic, 2 = manual (the same values for VideoProcAmp_Flags and CameraControl_Flags).
	HRESULT SetValue(IBaseFilter* camera, const Setting& s, long value, long flags)
	{
		ComPtr<IAMVideoProcAmp> procAmp;
		ComPtr<IAMCameraControl> control;
		if (s.hardware == Hardware::ProcAmp && SUCCEEDED(camera->QueryInterface(IID_PPV_ARGS(&procAmp))))
			return procAmp->Set(s.property, value, flags);
		if (s.hardware == Hardware::Camera && SUCCEEDED(camera->QueryInterface(IID_PPV_ARGS(&control))))
			return control->Set(s.property, value, flags);
		return E_NOINTERFACE;
	}

	// The settings the camera supports itself (worker thread).
	ProbeResult ProbeCamera(const std::wstring& deviceId)
	{
		ProbeResult result;
		const DeviceId id = DecodeDeviceId(deviceId);
		ComPtr<IBaseFilter> camera;
		std::wstring found;
		const HRESULT hr = OpenCamera(id, camera, found);
		if (FAILED(hr))
		{
			result.error = L"camera \"" + id.name + L"\" not found (" + Logger::HResult(hr) + L")";
			return result;
		}
		result.device = found;
		for (const Setting& s : kSettings)
		{
			Range range;
			if (s.hardware != Hardware::None && SUCCEEDED(GetRange(camera.Get(), s, range)) && range.max > range.min)
			{
				if (range.step <= 0) range.step = 1;
				result.ranges[s.symbol] = range;
			}
		}
		return result;
	}

	// The value one 5% step up or down from 'value', on the camera's step grid and within its range.
	long StepValue(const Range& r, long value, Action action)
	{
		const double span = (double)r.max - (double)r.min;
		const long steps = (std::max)(1L, (long)std::lround(span * kStepFraction / r.step));
		const long long delta = (long long)steps * r.step;
		long long next = (long long)value + (action == Action::Increase ? delta : -delta);
		next = r.min + (long long)std::llround((double)(next - r.min) / r.step) * r.step;
		return (long)std::clamp<long long>(next, r.min, r.max);
	}

	// Changes one camera setting, or resets them all (setting nullptr with Action::Reset); worker thread.
	// Returns the text for the Status window and whether it worked.
	std::pair<bool, std::wstring> ChangeCamera(const std::wstring& source, const std::wstring& deviceId, const Setting* setting, Action action)
	{
		const DeviceId id = DecodeDeviceId(deviceId);
		ComPtr<IBaseFilter> camera;
		std::wstring found;
		HRESULT hr = OpenCamera(id, camera, found);
		if (FAILED(hr))
			return { false, L"Cannot " + std::wstring(ActionVerb(action)) + L" the camera settings of " + source + L": camera \"" +
					 id.name + L"\" not found (" + Logger::HResult(hr) + L")" };

		if (!setting)
		{
			int reset = 0;
			std::wstring failed;
			for (const Setting& s : kSettings)
			{
				Range r;
				if (s.hardware == Hardware::None || FAILED(GetRange(camera.Get(), s, r)) || r.max <= r.min)
					continue;
				const long flags = (r.caps & VideoProcAmp_Flags_Auto) ? VideoProcAmp_Flags_Auto : VideoProcAmp_Flags_Manual;
				hr = SetValue(camera.Get(), s, r.def, flags);
				if (FAILED(hr) && flags == VideoProcAmp_Flags_Auto)
					hr = SetValue(camera.Get(), s, r.def, VideoProcAmp_Flags_Manual);
				if (SUCCEEDED(hr)) ++reset;
				else failed += (failed.empty() ? L"" : L", ") + std::wstring(s.label);
			}
			LOG_INFO(L"Reset " + std::to_wstring(reset) + L" setting(s) of camera \"" + found + L"\"" +
					 (failed.empty() ? L"" : L"; could not reset " + failed));
			if (!failed.empty())
				return { false, L"Could not reset the " + failed + L" of " + source };
			return { true, std::to_wstring(reset) + L" camera setting(s)" };
		}

		Range r;
		hr = GetRange(camera.Get(), *setting, r);
		if (FAILED(hr) || r.max <= r.min)
			return { false, L"Camera \"" + found + L"\" of " + source + L" has no " + setting->label + L" setting" };
		if (r.step <= 0) r.step = 1;

		if (action == Action::Reset)
		{
			const long flags = (r.caps & VideoProcAmp_Flags_Auto) ? VideoProcAmp_Flags_Auto : VideoProcAmp_Flags_Manual;
			hr = SetValue(camera.Get(), *setting, r.def, flags);
			if (FAILED(hr) && flags == VideoProcAmp_Flags_Auto)
				hr = SetValue(camera.Get(), *setting, r.def, VideoProcAmp_Flags_Manual);
			if (FAILED(hr))
				return { false, L"Could not reset the " + std::wstring(setting->label) + L" of " + source + L": " + Logger::HResult(hr) };
			LOG_INFO(L"Camera \"" + found + L"\" " + setting->label + L" reset to " + std::to_wstring(r.def) +
					 (flags == VideoProcAmp_Flags_Auto ? L" (automatic)" : L""));
			return { true, source + L" " + setting->label + L" reset" +
					 (flags == VideoProcAmp_Flags_Auto ? L" (automatic)" : L" (" + std::to_wstring(Percent(r.def, r.min, r.max)) + L"%)") };
		}

		long value = r.def;
		hr = GetValue(camera.Get(), *setting, value);
		if (FAILED(hr))
		{
			LOG_WARN(L"Reading the " + std::wstring(setting->label) + L" of camera \"" + found + L"\" failed (" + Logger::HResult(hr) +
					 L"); starting from its default");
			value = r.def;
		}
		const long next = StepValue(r, value, action);
		if (next == value)
			return { false, source + L" " + setting->label + L" is already at its " +
					 (action == Action::Increase ? L"maximum" : L"minimum") };
		hr = SetValue(camera.Get(), *setting, next, VideoProcAmp_Flags_Manual);
		if (FAILED(hr))
			return { false, L"Could not " + std::wstring(ActionVerb(action)) + L" the " + setting->label + L" of " + source + L": " +
					 Logger::HResult(hr) };
		LOG_INFO(L"Camera \"" + found + L"\" " + setting->label + L" changed from " + std::to_wstring(value) + L" to " +
				 std::to_wstring(next) + L" (range " + std::to_wstring(r.min) + L" to " + std::to_wstring(r.max) + L", step " +
				 std::to_wstring(r.step) + L")");
		return { true, source + L" " + setting->label + L" " + std::to_wstring(Percent(next, r.min, r.max)) + L"%" };
	}

	// ------------------------------------------------------------------------------------------------------------
	// Facts for the rules and the Status window (UI thread).
	// ------------------------------------------------------------------------------------------------------------
	void Publish(bool listChanged)
	{
		std::vector<std::wstring> sourceFacts, controlFacts;
		std::map<std::wstring, std::wstring> owners;  // spoken name -> OBS input name
		auto addName = [&](const std::wstring& spoken, const std::wstring& source)
		{
			const auto [it, added] = owners.emplace(spoken, source);
			if (!added)
			{
				if (it->second != source && listChanged)
					LOG_WARN(L"The spoken name \"" + spoken + L"\" of video source \"" + source + L"\" is also a name of \"" +
							 it->second + L"\"; saying it changes \"" + it->second + L"\"");
				return;
			}
			sourceFacts.push_back(L"(obs-video-source " + ClipsEngine::StringLiteral(source) + L" " + ClipsEngine::StringLiteral(spoken) + L")");
		};

		std::wstring list;
		for (const Source& s : g_sources)
		{
			int count = 0;
			for (const Setting& setting : kSettings)
			{
				const bool hardware = s.ranges.count(setting.symbol) != 0;
				if (!hardware && setting.filter == Filter::None)
					continue;
				controlFacts.push_back(L"(obs-video-control " + ClipsEngine::StringLiteral(s.name) + L" " + FromUtf8(setting.symbol) +
									   (hardware ? L" hardware)" : L" filter)"));
				++count;
			}
			list += (list.empty() ? L"" : L", ") + s.name + L" (" +
				(s.camera ? (s.device.empty() ? L"camera not found, filters" : L"camera") : L"filters") + L": " +
				std::to_wstring(count) + L" settings)";
			for (const std::wstring& name : SceneNames::SourceSpokenNames(s.name))
			{
				const std::wstring spoken = ClipsEngine::NormalizePhrase(name);
				if (spoken.empty())
					continue;
				addName(spoken, s.name);
				addName(SceneNames::NumbersInWords(spoken), s.name);
			}
		}

		if (listChanged)
		{
			LOG_INFO(L"Giving the rules " + std::to_wstring(sourceFacts.size()) + L" spoken name(s) and " +
					 std::to_wstring(controlFacts.size()) + L" setting(s) for " + std::to_wstring(g_sources.size()) +
					 L" video source(s) of scene \"" + g_scene + L"\"" + (list.empty() ? L"" : L": " + list));
			StatusWindow::AddEvent(L"Video", L"Video sources in scene \"" + g_scene + L"\": " + (list.empty() ? std::wstring(L"none") : list));
		}
		StatusWindow::SetValue(L"Video", L"Sources", std::to_wstring(g_sources.size()) + L" in \"" + g_scene + L"\"" +
							   (list.empty() ? L"" : L": " + list), true);
		StatusWindow::SetValue(L"Video", L"Adjust by name", std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " +
							   std::to_wstring(g_sources.size()) + L" source(s)", true);
		ClipsEngine::SetStateFacts(L"obs-video-control", controlFacts);
		ClipsEngine::SetStateFacts(L"obs-video-source", sourceFacts);
	}

	// Reads the camera's video_device_id from OBS, then runs 'work' with it on the DirectShow worker.
	// 'failed' is called (on the websocket thread) when OBS does not answer with a device.
	bool WithCameraDevice(const std::wstring& source, std::function<void(const std::wstring& deviceId)> work,
						  std::function<void(const std::wstring& error)> failed)
	{
		return g_obs && g_obs->SendRequestWithResponse("GetInputSettings", json{ { "inputName", ToUtf8(source) } },
			[work, failed](bool ok, int code, const std::wstring& comment, const json& data)
			{
				const json settings = data.value("inputSettings", json::object());
				const auto id = settings.find("video_device_id");
				if (!ok || id == settings.end() || !id->is_string() || id->get<std::string>().empty())
				{
					failed(ok ? L"no camera is chosen in its properties" : comment + L" (code " + std::to_wstring(code) + L")");
					return;
				}
				const std::wstring deviceId = FromUtf8(id->get<std::string>());
				g_worker.Queue([work, deviceId] { work(deviceId); });
			});
	}

	// Finds out which settings a camera source supports itself; publishes them when the probe is done.
	void StartProbe(Source& source)
	{
		const uint64_t probe = source.probe = g_nextProbe++;
		const std::wstring name = source.name;
		LOG_DEBUG(L"Reading the settings of the camera of \"" + name + L"\"");
		const bool sent = WithCameraDevice(name,
			[name, probe](const std::wstring& deviceId)
			{
				ProbeResult result = ProbeCamera(deviceId);
				Post([name, probe, result]
				{
					Source* s = FindSource(name);
					if (!s || s->probe != probe) return;
					if (!result.error.empty())
						LOG_WARN(L"Video source \"" + name + L"\": " + result.error + L"; using OBS filters for its settings");
					else
					{
						std::wstring names;
						for (const auto& [symbol, range] : result.ranges)
							names += (names.empty() ? L"" : L", ") + FromUtf8(symbol) + L" " + std::to_wstring(range.min) + L".." +
								std::to_wstring(range.max);
						LOG_INFO(L"Camera \"" + result.device + L"\" of video source \"" + name + L"\" has " +
								 std::to_wstring(result.ranges.size()) + L" setting(s)" + (names.empty() ? L"" : L": " + names));
					}
					const bool changed = s->device != result.device || s->ranges.size() != result.ranges.size();
					s->device = result.device;
					s->ranges = result.ranges;
					Publish(changed);
				});
			},
			[name](const std::wstring& error)
			{
				LOG_WARN(L"Could not read the camera of video source \"" + name + L"\": " + error + L"; using OBS filters for its settings");
			});
		if (!sent)
			LOG_WARN(L"Could not ask OBS for the camera of video source \"" + name + L"\"");
	}

	void OnVideoSources(const std::wstring& scene, const std::vector<ObsWebSocket::VideoSource>& sources)
	{
		bool listChanged = scene != g_scene || sources.size() != g_sources.size();
		std::vector<Source> next;
		for (const auto& v : sources)
		{
			Source s;
			s.name = v.name;
			s.kind = v.kind;
			s.camera = IsCameraKind(v.kind);
			// Keep what the last probe found until the new probe is done, so the phrases do not come and go.
			if (const Source* old = FindSource(v.name); old && old->kind == v.kind)
			{
				s.device = old->device;
				s.ranges = old->ranges;
			}
			else
				listChanged = true;
			next.push_back(std::move(s));
		}
		g_scene = scene;
		g_sources = std::move(next);
		for (Source& s : g_sources)
			if (s.camera)
				StartProbe(s);
		Publish(listChanged);
	}

	// ------------------------------------------------------------------------------------------------------------
	// OBS-Talk filters (any thread: the requests' responses arrive on the websocket thread).
	// ------------------------------------------------------------------------------------------------------------
	const char* FilterName(Filter filter) { return filter == Filter::Sharpen ? kSharpenFilterName : kColorFilterName; }
	const char* FilterKind(Filter filter) { return filter == Filter::Sharpen ? kSharpenFilterKind : kColorFilterKind; }

	double RoundFilterValue(double value)
	{
		return std::round(value * 1000.0) / 1000.0;
	}

	std::wstring FilterResultText(const std::wstring& source, const Setting& s, Action action, double value)
	{
		if (action == Action::Reset)
			return source + L" " + s.label + L" reset";
		return source + L" " + s.label + L" " + std::to_wstring(Percent(value, s.min, s.max)) + L"%";
	}

	void SetFilterValue(const std::wstring& source, const Setting& s, Action action, double value, bool create)
	{
		const std::string sourceName = ToUtf8(source);
		json request = { { "sourceName", sourceName }, { "filterName", FilterName(s.filter) },
						 { "filterSettings", json{ { s.key, value } } } };
		const char* type = "SetSourceFilterSettings";
		if (create)
		{
			type = "CreateSourceFilter";
			request["filterKind"] = FilterKind(s.filter);
		}
		else
			request["overlay"] = true;
		const Setting* setting = &s;
		const bool sent = g_obs->SendRequestWithResponse(type, request,
			[source, setting, action, value, create](bool ok, int code, const std::wstring& comment, const json&)
			{
				if (ok)
				{
					if (create)
						LOG_INFO(L"Added the filter \"" + FromUtf8(FilterName(setting->filter)) + L"\" to \"" + source + L"\"");
					LOG_INFO(L"Filter \"" + FromUtf8(FilterName(setting->filter)) + L"\" of \"" + source + L"\": " +
							 FromUtf8(setting->key) + L" = " + std::to_wstring(value));
					PostReport(true, FilterResultText(source, *setting, action, value), true);
				}
				else
					PostReport(false, L"Could not " + std::wstring(ActionVerb(action)) + L" the " + setting->label + L" of " + source +
							   L": " + comment + L" (code " + std::to_wstring(code) + L")", false);
			});
		if (!sent)
			PostReport(false, L"Could not " + std::wstring(ActionVerb(action)) + L" the " + s.label + L" of " + source + L": not connected to OBS", false);
	}

	// Reads the OBS-Talk filter of the setting, then changes its value (adding the filter when the source has none).
	bool AdjustFilter(const std::wstring& source, const Setting& s, Action action)
	{
		const Setting* setting = &s;
		return g_obs->SendRequestWithResponse("GetSourceFilter",
			json{ { "sourceName", ToUtf8(source) }, { "filterName", FilterName(s.filter) } },
			[source, setting, action](bool ok, int code, const std::wstring& comment, const json& data)
			{
				const Setting& s = *setting;
				const double step = (s.max - s.min) * kStepFraction;
				if (!ok && code == kResourceNotFound)
				{
					if (action == Action::Reset)
					{
						PostReport(true, source + L" " + s.label + L" is already at its default", false);
						return;
					}
					const double value = RoundFilterValue(std::clamp(s.def + (action == Action::Increase ? step : -step), s.min, s.max));
					SetFilterValue(source, s, action, value, true);
					return;
				}
				if (!ok)
				{
					PostReport(false, L"Could not " + std::wstring(ActionVerb(action)) + L" the " + s.label + L" of " + source + L": " +
							   comment + L" (code " + std::to_wstring(code) + L")", false);
					return;
				}
				const json settings = data.value("filterSettings", json::object());
				const auto current = settings.find(s.key);
				const double now = current != settings.end() && current->is_number() ? current->get<double>() : s.def;
				const double value = action == Action::Reset ? s.def
					: RoundFilterValue(std::clamp(now + (action == Action::Increase ? step : -step), s.min, s.max));
				if (std::fabs(value - now) < 1e-9)
				{
					PostReport(true, source + L" " + s.label + L" is already at its " +
							   (action == Action::Reset ? L"default" : action == Action::Increase ? L"maximum" : L"minimum"), false);
					return;
				}
				// The user may have turned the filter off in OBS; a change they ask for should be seen.
				if (data.contains("filterEnabled") && data["filterEnabled"].is_boolean() && !data["filterEnabled"].get<bool>())
					g_obs->SendRequestWithResponse("SetSourceFilterEnabled",
						json{ { "sourceName", ToUtf8(source) }, { "filterName", FilterName(s.filter) }, { "filterEnabled", true } },
						[source, setting](bool ok, int, const std::wstring& comment, const json&)
						{
							if (ok) LOG_INFO(L"Turned on the filter \"" + FromUtf8(FilterName(setting->filter)) + L"\" of \"" + source + L"\"");
							else LOG_WARN(L"Could not turn on the filter \"" + FromUtf8(FilterName(setting->filter)) + L"\" of \"" + source + L"\": " + comment);
						});
				SetFilterValue(source, s, action, value, false);
			});
	}

	// Collects the parts of a reset of every setting of a source and reports once they are all done.
	struct ResetAll
	{
		std::mutex lock;
		std::wstring source;
		int pending = 0;
		std::vector<std::wstring> done;
		std::vector<std::wstring> failed;

		void Finish(const std::wstring& part, bool ok)
		{
			std::lock_guard<std::mutex> guard(lock);
			if (!part.empty())
				(ok ? done : failed).push_back(part);
			if (--pending > 0) return;
			std::wstring text;
			if (failed.empty())
				text = L"Reset " + source + L" settings" + (done.empty() ? L" (already at their defaults)" : L"");
			else
			{
				text = L"Could not reset all the settings of " + source + L": ";
				for (size_t i = 0; i < failed.size(); ++i)
					text += (i ? L"; " : L"") + failed[i];
			}
			PostReport(failed.empty(), text, failed.empty());
		}
	};

	void ResetFilter(const std::shared_ptr<ResetAll>& reset, Filter filter)
	{
		const std::wstring name = FromUtf8(FilterName(filter));
		const bool sent = g_obs->SendRequestWithResponse("SetSourceFilterSettings",
			json{ { "sourceName", ToUtf8(reset->source) }, { "filterName", FilterName(filter) }, { "filterSettings", json::object() },
				  { "overlay", false } },
			[reset, name](bool ok, int code, const std::wstring& comment, const json&)
			{
				if (ok)
				{
					LOG_INFO(L"Reset the filter \"" + name + L"\" of \"" + reset->source + L"\" to its defaults");
					reset->Finish(L"filter " + name, true);
				}
				else if (code == kResourceNotFound)
					reset->Finish(L"", true);  // the source has no such filter: nothing to reset
				else
					reset->Finish(L"filter " + name + L": " + comment, false);
			});
		if (!sent)
			reset->Finish(L"filter " + name + L": not connected to OBS", false);
	}

	bool StartResetAll(const Source& source)
	{
		auto reset = std::make_shared<ResetAll>();
		reset->source = source.name;
		const bool camera = source.camera && !source.ranges.empty();
		reset->pending = camera ? 3 : 2;
		if (camera)
		{
			const std::wstring name = source.name;
			const bool sent = WithCameraDevice(name,
				[reset, name](const std::wstring& deviceId)
				{
					const auto [ok, text] = ChangeCamera(name, deviceId, nullptr, Action::Reset);
					reset->Finish(text, ok);
				},
				[reset](const std::wstring& error) { reset->Finish(L"camera: " + error, false); });
			if (!sent)
				reset->Finish(L"camera: not connected to OBS", false);
		}
		ResetFilter(reset, Filter::Color);
		ResetFilter(reset, Filter::Sharpen);
		return true;
	}

	bool ParseAction(const std::string& text, Action& action)
	{
		if (text == "increase") action = Action::Increase;
		else if (text == "decrease") action = Action::Decrease;
		else if (text == "reset") action = Action::Reset;
		else return false;
		return true;
	}
}

void Initialize(HWND window, ObsWebSocket& obs)
{
	g_window = window;
	g_postWindow = window;
	g_obs = &obs;
	g_initialized = true;
	g_worker.Start();
	LOG_INFO(L"Video settings ready");
}

void Shutdown()
{
	if (!g_initialized) return;
	LOG_INFO(L"Stopping the video settings");
	g_initialized = false;
	g_postWindow = nullptr;
	g_worker.Stop();
	g_sources.clear();
}

void RunPosted(LPARAM lParam)
{
	std::unique_ptr<std::function<void()>> task(reinterpret_cast<std::function<void()>*>(lParam));
	if (task && *task && g_initialized)
		(*task)();
}

void PostVideoSources(const std::wstring& scene, const std::vector<ObsWebSocket::VideoSource>& sources)
{
	Post([scene, sources]
	{
		if (g_obs && g_obs->IsConnected())
			OnVideoSources(scene, sources);
		else
			LOG_DEBUG(L"Ignored the video sources of scene \"" + scene + L"\": not connected to OBS");
	});
}

void OnConnectionChanged(bool connected)
{
	if (connected || !g_initialized) return;
	g_scene.clear();
	g_sources.clear();
	ClipsEngine::SetStateFacts(L"obs-video-source", {});
	ClipsEngine::SetStateFacts(L"obs-video-control", {});
	StatusWindow::SetValue(L"Video", L"Sources", L"Unknown (not connected)");
	StatusWindow::SetValue(L"Video", L"Adjust by name", L"Waiting for the video sources from OBS");
}

void RepublishNames()
{
	if (g_initialized && !g_scene.empty())
		Publish(false);
}

bool Adjust(const std::string& sourceUtf8, const std::string& settingSymbol, const std::string& actionText)
{
	const std::wstring source = FromUtf8(sourceUtf8);
	const std::wstring request = L"(video-adjust \"" + source + L"\" " + FromUtf8(settingSymbol) + L" " + FromUtf8(actionText) + L")";
	Action action;
	if (!ParseAction(actionText, action))
	{
		LOG_WARN(request + L" ignored: the action must be increase, decrease or reset");
		return false;
	}
	if (!g_initialized || !g_obs || !g_obs->IsConnected())
	{
		LOG_WARN(request + L" ignored: not connected to OBS");
		return false;
	}
	const Source* s = FindSource(source);
	if (!s)
	{
		LOG_WARN(request + L" ignored: \"" + source + L"\" is not a video source of the current scene");
		return false;
	}
	LOG_INFO(L"Video adjustment requested: " + request);
	StatusWindow::SetValue(L"Video", L"Last adjustment", request + L" (working)", true);

	if (settingSymbol == "all")
	{
		if (action != Action::Reset)
		{
			LOG_WARN(request + L" ignored: all can only be reset");
			return false;
		}
		return StartResetAll(*s);
	}

	const Setting* setting = FindSetting(settingSymbol);
	if (!setting)
	{
		LOG_WARN(request + L" ignored: unknown setting");
		return false;
	}
	if (s->ranges.count(setting->symbol))
	{
		const std::wstring name = s->name;
		return WithCameraDevice(name,
			[name, setting, action](const std::wstring& deviceId)
			{
				const auto [ok, text] = ChangeCamera(name, deviceId, setting, action);
				PostReport(ok, text, ok);
			},
			[name, setting, action](const std::wstring& error)
			{
				PostReport(false, L"Could not " + std::wstring(ActionVerb(action)) + L" the " + setting->label + L" of " + name +
						   L": " + error, false);
			});
	}
	if (setting->filter == Filter::None)
	{
		LOG_WARN(request + L" ignored: \"" + source + L"\" has no " + setting->label + L" setting" +
				 (s->camera ? L" (its camera does not support it)" : L" (only cameras have it)"));
		return false;
	}
	return AdjustFilter(s->name, *setting, action);
}
}
