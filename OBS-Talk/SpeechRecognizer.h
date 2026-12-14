// SpeechRecognizer.h : Speech-to-text with the speech recognizer built into Windows (SAPI 5 in-process
// recognizer, dictation on the selected or default microphone). Fully offline; no UI.
//
// Command phrases (SetCommandPhrases) are loaded as a grammar together with free speech, so the recognizer
// hears "OBS start recording" as the wake word (see WakeWord.h) plus that exact phrase instead of a near miss
// such as "star reporting", while other speech is still recognized as dictation.
//
// The microphone is always opened in shared mode (SAPI SpMMAudioIn through the Windows audio engine, or WASAPI /
// the Voice Capture DSP when noise reduction is on), so OBS and other apps can use it at the same time.
// With noise reduction (SetNoiseReduction, see NoiseReduction.h) SAPI reads the cleaned audio from a
// NoiseReduction::Processor instead of the microphone; if it cannot start, recognition falls back to the plain
// microphone and the status says so.
//
// Recognition runs on its own background thread and does not depend on window focus, so it keeps
// listening while another program (e.g. OBS) is in the foreground. This is not the WinRT
// Windows.Media.SpeechRecognition API, which does not run in the background.
// Callbacks are invoked on that background thread; marshal to the UI thread (e.g. PostMessage).
// Do not call Start or Stop from a callback.

#pragma once

#include <windows.h>
#include <wrl/client.h>

#include "NoiseReduction.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ISpRecoContext;
struct ISpRecoGrammar;

class SpeechRecognizer
{
public:
	std::function<void(const std::wstring& text)> OnRecognized;        // One recognized phrase
	std::function<void(const std::wstring& status)> OnStatusChanged;

	SpeechRecognizer() = default;
	~SpeechRecognizer() { Stop(); }

	SpeechRecognizer(const SpeechRecognizer&) = delete;
	SpeechRecognizer& operator=(const SpeechRecognizer&) = delete;

	// Starts listening (restarts if already running). Retries automatically until Stop(),
	// e.g. if the microphone is unplugged.
	void Start();
	void Stop();
	bool IsRunning() const { return m_running; }

	// Selects the microphone by endpoint ID (see AudioSettings::InputDeviceId); empty uses the
	// Windows default recording device. If listening, switches to the new device right away.
	void SetInputDevice(const std::wstring& endpointId);

	// Selects the noise reduction for the microphone (see AudioSettings::NoiseReductionMethod). If listening,
	// restarts with it right away.
	void SetNoiseReduction(NoiseReduction::Method method, NoiseReduction::Strength strength);

	// Exact phrases (lowercase words separated by spaces) to listen for as commands after the wake word
	// (WakeWord::Variants, e.g. "OBS start recording"), in addition to dictation. Recognized commands are passed
	// to OnRecognized like any other phrase, wake word included. If listening, the new phrases take effect right away.
	void SetCommandPhrases(const std::vector<std::wstring>& phrases);

private:
	void Run();
	void Listen(std::wstring& error);
	// Replaces 'grammar' with a grammar of the wake word followed by the current command phrases, plus free speech,
	// dictation grammar off; with no phrases (or on failure) only the dictation grammar is active.
	HRESULT LoadCommandGrammar(ISpRecoContext* context, unsigned short language, ISpRecoGrammar* dictation,
							   Microsoft::WRL::ComPtr<ISpRecoGrammar>& grammar);
	void WaitMs(int ms);
	void ReportStatus(const std::wstring& status);

	std::thread m_thread;
	std::atomic<bool> m_stop{ false };
	std::atomic<bool> m_running{ false };

	std::mutex m_deviceLock;  // guards the microphone and noise reduction settings
	std::wstring m_deviceId;
	NoiseReduction::Method m_noiseMethod = NoiseReduction::Method::Off;
	NoiseReduction::Strength m_noiseStrength = NoiseReduction::Strength::Medium;
	std::atomic<bool> m_inputChanged{ false };

	std::mutex m_phraseLock;
	std::vector<std::wstring> m_phrases;
	std::atomic<bool> m_phrasesChanged{ false };
};