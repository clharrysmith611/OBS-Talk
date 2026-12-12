// ObsWebSocket.h : Minimal client for the obs-websocket v5 protocol (built into OBS Studio 28+).
//
// Uses the WinHTTP WebSocket API that ships with Windows, so no extra runtime is required.
// Callbacks are invoked on a background thread; marshal to the UI thread (e.g. PostMessage).

#pragma once

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "third_party/nlohmann/json.hpp"

class ObsWebSocket
{
public:
	enum class ConnectionState
	{
		Disconnected,
		Connecting,
		Connected,  // WebSocket open and Identify accepted by OBS
		Error,
	};

	std::function<void(ConnectionState, const std::wstring& message)> OnConnectionChanged;
	std::function<void(bool active, const std::wstring& outputState)> OnRecordStateChanged;
	std::function<void(bool active)> OnStreamStateChanged;
	std::function<void(const std::string& requestType, const std::wstring& error)> OnRequestFailed;

	ObsWebSocket() = default;
	~ObsWebSocket();

	ObsWebSocket(const ObsWebSocket&) = delete;
	ObsWebSocket& operator=(const ObsWebSocket&) = delete;

	void Connect(const std::wstring& host, INTERNET_PORT port, const std::wstring& password);
	void Disconnect();
	bool IsConnected() const { return m_identified; }

	// Sends an obs-websocket request (op 6). Returns false if not connected.
	bool SendRequest(const std::string& requestType, const nlohmann::json& requestData = nullptr);

	bool ToggleRecord() { return SendRequest("ToggleRecord"); }
	bool GetRecordStatus() { return SendRequest("GetRecordStatus"); }
	bool GetStreamStatus() { return SendRequest("GetStreamStatus"); }

private:
	void Run(std::wstring host, INTERNET_PORT port, std::string password);
	bool OpenWebSocket(const std::wstring& host, INTERNET_PORT port, std::wstring& error);
	void ReceiveLoop(const std::string& password);
	void HandleMessage(const nlohmann::json& msg, const std::string& password);
	bool SendJson(const nlohmann::json& msg);
	void CloseHandles();
	void ReportState(ConnectionState state, const std::wstring& message);

	std::thread m_thread;
	std::mutex m_handleMutex;  // guards the handles below and serializes sends
	HINTERNET m_session = nullptr;
	HINTERNET m_connection = nullptr;
	HINTERNET m_request = nullptr;
	HINTERNET m_webSocket = nullptr;

	std::atomic<bool> m_stopping{ false };
	std::atomic<bool> m_running{ false };
	std::atomic<bool> m_identified{ false };
	std::atomic<uint64_t> m_nextRequestId{ 1 };
};
