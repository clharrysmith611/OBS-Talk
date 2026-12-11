// SpeechRecognizer.h : Speech-to-text with the speech recognizer built into Windows (SAPI 5 in-process
// recognizer, dictation on the selected or default microphone). Fully offline; no UI.
//
// The microphone is always opened in shared mode (waveIn through the Windows audio engine), so OBS
// and other apps can use it at the same time.
//
// Recognition runs on its own background thread and does not depend on window focus, so it keeps
// listening while another program (e.g. OBS) is in the foreground. This is not the WinRT
// Windows.Media.SpeechRecognition API, which does not run in the background.
// Callbacks are invoked on that background thread; marshal to the UI thread (e.g. PostMessage).
// Do not call Start or Stop from a callback.

#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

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

private:
	void Run();
	void Listen(std::wstring& error);
	void WaitMs(int ms);
	void ReportStatus(const std::wstring& status);

	std::thread m_thread;
	std::atomic<bool> m_stop{ false };
	std::atomic<bool> m_running{ false };

	std::mutex m_deviceLock;
	std::wstring m_deviceId;
	std::atomic<bool> m_deviceChanged{ false };
};