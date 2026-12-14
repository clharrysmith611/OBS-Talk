// SpeechRecognizer.cpp : Windows SAPI 5 in-process dictation on the selected or default microphone, plus a
// command grammar of the exact speech-command phrases.
// LOGGING: log start/stop, microphone changes, recognized phrases and every recognizer error (see Logger.h).

#include "framework.h"
#include "SpeechRecognizer.h"
#include "Logger.h"
#include "WakeWord.h"

#include <objbase.h>
#include <sapi.h>
#include <wrl/client.h>

#include <chrono>

#pragma comment(lib, "sapi.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr ULONGLONG DictationGrammarId = 1;
	constexpr ULONGLONG CommandGrammarId = 2;
	constexpr ULONG CommandRuleId = 1;     // the exact speech-command phrases
	constexpr ULONG FreeSpeechRuleId = 2;  // any other words (dictation)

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

	// The recognizer's language from its token (Attributes\Language, e.g. "409;9"); the user's UI language if unknown.
	WORD RecognizerLanguage(ISpRecognizer* recognizer)
	{
		ComPtr<ISpObjectToken> token;
		ComPtr<ISpDataKey> attributes;
		LPWSTR value = nullptr;
		WORD language = 0;
		if (SUCCEEDED(recognizer->GetRecognizer(&token)) && SUCCEEDED(token->OpenKey(L"Attributes", &attributes)) &&
			SUCCEEDED(attributes->GetStringValue(L"Language", &value)) && value)
			language = static_cast<WORD>(wcstoul(value, nullptr, 16));
		CoTaskMemFree(value);
		return language ? language : GetUserDefaultUILanguage();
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

	// Finds the SAPI audio-input token whose DeviceId is the audio endpoint ID (IMMDevice::GetId).
	HRESULT FindMicrophoneToken(const std::wstring& endpointId, ComPtr<ISpObjectToken>& found)
	{
		ComPtr<ISpObjectTokenCategory> category;
		ComPtr<IEnumSpObjectTokens> tokens;
		HRESULT hr = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&category));
		if (SUCCEEDED(hr)) hr = category->SetId(SPCAT_AUDIOIN, FALSE);
		if (SUCCEEDED(hr)) hr = category->EnumTokens(nullptr, nullptr, &tokens);
		if (FAILED(hr)) return hr;

		ComPtr<ISpObjectToken> token;
		ULONG fetched = 0;
		while (tokens->Next(1, token.ReleaseAndGetAddressOf(), &fetched) == S_OK && fetched == 1)
		{
			LPWSTR deviceId = nullptr;
			const bool match = SUCCEEDED(token->GetStringValue(L"DeviceId", &deviceId)) && deviceId &&
				_wcsicmp(deviceId, endpointId.c_str()) == 0;
			CoTaskMemFree(deviceId);
			if (match)
			{
				found = token;
				return S_OK;
			}
		}
		return HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
	}

	// Uses the endpoint's SAPI audio-input token (SpMMAudioIn), the same shared-mode capture path as the
	// default microphone; it never takes exclusive control of the device. Creating SpMMAudioIn directly and
	// calling SetDeviceId fails with SPERR_UNINITIALIZED, so the token is required.
	HRESULT UseMicrophone(ISpRecognizer* recognizer, const std::wstring& endpointId)
	{
		if (endpointId.empty())
		{
			LOG_DEBUG(L"Using the Windows default recording device");
			return UseDefaultMicrophone(recognizer);
		}
		ComPtr<ISpObjectToken> token;
		HRESULT hr = FindMicrophoneToken(endpointId, token);
		if (FAILED(hr))
		{
			LOG_WARN(L"The selected microphone is not connected: " + endpointId);
			return hr;
		}
		LPWSTR tokenId = nullptr;
		if (SUCCEEDED(token->GetId(&tokenId)) && tokenId)
			LOG_DEBUG(std::wstring(L"Using audio input token ") + tokenId);
		CoTaskMemFree(tokenId);
		return recognizer->SetInput(token.Get(), TRUE);
	}

	// Makes the recognizer read the processor's cleaned audio as its live input.
	HRESULT UseProcessedAudio(ISpRecognizer* recognizer, NoiseReduction::Processor& processor)
	{
		ComPtr<ISpStream> stream;
		HRESULT hr = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&stream));
		if (SUCCEEDED(hr)) hr = stream->SetBaseStream(processor.Stream(), SPDFID_WaveFormatEx, &NoiseReduction::OutputFormat());
		if (SUCCEEDED(hr)) hr = recognizer->SetInput(stream.Get(), TRUE);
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
	m_inputChanged = true;
}

