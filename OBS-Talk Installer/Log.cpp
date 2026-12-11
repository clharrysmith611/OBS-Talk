// Log.cpp : diagnostic log for OBS-Talk Installer (see Log.h).

#include "framework.h"
#include "Log.h"

#include <cstdio>
#include <mutex>

namespace
{
	constexpr LONGLONG kMaxLogSize = 1024 * 1024;

	std::mutex g_lock;
	HANDLE g_file = INVALID_HANDLE_VALUE;
	std::wstring g_path;

	std::string ToUtf8(const std::wstring& w)
	{
		if (w.empty()) return {};
		int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
		std::string s(n, '\0');
		WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
		return s;
	}

	const char* LevelName(Log::Level level)
	{
		switch (level)
		{
		case Log::Level::Debug:   return "DEBUG";
		case Log::Level::Info:    return "INFO ";
		case Log::Level::Warning: return "WARN ";
		default:                  return "ERROR";
		}
	}

	std::wstring SystemMessage(DWORD code)
	{
		wchar_t* buffer = nullptr;
		DWORD len = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			nullptr, code, 0, (LPWSTR)&buffer, 0, nullptr);
		std::wstring msg;
		if (len && buffer)
		{
			msg.assign(buffer, len);
			while (!msg.empty() && (msg.back() == L'\n' || msg.back() == L'\r' || msg.back() == L' ' || msg.back() == L'.'))
				msg.pop_back();
		}
		if (buffer) LocalFree(buffer);
		return msg;
	}
}

namespace Log
{
	void Initialize()
	{
		wchar_t temp[MAX_PATH + 1] = {};
		DWORD n = GetTempPathW(MAX_PATH + 1, temp);
		if (n == 0 || n > MAX_PATH)
			return;
		std::lock_guard<std::mutex> lock(g_lock);
		g_path = std::wstring(temp) + L"OBS-Talk Installer.log";
		g_file = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		LARGE_INTEGER size = {};
		if (g_file != INVALID_HANDLE_VALUE && GetFileSizeEx(g_file, &size) && size.QuadPart > kMaxLogSize)
		{
			CloseHandle(g_file);
			g_file = CreateFileW(g_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
				FILE_ATTRIBUTE_NORMAL, nullptr);
		}
		if (g_file == INVALID_HANDLE_VALUE)
			g_path.clear();
	}

	void Shutdown()
	{
		LOG_INFO(L"OBS-Talk Installer exiting");
		std::lock_guard<std::mutex> lock(g_lock);
		if (g_file != INVALID_HANDLE_VALUE)
		{
			CloseHandle(g_file);
			g_file = INVALID_HANDLE_VALUE;
		}
	}

	std::wstring Path()
	{
		std::lock_guard<std::mutex> lock(g_lock);
		return g_path;
	}

	void Write(Level level, const char* where, const std::wstring& message)
	{
		std::lock_guard<std::mutex> lock(g_lock);
		if (g_file == INVALID_HANDLE_VALUE)
			return;

		SYSTEMTIME t;
		GetLocalTime(&t);
		char prefix[128];
		sprintf_s(prefix, "%04u-%02u-%02u %02u:%02u:%02u.%03u %s [tid %5lu] ", t.wYear, t.wMonth, t.wDay,
			t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, LevelName(level), GetCurrentThreadId());

		std::string text = prefix;
		text += where ? where : "?";
		text += ": ";
		const std::string body = ToUtf8(message);
		for (size_t i = 0; i < body.size(); ++i)
		{
			if (body[i] == '\r')
				continue;
			text += body[i];
			if (body[i] == '\n')
				text += "    ";
		}
		text += "\r\n";
		DWORD written = 0;
		WriteFile(g_file, text.data(), (DWORD)text.size(), &written, nullptr);
	}

	std::wstring Win32Error(DWORD error)
	{
		std::wstring text = L"error " + std::to_wstring(error);
		const std::wstring msg = SystemMessage(error);
		if (!msg.empty())
			text += L": " + msg + L".";
		return text;
	}

	std::wstring HResult(HRESULT hr)
	{
		wchar_t code[16];
		swprintf_s(code, L"0x%08X", (unsigned)hr);
		std::wstring text = code;
		const std::wstring msg = SystemMessage((DWORD)hr);
		if (!msg.empty())
			text += L": " + msg + L".";
		return text;
	}
}
