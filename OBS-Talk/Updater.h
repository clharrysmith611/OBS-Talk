#pragma once

#include <windows.h>
#include <functional>
#include <string>

// Automatic updates from the GitHub releases of OBSTALK_GITHUB_OWNER/OBSTALK_GITHUB_REPO (Version.h).
//
// The latest release must have an "OBS-Talk.exe" asset and an "OBS-Talk.exe.sha256" asset (the
// release workflow uploads both). When a newer version is found it is installed without asking: a dialog in
// the middle of the screen says what is happening for 2 seconds, then the new exe is
// downloaded to %TEMP%, its SHA-256 is verified, and the running exe is replaced (renamed to
// OBS-Talk.exe.old, removed on the next start). If the install folder is not writable, the downloaded
// exe is started elevated with --apply-update to do the swap. OBS-Talk then restarts.
// Every function except HandleCommandLine must be called on the UI thread.
namespace Updater
{
	// Posted to the main window by the update check thread; pass it to OnMessage.
	constexpr UINT WM_APP_UPDATE_CHECKED = WM_APP + 10;

	// Call in wWinMain right after Logger::Initialize. Returns true when this process was started only
	// to install an update (--apply-update); then wWinMain must return 'exitCode' straight away.
	bool HandleCommandLine(int& exitCode);

	// Removes files left by a previous update and starts the automatic check (Release builds only).
	// onStartupCheckDone runs on the UI thread once the startup check is over and no update is being
	// downloaded or installed (no update, download cancelled, check/download/install failed; right away in
	// Debug builds). It does not run when an update was installed, because OBS-Talk then restarts.
	void Initialize(HWND mainWindow, std::function<void()> onStartupCheckDone);
	// Help > Check for Updates: checks now and always reports the result.
	void CheckNow();
	// Handles WM_APP_UPDATE_CHECKED.
	void OnMessage(WPARAM wParam, LPARAM lParam);
	// Stops a running check. Call when the main window is destroyed.
	void Shutdown();
	// Starts the updated exe if an update was installed. Call after the message loop ends.
	void RestartIfInstalled();
}
