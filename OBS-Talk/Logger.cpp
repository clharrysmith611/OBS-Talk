// Logger.cpp : Detailed log file in the app data folder. See Logger.h for the logging rules that every
// edit to OBS-Talk must follow.

#include "framework.h"
#include "Logger.h"
#include "ClipsEngine.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace Logger
{
namespace
{
	constexpr ULONGLONG kPruneIntervalMs = 24ull * 60 * 60 * 1000;
	constexpr ULONGLONG kFileTimeTicksPerDay = 24ull * 60 * 60 * 10000000;

	// SRWLOCK and HANDLE need no destructor, so a late Write during static destruction stays safe.
	SRWLOCK                      g_lock = SRWLOCK_INIT;
	HANDLE                       g_file = INVALID_HANDLE_VALUE;
	std::atomic<bool>            g_active{ false };
	ULONGLONG                    g_lastPrune = 0;
	std::wstring                 g_path;
	LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;
	std::terminate_handler       g_prevTerminate = nullptr;

	std::string ToUtf8(const std::wstring& w)
	{
		if (w.empty()) return {};
		int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
		std::string s(n, '\0');
		WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
		return s;
	}

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
		return w;
	}

	const char* LevelName(Level level)
	{
		switch (level)
		{
		case Level::Debug:    return "DEBUG";
		case Level::Info:     return "INFO ";
		case Level::Warning:  return "WARN ";
		case Level::Error:    return "ERROR";
		case Level::Critical: return "CRIT ";
		}
		return "?    ";
	}

	// "ObsConnection::`anonymous-namespace'::StartObs" -> "ObsConnection::StartObs"
	std::string CleanFunctionName(const char* where)
	{
		std::string s = where ? where : "";
		const std::string anon = "`anonymous-namespace'::";
		for (size_t p; (p = s.find(anon)) != std::string::npos;)
			s.erase(p, anon.size());
		return s;
	}

	std::string FormatEntry(Level level, const char* where, const std::string& message)
	{
		SYSTEMTIME st;
		GetLocalTime(&st);
		char head[96];
		sprintf_s(head, "%04u-%02u-%02u %02u:%02u:%02u.%03u %s [tid %5lu] ",
				  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
				  LevelName(level), GetCurrentThreadId());

		std::string out = head;
		out += CleanFunctionName(where);
		out += ": ";
		size_t end = message.find_last_not_of("\r\n");
		size_t pos = 0;
		bool first = true;
		while (end != std::string::npos && pos <= end)
		{
			size_t nl = message.find('\n', pos);
			if (nl == std::string::npos || nl > end) nl = end + 1;
			std::string line = message.substr(pos, nl - pos);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (!first) out += "\r\n    ";   // continuation lines keep every entry starting with a timestamp
			out += line;
			first = false;
			pos = nl + 1;
		}
		out += "\r\n";
		return out;
	}

	ULONGLONG ToTicks(const SYSTEMTIME& st)
	{
		FILETIME ft;
		if (!SystemTimeToFileTime(&st, &ft)) return 0;
		return (ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
	}

	// Reads the "YYYY-MM-DD HH:MM:SS" that starts each entry.
	bool ParseTimestamp(const char* p, size_t len, ULONGLONG& ticks)
	{
		if (len < 19) return false;
		auto digits = [p](int at, int count, WORD& value)
		{
			value = 0;
			for (int i = at; i < at + count; ++i)
			{
				if (p[i] < '0' || p[i] > '9') return false;
				value = WORD(value * 10 + (p[i] - '0'));
			}
			return true;
		};
		if (p[4] != '-' || p[7] != '-' || p[10] != ' ' || p[13] != ':' || p[16] != ':') return false;
		SYSTEMTIME st = {};
		if (!digits(0, 4, st.wYear) || !digits(5, 2, st.wMonth) || !digits(8, 2, st.wDay) ||
			!digits(11, 2, st.wHour) || !digits(14, 2, st.wMinute) || !digits(17, 2, st.wSecond))
			return false;
		ticks = ToTicks(st);
		return ticks != 0;
	}

	void CloseFileLocked()
	{
		if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
		g_file = INVALID_HANDLE_VALUE;
	}

	bool OpenFileLocked()
	{
		g_file = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
							 nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		return g_file != INVALID_HANDLE_VALUE;
	}

	void WriteRawLocked(const std::string& s)
	{
		if (g_file == INVALID_HANDLE_VALUE || s.empty()) return;
		DWORD written = 0;
		WriteFile(g_file, s.data(), (DWORD)s.size(), &written, nullptr);
	}

	bool ReadWholeFile(const std::wstring& path, std::string& data)
	{
		HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
							   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		LARGE_INTEGER size{};
		bool ok = GetFileSizeEx(h, &size) && size.QuadPart < 0x7FFFFFFF;
		if (ok)
		{
			data.resize((size_t)size.QuadPart);
			DWORD read = 0;
			ok = data.empty() || (ReadFile(h, data.data(), (DWORD)data.size(), &read, nullptr) && read == data.size());
		}
		CloseHandle(h);
		return ok;
	}

	bool WriteWholeFile(const std::wstring& path, const std::string& data)
	{
		HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &written, nullptr) && written == data.size());
		CloseHandle(h);
		return ok;
	}

	// Removes entries older than kRetentionDays, then (re)opens the file for appending.
	// Caller holds g_lock. Returns the number of removed entries, or -1 when the file could not be rewritten.
	int PruneLocked()
	{
		g_lastPrune = GetTickCount64();
		CloseFileLocked();

		int removed = 0;
		std::string data;
		if (ReadWholeFile(g_path, data) && !data.empty())
		{
			SYSTEMTIME now;
			GetLocalTime(&now);
			const ULONGLONG cutoff = ToTicks(now) - kRetentionDays * kFileTimeTicksPerDay;

			std::string kept;
			kept.reserve(data.size());
			bool keep = true;   // continuation lines follow the decision for their entry
			for (size_t pos = 0; pos < data.size();)
			{
				size_t nl = data.find('\n', pos);
				size_t next = nl == std::string::npos ? data.size() : nl + 1;
				ULONGLONG ticks = 0;
				if (ParseTimestamp(data.data() + pos, next - pos, ticks))
				{
					keep = ticks >= cutoff;
					if (!keep) ++removed;
				}
				if (keep) kept.append(data, pos, next - pos);
				pos = next;
			}

			if (removed > 0)
			{
				const std::wstring temp = g_path + L".tmp";
				if (!WriteWholeFile(temp, kept) ||
					!MoveFileExW(temp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
				{
					DeleteFileW(temp.c_str());
					removed = -1;
				}
			}
		}
		OpenFileLocked();
		return removed;
	}

	// Best effort for crash paths: never waits for the lock, in case the crash happened while logging.
	void WriteCrashEntry(const char* where, const std::string& text)
	{
		if (!g_active) return;
		std::string entry;
		try { entry = FormatEntry(Level::Critical, where, text); }
		catch (...) { return; }
		if (!TryAcquireSRWLockExclusive(&g_lock)) return;
		WriteRawLocked(entry);
		if (g_file != INVALID_HANDLE_VALUE) FlushFileBuffers(g_file);
		ReleaseSRWLockExclusive(&g_lock);
	}

	LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info)
	{
		char text[160];
		const EXCEPTION_RECORD* rec = info ? info->ExceptionRecord : nullptr;
		sprintf_s(text, "Unhandled exception 0x%08lX at address %p. OBS-Talk is about to crash.",
				  rec ? rec->ExceptionCode : 0ul, rec ? rec->ExceptionAddress : nullptr);
		WriteCrashEntry("Logger::CrashFilter", text);
		return g_prevFilter ? g_prevFilter(info) : EXCEPTION_CONTINUE_SEARCH;
	}

	void OnTerminate()
	{
		WriteCrashEntry("Logger::OnTerminate",
						"std::terminate was called (unhandled C++ exception or fatal runtime error). OBS-Talk is about to close.");
		if (g_prevTerminate) g_prevTerminate();
		std::abort();
	}

	std::wstring SystemMessage(DWORD code)
	{
		wchar_t* buffer = nullptr;
		DWORD len = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
								   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
		std::wstring text = len ? std::wstring(buffer, len) : L"";
		if (buffer) LocalFree(buffer);
		while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
			text.pop_back();
		return text;
	}
}

