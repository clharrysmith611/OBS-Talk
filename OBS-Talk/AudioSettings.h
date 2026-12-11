#pragma once

#include <windows.h>
#include <string>

// Microphone selection window and setting. The chosen audio input device is kept in
// %APPDATA%\OBS-Talk\Settings.json ("audio" section). OBS-Talk always opens the microphone in
// shared mode, so OBS and other apps can use it at the same time.
// Every function must be called on the UI thread.
namespace AudioSettings
{
	// Endpoint ID (IMMDevice::GetId) of the selected microphone; empty means the Windows default
	// recording device. Pass it to SpeechRecognizer::SetInputDevice.
	std::wstring InputDeviceId();

	// Opens (or brings forward) the microphone window.
	void OpenWindow(HWND owner);
	// The microphone window, or nullptr; for IsDialogMessage in the message loop.
	HWND Window();
	// Frees resources. Call when the main window is destroyed.
	void Shutdown();
}
