// Setup.cpp : installs, registers and uninstalls OBS-Talk for the current user (see Setup.h).

#include "framework.h"
#include "Setup.h"
#include "Log.h"
#include "Version.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <cwctype>
#include <filesystem>
#include <vector>

#pragma comment(lib, "version.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\OBS-Talk";
	constexpr wchar_t kAppPathsKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\OBS-Talk.exe";
	constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
	constexpr wchar_t kRunValue[] = L"OBS-Talk";
	constexpr wchar_t kShortcutName[] = L"OBS-Talk.lnk";
	// Keeps every installed file path well under MAX_PATH, which OBS-Talk and older shell APIs use.
	constexpr size_t kMaxFolderLength = 200;

	std::wstring FromUtf8(const char* s)
	{
		const int len = (int)strlen(s);
		if (!len) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s, len, nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s, len, w.data(), n);
		return w;
	}

	std::wstring KnownFolder(REFKNOWNFOLDERID id)
	{
		PWSTR path = nullptr;
		std::wstring result;
		HRESULT hr = SHGetKnownFolderPath(id, 0, nullptr, &path);
		if (SUCCEEDED(hr) && path)
			result = path;
		else
			LOG_ERROR(L"SHGetKnownFolderPath failed: " + Log::HResult(hr));
		if (path) CoTaskMemFree(path);
		return result;
	}

	std::wstring RepositoryUrl()
	{
		return L"https://github.com/" + FromUtf8(OBSTALK_GITHUB_OWNER) + L"/" + FromUtf8(OBSTALK_GITHUB_REPO);
	}

	bool FileExists(const std::wstring& path)
	{
		const DWORD attrs = GetFileAttributesW(path.c_str());
		return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
	}

	ULONGLONG FileSize(const std::wstring& path)
	{
		WIN32_FILE_ATTRIBUTE_DATA data;
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
			return 0;
		return ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
	}

	std::wstring FileVersion(const std::wstring& path)
	{
		DWORD handle = 0;
		const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
		if (!size)
			return {};
		std::vector<BYTE> data(size);
		VS_FIXEDFILEINFO* info = nullptr;
		UINT len = 0;
		if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
			!VerQueryValueW(data.data(), L"\\", (void**)&info, &len) || !info || len < sizeof(*info))
			return {};
		return std::to_wstring(HIWORD(info->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(info->dwFileVersionMS)) +
			L"." + std::to_wstring(HIWORD(info->dwFileVersionLS));
	}

	std::wstring ReadRegString(const wchar_t* key, const wchar_t* value)
	{
		DWORD bytes = 0;
		if (RegGetValueW(HKEY_CURRENT_USER, key, value, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes < sizeof(wchar_t))
			return {};
		std::wstring text(bytes / sizeof(wchar_t), L'\0');
		if (RegGetValueW(HKEY_CURRENT_USER, key, value, RRF_RT_REG_SZ, nullptr, text.data(), &bytes) != ERROR_SUCCESS)
			return {};
		text.resize(wcslen(text.c_str()));
		return text;
	}

	DWORD SetString(HKEY key, const wchar_t* name, const std::wstring& value)
	{
		return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
	}

	DWORD SetDword(HKEY key, const wchar_t* name, DWORD value)
	{
		return RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&value, sizeof(value));
	}

	std::wstring DesktopShortcut()
	{
		const std::wstring folder = KnownFolder(FOLDERID_Desktop);
		return folder.empty() ? folder : Setup::Join(folder, kShortcutName);
	}

	std::wstring StartMenuShortcut()
	{
		const std::wstring folder = KnownFolder(FOLDERID_Programs);
		return folder.empty() ? folder : Setup::Join(folder, kShortcutName);
	}

	std::wstring ShortcutTarget(const std::wstring& lnk)
	{
		if (lnk.empty() || !FileExists(lnk))
			return {};
		ComPtr<IShellLinkW> link;
		ComPtr<IPersistFile> file;
		wchar_t target[MAX_PATH] = {};
		if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
			FAILED(link.As(&file)) || FAILED(file->Load(lnk.c_str(), STGM_READ)) ||
			FAILED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)))
			return {};
		return target;
	}

	bool IsOurShortcut(const std::wstring& lnk, const std::wstring& exe)
	{
		const std::wstring target = ShortcutTarget(lnk);
		return !target.empty() && Setup::SamePath(target, exe);
	}

	HRESULT CreateShortcut(const std::wstring& lnk, const std::wstring& exe, const std::wstring& folder)
	{
		if (lnk.empty())
			return E_FAIL;
		ComPtr<IShellLinkW> link;
		ComPtr<IPersistFile> file;
		HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
		if (SUCCEEDED(hr)) hr = link->SetPath(exe.c_str());
		if (SUCCEEDED(hr)) hr = link->SetWorkingDirectory(folder.c_str());
		if (SUCCEEDED(hr)) hr = link->SetDescription(L"OBS-Talk");
		if (SUCCEEDED(hr)) hr = link->SetIconLocation(exe.c_str(), 0);
		if (SUCCEEDED(hr)) hr = link.As(&file);
		if (SUCCEEDED(hr)) hr = file->Save(lnk.c_str(), TRUE);
		if (SUCCEEDED(hr))
			LOG_INFO(L"Created the shortcut " + lnk + L" -> " + exe);
		else
			LOG_ERROR(L"Could not create the shortcut " + lnk + L": " + Log::HResult(hr));
		return hr;
	}

	void RemoveShortcutIfOurs(const std::wstring& lnk, const std::wstring& exe)
	{
		if (!IsOurShortcut(lnk, exe))
			return;
		if (DeleteFileW(lnk.c_str()))
			LOG_INFO(L"Removed the shortcut " + lnk);
		else
			LOG_WARN(L"Could not remove the shortcut " + lnk + L": " + Log::Win32Error(GetLastError()));
	}

	void DeleteIfExists(const std::wstring& path)
	{
		if (DeleteFileW(path.c_str()))
			LOG_INFO(L"Deleted " + path);
		else if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
			LOG_WARN(L"Could not delete " + path + L": " + Log::Win32Error(GetLastError()));
	}

	void RemoveFolderIfEmpty(const std::wstring& folder)
	{
		if (RemoveDirectoryW(folder.c_str()))
			LOG_INFO(L"Removed the empty folder " + folder);
		else
			LOG_DEBUG(L"Kept the folder " + folder + L": " + Log::Win32Error(GetLastError()));
	}

	void DeleteRegistryTree(const wchar_t* key)
	{
		const LSTATUS e = RegDeleteTreeW(HKEY_CURRENT_USER, key);
		if (e == ERROR_SUCCESS)
			LOG_INFO(L"Removed HKCU\\" + std::wstring(key));
		else if (e != ERROR_FILE_NOT_FOUND)
			LOG_WARN(L"Could not remove HKCU\\" + std::wstring(key) + L": " + Log::Win32Error(e));
	}

	void DeleteRunValue()
	{
		const LSTATUS e = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
		if (e == ERROR_SUCCESS)
			LOG_INFO(L"OBS-Talk no longer starts at sign-in");
		else if (e != ERROR_FILE_NOT_FOUND)
			LOG_WARN(L"Could not remove the start-at-sign-in value: " + Log::Win32Error(e));
	}
}