void Initialize()
{
	if (g_active) return;

	std::wstring folder = ClipsEngine::DataFolder();
	if (folder.empty())
	{
		wchar_t temp[MAX_PATH] = {};
		if (GetTempPathW(MAX_PATH, temp)) folder = temp;
		while (!folder.empty() && folder.back() == L'\\') folder.pop_back();
	}

	int removed = 0;
	AcquireSRWLockExclusive(&g_lock);
	try
	{
		g_path = folder + L"\\OBS-Talk.log";
		removed = PruneLocked();
	}
	catch (...)
	{
		CloseFileLocked();
	}
	g_active = g_file != INVALID_HANDLE_VALUE;
	ReleaseSRWLockExclusive(&g_lock);

	if (!g_active)
	{
		OutputDebugStringW((L"OBS-Talk: could not open the log file " + g_path + L"\n").c_str());
		return;
	}

	g_prevFilter = SetUnhandledExceptionFilter(CrashFilter);
	g_prevTerminate = std::set_terminate(OnTerminate);

	wchar_t exe[MAX_PATH] = {};
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
#ifdef _DEBUG
	const wchar_t* config = L"Debug";
#else
	const wchar_t* config = L"Release";
#endif
#ifdef _WIN64
	const wchar_t* platform = L"x64";
#else
	const wchar_t* platform = L"Win32";
#endif
	LOG_INFO(L"==================== OBS-Talk started ====================");
	LOG_INFO(std::wstring(L"Executable: ") + exe + L" (" + config + L" " + platform + L", built " +
			 FromUtf8(__DATE__ " " __TIME__) + L"), process id " + std::to_wstring(GetCurrentProcessId()));
	LOG_INFO(L"Log file: " + g_path + L" (entries older than " + std::to_wstring(kRetentionDays) + L" days are removed)");
	if (removed > 0)
		LOG_INFO(L"Removed " + std::to_wstring(removed) + L" log entries older than " + std::to_wstring(kRetentionDays) + L" days");
	else if (removed < 0)
		LOG_WARN(L"Could not remove old entries from the log file");
}

