// Updater.cpp : checks the GitHub releases of OBS-Talk for a newer version and installs it.
//
// GitHub API: https://docs.github.com/rest/releases/releases#get-the-latest-release
// The release workflow (.github/workflows/release.yml) uploads OBS-Talk.exe and OBS-Talk.exe.sha256.
//
// LOGGING: log every check, download, verification, install step and failure here (see the rules in
// Logger.h).

#include "framework.h"
#include "Updater.h"
#include "Version.h"
#include "Logger.h"
#include "ClipsEngine.h"
#include "third_party/nlohmann/json.hpp"

#include <winhttp.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comctl32.lib")

using nlohmann::json;

namespace
{
	constexpr char kExeAsset[] = "OBS-Talk.exe";
	constexpr char kHashAsset[] = "OBS-Talk.exe.sha256";
	constexpr wchar_t kApplyUpdateSwitch[] = L"--apply-update";
	constexpr wchar_t kDownloadPrefix[] = L"OBS-Talk-update-";
	constexpr size_t kMaxApiResponse = 4 * 1024 * 1024;
	constexpr ULONGLONG kMaxDownload = 256ull * 1024 * 1024;
	// The update dialog says what is happening for this long before the download (about a second) starts.
	constexpr DWORD kStartDelayMs = 2000;

	struct ReleaseInfo
	{
		bool ok = false;            // the check completed (even when there is no update)
		bool newer = false;         // the latest release is newer than this build
		std::wstring error;         // why the check failed
		std::wstring version;       // latest release version without the leading "v"
		std::wstring notes;         // release notes (Markdown)
		std::wstring pageUrl;       // release page on github.com
		std::wstring exeUrl;        // OBS-Talk.exe download
		ULONGLONG exeSize = 0;
		std::string sha256;         // expected SHA-256 of OBS-Talk.exe, lowercase hex
	};

	struct DownloadState
	{
		std::atomic<ULONGLONG> received{ 0 };
		std::atomic<ULONGLONG> total{ 0 };
		std::atomic<bool> started{ false };   // the start delay is over and the download is running
		std::atomic<bool> done{ false };
		bool ok = false;            // written by the download thread before 'done' is set
		std::wstring error;
		std::wstring versions;      // UI thread only: "Updating from version A to version B."
		bool closing = false;       // UI thread only
	};

	HWND g_hWnd = nullptr;
	std::thread g_thread;                 // startup cleanup / update check / download
	std::atomic<bool> g_cancel{ false };
	std::mutex g_requestLock;
	HINTERNET g_request = nullptr;        // request in progress; CancelRequest closes it to abort
	bool g_checking = false;              // UI thread only
	bool g_reportNextResult = false;      // UI thread only: user asked while an automatic check ran
	bool g_installing = false;            // UI thread only
	std::wstring g_restartPath;           // UI thread only: updated exe to start on exit
	std::function<void()> g_onStartupCheckDone;   // UI thread only: cleared once called

