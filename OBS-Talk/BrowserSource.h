#pragma once

#include <windows.h>
#include <string>

#include "ObsWebSocket.h"

// The OBS-Talk browser: one OBS Browser source named "OBS-Talk Browser", opened and closed by voice ("OBS open browser",
// "OBS open google", "OBS close browser"). See "Browser Commands" in the help and ADDING-COMMANDS.md.
//
// - Open adds it to the current program scene as the top source, showing https://www.google.com at the size of the OBS
//   canvas (Settings > Video > Base (Canvas) Resolution), fitted to the canvas, with custom CSS that keeps the page
//   scrollable but hides its scroll bars (kCss in BrowserSource.cpp). Then it opens OBS's Interact window for it, so
//   the page can be used with the mouse and keyboard.
// - Only one is open at a time: when it already exists (in any scene), Open does not add another; it only opens its
//   Interact window again. Close removes it from OBS (every scene), which also closes its Interact window.
//
// The rules call (app-action "open-browser") and (app-action "close-browser"), which call Open and Close. The result
// is reported later in the Browser rows of the Status window, the log and a toast.
// Every function must be called on the UI thread, except PostInputChanged.
namespace BrowserSource
{
	// Posted to the main window with a heap-allocated std::function<void()> in lParam; pass lParam to RunPosted.
	constexpr UINT WM_APP_BROWSER_TASK = WM_APP + 18;

	// 'window' is the main window, which receives WM_APP_BROWSER_TASK.
	void Initialize(HWND window, ObsWebSocket& obs);
	void Shutdown();
	// Runs (and frees) the task of a WM_APP_BROWSER_TASK message.
	void RunPosted(LPARAM lParam);

	// Checks whether the browser is open when OBS connects; forgets work in progress when it disconnects.
	void OnConnectionChanged(bool connected);
	// An input was created, removed or renamed in OBS (ObsWebSocket::OnInputChanged; newName is set for a rename only).
	// May be called on any thread.
	void PostInputChanged(const std::string& eventType, const std::wstring& inputName, const std::wstring& newName);

	// Starts opening the browser and returns true, or returns false when it cannot be started (not connected to OBS, or
	// the browser is already being opened or closed).
	bool Open();
	// Starts closing the browser and returns true, or returns false when it cannot be started (as for Open).
	bool Close();
}
