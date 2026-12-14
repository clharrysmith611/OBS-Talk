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
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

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
	// Every request response from OBS, with the requestId given by SendRequest and whether OBS reports success.
	std::function<void(const std::string& requestId, bool succeeded)> OnRequestCompleted;

	struct SceneInfo
	{
		std::wstring name;
		std::wstring uuid;  // empty with obs-websocket versions that do not report scene UUIDs
	};
	// The GetSceneList response, in the order OBS shows the scenes (top first).
	std::function<void(const std::vector<SceneInfo>& scenes)> OnSceneList;
	// The program scene OBS is showing: from GetSceneList and the CurrentProgramSceneChanged event.
	std::function<void(const std::wstring& sceneName)> OnCurrentSceneChanged;

	struct AudioSource
	{
		std::wstring name;    // the OBS input name
		bool muted = false;
		bool global = false;  // a global audio device (OBS Settings > Audio), heard in every scene
	};
	// The inputs with audio in the current program scene (including its nested scenes and groups), then the global
	// audio devices. Sent after every scan (the program scene changed, or sources were added, removed or renamed)
	// and whenever one of them is muted or unmuted.
	std::function<void(const std::wstring& sceneName, const std::vector<AudioSource>& sources)> OnAudioSources;

	ObsWebSocket() = default;
	~ObsWebSocket();

	ObsWebSocket(const ObsWebSocket&) = delete;
	ObsWebSocket& operator=(const ObsWebSocket&) = delete;

	void Connect(const std::wstring& host, INTERNET_PORT port, const std::wstring& password);
	void Disconnect();
	bool IsConnected() const { return m_identified; }

	// Sends an obs-websocket request (op 6). Returns false if not connected. 'sentRequestId' receives the
	// requestId of a sent request (matched by OnRequestCompleted).
	bool SendRequest(const std::string& requestType, const nlohmann::json& requestData = nullptr, std::string* sentRequestId = nullptr);

	bool ToggleRecord() { return SendRequest("ToggleRecord"); }
	bool GetRecordStatus() { return SendRequest("GetRecordStatus"); }
	bool GetStreamStatus() { return SendRequest("GetStreamStatus"); }
	bool GetSceneList() { return SendRequest("GetSceneList"); }

private:
	void Run(std::wstring host, INTERNET_PORT port, std::string password);
	bool OpenWebSocket(const std::wstring& host, INTERNET_PORT port, std::wstring& error);
	void ReceiveLoop(const std::string& password);
	void HandleMessage(const nlohmann::json& msg, const std::string& password);
	bool SendJson(const nlohmann::json& msg);
	void CloseHandles();
	void ReportState(ConnectionState state, const std::wstring& message);

	// Audio source scan of the current program scene. Runs on the worker thread only (started from responses and
	// events), so its state needs no lock.
	void StartAudioScan(const std::string& sceneName, const char* reason);
	void SendAudioScanRequest(const std::string& requestType, const nlohmann::json& requestData, const std::string& name, bool global);
	// Handles a response to a request sent by the scan; false when the response is for another request.
	bool HandleAudioScanResponse(const std::string& requestId, bool succeeded, const nlohmann::json& data);
	void HandleAudioScanItems(const nlohmann::json& data);
	void PublishAudioSources();

	struct AudioScanRequest
	{
		std::string requestType;
		std::string name;  // scene, group or input name
		bool global = false;
		uint64_t scan = 0;
	};
	std::map<std::string, AudioScanRequest> m_audioRequests;  // requestId -> scan request waiting for its response
	uint64_t m_audioScan = 0;                // number of the latest scan; responses to older scans are dropped
	int m_audioPending = 0;                  // requests of the latest scan still waiting for a response
	bool m_audioScanDone = false;
	std::string m_audioScene;                // the program scene of the latest scan
	std::set<std::string> m_audioScenesSeen; // scenes and groups the latest scan looked into
	std::set<std::string> m_audioInputsSeen; // inputs the latest scan asked about
	std::vector<std::string> m_audioOrder;   // inputs with audio, in the order they were asked about
	std::map<std::string, std::pair<bool, bool>> m_audioMuted;  // input with audio -> (muted, global)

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