void Shutdown()
{
	if (!g_active) return;
	LOG_INFO(L"==================== OBS-Talk closed =====================");

	AcquireSRWLockExclusive(&g_lock);
	g_active = false;
	if (g_file != INVALID_HANDLE_VALUE) FlushFileBuffers(g_file);
	CloseFileLocked();
	ReleaseSRWLockExclusive(&g_lock);

	SetUnhandledExceptionFilter(g_prevFilter);
	std::set_terminate(g_prevTerminate);
}

std::wstring LogPath()
{
	return g_path;
}

bool ReadRecent(size_t maxBytes, std::wstring& text, bool& truncated, std::wstring& error)
{
	text.clear();
	error.clear();
	truncated = false;
	if (g_path.empty())
	{
		error = L"The log file is not open.";
		return false;
	}

	std::string data;
	DWORD readError = 0;
	const wchar_t* failedStep = nullptr;
	// Shared lock: the daily cleanup cannot replace the file while it is being read.
	AcquireSRWLockShared(&g_lock);
	HANDLE h = CreateFileW(g_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
						   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
	{
		readError = GetLastError();
		failedStep = L"open";
	}
	else
	{
		LARGE_INTEGER size{};
		if (!GetFileSizeEx(h, &size))
		{
			readError = GetLastError();
			failedStep = L"get the size of";
		}
		else
		{
			const ULONGLONG total = (ULONGLONG)size.QuadPart;
			const ULONGLONG count = total < maxBytes ? total : maxBytes;
			LARGE_INTEGER start{};
			start.QuadPart = (LONGLONG)(total - count);
			truncated = start.QuadPart > 0;
			try { data.resize((size_t)count); }
			catch (...) { data.clear(); }
			DWORD read = 0;
			if (data.size() != count)
			{
				readError = ERROR_NOT_ENOUGH_MEMORY;
				failedStep = L"read";
			}
			else if (!data.empty() && (!SetFilePointerEx(h, start, nullptr, FILE_BEGIN) ||
					 !ReadFile(h, data.data(), (DWORD)data.size(), &read, nullptr)))
			{
				readError = GetLastError();
				failedStep = L"read";
			}
			else
				data.resize(read);
		}
		CloseHandle(h);
	}
	ReleaseSRWLockShared(&g_lock);

	if (failedStep)
	{
		error = std::wstring(L"Could not ") + failedStep + L" the log file " + g_path + L": " + Win32Error(readError);
		LOG_ERROR(error);
		return false;
	}

	// The cut may land inside an entry (or a UTF-8 character): start at the next entry's timestamp.
	size_t begin = 0;
	if (truncated)
	{
		begin = data.size();
		for (size_t nl = data.find('\n'); nl != std::string::npos; nl = data.find('\n', nl + 1))
		{
			ULONGLONG ticks = 0;
			if (ParseTimestamp(data.data() + nl + 1, data.size() - nl - 1, ticks))
			{
				begin = nl + 1;
				break;
			}
		}
	}
	try { text = FromUtf8(data.substr(begin)); }
	catch (...)
	{
		error = L"Not enough memory to read the log file.";
		LOG_ERROR(error);
		return false;
	}
	LOG_INFO(L"Read " + std::to_wstring(data.size() - begin) + L" bytes from the end of " + g_path +
			 (truncated ? L" (older entries left out)" : L" (whole file)"));
	return true;
}

void Write(Level level, const char* where, const std::wstring& message)
{
	if (!g_active) return;
	std::string utf8;
	try { utf8 = ToUtf8(message); }
	catch (...) { return; }
	Write(level, where, utf8);
}

void Write(Level level, const char* where, const std::string& utf8Message)
{
	if (!g_active) return;
	std::string entry;
	try { entry = FormatEntry(level, where, utf8Message); }
	catch (...) { return; }

	int removed = 0;
	AcquireSRWLockExclusive(&g_lock);
	if (g_active)
	{
		try
		{
			if (GetTickCount64() - g_lastPrune >= kPruneIntervalMs)
				removed = PruneLocked();
		}
		catch (...) {}
		WriteRawLocked(entry);
		if (level >= Level::Error && g_file != INVALID_HANDLE_VALUE)
			FlushFileBuffers(g_file);
	}
	ReleaseSRWLockExclusive(&g_lock);

#ifdef _DEBUG
	try { OutputDebugStringW(FromUtf8(entry).c_str()); }
	catch (...) {}
#endif

	if (removed > 0)
		LOG_INFO(L"Daily cleanup removed " + std::to_wstring(removed) + L" log entries older than " +
				 std::to_wstring(kRetentionDays) + L" days");
}

std::wstring Win32Error(DWORD error)
{
	std::wstring text = L"error " + std::to_wstring(error);
	std::wstring msg = SystemMessage(error);
	return msg.empty() ? text : text + L": " + msg;
}

std::wstring HResult(HRESULT hr)
{
	wchar_t code[16];
	swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
	std::wstring msg = SystemMessage(static_cast<DWORD>(hr));
	return msg.empty() ? code : std::wstring(code) + L": " + msg;
}
}
