// SpeechRecognizer.cpp : Windows SAPI 5 in-process dictation on the selected or default microphone.
// LOGGING: log start/stop, microphone changes, recognized phrases and every recognizer error (see Logger.h).

#include "framework.h"
#include "SpeechRecognizer.h"
#include "Logger.h"

#include <objbase.h>
#include <mmsystem.h>
#include <mmddk.h>
#include <sapi.h>
#include <wrl/client.h>

#include <chrono>

#pragma comment(lib, "sapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winmm.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr ULONGLONG DictationGrammarId = 1;

	std::wstring HResultText(const wchar_t* what, HRESULT hr)
	{
		wchar_t buffer[32];
		swprintf_s(buffer, L" failed (0x%08X)", static_cast<unsigned>(hr));
		return what + std::wstring(buffer);
	}

	// Releases the lParam payload of an SPEVENT (SpClearEvent from sphelper.h).
	void ClearEvent(SPEVENT& ev)
	{
		switch (ev.elParamType)
		{
		case SPET_LPARAM_IS_OBJECT:
		case SPET_LPARAM_IS_TOKEN:
			if (ev.lParam) reinterpret_cast<IUnknown*>(ev.lParam)->Release();
			break;
		case SPET_LPARAM_IS_POINTER:
		case SPET_LPARAM_IS_STRING:
			if (ev.lParam) CoTaskMemFree(reinterpret_cast<void*>(ev.lParam));
			break;
		default:
			break;
		}
		ev = {};
	}

	// Sets the recognizer's input to the default Windows recording device.
	HRESULT UseDefaultMicrophone(ISpRecognizer* recognizer)
	{
		ComPtr<ISpObjectTokenCategory> category;
		ComPtr<ISpObjectToken> token;
		LPWSTR tokenId = nullptr;
		HRESULT hr = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&category));
		if (SUCCEEDED(hr)) hr = category->SetId(SPCAT_AUDIOIN, FALSE);
		if (SUCCEEDED(hr)) hr = category->GetDefaultTokenId(&tokenId);
		if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&token));
		if (SUCCEEDED(hr)) hr = token->SetId(nullptr, tokenId, FALSE);
		if (SUCCEEDED(hr)) hr = recognizer->SetInput(token.Get(), TRUE);
		CoTaskMemFree(tokenId);
		return hr;
	}

	// Maps an audio endpoint ID (IMMDevice::GetId) to its waveIn device number, or WAVE_MAPPER if absent.
	UINT WaveInIdForEndpoint(const std::wstring& endpointId)
	{
		const UINT count = waveInGetNumDevs();
		for (UINT i = 0; i < count; ++i)
		{
			const HWAVEIN device = reinterpret_cast<HWAVEIN>(static_cast<UINT_PTR>(i));
			ULONG size = 0;
			if (waveInMessage(device, DRV_QUERYFUNCTIONINSTANCEIDSIZE, reinterpret_cast<DWORD_PTR>(&size), 0) != MMSYSERR_NOERROR ||
				size < sizeof(wchar_t))
				continue;
			std::wstring id(size / sizeof(wchar_t), L'\0');
			if (waveInMessage(device, DRV_QUERYFUNCTIONINSTANCEID, reinterpret_cast<DWORD_PTR>(id.data()), size) != MMSYSERR_NOERROR)
				continue;
			if (_wcsicmp(id.c_str(), endpointId.c_str()) == 0)
				return i;
		}
		return WAVE_MAPPER;
	}

	// SpMMAudioIn records through waveIn, which always uses the shared-mode audio engine and never
	// takes exclusive control of the device.
	HRESULT UseMicrophone(ISpRecognizer* recognizer, const std::wstring& endpointId)
	{
		if (endpointId.empty())
		{
			LOG_DEBUG(L"Using the Windows default recording device");
			return UseDefaultMicrophone(recognizer);
		}
		const UINT waveInId = WaveInIdForEndpoint(endpointId);
		if (waveInId == WAVE_MAPPER)
		{
			LOG_WARN(L"The selected microphone is not connected: " + endpointId);
			return HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
		}
		LOG_DEBUG(L"Using waveIn device " + std::to_wstring(waveInId) + L" for " + endpointId);
		ComPtr<ISpMMSysAudio> audio;
		HRESULT hr = CoCreateInstance(CLSID_SpMMAudioIn, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&audio));
		if (SUCCEEDED(hr)) hr = audio->SetDeviceId(waveInId);
		if (SUCCEEDED(hr)) hr = recognizer->SetInput(audio.Get(), TRUE);
		return hr;
	}
}

void SpeechRecognizer::Start()
{
	Stop();
	LOG_INFO(L"Starting speech recognition");
	m_stop = false;
	m_running = true;
	m_thread = std::thread(&SpeechRecognizer::Run, this);
}

void SpeechRecognizer::Stop()
{
	if (m_thread.joinable())
		LOG_INFO(L"Stopping speech recognition");
	m_stop = true;
	if (m_thread.joinable())
		m_thread.join();
	m_running = false;
}

