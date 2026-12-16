#pragma once

#include <windows.h>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "ObsWebSocket.h"

// Spoken names for OBS scenes and sources: the Settings > Spoken Names window and its settings.
// The window lists the scenes in OBS as a tree: each scene can be expanded to show its sources. Next to every scene
// and source is a box where the user types the name(s) they will say to refer to it in voice commands, separated by
// commas (e.g. "opening scene, first scene"). A scene or source without spoken names uses its OBS name. A source in
// several scenes has the same spoken names in each. The names are kept in %APPDATA%\OBS-Talk\Settings.json
// ("scenes" and "sources" sections), matched by UUID (so they survive renaming in OBS) or by name.
// Every function must be called on the UI thread.
namespace SceneNames
{
	using Scene = ObsWebSocket::SceneInfo;
	using Source = ObsWebSocket::SceneSource;

	// The spoken names for an OBS scene: the user's names, or { sceneName } when there are none.
	std::vector<std::wstring> SpokenNames(const std::wstring& sceneName);
	// The spoken names for an OBS source (input or group): the user's names, or { sourceName } when there are none.
	std::vector<std::wstring> SourceSpokenNames(const std::wstring& sourceName);
	// The OBS scene name that a spoken name refers to (case and extra spaces are ignored), or "" if none.
	// Uses the scenes from the last scan of OBS, or only the saved names when OBS has not been scanned.
	std::wstring SceneForSpokenName(const std::wstring& spokenName);
	// The scenes from the last scan of OBS, in OBS's order (top first); empty before the first scan.
	const std::vector<Scene>& Scenes();
	// Short summary for the Status window, e.g. "2 scenes and 1 source have spoken names".
	std::wstring Summary();
	// A normalized phrase with its numbers from 0 to 99 in words, as the recognizer writes them: "mic 2" -> "mic two".
	std::wstring NumbersInWords(const std::wstring& phrase);

	// Sends the GetSceneList request to OBS; returns false when not connected.
	void SetSceneListRequester(std::function<bool()> request);
	// The main window forwards the GetSceneList response, a GetSceneList failure and connection changes here.
	void OnSceneList(const std::vector<Scene>& scenes);
	void OnSceneListFailed(const std::wstring& error);
	void OnConnectionChanged(bool connected);
	// The main window forwards the sources of every scene (ObsWebSocket::OnSceneSources) here.
	void OnSceneSources(const std::map<std::wstring, std::vector<Source>>& sources);
	// Called when the spoken names of sources may have changed (saved, or the sources were read from OBS again),
	// so the audio source names given to the rules can be rebuilt.
	void SetOnSourceNamesChanged(std::function<void()> handler);

	// Opens (or brings forward) the Spoken Names window and scans OBS for its scenes and sources.
	void OpenWindow(HWND owner);
	// The Spoken Names window, or nullptr; for IsDialogMessage in the message loop.
	HWND Window();
	// Asks to save unsaved changes in the window; returns false if the user cancels closing the app.
	bool ConfirmClose();
	// Frees resources. Call when the main window is destroyed.
	void Shutdown();
}
