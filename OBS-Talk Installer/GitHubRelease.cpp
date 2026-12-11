// GitHubRelease.cpp : finds the latest OBS-Talk release on GitHub and downloads its OBS-Talk.exe.
//
// GitHub API: https://docs.github.com/rest/releases/releases#get-the-latest-release
// The release workflow (.github/workflows/release.yml) uploads OBS-Talk.exe and OBS-Talk.exe.sha256.

#include "framework.h"
#include "GitHubRelease.h"
#include "InstallerVersion.h"
#include "Log.h"
#include "Version.h"
#include "third_party/nlohmann/json.hpp"

#include <bcrypt.h>

#include <cctype>
#include <cstdio>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

using nlohmann::json;

namespace
{
	constexpr char kExeAsset[] = "OBS-Talk.exe";
	constexpr char kHashAsset[] = "OBS-Talk.exe.sha256";
	constexpr size_t kMaxApiResponse = 4 * 1024 * 1024;
	constexpr ULONGLONG kMaxDownload = 256ull * 1024 * 1024;

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
		return w;
	}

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

	// HTTPS GET; onData receives the body in chunks along with the Content-Length (0 if unknown) and
	// returns false (after setting 'error') to stop. 'status' is the HTTP status (0 if none).
	bool HttpGet(const std::wstring& url, const wchar_t* accept, GitHubRelease::CancelToken& cancel,
				 DWORD& status, std::wstring& error,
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

		const std::wstring agent = L"OBS-Talk-Installer/" + FromUtf8(INSTALLER_VERSION_STRING);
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
		if (!cancel.Attach(request.get()))
		{
			error = L"Cancelled";
			return false;
		}
		// Runs before 'request' is destroyed: if Cancel already closed the handle, do not close it again.
		struct Unregister
		{
			GitHubRelease::CancelToken& cancel;
			InternetHandle& request;
			~Unregister()
			{
				if (!cancel.Detach(request.get()))
					request.release();
			}
		} unregister{ cancel, request };

		const std::wstring headers = std::wstring(L"Accept: ") + accept + L"\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
		if (!WinHttpSendRequest(request.get(), headers.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
			!WinHttpReceiveResponse(request.get(), nullptr))
		{
			error = cancel.IsCancelled() ? L"Cancelled" : L"Could not reach " + host + L": " + WinHttpError(GetLastError());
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
			if (cancel.IsCancelled())
			{
				error = L"Cancelled";
				return false;
			}
			DWORD read = 0;
			if (!WinHttpReadData(request.get(), buffer.data(), (DWORD)buffer.size(), &read))
			{
				error = cancel.IsCancelled() ? L"Cancelled" : L"Download from " + host + L" failed: " + WinHttpError(GetLastError());
				return false;
			}
			if (read == 0)
				return true;
			if (!onData(buffer.data(), read, total))
				return false;
		}
	}

	bool HttpGetText(const std::wstring& url, const wchar_t* accept, GitHubRelease::CancelToken& cancel,
					 std::string& body, DWORD& status, std::wstring& error)
	{
		body.clear();
		return HttpGet(url, accept, cancel, status, error, [&](const char* data, DWORD size, ULONGLONG)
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
}

namespace GitHubRelease
{
	void CancelToken::Cancel()
	{
		std::lock_guard<std::mutex> lock(m_lock);
		m_cancelled = true;
		if (m_request)
		{
			LOG_DEBUG(L"Aborting the request in progress");
			WinHttpCloseHandle(m_request);
			m_request = nullptr;
		}
	}

	bool CancelToken::Attach(HINTERNET request)
	{
		std::lock_guard<std::mutex> lock(m_lock);
		if (m_cancelled)
			return false;
		m_request = request;
		return true;
	}

	bool CancelToken::Detach(HINTERNET request)
	{
		std::lock_guard<std::mutex> lock(m_lock);
		if (m_request != request)
			return false;
		m_request = nullptr;
		return true;
	}

	bool GetLatest(Release& release, CancelToken& cancel, std::wstring& error)
	{
		release = {};
		const std::wstring url = L"https://api.github.com/repos/" + FromUtf8(OBSTALK_GITHUB_OWNER) + L"/" +
			FromUtf8(OBSTALK_GITHUB_REPO) + L"/releases/latest";
		LOG_INFO(L"Reading the latest release: " + url);

		std::string body;
		DWORD status = 0;
		if (!HttpGetText(url, L"application/vnd.github+json", cancel, body, status, error))
		{
			LOG_ERROR(L"Reading the latest release failed: " + error);
			if (status == 404)
				error = L"No OBS-Talk release has been published on GitHub yet.";
			else if (status == 403 || status == 429)
				error = L"GitHub refused the request (HTTP " + std::to_wstring(status) +
					L"); there were too many requests from this network. Try again in an hour.";
			return false;
		}

		std::string exeDigest, hashUrl;
		try
		{
			const json j = json::parse(body);
			release.version = FromUtf8(JsonString(j, "tag_name"));
			if (!release.version.empty() && (release.version[0] == L'v' || release.version[0] == L'V'))
				release.version.erase(0, 1);
			release.pageUrl = FromUtf8(JsonString(j, "html_url"));
			auto assets = j.find("assets");
			if (assets != j.end() && assets->is_array())
			{
				for (const json& asset : *assets)
				{
					const std::string name = JsonString(asset, "name");
					if (name == kExeAsset)
					{
						release.exeUrl = FromUtf8(JsonString(asset, "browser_download_url"));
						release.exeSize = asset.value("size", 0ull);
						exeDigest = JsonString(asset, "digest");
					}
					else if (name == kHashAsset)
						hashUrl = JsonString(asset, "browser_download_url");
				}
			}
		}
		catch (const std::exception& e)
		{
			error = L"The GitHub release information could not be read: " + FromUtf8(e.what());
			LOG_ERROR(error);
			return false;
		}

		if (release.version.empty())
			release.version = L"(unknown)";
		if (release.exeUrl.empty())
		{
			error = L"OBS-Talk " + release.version + L" on GitHub has no " + FromUtf8(kExeAsset) + L" download.";
			LOG_ERROR(error);
			return false;
		}

		// The published .sha256 file is preferred; GitHub's own asset digest is the fallback.
		if (!hashUrl.empty())
		{
			std::string hashText;
			std::wstring hashError;
			if (HttpGetText(FromUtf8(hashUrl), L"application/octet-stream", cancel, hashText, status, hashError))
				release.sha256 = ParseSha256(hashText);
			else
				LOG_WARN(L"Could not download " + FromUtf8(kHashAsset) + L": " + hashError);
			if (cancel.IsCancelled())
			{
				error = L"Cancelled";
				return false;
			}
			if (release.sha256.empty())
				LOG_WARN(L"The " + FromUtf8(kHashAsset) + L" file of version " + release.version + L" has no valid SHA-256");
		}
		if (release.sha256.empty())
			release.sha256 = ParseSha256(exeDigest);
		if (release.sha256.empty())
		{
			error = L"OBS-Talk " + release.version + L" on GitHub has no SHA-256 checksum, so the download cannot be verified.";
			LOG_ERROR(error);
			return false;
		}

		LOG_INFO(L"Latest release: " + release.version + L", " + release.exeUrl + L" (" +
			std::to_wstring(release.exeSize) + L" bytes, SHA-256 " + FromUtf8(release.sha256) + L")");
		return true;
	}

	bool DownloadExe(const Release& release, const std::wstring& path, CancelToken& cancel,
					 const ProgressCallback& progress, std::wstring& error)
	{
		LOG_INFO(L"Downloading " + release.exeUrl + L" to " + path);
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			error = L"Could not create " + path + L": " + Log::Win32Error(GetLastError());
			LOG_ERROR(error);
			return false;
		}

		Sha256 sha;
		ULONGLONG received = 0;
		DWORD status = 0;
		bool ok = HttpGet(release.exeUrl, L"application/octet-stream", cancel, status, error,
			[&](const char* data, DWORD size, ULONGLONG total)
		{
			if (received + size > kMaxDownload)
			{
				error = L"The download is larger than expected.";
				return false;
			}
			DWORD written = 0;
			if (!WriteFile(file, data, size, &written, nullptr) || written != size)
			{
				error = L"Could not write " + path + L": " + Log::Win32Error(GetLastError());
				return false;
			}
			if (!sha.Add(data, size))
			{
				error = L"Could not compute the SHA-256 of the download.";
				return false;
			}
			received += size;
			if (progress)
				progress(received, total ? total : release.exeSize);
			return true;
		});
		if (ok && !FlushFileBuffers(file))
		{
			error = L"Could not write " + path + L": " + Log::Win32Error(GetLastError());
			ok = false;
		}
		CloseHandle(file);

		if (ok && release.exeSize && received != release.exeSize)
		{
			error = L"The download is incomplete (" + std::to_wstring(received) + L" of " +
				std::to_wstring(release.exeSize) + L" bytes).";
			ok = false;
		}
		if (ok)
		{
			const std::string actual = sha.Finish();
			if (actual != release.sha256)
			{
				LOG_ERROR(L"SHA-256 mismatch: expected " + FromUtf8(release.sha256) + L", got " + FromUtf8(actual));
				error = L"The downloaded OBS-Talk.exe failed verification (its SHA-256 checksum does not match the release).";
				ok = false;
			}
		}

		if (!ok)
		{
			if (cancel.IsCancelled())
				error = L"Cancelled";
			LOG_ERROR(L"Download failed: " + error);
			if (!DeleteFileW(path.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
				LOG_WARN(L"Could not delete " + path + L": " + Log::Win32Error(GetLastError()));
			return false;
		}
		LOG_INFO(L"Downloaded and verified " + std::to_wstring(received) + L" bytes");
		return true;
	}
}
