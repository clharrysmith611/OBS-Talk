// ObsConnection.cpp : Automatic connection to OBS Studio, with progress shown in the main window's status bar.
// At startup OBS-Talk writes the obs-websocket server settings it needs to OBS's config file, starts OBS if
// it is not running (once the update check is over, see StartObsIfNotRunning), and then keeps trying to
// connect until it succeeds (and again whenever OBS restarts).
// LOGGING: log config file I/O, OBS start, retries and connection changes here (see the rules in Logger.h).
// Never log the OBS WebSocket password.

#include "framework.h"
#include "ObsConnection.h"
#include "ClipsEngine.h"
#include "Logger.h"
#include "StatusWindow.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>

#include "third_party/nlohmann/json.hpp"

namespace ObsConnection
{
namespace
{
	// OBS-Talk always connects with these values, and ApplyObsWebSocketConfig() writes the same port and
	// password to OBS. The password is stored as plain text by design.
	const wchar_t       kHost[] = L"127.0.0.1";
	const INTERNET_PORT kPort = 4455;
	const wchar_t       kPassword[] = L"Password";

	const UINT_PTR kRetryTimer = 0x0B5;   // on the main window
	const UINT     kRetryMs = 3000;
	const UINT     kSlowRetryMs = 15000;
	const int      kFastRetries = 20;     // about a minute of quick retries while OBS starts
	const wchar_t  kWaitingForObsText[] = L"OBS is not running. Waiting for OBS to start...";

	enum class ConfigResult { Unchanged, Written, Failed };

	HWND          g_main = nullptr;
	HWND          g_statusBar = nullptr;
	ObsWebSocket* g_obs = nullptr;
	State         g_state = State::Disconnected;
	bool          g_shuttingDown = false;
	bool          g_restartNeeded = false;   // OBS was already running when its WebSocket settings changed
	DWORD         g_rejectedPid = 0;         // OBS process that rejected the password; wait for it to restart
	bool          g_waitingForObs = false;   // OBS is not running
	std::wstring  g_waitingText = kWaitingForObsText;
	int           g_failedAttempts = 0;
	bool          g_configErrorLogged = false;
	bool          g_wasConnected = false;    // OBS-Talk closes when OBS exits after this is set
	bool          g_closeRequested = false;
	bool          g_obsStartPending = false; // OBS was not running at startup; StartObsIfNotRunning starts it

	std::string ToUtf8(const std::wstring& w)
	{
		if (w.empty()) return {};
		int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
		std::string s(n, '\0');
		WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
		return s;
	}

	std::wstring Endpoint()
	{
		return std::wstring(kHost) + L":" + std::to_wstring(kPort);
	}

	void SetStatus(const std::wstring& text)
	{
		StatusWindow::SetValue(L"OBS", L"Status", text);
		if (g_statusBar)
			SendMessageW(g_statusBar, SB_SETTEXTW, 0, (LPARAM)text.c_str());
	}

	std::wstring ObsWebSocketConfigPath()
	{
		PWSTR appData = nullptr;
		std::wstring path;
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData)
		{
			path = appData;
			if (!path.empty() && path.back() != L'\\') path += L'\\';
			path += L"obs-studio\\plugin_config\\obs-websocket\\config.json";
		}
		if (appData) CoTaskMemFree(appData);
		return path;
	}