void SpeechRecognizer::SetNoiseReduction(NoiseReduction::Method method, NoiseReduction::Strength strength)
{
	std::lock_guard<std::mutex> lock(m_deviceLock);
	const bool same = m_noiseMethod == method && (m_noiseStrength == strength || !NoiseReduction::HasStrength(method));
	m_noiseStrength = strength;
	if (same)
		return;
	LOG_INFO(L"Noise reduction changed to " + NoiseReduction::Describe(method, strength));
	m_noiseMethod = method;
	m_inputChanged = true;
}

void SpeechRecognizer::SetCommandPhrases(const std::vector<std::wstring>& phrases)
{
	std::lock_guard<std::mutex> lock(m_phraseLock);
	if (m_phrases == phrases)
		return;
	LOG_INFO(L"Command phrases set: " + std::to_wstring(phrases.size()) + L" phrase(s)");
	m_phrases = phrases;
	m_phrasesChanged = true;
}

HRESULT SpeechRecognizer::LoadCommandGrammar(ISpRecoContext* context, unsigned short language, ISpRecoGrammar* dictation,
										  ComPtr<ISpRecoGrammar>& grammar)
{
	std::vector<std::wstring> phrases;
	{
		std::lock_guard<std::mutex> lock(m_phraseLock);
		phrases = m_phrases;
		m_phrasesChanged = false;
	}
	if (grammar)
	{
		grammar->SetRuleState(nullptr, nullptr, SPRS_INACTIVE);
		grammar.Reset();
	}
	if (phrases.empty())
	{
		LOG_INFO(L"No command phrases; listening with dictation only");
		return dictation->SetDictationState(SPRS_ACTIVE);
	}

	// One grammar with two rules: the wake word followed by an exact command phrase ("OBS start recording"),
	// and any words (FreeSpeech, dictation words in a loop). The engine picks the better path, so commands are
	// heard exactly and other speech still comes through. A separate active dictation grammar would always win
	// over the command rule.
	SPSTATEHANDLE commandRule = nullptr, afterWake = nullptr, freeRule = nullptr, word = nullptr;
	HRESULT hr = context->CreateGrammar(CommandGrammarId, &grammar);
	if (SUCCEEDED(hr)) hr = grammar->ResetGrammar(language);
	if (SUCCEEDED(hr)) hr = grammar->GetRule(L"SpeechCommands", CommandRuleId, SPRAF_TopLevel | SPRAF_Active, TRUE, &commandRule);
	if (SUCCEEDED(hr)) hr = grammar->CreateNewState(commandRule, &afterWake);
	const auto& wakeWords = WakeWord::Variants();
	size_t wakeAdded = 0;
	for (size_t i = 0; SUCCEEDED(hr) && i < wakeWords.size(); ++i)
	{
		const HRESULT hrWake = grammar->AddWordTransition(commandRule, afterWake, wakeWords[i].c_str(), L" ", SPWT_LEXICAL, 1.0f, nullptr);
		if (SUCCEEDED(hrWake)) ++wakeAdded;
		else LOG_WARN(HResultText((L"Adding the wake word \"" + wakeWords[i] + L"\"").c_str(), hrWake));
	}
	if (SUCCEEDED(hr) && wakeAdded == 0) hr = E_FAIL;
	size_t added = 0;
	for (size_t i = 0; SUCCEEDED(hr) && i < phrases.size(); ++i)
	{
		const HRESULT hrPhrase = grammar->AddWordTransition(afterWake, nullptr, phrases[i].c_str(), L" ", SPWT_LEXICAL, 1.0f, nullptr);
		if (SUCCEEDED(hrPhrase)) ++added;
		else LOG_WARN(HResultText((L"Adding the command phrase \"" + phrases[i] + L"\"").c_str(), hrPhrase));
	}
	if (SUCCEEDED(hr) && added == 0) hr = E_FAIL;
	if (SUCCEEDED(hr)) hr = grammar->GetRule(L"FreeSpeech", FreeSpeechRuleId, SPRAF_TopLevel | SPRAF_Active, TRUE, &freeRule);
	if (SUCCEEDED(hr)) hr = grammar->CreateNewState(freeRule, &word);
	if (SUCCEEDED(hr)) hr = grammar->AddRuleTransition(freeRule, word, SPRULETRANS_DICTATION, 1.0f, nullptr);
	if (SUCCEEDED(hr)) hr = grammar->AddRuleTransition(word, word, SPRULETRANS_DICTATION, 1.0f, nullptr);
	if (SUCCEEDED(hr)) hr = grammar->AddWordTransition(word, nullptr, nullptr, nullptr, SPWT_LEXICAL, 1.0f, nullptr);
	if (SUCCEEDED(hr)) hr = grammar->Commit(0);
	if (SUCCEEDED(hr)) hr = dictation->SetDictationState(SPRS_INACTIVE);
	if (SUCCEEDED(hr)) hr = grammar->SetRuleState(nullptr, nullptr, SPRS_ACTIVE);
	if (FAILED(hr))
	{
		LOG_ERROR(HResultText(L"Loading the command grammar", hr) + L"; listening with dictation only");
		if (grammar) grammar->SetRuleState(nullptr, nullptr, SPRS_INACTIVE);
		grammar.Reset();
		return dictation->SetDictationState(SPRS_ACTIVE);
	}
	wchar_t languageText[8];
	swprintf_s(languageText, L"%04X", language);
	LOG_INFO(L"Listening for " + std::to_wstring(added) + L" command phrase(s) after the wake word \"" + WakeWord::Name + L"\" (" +
			 std::to_wstring(wakeAdded) + L" variant(s)) and free speech (language 0x" + languageText + L")");
	return S_OK;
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
		if (m_inputChanged)
		{
			LOG_INFO(L"Restarting recognition with the new microphone settings");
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

// Listens until Stop(), a microphone settings change, or until the microphone stream ends; error explains why it
// returned early.
void SpeechRecognizer::Listen(std::wstring& error)
{
	std::wstring deviceId;
	NoiseReduction::Method noiseMethod;
	NoiseReduction::Strength noiseStrength;
	{
		std::lock_guard<std::mutex> lock(m_deviceLock);
		deviceId = m_deviceId;
		noiseMethod = m_noiseMethod;
		noiseStrength = m_noiseStrength;
		m_inputChanged = false;
	}

	ComPtr<ISpRecognizer> recognizer;
	ComPtr<ISpRecoContext> context;
	ComPtr<ISpRecoGrammar> dictation;
	ComPtr<ISpRecoGrammar> commands;
	NoiseReduction::Processor processor;  // declared last, so it stops (ending its stream) before SAPI is released

	HRESULT hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&recognizer));
	if (FAILED(hr)) { error = HResultText(L"Creating the Windows speech recognizer", hr); return; }

	bool processed = false;
	std::wstring noiseProblem;
	if (NoiseReduction::NeedsProcessor(noiseMethod))
	{
		if (processor.Start(noiseMethod, noiseStrength, deviceId, noiseProblem))
		{
			hr = UseProcessedAudio(recognizer.Get(), processor);
			processed = SUCCEEDED(hr);
			if (!processed)
			{
				noiseProblem = HResultText(L"Connecting the cleaned audio to the speech recognizer", hr);
				processor.Stop();
			}
		}
		if (!processed)
			LOG_WARN(L"Listening without noise reduction: " + noiseProblem);
	}
	if (!processed)
	{
		hr = UseMicrophone(recognizer.Get(), deviceId);
		if (FAILED(hr)) { error = HResultText(deviceId.empty() ? L"Opening the default microphone" : L"Opening the selected microphone", hr); return; }
	}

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
	if (FAILED(hr)) { error = HResultText(L"Loading dictation", hr); return; }

	const WORD language = RecognizerLanguage(recognizer.Get());
	hr = LoadCommandGrammar(context.Get(), language, dictation.Get(), commands);
	if (FAILED(hr)) { error = HResultText(L"Starting dictation", hr); return; }

	hr = recognizer->SetRecoState(SPRST_ACTIVE);
	if (FAILED(hr)) { error = HResultText(L"Starting recognition", hr); return; }

	ReportStatus(noiseProblem.empty() ? std::wstring(L"Listening") : L"Listening without noise reduction (" + noiseProblem + L")");
	LOG_INFO(L"Listening on " + (deviceId.empty() ? std::wstring(L"the Windows default microphone") : deviceId) +
			 (processed ? L" with noise reduction " + NoiseReduction::Describe(noiseMethod, noiseStrength) : std::wstring()));

	bool streamEnded = false;
	while (!m_stop && !streamEnded && !m_inputChanged)
	{
		context->WaitForNotifyEvent(200);
		if (m_phrasesChanged)
			LoadCommandGrammar(context.Get(), language, dictation.Get(), commands);

		SPEVENT ev = {};
		ULONG fetched = 0;
		while (SUCCEEDED(context->GetEvents(1, &ev, &fetched)) && fetched == 1)
		{
			if (ev.eEventId == SPEI_RECOGNITION && ev.elParamType == SPET_LPARAM_IS_OBJECT && ev.lParam)
			{
				LPWSTR text = nullptr;
				auto result = reinterpret_cast<ISpRecoResult*>(ev.lParam);
				bool command = false;
				signed char confidence = SP_NORMAL_CONFIDENCE;
				SPPHRASE* phrase = nullptr;
				if (SUCCEEDED(result->GetPhrase(&phrase)) && phrase)
				{
					command = phrase->ullGrammarID == CommandGrammarId && phrase->Rule.ulId == CommandRuleId;
					confidence = phrase->Rule.Confidence;
				}
				CoTaskMemFree(phrase);
				if (SUCCEEDED(result->GetText(SP_GETWHOLEPHRASE, SP_GETWHOLEPHRASE, TRUE, &text, nullptr)) &&
					text && *text)
				{
					if (command)
						LOG_INFO(std::wstring(L"Recognized command: \"") + text + L"\" (confidence " +
								 (confidence == SP_HIGH_CONFIDENCE ? L"high" : confidence == SP_LOW_CONFIDENCE ? L"low" : L"normal") + L")");
					else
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

	// Ends the processor's stream first, so SAPI is not left waiting for audio while it stops.
	processor.Stop();
	if (commands)
		commands->SetRuleState(nullptr, nullptr, SPRS_INACTIVE);
	dictation->SetDictationState(SPRS_INACTIVE);
	recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
	if (streamEnded)
	{
		const std::wstring noiseError = processor.Error();
		error = noiseError.empty() ? std::wstring(L"Microphone stopped") : noiseError;
	}
}

void SpeechRecognizer::WaitMs(int ms)
{
	for (int t = 0; t < ms && !m_stop && !m_inputChanged; t += 100)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void SpeechRecognizer::ReportStatus(const std::wstring& status)
{
	if (OnStatusChanged)
		OnStatusChanged(status);
}