namespace Setup
{
	std::wstring DataFolder()
	{
		const std::wstring appData = KnownFolder(FOLDERID_RoamingAppData);
		return appData.empty() ? appData : Join(appData, L"OBS-Talk");
	}

	std::wstring DefaultInstallFolder()
	{
		return DataFolder();
	}

	std::wstring Join(const std::wstring& folder, const std::wstring& name)
	{
		if (!folder.empty() && folder.back() == L'\\')
			return folder + name;
		return folder + L"\\" + name;
	}

	std::wstring ExePath(const std::wstring& folder) { return Join(folder, kExeName); }
	std::wstring UninstallerPath(const std::wstring& folder) { return Join(folder, kUninstallerName); }

	std::wstring SelfPath()
	{
		std::wstring path(MAX_PATH, L'\0');
		for (;;)
		{
			DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
			if (n == 0)
			{
				LOG_ERROR(L"GetModuleFileNameW failed: " + Log::Win32Error(GetLastError()));
				return {};
			}
			if (n < path.size())
			{
				path.resize(n);
				return path;
			}
			path.resize(path.size() * 2);
		}
	}

	bool SamePath(const std::wstring& a, const std::wstring& b)
	{
		return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
	}

	ExistingInstall FindExistingInstall()
	{
		ExistingInstall existing;
		std::wstring folder = ReadRegString(kUninstallKey, L"InstallLocation");
		while (folder.size() > 3 && folder.back() == L'\\')
			folder.pop_back();
		if (folder.empty() || !FileExists(ExePath(folder)))
		{
			const std::wstring def = DefaultInstallFolder();
			folder = !def.empty() && FileExists(ExePath(def)) ? def : L"";
		}
		if (folder.empty())
		{
			LOG_INFO(L"OBS-Talk is not installed for this user");
			return existing;
		}

		const std::wstring exe = ExePath(folder);
		existing.found = true;
		existing.folder = folder;
		existing.version = FileVersion(exe);
		existing.desktopShortcut = IsOurShortcut(DesktopShortcut(), exe);
		existing.startMenuShortcut = IsOurShortcut(StartMenuShortcut(), exe);
		existing.runAtSignIn = !ReadRegString(kRunKey, kRunValue).empty();
		LOG_INFO(L"Found OBS-Talk " + (existing.version.empty() ? L"(unknown version)" : existing.version) + L" in " + folder +
			L" (desktop shortcut: " + (existing.desktopShortcut ? L"yes" : L"no") +
			L", Start menu: " + (existing.startMenuShortcut ? L"yes" : L"no") +
			L", start at sign-in: " + (existing.runAtSignIn ? L"yes" : L"no") + L")");
		return existing;
	}