	void FinishStartupCheck()
	{
		if (!g_onStartupCheckDone || !g_restartPath.empty())
			return;
		auto callback = std::move(g_onStartupCheckDone);
		g_onStartupCheckDone = nullptr;
		LOG_INFO(L"Startup update check finished and no update is being installed");
		callback();
	}

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
		return w;
	}

	std::wstring CurrentVersion() { return FromUtf8(OBSTALK_VERSION_STRING); }

	std::wstring WinHttpError(DWORD error)
	{
		wchar_t* buffer = nullptr;
		DWORD len = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE |
			FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			GetModuleHandleW(L"winhttp.dll"), error, 0, (LPWSTR)&buffer, 0, nullptr);
		std::wstring text = L"error " + std::to_wstring(error);
		if (len && buffer)
		{
			std::wstring msg(buffer, len);
			while (!msg.empty() && (msg.back() == L'\n' || msg.back() == L'\r' || msg.back() == L' '))
				msg.pop_back();
			text += L": " + msg;
		}
		if (buffer) LocalFree(buffer);
		return text;
	}

	std::wstring ExePath()
	{
		std::wstring path(MAX_PATH, L'\0');
		for (;;)
		{
			DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
			if (n == 0)
			{
				LOG_ERROR(L"GetModuleFileNameW failed: " + Logger::Win32Error(GetLastError()));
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

	std::wstring TempFolder()
	{
		wchar_t temp[MAX_PATH + 1] = {};
		DWORD n = GetTempPathW(MAX_PATH + 1, temp);
		if (n == 0 || n > MAX_PATH)
		{
			LOG_ERROR(L"GetTempPathW failed: " + Logger::Win32Error(GetLastError()));
			return {};
		}
		return temp;
	}

	// "v1.2.3" or "1.2.3-beta" -> {1, 2, 3}; empty when the text does not start with a version.
	std::vector<int> ParseVersion(std::wstring text)
	{
		if (!text.empty() && (text[0] == L'v' || text[0] == L'V'))
			text.erase(0, 1);
		std::vector<int> parts;
		int value = 0;
		bool digits = false;
		for (wchar_t c : text)
		{
			if (c >= L'0' && c <= L'9')
			{
				value = value * 10 + (c - L'0');
				digits = true;
				if (value > 1000000) return {};
			}
			else if (c == L'.')
			{
				if (!digits) return {};
				parts.push_back(value);
				value = 0;
				digits = false;
			}
			else
				break;
		}
		if (!digits) return {};
		parts.push_back(value);
		return parts;
	}

	bool IsNewer(const std::vector<int>& candidate, const std::vector<int>& current)
	{
		const size_t n = (std::max)(candidate.size(), current.size());
		for (size_t i = 0; i < n; ++i)
		{
			const int a = i < candidate.size() ? candidate[i] : 0;
			const int b = i < current.size() ? current[i] : 0;
			if (a != b) return a > b;
		}
		return false;
	}

	class InternetHandle
	{
	public:
		explicit InternetHandle(HINTERNET h = nullptr) : m_h(h) {}
		~InternetHandle() { if (m_h) WinHttpCloseHandle(m_h); }
		InternetHandle(const InternetHandle&) = delete;
		InternetHandle& operator=(const InternetHandle&) = delete;
		HINTERNET get() const { return m_h; }
		void release() { m_h = nullptr; }
	private:
		HINTERNET m_h;
	};

	// Closes the request in progress (if any) so a blocked WinHTTP call returns straight away.
	void CancelRequest()
	{
		std::lock_guard<std::mutex> lock(g_requestLock);
		if (g_request)
		{
			LOG_DEBUG(L"Aborting the update request in progress");
			WinHttpCloseHandle(g_request);
			g_request = nullptr;
		}
	}

	// HTTPS GET; onData receives the body in chunks along with the Content-Length (0 if unknown) and
	// returns false (after setting 'error') to stop. 'status' is the HTTP status (0 if none).
	bool HttpGet(const std::wstring& url, const wchar_t* accept, DWORD& status, std::wstring& error,
				 const std::function<bool(const char*, DWORD, ULONGLONG)>& onData)
	{
		status = 0;
		std::wstring host(url.size() + 1, L'\0'), path(url.size() + 1, L'\0'), extra(url.size() + 1, L'\0');
		URL_COMPONENTS uc = { sizeof(uc) };
		uc.lpszHostName = host.data();   uc.dwHostNameLength = (DWORD)host.size();
		uc.lpszUrlPath = path.data();    uc.dwUrlPathLength = (DWORD)path.size();
		uc.lpszExtraInfo = extra.data(); uc.dwExtraInfoLength = (DWORD)extra.size();
		if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc))
		{
			error = L"Invalid address " + url + L" (" + WinHttpError(GetLastError()) + L")";
			return false;
		}
		host.resize(uc.dwHostNameLength);
		path.resize(uc.dwUrlPathLength);
		extra.resize(uc.dwExtraInfoLength);
		if (uc.nScheme != INTERNET_SCHEME_HTTPS)
		{
			error = L"Refusing to download over plain HTTP: " + url;
			return false;
		}

		const std::wstring agent = L"OBS-Talk/" + CurrentVersion();
		InternetHandle session(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
		if (!session.get())
		{
			error = L"WinHttpOpen failed: " + WinHttpError(GetLastError());
			return false;
		}
		WinHttpSetTimeouts(session.get(), 15000, 15000, 30000, 30000);

		InternetHandle connection(WinHttpConnect(session.get(), host.c_str(), uc.nPort, 0));
		if (!connection.get())
		{
			error = L"Could not connect to " + host + L": " + WinHttpError(GetLastError());
			return false;
		}

		const std::wstring object = path + extra;
		InternetHandle request(WinHttpOpenRequest(connection.get(), L"GET", object.c_str(), nullptr,
			WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
		if (!request.get())
		{
			error = L"WinHttpOpenRequest failed for " + url + L": " + WinHttpError(GetLastError());
			return false;
		}

		{
			std::lock_guard<std::mutex> lock(g_requestLock);
			if (g_cancel)
			{
				error = L"Cancelled";
				return false;
			}
			g_request = request.get();
		}
		// Runs before 'request' is destroyed: if CancelRequest already closed the handle, do not close it again.
		struct Unregister
		{
			InternetHandle& request;
			~Unregister()
			{
				std::lock_guard<std::mutex> lock(g_requestLock);
				if (g_request == request.get())
					g_request = nullptr;
				else
					request.release();
			}
		} unregister{ request };

		const std::wstring headers = std::wstring(L"Accept: ") + accept + L"\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
		if (!WinHttpSendRequest(request.get(), headers.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
			!WinHttpReceiveResponse(request.get(), nullptr))
		{
			error = g_cancel ? L"Cancelled" : L"Could not reach " + host + L": " + WinHttpError(GetLastError());
			return false;
		}

		DWORD size = sizeof(status);
		if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
		{
			error = L"Could not read the HTTP status from " + host + L": " + WinHttpError(GetLastError());
			return false;
		}
		if (status != 200)
		{
			error = L"HTTP status " + std::to_wstring(status) + L" from " + url;
			return false;
		}

		ULONGLONG total = 0;
		size = sizeof(total);
		if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64,
			WINHTTP_HEADER_NAME_BY_INDEX, &total, &size, WINHTTP_NO_HEADER_INDEX))
			total = 0;

		std::vector<char> buffer(64 * 1024);
		for (;;)
		{
			if (g_cancel)
			{
				error = L"Cancelled";
				return false;
			}
			DWORD read = 0;
			if (!WinHttpReadData(request.get(), buffer.data(), (DWORD)buffer.size(), &read))
			{
				error = g_cancel ? L"Cancelled" : L"Download from " + host + L" failed: " + WinHttpError(GetLastError());
				return false;
			}
			if (read == 0)
				return true;
			if (!onData(buffer.data(), read, total))
				return false;
		}
	}

	bool HttpGetText(const std::wstring& url, const wchar_t* accept, std::string& body, DWORD& status, std::wstring& error)
	{
		body.clear();
		return HttpGet(url, accept, status, error, [&](const char* data, DWORD size, ULONGLONG)
		{
			if (body.size() + size > kMaxApiResponse)
			{
				error = L"The response from " + url + L" is too large";
				return false;
			}
			body.append(data, size);
			return true;
		});
	}

	class Sha256
	{
	public:
		Sha256()
		{
			m_ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&m_alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
				   BCRYPT_SUCCESS(BCryptCreateHash(m_alg, &m_hash, nullptr, 0, nullptr, 0, 0));
		}
		~Sha256()
		{
			if (m_hash) BCryptDestroyHash(m_hash);
			if (m_alg) BCryptCloseAlgorithmProvider(m_alg, 0);
		}
		Sha256(const Sha256&) = delete;
		Sha256& operator=(const Sha256&) = delete;

		bool Add(const char* data, DWORD size)
		{
			return m_ok && BCRYPT_SUCCESS(BCryptHashData(m_hash, (PUCHAR)data, size, 0));
		}
		// Lowercase hex digest, or "" on failure.
		std::string Finish()
		{
			UCHAR digest[32];
			if (!m_ok || !BCRYPT_SUCCESS(BCryptFinishHash(m_hash, digest, sizeof(digest), 0)))
				return {};
			std::string hex;
			char byte[3];
			for (UCHAR b : digest)
			{
				sprintf_s(byte, "%02x", b);
				hex += byte;
			}
			return hex;
		}
	private:
		BCRYPT_ALG_HANDLE m_alg = nullptr;
		BCRYPT_HASH_HANDLE m_hash = nullptr;
		bool m_ok = false;
	};

	// First 64 hex digits of a "<hash>  <file>" line (sha256sum format) or a "sha256:<hash>" digest.
	std::string ParseSha256(std::string text)
	{
		if (text.rfind("sha256:", 0) == 0)
			text.erase(0, 7);
		size_t start = text.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
		if (start == std::string::npos || text.size() - start < 64)
			return {};
		std::string hex = text.substr(start, 64);
		for (char& c : hex)
		{
			if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
				return {};
		}
		if (text.size() > start + 64 && !isspace((unsigned char)text[start + 64]))
			return {};
		return hex;
	}

	std::string JsonString(const json& j, const char* key)
	{
		auto it = j.find(key);
		return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
	}

	ReleaseInfo CheckLatestRelease()
	{
		ReleaseInfo info;
		const std::wstring url = L"https://api.github.com/repos/" + FromUtf8(OBSTALK_GITHUB_OWNER) + L"/" +
			FromUtf8(OBSTALK_GITHUB_REPO) + L"/releases/latest";
		LOG_INFO(L"Checking for updates: " + url + L" (running version " + CurrentVersion() + L")");

		std::string body;
		DWORD status = 0;
		if (!HttpGetText(url, L"application/vnd.github+json", body, status, info.error))
		{
			if (status == 404)
			{
				LOG_INFO(L"No OBS-Talk release has been published on GitHub yet");
				info.ok = true;
				info.error.clear();
			}
			else if (status == 403 || status == 429)
				info.error = L"GitHub refused the update check (HTTP " + std::to_wstring(status) +
					L"); too many checks from this network. Try again in an hour.";
			return info;
		}

		std::string exeDigest, hashUrl;
		try
		{
			const json release = json::parse(body);
			const std::string tag = JsonString(release, "tag_name");
			info.version = FromUtf8(tag);
			if (!info.version.empty() && (info.version[0] == L'v' || info.version[0] == L'V'))
				info.version.erase(0, 1);
			info.notes = FromUtf8(JsonString(release, "body"));
			info.pageUrl = FromUtf8(JsonString(release, "html_url"));
			auto assets = release.find("assets");
			if (assets != release.end() && assets->is_array())
			{
				for (const json& asset : *assets)
				{
					const std::string name = JsonString(asset, "name");
					if (name == kExeAsset)
					{
						info.exeUrl = FromUtf8(JsonString(asset, "browser_download_url"));
						info.exeSize = asset.value("size", 0ull);
						exeDigest = JsonString(asset, "digest");
					}
					else if (name == kHashAsset)
						hashUrl = JsonString(asset, "browser_download_url");
				}
			}
		}
		catch (const std::exception& e)
		{
			info.error = L"The GitHub release information could not be read: " + FromUtf8(e.what());
			return info;
		}

		const std::vector<int> latest = ParseVersion(info.version);
		if (latest.empty())
		{
			info.error = L"The latest GitHub release has no version number in its tag (\"" + info.version + L"\")";
			return info;
		}
		info.newer = IsNewer(latest, ParseVersion(CurrentVersion()));
		LOG_INFO(L"Latest release on GitHub: " + info.version + (info.newer ? L" (newer)" : L" (not newer)"));
		if (!info.newer)
		{
			info.ok = true;
			return info;
		}

		if (info.exeUrl.empty())
		{
			info.error = L"Version " + info.version + L" on GitHub has no " + FromUtf8(kExeAsset) + L" download";
			return info;
		}

		// The published .sha256 file is preferred; GitHub's own asset digest is the fallback.
		if (!hashUrl.empty())
		{
			std::string hashText;
			std::wstring hashError;
			if (HttpGetText(FromUtf8(hashUrl), L"application/octet-stream", hashText, status, hashError))
				info.sha256 = ParseSha256(hashText);
			else
				LOG_WARN(L"Could not download " + FromUtf8(kHashAsset) + L": " + hashError);
			if (info.sha256.empty())
				LOG_WARN(L"The " + FromUtf8(kHashAsset) + L" file of version " + info.version + L" has no valid SHA-256");
		}
		if (info.sha256.empty())
			info.sha256 = ParseSha256(exeDigest);
		if (info.sha256.empty())
		{
			info.error = L"Version " + info.version + L" on GitHub has no SHA-256 checksum, so it cannot be verified";
			return info;
		}
		LOG_DEBUG(L"Expected SHA-256 of the new " + FromUtf8(kExeAsset) + L": " + FromUtf8(info.sha256));
		info.ok = true;
		return info;
	}

	// Removes OBS-Talk.exe.old and old downloads. The previous OBS-Talk may still be exiting after a
	// restart, so locked files are retried for a few seconds.
	void RemoveLeftoverFiles()
	{
		std::vector<std::wstring> files;
		const std::wstring exe = ExePath();
		if (!exe.empty() && GetFileAttributesW((exe + L".old").c_str()) != INVALID_FILE_ATTRIBUTES)
			files.push_back(exe + L".old");

		const std::wstring temp = TempFolder();
		if (!temp.empty())
		{
			WIN32_FIND_DATAW fd;
			HANDLE find = FindFirstFileW((temp + kDownloadPrefix + L"*.exe").c_str(), &fd);
			if (find != INVALID_HANDLE_VALUE)
			{
				do
					files.push_back(temp + fd.cFileName);
				while (FindNextFileW(find, &fd));
				FindClose(find);
			}
		}

		for (const std::wstring& file : files)
		{
			DWORD error = ERROR_SUCCESS;
			for (int attempt = 0; attempt < 20 && !g_cancel; ++attempt)
			{
				if (DeleteFileW(file.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND)
				{
					error = ERROR_SUCCESS;
					break;
				}
				error = GetLastError();
				if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)
					break;
				Sleep(500);
			}
			if (error == ERROR_SUCCESS)
				LOG_INFO(L"Removed the leftover update file " + file);
			else
				LOG_WARN(L"Could not remove the leftover update file " + file + L": " + Logger::Win32Error(error));
		}
	}

	void UpdateThread(HWND hWnd, bool check, bool interactive)
	{
		LOG_DEBUG(L"Update thread started");
		RemoveLeftoverFiles();
		if (check && !g_cancel)
		{
			auto info = std::make_unique<ReleaseInfo>(CheckLatestRelease());
			if (!g_cancel)
			{
				if (PostMessageW(hWnd, Updater::WM_APP_UPDATE_CHECKED, interactive ? 1 : 0, (LPARAM)info.get()))
					info.release();
				else
					LOG_WARN(L"Could not deliver the update check result: " + Logger::Win32Error(GetLastError()));
			}
		}
		LOG_DEBUG(L"Update thread exiting");
	}

	void StartThread(bool check, bool interactive)
	{
		if (g_thread.joinable())
			g_thread.join();
		g_cancel = false;
		try
		{
			g_thread = std::thread(UpdateThread, g_hWnd, check, interactive);
			g_checking = check;
		}
		catch (const std::exception& e)
		{
			LOG_ERROR(L"Could not start the update thread: " + FromUtf8(e.what()));
			if (interactive)
				MessageBoxW(g_hWnd, L"OBS-Talk could not check for updates.", L"Check for Updates", MB_OK | MB_ICONERROR);
		}
	}

	// Swaps 'target' for a copy of 'source', keeping the old exe as target.old. The running exe can be
	// renamed but not overwritten. Returns a Win32 error code.
	DWORD ReplaceExe(const std::wstring& source, const std::wstring& target)
	{
		const std::wstring old = target + L".old";
		if (!DeleteFileW(old.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
			LOG_DEBUG(L"Could not delete " + old + L" before the update: " + Logger::Win32Error(GetLastError()));

		DWORD error = ERROR_SUCCESS;
		for (int attempt = 0; attempt < 10; ++attempt)
		{
			if (MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
			{
				error = ERROR_SUCCESS;
				break;
			}
			error = GetLastError();
			if (error != ERROR_SHARING_VIOLATION)
				break;
			Sleep(300);
		}
		if (error != ERROR_SUCCESS)
		{
			LOG_WARN(L"Could not rename " + target + L" to " + old + L": " + Logger::Win32Error(error));
			return error;
		}

		// Copy rather than move so the new exe gets the install folder's permissions.
		if (!CopyFileW(source.c_str(), target.c_str(), FALSE))
		{
			error = GetLastError();
			LOG_ERROR(L"Could not copy " + source + L" to " + target + L": " + Logger::Win32Error(error));
			if (MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
				LOG_INFO(L"Restored the previous " + target);
			else
				LOG_CRITICAL(L"Could not restore " + target + L" from " + old + L": " + Logger::Win32Error(GetLastError()));
			return error;
		}
		LOG_INFO(L"Installed " + source + L" as " + target + L"; the previous version is " + old + L" until the next start");
		return ERROR_SUCCESS;
	}

	// Starts the downloaded exe as administrator to do ReplaceExe (install folder not writable).
	DWORD ReplaceExeElevated(const std::wstring& source, const std::wstring& target)
	{
		const std::wstring params = std::wstring(kApplyUpdateSwitch) + L" \"" + target + L"\"";
		SHELLEXECUTEINFOW sei = { sizeof(sei) };
		sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
		sei.hwnd = g_hWnd;
		sei.lpVerb = L"runas";
		sei.lpFile = source.c_str();
		sei.lpParameters = params.c_str();
		sei.nShow = SW_HIDE;
		LOG_INFO(L"Starting the update installer as administrator: " + source + L" " + params);
		if (!ShellExecuteExW(&sei) || !sei.hProcess)
		{
			DWORD error = GetLastError();
			if (error == ERROR_CANCELLED)
				LOG_INFO(L"The user declined the administrator prompt for the update");
			else
				LOG_ERROR(L"Could not start the update installer as administrator: " + Logger::Win32Error(error));
			return error ? error : ERROR_GEN_FAILURE;
		}

		DWORD exitCode = ERROR_TIMEOUT;
		if (WaitForSingleObject(sei.hProcess, 60000) == WAIT_OBJECT_0)
			GetExitCodeProcess(sei.hProcess, &exitCode);
		else
			LOG_ERROR(L"The update installer did not finish within 60 seconds");
		CloseHandle(sei.hProcess);
		LOG_INFO(L"The update installer finished: " + Logger::Win32Error(exitCode));
		return exitCode;
	}

	void DownloadThread(std::wstring url, std::wstring path, std::string expectedSha256, ULONGLONG expectedSize, DownloadState* state)
	{
		LOG_INFO(L"Download thread started: " + url + L" -> " + path);
		state->total = expectedSize;
		for (DWORD waited = 0; waited < kStartDelayMs && !g_cancel; waited += 100)
			Sleep(100);
		if (g_cancel)
		{
			state->error = L"Cancelled";
			LOG_INFO(L"Update download cancelled before it started");
			state->done = true;
			return;
		}
		state->started = true;
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			state->error = L"Could not create " + path + L": " + Logger::Win32Error(GetLastError());
		}
		else
		{
			Sha256 hash;
			DWORD status = 0;
			bool ok = HttpGet(url, L"application/octet-stream", status, state->error,
				[&](const char* data, DWORD size, ULONGLONG total)
			{
				if (total && !expectedSize)
					state->total = total;
				const ULONGLONG received = state->received + size;
				if (received > kMaxDownload || (expectedSize && received > expectedSize))
				{
					state->error = L"The download is larger than expected";
					return false;
				}
				DWORD written = 0;
				if (!WriteFile(file, data, size, &written, nullptr) || written != size)
				{
					state->error = L"Could not write " + path + L": " + Logger::Win32Error(GetLastError());
					return false;
				}
				if (!hash.Add(data, size))
				{
					state->error = L"Could not compute the SHA-256 of the download";
					return false;
				}
				state->received = received;
				return true;
			});
			CloseHandle(file);

			if (ok && expectedSize && state->received != expectedSize)
			{
				ok = false;
				state->error = L"The download is incomplete (" + std::to_wstring(state->received.load()) + L" of " +
					std::to_wstring(expectedSize) + L" bytes)";
			}
			if (ok)
			{
				const std::string actual = hash.Finish();
				if (actual != expectedSha256)
				{
					ok = false;
					state->error = L"The download failed verification (SHA-256 " + FromUtf8(actual) + L", expected " +
						FromUtf8(expectedSha256) + L")";
				}
				else
					LOG_INFO(L"Downloaded " + std::to_wstring(state->received.load()) + L" bytes to " + path + L"; SHA-256 verified");
			}
			state->ok = ok;
			if (!ok && !DeleteFileW(path.c_str()))
				LOG_DEBUG(L"Could not delete the partial download " + path + L": " + Logger::Win32Error(GetLastError()));
		}
		if (!state->ok)
			LOG_WARN(L"Update download failed: " + state->error);
		state->done = true;
		LOG_DEBUG(L"Download thread exiting");
	}

	HRESULT CALLBACK DownloadDialogCallback(HWND hDlg, UINT msg, WPARAM wParam, LPARAM, LONG_PTR refData)
	{
		auto state = reinterpret_cast<DownloadState*>(refData);
		if (msg == TDN_CREATED)
			SendMessageW(hDlg, TDM_SET_PROGRESS_BAR_RANGE, 0, MAKELPARAM(0, 1000));
		else if (msg == TDN_TIMER)
		{
			if (state->done)
			{
				if (!state->closing)
				{
					state->closing = true;
					PostMessageW(hDlg, TDM_CLICK_BUTTON, IDCANCEL, 0);
				}
				return S_OK;
			}
			std::wstring text = state->versions + L"\n";
			if (!state->started)
			{
				// wParam is the time in ms since the dialog was created.
				const DWORD elapsed = (DWORD)wParam;
				const DWORD seconds = elapsed < kStartDelayMs ? (kStartDelayMs - elapsed + 999) / 1000 : 1;
				text += L"Starting in " + std::to_wstring(seconds) + (seconds == 1 ? L" second..." : L" seconds...");
			}
			else
			{
				const ULONGLONG received = state->received, total = state->total;
				wchar_t progress[128];
				if (total)
				{
					SendMessageW(hDlg, TDM_SET_PROGRESS_BAR_POS, (WPARAM)(received * 1000 / total), 0);
					swprintf_s(progress, L"Downloading: %.1f MB of %.1f MB", received / 1048576.0, total / 1048576.0);
				}
				else
					swprintf_s(progress, L"Downloading: %.1f MB", received / 1048576.0);
				text += progress;
			}
			SendMessageW(hDlg, TDM_UPDATE_ELEMENT_TEXT, TDE_CONTENT, (LPARAM)text.c_str());
		}
		return S_OK;
	}

	// Shows the update dialog in the middle of the screen, waits kStartDelayMs so the user can read it, then
	// downloads and verifies the new exe. Returns false if it failed or was cancelled.
	bool Download(const ReleaseInfo& info, const std::wstring& path)
	{
		DownloadState state;
		state.versions = L"Updating from version " + CurrentVersion() + L" to version " + info.version + L".";
		if (g_thread.joinable())
			g_thread.join();
		g_cancel = false;
		try
		{
			g_thread = std::thread(DownloadThread, info.exeUrl, path, info.sha256, info.exeSize, &state);
		}
		catch (const std::exception& e)
		{
			LOG_ERROR(L"Could not start the download thread: " + FromUtf8(e.what()));
			return false;
		}

		const std::wstring title = L"Updating OBS-Talk to version " + info.version;
		const std::wstring content = state.versions + L"\nStarting in " + std::to_wstring(kStartDelayMs / 1000) + L" seconds...";
		std::wstring notes = info.notes;
		if (notes.size() > 3000)
			notes = notes.substr(0, 3000) + L"\n...";
		TASKDIALOGCONFIG config = { sizeof(config) };
		config.hwndParent = g_hWnd;
		// Without TDF_POSITION_RELATIVE_TO_WINDOW the dialog is centered on the monitor.
		config.dwFlags = TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER;
		config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
		config.pszWindowTitle = L"OBS-Talk Update";
		config.pszMainIcon = TD_INFORMATION_ICON;
		config.pszMainInstruction = title.c_str();
		config.pszContent = content.c_str();
		config.pszFooter = L"OBS-Talk restarts by itself when the update is installed.";
		if (!notes.empty())
		{
			config.pszExpandedInformation = notes.c_str();
			config.pszExpandedControlText = L"Hide what's new";
			config.pszCollapsedControlText = L"What's new";
		}
		config.pfCallback = DownloadDialogCallback;
		config.lpCallbackData = (LONG_PTR)&state;
		HRESULT hr = TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
		if (FAILED(hr))
			LOG_ERROR(L"Could not show the download progress dialog: " + Logger::HResult(hr));

		if (!state.done)
		{
			LOG_INFO(L"User cancelled the update download");
			g_cancel = true;
			CancelRequest();
		}
		g_thread.join();
		g_cancel = false;

		if (state.ok)
			return true;
		if (state.error != L"Cancelled")
		{
			const std::wstring text = L"The update could not be downloaded.\n\n" + state.error;
			MessageBoxW(g_hWnd, text.c_str(), L"OBS-Talk Update", MB_OK | MB_ICONERROR);
		}
		DeleteFileW(path.c_str());
		return false;
	}

	void Install(const ReleaseInfo& info)
	{
		const std::wstring target = ExePath();
		const std::wstring temp = TempFolder();
		if (target.empty() || temp.empty())
		{
			MessageBoxW(g_hWnd, L"The update could not be installed (see the log file for details).",
				L"OBS-Talk Update", MB_OK | MB_ICONERROR);
			return;
		}
		const std::wstring download = temp + kDownloadPrefix + info.version + L".exe";

		g_installing = true;
		if (!Download(info, download))
		{
			g_installing = false;
			return;
		}

		LOG_INFO(L"Update downloaded; asking to close the CLIPS rules window if it has unsaved changes");
		if (!ClipsEngine::ConfirmClose())
		{
			LOG_INFO(L"Update installation cancelled by the user (unsaved CLIPS rules)");
			DeleteFileW(download.c_str());
			g_installing = false;
			return;
		}

		DWORD error = ReplaceExe(download, target);
		if (error == ERROR_ACCESS_DENIED)
		{
			LOG_INFO(L"The install folder of " + target + L" needs administrator rights to update");
			error = ReplaceExeElevated(download, target);
		}
		if (!DeleteFileW(download.c_str()))
			LOG_DEBUG(L"Could not delete the download " + download + L": " + Logger::Win32Error(GetLastError()));
		g_installing = false;

		if (error != ERROR_SUCCESS)
		{
			LOG_ERROR(L"Installing update " + info.version + L" failed: " + Logger::Win32Error(error));
			if (error != ERROR_CANCELLED)
			{
				const std::wstring text = L"The update could not be installed.\n\n" + Logger::Win32Error(error);
				MessageBoxW(g_hWnd, text.c_str(), L"OBS-Talk Update", MB_OK | MB_ICONERROR);
			}
			return;
		}

		LOG_INFO(L"Update " + info.version + L" installed; closing OBS-Talk to restart it");
		g_restartPath = target;
		DestroyWindow(g_hWnd);
	}

	// Reports the check result and installs a newer version straight away (the user is not asked).
	void HandleCheckResult(const ReleaseInfo& info, bool interactive)
	{
		if (!info.ok)
		{
			LOG_WARN(L"Update check failed: " + info.error);
			if (interactive)
			{
				const std::wstring text = L"OBS-Talk could not check for updates.\n\n" + info.error;
				MessageBoxW(g_hWnd, text.c_str(), L"Check for Updates", MB_OK | MB_ICONWARNING);
			}
			return;
		}
		if (!info.newer)
		{
			LOG_INFO(L"OBS-Talk is up to date (version " + CurrentVersion() + L")");
			if (interactive)
			{
				const std::wstring text = L"You have the latest version of OBS-Talk (" + CurrentVersion() + L").";
				MessageBoxW(g_hWnd, text.c_str(), L"Check for Updates", MB_OK | MB_ICONINFORMATION);
			}
			return;
		}

		LOG_INFO(L"Installing update " + info.version + L" without asking (version " + CurrentVersion() + L" is running)");
		Install(info);
	}
}

namespace Updater
{
	bool HandleCommandLine(int& exitCode)
	{
		int argc = 0;
		LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
		if (!argv)
			return false;
		const bool apply = argc >= 2 && _wcsicmp(argv[1], kApplyUpdateSwitch) == 0;
		std::wstring target = apply && argc >= 3 ? argv[2] : L"";
		LocalFree(argv);
		if (!apply)
			return false;

		LOG_INFO(L"Started to install an update (" + std::wstring(kApplyUpdateSwitch) + L" \"" + target + L"\")");
		const std::wstring self = ExePath();
		if (target.size() < 5 || _wcsicmp(target.c_str() + target.size() - 4, L".exe") != 0 ||
			GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES || self.empty())
		{
			LOG_ERROR(L"Invalid update target \"" + target + L"\"");
			exitCode = ERROR_INVALID_PARAMETER;
			return true;
		}
		exitCode = (int)ReplaceExe(self, target);
		return true;
	}

	void Initialize(HWND mainWindow, std::function<void()> onStartupCheckDone)
	{
		g_hWnd = mainWindow;
		g_onStartupCheckDone = std::move(onStartupCheckDone);
#ifdef _DEBUG
		LOG_INFO(L"Updater initialized (version " + CurrentVersion() + L"); Debug build, so no automatic update check");
		StartThread(false, false);
#else
		LOG_INFO(L"Updater initialized (version " + CurrentVersion() + L"); checking for updates in the background");
		StartThread(true, false);
#endif
		if (!g_checking)
			FinishStartupCheck();
	}

	void CheckNow()
	{
		if (g_installing)
			return;
		if (g_checking)
		{
			LOG_INFO(L"An update check is already running; its result will be shown");
			g_reportNextResult = true;
			return;
		}
		LOG_INFO(L"Checking for updates at the user's request");
		StartThread(true, true);
	}

	void OnMessage(WPARAM wParam, LPARAM lParam)
	{
		std::unique_ptr<ReleaseInfo> info(reinterpret_cast<ReleaseInfo*>(lParam));
		const bool interactive = wParam != 0 || g_reportNextResult;
		g_reportNextResult = false;
		g_checking = false;
		if (g_thread.joinable())
			g_thread.join();

		HandleCheckResult(*info, interactive);
		FinishStartupCheck();
	}

	void Shutdown()
	{
		g_onStartupCheckDone = nullptr;
		g_cancel = true;
		CancelRequest();
		if (g_thread.joinable())
			g_thread.join();
		LOG_INFO(L"Updater shut down");
	}

	void RestartIfInstalled()
	{
		if (g_restartPath.empty())
			return;
		std::wstring commandLine = L"\"" + g_restartPath + L"\"";
		STARTUPINFOW si = { sizeof(si) };
		PROCESS_INFORMATION pi = {};
		if (CreateProcessW(g_restartPath.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
		{
			LOG_INFO(L"Started the updated OBS-Talk: " + g_restartPath + L" (process id " + std::to_wstring(pi.dwProcessId) + L")");
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
		}
		else
		{
			LOG_ERROR(L"Could not start the updated OBS-Talk " + g_restartPath + L": " + Logger::Win32Error(GetLastError()));
			MessageBoxW(nullptr, L"OBS-Talk was updated but could not restart. Please start it again.",
				L"OBS-Talk Update", MB_OK | MB_ICONWARNING);
		}
	}
}