void SpeechRecognizer::SetInputDevice(const std::wstring& endpointId)
{
	std::lock_guard<std::mutex> lock(m_deviceLock);
	if (m_deviceId == endpointId)
		return;
	LOG_INFO(L"Microphone changed to " + (endpointId.empty() ? std::wstring(L"the Windows default") : endpointId));
	m_deviceId = endpointId;
	m_deviceChanged = true;
}

void SpeechRecognizer::Run()
{
	LOG_DEBUG(L"Speech worker thread started");
	const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(init))
		LOG_ERROR(L"CoInitializeEx failed on the speech thread: " + Logger::HResult(init));
	while (!m_stop)
	{
		std::wstring error;
		Listen(error);
		if (m_stop)
			break;
		if (m_deviceChanged)
		{
			LOG_INFO(L"Restarting recognition on the new microphone");
			continue;
		}
		LOG_ERROR(L"Speech recognition stopped: " + error + L"; retrying in 2 seconds");
		ReportStatus(error);
		WaitMs(2000);
	}
	if (SUCCEEDED(init))
		CoUninitialize();
	ReportStatus(L"Stopped");
	LOG_DEBUG(L"Speech worker thread ended");
}

// Listens until Stop(), a device change, or until the microphone stream ends; error explains why it returned early.
void SpeechRecognizer::Listen(std::wstring& error)
{
	std::wstring deviceId;
	{
		std::lock_guard<std::mutex> lock(m_deviceLock);
		deviceId = m_deviceId;
		m_deviceChanged = false;
	}

	ComPtr<ISpRecognizer> recognizer;
	ComPtr<ISpRecoContext> context;
	ComPtr<ISpRecoGrammar> dictation;

	HRESULT hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&recognizer));
	if (FAILED(hr)) { error = HResultText(L"Creating the Windows speech recognizer", hr); return; }

	hr = UseMicrophone(recognizer.Get(), deviceId);
	if (FAILED(hr)) { error = HResultText(deviceId.empty() ? L"Opening the default microphone" : L"Opening the selected microphone", hr); return; }

	hr = recognizer->CreateRecoContext(&context);
	if (SUCCEEDED(hr)) hr = context->SetNotifyWin32Event();
	if (SUCCEEDED(hr))
	{
		const ULONGLONG interest = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_END_SR_STREAM);
		hr = context->SetInterest(interest, interest);
	}
	if (FAILED(hr)) { error = HResultText(L"Creating the recognition context", hr); return; }

	hr = context->CreateGrammar(DictationGrammarId, &dictation);
	if (SUCCEEDED(hr)) hr = dictation->LoadDictation(nullptr, SPLO_STATIC);
	if (SUCCEEDED(hr)) hr = dictation->SetDictationState(SPRS_ACTIVE);
	if (FAILED(hr)) { error = HResultText(L"Loading dictation", hr); return; }

	hr = recognizer->SetRecoState(SPRST_ACTIVE);
	if (FAILED(hr)) { error = HResultText(L"Starting recognition", hr); return; }

	ReportStatus(L"Listening");
	LOG_INFO(L"Listening on " + (deviceId.empty() ? std::wstring(L"the Windows default microphone") : deviceId));

	bool streamEnded = false;
	while (!m_stop && !streamEnded && !m_deviceChanged)
	{
		context->WaitForNotifyEvent(200);

		SPEVENT ev = {};
		ULONG fetched = 0;
		while (SUCCEEDED(context->GetEvents(1, &ev, &fetched)) && fetched == 1)
		{
			if (ev.eEventId == SPEI_RECOGNITION && ev.elParamType == SPET_LPARAM_IS_OBJECT && ev.lParam)
			{
				LPWSTR text = nullptr;
				auto result = reinterpret_cast<ISpRecoResult*>(ev.lParam);
				if (SUCCEEDED(result->GetText(SP_GETWHOLEPHRASE, SP_GETWHOLEPHRASE, TRUE, &text, nullptr)) &&
					text && *text)
				{
					LOG_INFO(std::wstring(L"Recognized: \"") + text + L"\"");
					if (OnRecognized)
						OnRecognized(text);
				}
				CoTaskMemFree(text);
			}
			else if (ev.eEventId == SPEI_END_SR_STREAM)
			{
				LOG_WARN(L"The microphone stream ended (unplugged or disabled?)");
				streamEnded = true;  // e.g. microphone unplugged
			}
			ClearEvent(ev);
			fetched = 0;
		}
	}

	dictation->SetDictationState(SPRS_INACTIVE);
	recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
	if (streamEnded)
		error = L"Microphone stopped";
}

void SpeechRecognizer::WaitMs(int ms)
{
	for (int t = 0; t < ms && !m_stop && !m_deviceChanged; t += 100)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void SpeechRecognizer::ReportStatus(const std::wstring& status)
{
	if (OnStatusChanged)
		OnStatusChanged(status);
}