	bool NormalizeFolder(const std::wstring& input, std::wstring& folder, std::wstring& error)
	{
		std::wstring text = input;
		const size_t first = text.find_first_not_of(L" \t");
		const size_t last = text.find_last_not_of(L" \t");
		text = first == std::wstring::npos ? L"" : text.substr(first, last - first + 1);
		if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
			text = text.substr(1, text.size() - 2);
		if (text.empty())
		{
			error = L"Enter the folder to install OBS-Talk in.";
			return false;
		}

		DWORD n = ExpandEnvironmentStringsW(text.c_str(), nullptr, 0);
		std::wstring expanded(n, L'\0');
		if (n == 0 || ExpandEnvironmentStringsW(text.c_str(), expanded.data(), n) == 0)
		{
			error = L"The folder name could not be read.";
			return false;
		}
		expanded.resize(wcslen(expanded.c_str()));

		const bool drivePath = expanded.size() >= 3 && iswalpha(expanded[0]) && expanded[1] == L':' &&
			(expanded[2] == L'\\' || expanded[2] == L'/');
		const bool uncPath = expanded.rfind(L"\\\\", 0) == 0;
		if (!drivePath && !uncPath)
		{
			error = L"Enter a full folder path, such as " + DefaultInstallFolder() + L".";
			return false;
		}
		for (size_t i = 0; i < expanded.size(); ++i)
		{
			const wchar_t c = expanded[i];
			if (c < 32 || wcschr(L"<>\"|?*", c) || (c == L':' && i != 1))
			{
				error = L"The folder name contains characters Windows does not allow (< > : \" | ? *).";
				return false;
			}
		}

		n = GetFullPathNameW(expanded.c_str(), 0, nullptr, nullptr);
		std::wstring full(n, L'\0');
		if (n == 0 || GetFullPathNameW(expanded.c_str(), n, full.data(), nullptr) == 0)
		{
			error = L"The folder name is not valid: " + Log::Win32Error(GetLastError());
			return false;
		}
		full.resize(wcslen(full.c_str()));
		while (full.size() > 3 && full.back() == L'\\')
			full.pop_back();

		if (full.size() > kMaxFolderLength)
		{
			error = L"The folder path is too long. Choose a folder with a path shorter than " +
				std::to_wstring(kMaxFolderLength) + L" characters.";
			return false;
		}
		const DWORD attrs = GetFileAttributesW(full.c_str());
		if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
		{
			error = full + L" is a file, not a folder.";
			return false;
		}
		folder = full;
		return true;
	}

