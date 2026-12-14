#pragma once

#include <windows.h>
#include <functional>
#include <string>

#include "NoiseReduction.h"

// Microphone selection window and settings: the audio input device and the noise reduction method, kept in
// %APPDATA%\OBS-Talk\Settings.json ("audio" section). OBS-Talk always opens the microphone in
// shared mode, so OBS and other apps can use it at the same time.
// Every function must be called on the UI thread.
namespace AudioSettings
{
	// Endpoint ID (IMMDevice::GetId) of the selected microphone; empty means the Windows default
	// recording device. Pass it to SpeechRecognizer::SetInputDevice.
	std::wstring InputDeviceId();
	// False until the user saves a microphone in the window (first run); the app then opens the window at startup.
	bool IsInputDeviceSaved();
	// Name of the selected microphone, or "Windows default recording device"; for status display.
	std::wstring InputDeviceName();
	// Called with the new InputDeviceId() after the user saves a microphone in the window.
	void SetOnInputDeviceChanged(std::function<void(const std::wstring& endpointId)> handler);

	// The saved noise reduction method (Off unless the user chose one) and its strength. Pass them to
	// SpeechRecognizer::SetNoiseReduction.
	NoiseReduction::Method NoiseReductionMethod();
	NoiseReduction::Strength NoiseReductionStrength();
	// Called after the user saves a different noise reduction method or strength in the window.
	void SetOnNoiseReductionChanged(std::function<void(NoiseReduction::Method, NoiseReduction::Strength)> handler);

	// Opens (or brings forward) the microphone window.
	void OpenWindow(HWND owner);
	// The microphone window, or nullptr; for IsDialogMessage in the message loop.
	HWND Window();
	// Frees resources. Call when the main window is destroyed.
	void Shutdown();
}