	// obs-websocket reads this file only when OBS starts. Only the keys OBS-Talk needs are changed;
	// other keys (e.g. alerts_enabled) are kept. Failures are logged once until the next success.
	ConfigResult ApplyObsWebSocketConfig()
	{
		const std::wstring path = ObsWebSocketConfigPath();
		if (path.empty())
		{
			if (!g_configErrorLogged)
				LOG_ERROR(L"Cannot update the OBS WebSocket settings: the Roaming AppData folder was not found");
			g_configErrorLogged = true;
			return ConfigResult::Failed;
		}

		nlohmann::json j = nlohmann::json::object();
		{
			std::ifstream in(path, std::ios::binary);
			if (in)
			{
				j = nlohmann::json::parse(in, nullptr, false);
				if (!j.is_object())
				{
					LOG_WARN(L"The OBS WebSocket config is not valid JSON; replacing it: " + path);
					j = nlohmann::json::object();
				}
			}
		}

		const nlohmann::json wanted = {
			{ "server_enabled", true },
			{ "server_port", (unsigned)kPort },
			{ "auth_required", true },
			{ "server_password", ToUtf8(kPassword) },
			{ "first_load", false },
		};
		std::wstring changed;
		for (const auto& item : wanted.items())
		{
			auto it = j.find(item.key());
			if (it != j.end() && *it == item.value()) continue;
			j[item.key()] = item.value();
			changed += (changed.empty() ? L"" : L", ") + std::wstring(item.key().begin(), item.key().end());
		}
		if (changed.empty())
		{
			g_configErrorLogged = false;
			return ConfigResult::Unchanged;
		}

		std::string text;
		try { text = j.dump(4); }
		catch (const std::exception& e)
		{
			if (!g_configErrorLogged)
				LOG_ERROR(std::string("Could not serialize the OBS WebSocket settings: ") + e.what());
			g_configErrorLogged = true;
			return ConfigResult::Failed;
		}
		std::error_code ec;
		std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out.write(text.data(), (std::streamsize)text.size());
		out.flush();
		if (!out.good())
		{
			if (!g_configErrorLogged)
				LOG_ERROR(L"Could not write the OBS WebSocket settings to " + path +
						  (ec ? L" (creating the folder failed with error " + std::to_wstring(ec.value()) + L")" : L""));
			g_configErrorLogged = true;
			return ConfigResult::Failed;
		}
		g_configErrorLogged = false;
		LOG_INFO(L"Updated the OBS WebSocket settings in " + path + L" (changed: " + changed + L"; port " +
				 std::to_wstring(kPort) + L", authentication on, password set: yes)");
		return ConfigResult::Written;
	}

	// Earlier versions kept the OBS host, port and password in Settings.json; they are now fixed.
	void RemoveOldSettings()
	{
		const std::wstring path = ClipsEngine::DataFolder() + L"\\Settings.json";
		nlohmann::json j;
		{
			std::ifstream in(path, std::ios::binary);
			if (!in) return;
			j = nlohmann::json::parse(in, nullptr, false);
		}
		if (!j.is_object() || !j.contains("obs")) return;
		j.erase("obs");
		std::string text;
		try { text = j.dump(2); }
		catch (const std::exception& e)
		{
			LOG_ERROR(std::string("Could not serialize Settings.json without the old OBS settings: ") + e.what());
			return;
		}
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out.write(text.data(), (std::streamsize)text.size());
		out.flush();
		if (out.good())
			LOG_INFO(L"Removed the old OBS connection settings from " + path);
		else
			LOG_ERROR(L"Could not remove the old OBS connection settings from " + path);
	}

