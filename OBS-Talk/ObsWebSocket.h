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
	// Whether OBS is in studio mode: from GetStudioModeEnabled and the StudioModeStateChanged event.
	std::function<void(bool enabled)> OnStudioModeChanged;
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

	struct SceneSource
	{
		std::wstring name;    // the OBS source name
		std::wstring uuid;    // empty with obs-websocket versions that do not report source UUIDs
		bool isGroup = false;
		int depth = 0;        // 0 for a source in the scene, 1 for a source inside a group in the scene
		std::wstring parent;  // the scene or group the source is in: the sceneName of its scene item requests
		long long itemId = -1;  // its sceneItemId in that scene or group
		bool enabled = true;  // shown in OBS (the eye in the Sources list)
	};
	// The sources in every scene, by scene name, each in the order OBS shows them (top first), a group followed by its
	// sources. Scenes placed inside a scene are not listed (they are named as scenes). Sent after every scene list and
	// whenever a source is added to or removed from a scene, reordered or renamed.
	std::function<void(const std::map<std::wstring, std::vector<SceneSource>>& sources)> OnSceneSources;
	// A source in a scene or group was enabled (shown) or disabled (hidden): the SceneItemEnableStateChanged event.
	std::function<void(const std::wstring& sceneName, long long itemId, bool enabled)> OnSceneItemEnabled;
	// An input was created, removed or renamed: the InputCreated, InputRemoved and InputNameChanged events (eventType).
	// inputName is the old name of a renamed input and newInputName its new name (empty for the other events).
	std::function<void(const std::string& eventType, const std::wstring& inputName, const std::wstring& newInputName)> OnInputChanged;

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

	struct MediaSource
	{
		std::wstring name;   // the OBS input name
		std::wstring kind;   // its inputKind, e.g. ffmpeg_source (Media Source), vlc_source or slideshow
		std::wstring state;  // playing, paused, stopped, ended, opening, buffering, error or none
	};
	// The media inputs (inputs OBS can play, pause and stop: Media Source, VLC Video Source, Image Slide Show, ...) in the
	// current program scene, including its nested scenes and groups. Sent after every scan of the scene (with the audio
	// sources) and whenever one of them starts or ends playing or is played, paused, stopped or restarted.
	std::function<void(const std::wstring& sceneName, const std::vector<MediaSource>& sources)> OnMediaSources;

	struct VideoSource
	{
		std::wstring name;  // the OBS input name
		std::wstring kind;  // its inputKind, e.g. dshow_input (Video Capture Device), ffmpeg_source or image_source
	};
	// The inputs with video (cameras, media files, images, browser sources, captures, ...) in the current program scene,
	// including its nested scenes and groups, in the order they were found. Sent after every scan of the scene (with the
	// audio and media sources).
	std::function<void(const std::wstring& sceneName, const std::vector<VideoSource>& sources)> OnVideoSources;

	// The response to a request sent by SendRequestWithResponse: whether OBS reports success, its requestStatus code
	// (e.g. 600 when the resource was not found) and comment, and its responseData (an empty object when none).
	using ResponseHandler = std::function<void(bool succeeded, int code, const std::wstring& comment, const nlohmann::json& data)>;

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
	// Sends a request whose response goes to 'handler' (on the worker thread) instead of OnRequestFailed and
	// OnRequestCompleted. Returns false, without calling the handler, when the request was not sent. Handlers still
	// waiting when the connection ends are dropped without being called.
	bool SendRequestWithResponse(const std::string& requestType, const nlohmann::json& requestData, ResponseHandler handler);

	bool ToggleRecord() { return SendRequest("ToggleRecord"); }
	bool GetRecordStatus() { return SendRequest("GetRecordStatus"); }
	bool GetStreamStatus() { return SendRequest("GetStreamStatus"); }
	bool GetStudioModeEnabled() { return SendRequest("GetStudioModeEnabled"); }
	bool GetSceneList() { return SendRequest("GetSceneList"); }

