#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

#include "ObsWebSocket.h"

// Spoken names for OBS scenes: the Scenes > Name Scenes window and its setting.
// The window lists the scenes in OBS with a box next to each one where the user types the name(s) they will
// say to refer to that scene in voice commands, separated by commas (e.g. "opening scene, first scene").
// A scene without spoken names uses its OBS name. The names are kept in %APPDATA%\OBS-Talk\Settings.json
// ("scenes" section), matched to a scene by its UUID (so they survive renaming in OBS) or by its name.
// Every function must be called on the UI thread.
namespace SceneNames
{
	using Scene = ObsWebSocket::SceneInfo;

	// The spoken names for an OBS scene: the user's names, or { sceneName } when there are none.
	std::vector<std::wstring> SpokenNames(const std::wstring& sceneName);
	// The OBS scene name that a spoken name refers to (case and extra spaces are ignored), or "" if none.
	// Uses the scenes from the last scan of OBS, or only the saved names when OBS has not been scanned.
	std::wstring SceneForSpokenName(const std::wstring& spokenName);
	// The scenes from the last scan of OBS, in OBS's order (top first); empty before the first scan.
	const std::vector<Scene>& Scenes();
	// Short summary for the Status window, e.g. "2 scene(s) have spoken names".
	std::wstring Summary();
	// A normalized phrase with its numbers from 0 to 99 in words, as the recognizer writes them: "mic 2" -> "mic two".
	std::wstring NumbersInWords(const std::wstring& phrase);

	// Sends the GetSceneList request to OBS; returns false when not connected.
	void SetSceneListRequester(std::function<bool()> request);
	// The main window forwards the GetSceneList response, a GetSceneList failure and connection changes here.
	void OnSceneList(const std::vector<Scene>& scenes);
	void OnSceneListFailed(const std::wstring& error);
	void OnConnectionChanged(bool connected);

	// Opens (or brings forward) the Name Scenes window and scans OBS for its scenes.
	void OpenWindow(HWND owner);
	// The Name Scenes window, or nullptr; for IsDialogMessage in the message loop.
	HWND Window();
	// Asks to save unsaved changes in the window; returns false if the user cancels closing the app.
	bool ConfirmClose();
	// Frees resources. Call when the main window is destroyed.
	void Shutdown();
}
