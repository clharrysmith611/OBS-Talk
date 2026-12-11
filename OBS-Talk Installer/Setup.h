// Setup.h : installs, registers and uninstalls OBS-Talk for the current user.
//
// Install folder (default %APPDATA%\OBS-Talk, which is also OBS-Talk's own data folder):
//   OBS-Talk.exe             the app (later replaced in place by OBS-Talk's own updater)
//   OBS-Talk Uninstall.exe   a copy of this installer; run with /uninstall [/quiet]
// Registry (HKEY_CURRENT_USER, so no administrator rights are needed):
//   Software\Microsoft\Windows\CurrentVersion\Uninstall\OBS-Talk    Settings > Apps entry
//   Software\Microsoft\Windows\CurrentVersion\App Paths\OBS-Talk.exe  lets Win+R "OBS-Talk" start it
//   Software\Microsoft\Windows\CurrentVersion\Run, value "OBS-Talk"   optional start at sign-in
// Shortcuts: "OBS-Talk.lnk" on the desktop and in the Start menu (optional).
//
// Functions that touch shortcuts need COM initialized on the calling thread.

#pragma once

#include <windows.h>
#include <string>

namespace Setup
{
	constexpr wchar_t kExeName[] = L"OBS-Talk.exe";
	constexpr wchar_t kUninstallerName[] = L"OBS-Talk Uninstall.exe";

	struct Options
	{
		std::wstring folder;            // full path, no trailing backslash
		bool desktopShortcut = true;
		bool startMenuShortcut = true;
		bool runAtSignIn = false;
		std::wstring previousFolder;    // an existing install elsewhere to remove after installing (or "")
	};

	struct ExistingInstall
	{
		bool found = false;
		std::wstring folder;
		std::wstring version;           // from OBS-Talk.exe's version resource
		bool desktopShortcut = false;
		bool startMenuShortcut = false;
		bool runAtSignIn = false;
	};

	// %APPDATA%\OBS-Talk: OBS-Talk's settings, rules and log.
	std::wstring DataFolder();
	std::wstring DefaultInstallFolder();
	std::wstring Join(const std::wstring& folder, const std::wstring& name);
	std::wstring ExePath(const std::wstring& folder);
	std::wstring UninstallerPath(const std::wstring& folder);
	// Full path of this program.
	std::wstring SelfPath();
	bool SamePath(const std::wstring& a, const std::wstring& b);

	ExistingInstall FindExistingInstall();

	// Expands environment variables and turns 'input' into a full path without a trailing backslash.
	// Returns false with a user-readable 'error' if it cannot be used as the install folder.
	bool NormalizeFolder(const std::wstring& input, std::wstring& folder, std::wstring& error);
	// Creates the folder (with its parents) and checks that files can be written in it.
	DWORD PrepareFolder(const std::wstring& folder);
	// True if OBS-Talk.exe from 'folder' is running.
	bool IsAppRunning(const std::wstring& folder);

	// Moves the verified download to OBS-Talk.exe and copies this program in as the uninstaller.
	DWORD InstallFiles(const std::wstring& download, const std::wstring& folder);
	// Creates or removes the desktop and Start menu shortcuts according to 'options'.
	HRESULT UpdateShortcuts(const Options& options);
	// Writes the Settings > Apps entry, App Paths and the optional start-at-sign-in value.
	DWORD Register(const Options& options, const std::wstring& version);
	// Deletes OBS-Talk.exe and the uninstaller (unless it is this program) and the folder if empty.
	void RemoveProgramFiles(const std::wstring& folder);

	// Removes everything Register / UpdateShortcuts / InstallFiles created; with 'removeUserData'
	// also OBS-Talk's settings, rules and logs (DataFolder()).
	void Uninstall(const std::wstring& folder, bool removeUserData);
	// After this program exits, deletes it and removes 'folder' if it is then empty.
	void DeleteSelfAfterExit(const std::wstring& folder);
}
