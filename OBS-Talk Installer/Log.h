// Log.h : diagnostic log for OBS-Talk Installer.
//
// Log file: %TEMP%\OBS-Talk Installer.log (not the OBS-Talk data folder, which uninstall may delete).
// UTF-8 text, one entry per line, local time, in the same format as OBS-Talk's own log:
//   2026-12-11 10:10:39.417 INFO  [tid  1234] Setup::Register: Registered OBS-Talk 1.0.0 ...
// The file is started over when it grows past 1 MB.
//
// Log every user choice, every install / uninstall step with full paths, and every failure (include
// the code with Log::Win32Error or Log::HResult). The LOG_* macros are safe on any thread.

#pragma once

#include <windows.h>
#include <string>

namespace Log
{
	enum class Level { Debug, Info, Warning, Error };

	// Opens the log file. Call first thing in wWinMain. Logging before Initialize does nothing.
	void Initialize();
	void Shutdown();
	// Full path of the log file ("" if it could not be opened).
	std::wstring Path();

	// 'where' is the calling function (the LOG_* macros pass __FUNCTION__).
	void Write(Level level, const char* where, const std::wstring& message);

	// "error 5: Access is denied." for a Win32 error code (GetLastError()).
	std::wstring Win32Error(DWORD error);
	// "0x80070005: Access is denied." for an HRESULT.
	std::wstring HResult(HRESULT hr);
}

#define LOG_DEBUG(msg) ::Log::Write(::Log::Level::Debug, __FUNCTION__, (msg))
#define LOG_INFO(msg)  ::Log::Write(::Log::Level::Info, __FUNCTION__, (msg))
#define LOG_WARN(msg)  ::Log::Write(::Log::Level::Warning, __FUNCTION__, (msg))
#define LOG_ERROR(msg) ::Log::Write(::Log::Level::Error, __FUNCTION__, (msg))
