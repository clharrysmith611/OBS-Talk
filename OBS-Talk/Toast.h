// Toast.h : View > Toast Successful Commands. After a speech command succeeds in OBS, a short message in
// large text (a "toast", as on Android), e.g. a check mark and "Recording Started", pops up in the middle of the screen
// with a beep and closes by itself after kDurationMs (or when clicked). It never takes the keyboard focus.
//
// The setting is kept in %APPDATA%\OBS-Talk\Settings.json ("toast" section). OBS-Talk.cpp remembers the
// requestId of every obs-request sent by a CLIPS rule and calls Show when OBS reports that it succeeded.
// UI thread only.

#pragma once

#include <windows.h>
#include <string>

namespace Toast
{
	constexpr UINT kDurationMs = 2000;

	// Whether successful commands are toasted (the View menu check box); read from Settings.json on first use.
	bool IsEnabled();
	// Changes the setting and saves it; returns false when it could not be saved (it still applies until exit).
	bool SetEnabled(bool enabled);

	// The short toast text for an OBS request sent by a command, e.g. a check mark and "Recording Started" for
	// StartRecord, "Scene: Game" for SetCurrentProgramScene or "Muted: Mic/Aux" for SetInputMute. Add the text of new
	// request types here.
	std::wstring CommandText(const std::string& requestType, const std::string& jsonData);

	// Shows 'text' (keep it to a few words) for kDurationMs with a beep, replacing a toast that is still showing.
	void Show(const std::wstring& text);
	// Closes the toast and frees its resources. Call when the main window is destroyed.
	void Shutdown();
}
