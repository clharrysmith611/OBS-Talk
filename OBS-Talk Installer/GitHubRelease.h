// GitHubRelease.h : finds the latest OBS-Talk release on GitHub and downloads its OBS-Talk.exe.
//
// Uses the same release assets as OBS-Talk's own updater (see RELEASING.md and
// ..\OBS-Talk\Updater.cpp): "OBS-Talk.exe" and "OBS-Talk.exe.sha256" on the latest (non-draft,
// non-pre-release) release of OBSTALK_GITHUB_OWNER/OBSTALK_GITHUB_REPO from ..\OBS-Talk\Version.h.
// The download is always verified against the published SHA-256.

#pragma once

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>

namespace GitHubRelease
{
	struct Release
	{
		std::wstring version;   // without the leading "v"
		std::wstring pageUrl;   // release page on github.com
		std::wstring exeUrl;    // OBS-Talk.exe download
		ULONGLONG exeSize = 0;
		std::string sha256;     // expected SHA-256 of OBS-Talk.exe, lowercase hex
	};

	// Lets another thread abort a running GetLatest / DownloadExe. Use a new token for each operation.
	class CancelToken
	{
	public:
		CancelToken() = default;
		CancelToken(const CancelToken&) = delete;
		CancelToken& operator=(const CancelToken&) = delete;

		// Thread-safe; closes the request in progress so a blocked WinHTTP call returns at once.
		void Cancel();
		bool IsCancelled() const { return m_cancelled; }

		// Used by GitHubRelease.cpp. Attach returns false when already cancelled; Detach returns false
		// when Cancel has already closed the handle.
		bool Attach(HINTERNET request);
		bool Detach(HINTERNET request);

	private:
		std::atomic<bool> m_cancelled{ false };
		std::mutex m_lock;
		HINTERNET m_request = nullptr;
	};

	// received / total bytes (total is 0 when unknown). Called on the downloading thread.
	using ProgressCallback = std::function<void(ULONGLONG received, ULONGLONG total)>;

	// Blocking. Returns false with a user-readable 'error' on failure.
	bool GetLatest(Release& release, CancelToken& cancel, std::wstring& error);

	// Blocking. Downloads OBS-Talk.exe to 'path' and verifies its SHA-256; 'path' is deleted on failure.
	bool DownloadExe(const Release& release, const std::wstring& path, CancelToken& cancel,
					 const ProgressCallback& progress, std::wstring& error);
}
