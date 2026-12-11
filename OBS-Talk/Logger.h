// Logger.h : Detailed, thread-safe diagnostic log for OBS-Talk.
//
// Log file: %APPDATA%\OBS-Talk\OBS-Talk.log (the app data folder, ClipsEngine::DataFolder()).
// UTF-8 text, one entry per line, local time:
//   2026-12-11 10:10:39.417 INFO  [tid  1234] ObsConnection::StartObs: Starting OBS: C:\...\obs64.exe
// Extra lines of a multi-line message are indented by four spaces under their entry.
// Entries older than 28 days (kRetentionDays) are removed when the app starts and once a day
// while it keeps running. Unhandled exceptions and std::terminate are logged as CRIT.
// Help > Copy Log to Clipboard copies the last 1 MB (ReadRecent) so a user can send it to us.
//
// =====================================================================================================
// LOGGING RULES FOR ALL FUTURE EDITS (developers and GitHub Copilot: read and follow before editing)
// =====================================================================================================
// Every change to OBS-Talk must keep this log complete. When you add or change code, log all
// appropriate functions and events with the LOG_* macros below, including:
//   - Application startup and shutdown, window creation failures, and every subsystem's
//     Initialize / Shutdown.
//   - Every user action: menu commands, buttons, check boxes and dialogs that change settings or state
//     (log what was chosen, and when the user cancels).
//   - OBS WebSocket: connect, disconnect, retries, Hello / Identify / authentication result, close
//     codes, connection loss, every request sent (DEBUG) and every failed request (WARN), events
//     such as recording state changes.
//   - Speech recognition: start / stop, microphone selection and changes, each recognized phrase,
//     recognizer errors and automatic restarts.
//   - CLIPS: rules load / reload / save / validate / import / export / merge, console commands,
//     facts asserted, rules run, rule output and CLIPS errors.
//   - Reading and writing settings or other files (Settings.json, ClipsRules.json, rules files),
//     with the full path, and every failure to read, parse or write them.
//   - Every failure path: failed Win32 / COM / WinHTTP calls (include the code with
//     Logger::Win32Error or Logger::HResult), caught exceptions, and early returns caused by errors.
//   - Worker thread start and exit.
// Levels:
//   LOG_DEBUG    step-by-step tracing and detail that is only needed when diagnosing a problem.
//   LOG_INFO     normal events, state changes and user actions.
//   LOG_WARN     recoverable problems (bad input, missing optional file, retrying).
//   LOG_ERROR    an operation failed.
//   LOG_CRITICAL the app or a whole subsystem cannot continue.
// Do:
//   - Make messages self-explanatory: say what happened, to what (path, host:port, device name) and why.
//   - Use the macros (they record the calling function automatically); they are safe on any thread.
//   - In a new .cpp file, #include "Logger.h", follow these rules, and keep this block up to date.
// Do not:
//   - Log secrets: passwords, authentication strings, salts, challenges or tokens. Log
//     "password set: yes/no" instead. Never log raw obs-websocket Identify messages.
//   - Log in tight loops, WM_PAINT / WM_SIZE / live-view timers or on every keystroke; log the
//     event that changes state instead.
//   - Let logging change behavior: logging never throws, shows UI or blocks for long.
// =====================================================================================================

#pragma once

#include <windows.h>
#include <string>

namespace Logger
{
	enum class Level { Debug, Info, Warning, Error, Critical };

	// Entries older than this are removed from the log file.
	constexpr int kRetentionDays = 28;

	// Opens the log file, removes entries older than kRetentionDays and installs the crash hooks.
	// Call first thing in wWinMain, on the UI thread. Logging before Initialize does nothing.
	void Initialize();
	// Writes the closing entry and closes the file. Logging after Shutdown does nothing.
	void Shutdown();
	// Full path of the log file ("" before Initialize).
	std::wstring LogPath();
	// Reads at most the last 'maxBytes' of the log file into 'text', starting at a whole entry.
	// 'truncated' is set when older entries were left out. Returns false and sets 'error' on failure.
	bool ReadRecent(size_t maxBytes, std::wstring& text, bool& truncated, std::wstring& error);

	// 'where' is the calling function (the LOG_* macros pass __FUNCTION__).
	void Write(Level level, const char* where, const std::wstring& message);
	void Write(Level level, const char* where, const std::string& utf8Message);

	// "error 5: Access is denied." for a Win32 error code (GetLastError()).
	std::wstring Win32Error(DWORD error);
	// "0x80070005: Access is denied." for an HRESULT.
	std::wstring HResult(HRESULT hr);
}

#define LOG_DEBUG(msg)    ::Logger::Write(::Logger::Level::Debug, __FUNCTION__, (msg))
#define LOG_INFO(msg)     ::Logger::Write(::Logger::Level::Info, __FUNCTION__, (msg))
#define LOG_WARN(msg)     ::Logger::Write(::Logger::Level::Warning, __FUNCTION__, (msg))
#define LOG_ERROR(msg)    ::Logger::Write(::Logger::Level::Error, __FUNCTION__, (msg))
#define LOG_CRITICAL(msg) ::Logger::Write(::Logger::Level::Critical, __FUNCTION__, (msg))