	// Process ID of obs64.exe, or 0 when OBS is not running. Not logged: it runs on every retry.
	DWORD FindObsProcess()
	{
		HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snap == INVALID_HANDLE_VALUE)
		{
			LOG_WARN(L"Could not list running processes: " + Logger::Win32Error(GetLastError()));
			return 0;
		}
		PROCESSENTRY32W pe = { sizeof(pe) };
		DWORD pid = 0;
		for (BOOL ok = Process32FirstW(snap, &pe); ok && !pid; ok = Process32NextW(snap, &pe))
			if (_wcsicmp(pe.szExeFile, L"obs64.exe") == 0)
				pid = pe.th32ProcessID;
		CloseHandle(snap);
		return pid;
	}

	// OBS Studio's installer records its folder in HKLM\SOFTWARE\OBS Studio.
	std::wstring ObsInstallFolder()
	{
		wchar_t buf[MAX_PATH] = {};
		DWORD size = sizeof(buf);
		if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\OBS Studio", nullptr, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
						 nullptr, buf, &size) == ERROR_SUCCESS && buf[0])
		{
			LOG_DEBUG(std::wstring(L"OBS install folder from the registry: ") + buf);
			return buf;
		}
		wchar_t pf[MAX_PATH] = {};
		if (!GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH) && !GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH))
		{
			LOG_WARN(L"OBS install folder not found: no registry entry and no Program Files folder");
			return {};
		}
		LOG_DEBUG(std::wstring(L"OBS registry entry not found; trying ") + pf + L"\\obs-studio");
		return std::wstring(pf) + L"\\obs-studio";
	}

	// OBS must start in its bin folder or it cannot find its data files.
	bool StartObs()
	{
		std::wstring folder = ObsInstallFolder();
		if (folder.empty()) return false;
		if (folder.back() == L'\\') folder.pop_back();
		const std::wstring bin = folder + L"\\bin\\64bit";
		const std::wstring exe = bin + L"\\obs64.exe";
		if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			LOG_ERROR(L"Cannot start OBS: " + exe + L" not found (" + Logger::Win32Error(GetLastError()) + L")");
			return false;
		}
		LOG_INFO(L"Starting OBS: " + exe);
		const INT_PTR result = (INT_PTR)ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, bin.c_str(), SW_SHOWNORMAL);
		if (result <= 32)
			LOG_ERROR(L"Starting OBS failed (ShellExecute code " + std::to_wstring(result) + L", " +
					  Logger::Win32Error(GetLastError()) + L")");
		return result > 32;
	}

	bool IsIdle()
	{
		return g_state == State::Disconnected || g_state == State::Error;
	}

	void CALLBACK RetryProc(HWND hWnd, UINT, UINT_PTR id, DWORD);

	// Called when obs64.exe is not running. Once OBS-Talk has been connected, OBS exiting closes
	// OBS-Talk too (the main window may still ask about unsaved CLIPS rules).
	bool CloseIfObsExited()
	{
		if (!g_wasConnected || g_closeRequested || !g_main) return false;
		g_closeRequested = true;
		LOG_INFO(L"OBS has closed; closing OBS-Talk");
		SetStatus(L"OBS closed. Closing OBS-Talk...");
		PostMessageW(g_main, WM_CLOSE, 0, 0);
		return true;
	}

	void ScheduleRetry(UINT ms)
	{
		if (!g_shuttingDown && g_main)
			SetTimer(g_main, kRetryTimer, ms, RetryProc);
	}

	void StartConnect()
	{
		g_state = State::Connecting;
		SetStatus(L"Connecting to OBS at " + Endpoint() + L"...");
		g_obs->Connect(kHost, kPort, kPassword);
	}

	// Runs while not connected: waits for OBS to start (or restart) and then connects.
	void CALLBACK RetryProc(HWND hWnd, UINT, UINT_PTR id, DWORD)
	{
		KillTimer(hWnd, id);
		if (g_shuttingDown || !IsIdle()) return;

		const DWORD pid = FindObsProcess();
		if (!pid)
		{
			if (CloseIfObsExited())
			{
				ScheduleRetry(kRetryMs);   // keeps waiting if the user cancels the close
				return;
			}
			if (!g_waitingForObs)
			{
				LOG_INFO(L"OBS is not running; waiting for it to start");
				g_waitingForObs = true;
			}
			g_rejectedPid = 0;
			g_restartNeeded = false;
			g_failedAttempts = 0;
			ApplyObsWebSocketConfig();   // OBS loads it when it starts
			SetStatus(g_waitingText);
			ScheduleRetry(kRetryMs);
			return;
		}
		if (pid == g_rejectedPid)
		{
			ScheduleRetry(kRetryMs);   // the status bar already asks the user to restart OBS
			return;
		}
		if (g_waitingForObs)
		{
			LOG_INFO(L"OBS started (process " + std::to_wstring(pid) + L"); connecting");
			g_waitingForObs = false;
		}
		g_rejectedPid = 0;
		LOG_INFO(L"Retrying the OBS connection (attempt " + std::to_wstring(g_failedAttempts + 1) + L")");
		StartConnect();
	}

	void OnConnectFailed(const std::wstring& text)
	{
		const DWORD pid = FindObsProcess();
		if (!pid)
		{
			if (!CloseIfObsExited())
				SetStatus(g_waitingText);
			ScheduleRetry(kRetryMs);
			return;
		}

		// obs-websocket closes with code 4009 when the password is wrong. Retrying cannot help until
		// OBS restarts and reads the settings OBS-Talk wrote.
		if (text.find(L"(4009)") != std::wstring::npos)
		{
			LOG_WARN(L"OBS (process " + std::to_wstring(pid) + L") rejected the password; waiting for OBS to restart "
					 L"so it loads OBS-Talk's WebSocket settings");
			g_rejectedPid = pid;
			SetStatus(L"OBS rejected the password. Close and reopen OBS so it loads OBS-Talk's WebSocket settings.");
			ScheduleRetry(kRetryMs);
			return;
		}

		++g_failedAttempts;
		const UINT ms = g_failedAttempts < kFastRetries ? kRetryMs : kSlowRetryMs;
		const std::wstring retry = L"Retrying in " + std::to_wstring(ms / 1000) + L" s (attempt " +
								   std::to_wstring(g_failedAttempts) + L").";
		LOG_INFO(L"Could not connect to OBS (attempt " + std::to_wstring(g_failedAttempts) + L"); next try in " +
				 std::to_wstring(ms / 1000) + L" seconds");
		if (g_restartNeeded)
			SetStatus(L"Close and reopen OBS so it loads OBS-Talk's WebSocket settings. " + retry);
		else if (g_failedAttempts < kFastRetries)
			SetStatus(L"Waiting for OBS to accept connections... " + retry);
		else
			SetStatus(L"Cannot connect to OBS: " + text + L" " + retry);
		ScheduleRetry(ms);
	}
}