	DWORD PrepareFolder(const std::wstring& folder)
	{
		const int result = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
		if (result == ERROR_SUCCESS)
			LOG_INFO(L"Created the folder " + folder);
		else if (result != ERROR_ALREADY_EXISTS && result != ERROR_FILE_EXISTS)
		{
			LOG_ERROR(L"Could not create the folder " + folder + L": " + Log::Win32Error(result));
			return (DWORD)result;
		}
		const DWORD attrs = GetFileAttributesW(folder.c_str());
		if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
		{
			LOG_ERROR(folder + L" is not a folder");
			return ERROR_DIRECTORY;
		}

		const std::wstring probe = Join(folder, L"OBS-Talk-write-test-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
		HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
			FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			const DWORD error = GetLastError();
			LOG_ERROR(L"Files cannot be written in " + folder + L": " + Log::Win32Error(error));
			return error;
		}
		CloseHandle(file);
		LOG_DEBUG(L"The folder " + folder + L" is writable");
		return ERROR_SUCCESS;
	}

	bool IsAppRunning(const std::wstring& folder)
	{
		const std::wstring exe = ExePath(folder);
		HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
		{
			LOG_WARN(L"CreateToolhelp32Snapshot failed: " + Log::Win32Error(GetLastError()));
			return false;
		}
		bool running = false;
		PROCESSENTRY32W entry = { sizeof(entry) };
		for (BOOL more = Process32FirstW(snapshot, &entry); more && !running; more = Process32NextW(snapshot, &entry))
		{
			if (_wcsicmp(entry.szExeFile, kExeName) != 0)
				continue;
			HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
			if (!process)
				continue;
			wchar_t path[MAX_PATH * 2];
			DWORD size = ARRAYSIZE(path);
			if (QueryFullProcessImageNameW(process, 0, path, &size) && SamePath(path, exe))
				running = true;
			CloseHandle(process);
		}
		CloseHandle(snapshot);
		if (running)
			LOG_INFO(exe + L" is running");
		return running;
	}