private:
	void Run(std::wstring host, INTERNET_PORT port, std::string password);
	bool OpenWebSocket(const std::wstring& host, INTERNET_PORT port, std::wstring& error);
	void ReceiveLoop(const std::string& password);
	void HandleMessage(const nlohmann::json& msg, const std::string& password);
	bool SendJson(const nlohmann::json& msg);
	void CloseHandles();
	void ReportState(ConnectionState state, const std::wstring& message);

	// Audio and media source scan of the current program scene. Runs on the worker thread only (started from responses
	// and events), so its state needs no lock.
	void StartAudioScan(const std::string& sceneName, const char* reason);
	void SendAudioScanRequest(const std::string& requestType, const nlohmann::json& requestData, const std::string& name, bool global,
							  const std::string& kind = {});
	// Handles a response to a request sent by the scan; false when the response is for another request.
	bool HandleAudioScanResponse(const std::string& requestId, bool succeeded, const nlohmann::json& data);
	void HandleAudioScanItems(const nlohmann::json& data);
	void PublishAudioSources();

	// Media sources found by the scan: their play state is kept up to date from the media input events.
	void FinishMediaScan();
	void RefreshMediaState(const std::string& input, const char* reason);
	// Handles a response to a GetMediaInputStatus sent by RefreshMediaState; false when it is for another request.
	bool HandleMediaStatusResponse(const std::string& requestId, bool succeeded, const nlohmann::json& data);
	void PublishMediaSources();
	// Picks the inputs with video from the inputs found by the scan and calls OnVideoSources.
	void FinishVideoScan();
	// Calls the SendRequestWithResponse handler of a response; false when the response is for another request.
	bool HandleResponseCallback(const std::string& requestId, bool succeeded, const nlohmann::json& status, const nlohmann::json& data);

	// Source scan of every scene in the last scene list (GetSceneItemList, then GetGroupSceneItemList for every group),
	// for OnSceneSources. Runs on the worker thread only, like the audio scan.
	void StartSourceScan(const char* reason);
	void SendSourceScanRequest(const std::string& requestType, const std::string& sceneName);
	// Handles a response to a request sent by the scan; false when the response is for another request.
	bool HandleSourceScanResponse(const std::string& requestId, bool succeeded, const nlohmann::json& data);
	void PublishSceneSources();

	struct SourceScanItem
	{
		std::string name;
		std::string uuid;
		bool isGroup = false;
		long long itemId = -1;
		bool enabled = true;
	};
	struct SourceScanRequest
	{
		std::string sceneName;  // scene or group name
		uint64_t scan = 0;
	};
	std::map<std::string, SourceScanRequest> m_sourceRequests;  // requestId -> scan request waiting for its response
	uint64_t m_sourceScan = 0;                // number of the latest scan; responses to older scans are dropped
	int m_sourcePending = 0;                  // requests of the latest scan still waiting for a response
	std::vector<std::string> m_sourceScenes;  // the scenes of the last scene list, top first
	std::map<std::string, std::vector<SourceScanItem>> m_sourceItems;  // scene or group -> its sources, top first

	struct AudioScanRequest
	{
		std::string requestType;
		std::string name;  // scene, group or input name
		bool global = false;
		uint64_t scan = 0;
		std::string kind;  // the inputKind of the input (GetMediaInputStatus)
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

	struct MediaInfo
	{
		std::string kind;
		std::string state;  // playing, paused, stopped, ended, opening, buffering, error or none
	};
	std::vector<std::string> m_mediaAsked;              // inputs that answered GetMediaInputStatus in the latest scan, in order
	std::map<std::string, MediaInfo> m_mediaAnswers;    // their inputKind and media state
	std::map<std::string, long long> m_inputCaps;       // input -> inputKindCaps from GetInputList (newer obs-websocket only)
	std::vector<std::string> m_mediaOrder;              // media inputs of the latest finished scan, in order
	std::map<std::string, MediaInfo> m_media;           // media input -> its kind and current state
	std::map<std::string, std::string> m_mediaStatusRequests;  // requestId -> media input whose state is being refreshed
	std::vector<std::pair<std::string, std::string>> m_scanInputs;  // inputs found by the latest scan, in order, with their inputKind

	std::mutex m_responseMutex;  // guards m_responseHandlers (SendRequestWithResponse may be called on any thread)
	std::map<std::string, ResponseHandler> m_responseHandlers;  // requestId -> handler waiting for its response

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