void Initialize(HWND mainWnd, HWND statusBar, ObsWebSocket& obs)
{
	g_main = mainWnd;
	g_statusBar = statusBar;
	g_obs = &obs;
	g_shuttingDown = false;
	LOG_INFO(L"Connecting to OBS at " + Endpoint() + L" automatically");
	RemoveOldSettings();

	const DWORD pid = FindObsProcess();
	SetStatus(L"Applying the OBS WebSocket settings...");
	const ConfigResult config = ApplyObsWebSocketConfig();
	if (config == ConfigResult::Unchanged)
		LOG_INFO(L"OBS WebSocket settings are already correct in " + ObsWebSocketConfigPath());

	if (pid)
	{
		LOG_INFO(L"OBS is already running (process " + std::to_wstring(pid) + L")");
		g_restartNeeded = config == ConfigResult::Written;
		if (g_restartNeeded)
			LOG_WARN(L"OBS was running when its WebSocket settings were updated; it uses them after it restarts");
		StartConnect();
		return;
	}

	// Starting OBS waits for the update check: an update restarts OBS-Talk, which must not leave a
	// freshly started OBS behind. RetryProc still connects if the user starts OBS meanwhile.
	LOG_INFO(L"OBS is not running; it will be started after the OBS-Talk update check");
	g_obsStartPending = true;
	g_waitingForObs = true;
	g_waitingText = L"Checking for OBS-Talk updates before starting OBS...";
	SetStatus(g_waitingText);
	ScheduleRetry(kRetryMs);
}

void StartObsIfNotRunning()
{
	if (!g_obsStartPending || g_shuttingDown || !g_main) return;
	g_obsStartPending = false;
	g_waitingText = kWaitingForObsText;
	if (!IsIdle())
	{
		LOG_INFO(L"OBS was started while OBS-Talk checked for updates; not starting it again");
		return;
	}
	if (const DWORD pid = FindObsProcess())
	{
		LOG_INFO(L"OBS was started while OBS-Talk checked for updates (process " + std::to_wstring(pid) + L"); connecting");
		KillTimer(g_main, kRetryTimer);
		g_waitingForObs = false;
		StartConnect();
		return;
	}

	KillTimer(g_main, kRetryTimer);
	g_waitingForObs = false;
	SetStatus(L"Starting OBS...");
	if (StartObs())
	{
		StartConnect();   // fails until OBS has started; OnConnectFailed() keeps retrying
		return;
	}
	LOG_WARN(L"OBS is not running and could not be started; waiting for the user to start it");
	g_waitingForObs = true;
	g_waitingText = L"Could not start OBS. Start OBS and OBS-Talk will connect automatically.";
	SetStatus(g_waitingText);
	ScheduleRetry(kRetryMs);
}

void Shutdown()
{
	LOG_DEBUG(L"Shutting down");
	g_shuttingDown = true;
	if (g_main) KillTimer(g_main, kRetryTimer);
	g_statusBar = nullptr;
}

void OnStateChanged(State state, const std::wstring& text)
{
	g_state = state;
	if (g_shuttingDown) return;
	switch (state)
	{
	case State::Connecting:
		SetStatus(L"Connecting to OBS at " + Endpoint() + L"...");
		break;
	case State::Connected:
		if (g_main) KillTimer(g_main, kRetryTimer);
		g_failedAttempts = 0;
		g_rejectedPid = 0;
		g_restartNeeded = false;
		g_waitingForObs = false;
		g_wasConnected = true;
		g_closeRequested = false;
		g_waitingText = L"OBS is not running. Waiting for OBS to start...";
		SetStatus(L"Connected to OBS at " + Endpoint());
		break;
	case State::Disconnected:
	case State::Error:
		OnConnectFailed(text);
		break;
	}
}

State CurrentState()
{
	return g_state;
}
}