	DWORD InstallFiles(const std::wstring& download, const std::wstring& folder)
	{
		const std::wstring exe = ExePath(folder);
		if (!MoveFileExW(download.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			const DWORD error = GetLastError();
			LOG_ERROR(L"Could not move " + download + L" to " + exe + L": " + Log::Win32Error(error));
			DeleteFileW(download.c_str());
			return error;
		}
		LOG_INFO(L"Installed " + exe);
		DeleteIfExists(exe + L".old");   // left by OBS-Talk's own updater

		const std::wstring self = SelfPath();
		const std::wstring uninstaller = UninstallerPath(folder);
		if (!SamePath(self, uninstaller))
		{
			if (!CopyFileW(self.c_str(), uninstaller.c_str(), FALSE))
			{
				const DWORD error = GetLastError();
				LOG_ERROR(L"Could not copy " + self + L" to " + uninstaller + L": " + Log::Win32Error(error));
				return error;
			}
			LOG_INFO(L"Installed the uninstaller " + uninstaller);
		}
		return ERROR_SUCCESS;
	}

	HRESULT UpdateShortcuts(const Options& options)
	{
		const std::wstring exe = ExePath(options.folder);
		HRESULT result = S_OK;
		const struct { std::wstring lnk; bool wanted; } shortcuts[] = {
			{ DesktopShortcut(), options.desktopShortcut },
			{ StartMenuShortcut(), options.startMenuShortcut },
		};
		for (const auto& s : shortcuts)
		{
			if (s.wanted)
			{
				const HRESULT hr = CreateShortcut(s.lnk, exe, options.folder);
				if (FAILED(hr) && SUCCEEDED(result))
					result = hr;
			}
			else
				RemoveShortcutIfOurs(s.lnk, exe);
		}
		return result;
	}

	DWORD Register(const Options& options, const std::wstring& version)
	{
		const std::wstring exe = ExePath(options.folder);
		const std::wstring uninstaller = UninstallerPath(options.folder);
		DWORD firstError = ERROR_SUCCESS;
		auto check = [&](DWORD e, const wchar_t* what)
		{
			if (e != ERROR_SUCCESS)
			{
				LOG_ERROR(std::wstring(L"Could not write ") + what + L": " + Log::Win32Error(e));
				if (firstError == ERROR_SUCCESS)
					firstError = e;
			}
		};

		HKEY key = nullptr;
		DWORD e = RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
		check(e, L"the Settings > Apps entry");
		if (e == ERROR_SUCCESS)
		{
			SYSTEMTIME t;
			GetLocalTime(&t);
			wchar_t date[16];
			swprintf_s(date, L"%04u%02u%02u", t.wYear, t.wMonth, t.wDay);
			const DWORD sizeKb = (DWORD)((FileSize(exe) + FileSize(uninstaller) + 1023) / 1024);

			check(SetString(key, L"DisplayName", L"OBS-Talk"), L"DisplayName");
			check(SetString(key, L"DisplayVersion", version), L"DisplayVersion");
			check(SetString(key, L"Publisher", FromUtf8(OBSTALK_GITHUB_OWNER)), L"Publisher");
			check(SetString(key, L"DisplayIcon", exe + L",0"), L"DisplayIcon");
			check(SetString(key, L"InstallLocation", options.folder), L"InstallLocation");
			check(SetString(key, L"InstallDate", date), L"InstallDate");
			check(SetString(key, L"UninstallString", L"\"" + uninstaller + L"\" /uninstall"), L"UninstallString");
			check(SetString(key, L"QuietUninstallString", L"\"" + uninstaller + L"\" /uninstall /quiet"), L"QuietUninstallString");
			check(SetString(key, L"URLInfoAbout", RepositoryUrl()), L"URLInfoAbout");
			check(SetString(key, L"URLUpdateInfo", RepositoryUrl() + L"/releases"), L"URLUpdateInfo");
			check(SetDword(key, L"EstimatedSize", sizeKb), L"EstimatedSize");
			check(SetDword(key, L"NoModify", 1), L"NoModify");
			check(SetDword(key, L"NoRepair", 1), L"NoRepair");
			RegCloseKey(key);
			LOG_INFO(L"Registered OBS-Talk " + version + L" in Settings > Apps (HKCU\\" + std::wstring(kUninstallKey) + L")");
		}

		key = nullptr;
		e = RegCreateKeyExW(HKEY_CURRENT_USER, kAppPathsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
		check(e, L"App Paths");
		if (e == ERROR_SUCCESS)
		{
			check(SetString(key, nullptr, exe), L"App Paths");
			check(SetString(key, L"Path", options.folder), L"App Paths Path");
			RegCloseKey(key);
			LOG_INFO(L"Registered App Paths\\OBS-Talk.exe -> " + exe);
		}

		if (options.runAtSignIn)
		{
			key = nullptr;
			e = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
			check(e, L"the start-at-sign-in setting");
			if (e == ERROR_SUCCESS)
			{
				check(SetString(key, kRunValue, L"\"" + exe + L"\""), L"the start-at-sign-in setting");
				RegCloseKey(key);
				LOG_INFO(L"OBS-Talk starts when the user signs in");
			}
		}
		else
			DeleteRunValue();

		SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
		return firstError;
	}

	void RemoveProgramFiles(const std::wstring& folder)
	{
		const std::wstring exe = ExePath(folder);
		DeleteIfExists(exe);
		DeleteIfExists(exe + L".old");
		DeleteIfExists(exe + L".download");
		const std::wstring uninstaller = UninstallerPath(folder);
		if (!SamePath(uninstaller, SelfPath()))
			DeleteIfExists(uninstaller);
		RemoveFolderIfEmpty(folder);
	}

	void Uninstall(const std::wstring& folder, bool removeUserData)
	{
		LOG_INFO(L"Uninstalling OBS-Talk from " + folder + (removeUserData ? L" and deleting its settings, rules and logs" : L""));
		const std::wstring exe = ExePath(folder);
		RemoveShortcutIfOurs(DesktopShortcut(), exe);
		RemoveShortcutIfOurs(StartMenuShortcut(), exe);
		DeleteRegistryTree(kUninstallKey);
		DeleteRegistryTree(kAppPathsKey);
		DeleteRunValue();
		RemoveProgramFiles(folder);

		if (removeUserData)
		{
			const std::wstring data = DataFolder();
			if (!data.empty() && GetFileAttributesW(data.c_str()) != INVALID_FILE_ATTRIBUTES)
			{
				// Entry by entry: this program may be running from the same folder and is removed after exit.
				const std::wstring self = SelfPath();
				bool complete = true;
				std::error_code ec;
				std::vector<std::filesystem::path> entries;
				for (std::filesystem::directory_iterator it(data, ec), end; !ec && it != end; it.increment(ec))
					entries.push_back(it->path());
				for (const auto& entry : entries)
				{
					if (SamePath(entry.wstring(), self))
						continue;
					std::error_code removeError;
					std::filesystem::remove_all(entry, removeError);
					if (removeError)
					{
						complete = false;
						LOG_WARN(L"Could not delete " + entry.wstring() + L": " + Log::Win32Error((DWORD)removeError.value()));
					}
				}
				RemoveFolderIfEmpty(data);
				if (ec)
					LOG_WARN(L"Could not list " + data + L": " + Log::Win32Error((DWORD)ec.value()));
				else if (complete)
					LOG_INFO(L"Deleted OBS-Talk's settings, rules and logs in " + data);
			}
		}
		SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
	}

	void DeleteSelfAfterExit(const std::wstring& folder)
	{
		const std::wstring self = SelfPath();
		// cmd.exe would expand %...% inside these paths.
		if (self.empty() || self.find(L'%') != std::wstring::npos || folder.find(L'%') != std::wstring::npos)
		{
			LOG_WARN(L"Cannot remove " + self + L" after exit; it is left in place");
			return;
		}
		wchar_t system[MAX_PATH];
		const UINT n = GetSystemDirectoryW(system, MAX_PATH);
		if (n == 0 || n >= MAX_PATH)
		{
			LOG_WARN(L"GetSystemDirectoryW failed: " + Log::Win32Error(GetLastError()));
			return;
		}
		const std::wstring cmd = Join(system, L"cmd.exe");
		// ping waits about two seconds so this process has exited before del runs.
		std::wstring commandLine = L"\"" + cmd + L"\" /d /c ping -n 3 127.0.0.1 >nul & del /f /q \"" + self +
			L"\" & rmdir \"" + folder + L"\"";

		STARTUPINFOW si = { sizeof(si) };
		PROCESS_INFORMATION pi = {};
		if (!CreateProcessW(cmd.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
			nullptr, system, &si, &pi))
		{
			LOG_WARN(L"Could not schedule the removal of " + self + L": " + Log::Win32Error(GetLastError()));
			return;
		}
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		LOG_INFO(L"Scheduled the removal of " + self + L" and the folder " + folder + L" (if empty)");
	}
}
