// ObsWebSocket.cpp : obs-websocket v5 client built on WinHTTP WebSockets.
//
// Protocol reference: https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md
//
// LOGGING: log every connection step, protocol event, request and failure here (see the rules in Logger.h).
// Never log the password or the Identify message's authentication string.

#include "framework.h"
#include "ObsWebSocket.h"
#include "Logger.h"

#include <bcrypt.h>
#include <wincrypt.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

using nlohmann::json;

namespace
{
	// obs-websocket OpCodes
	constexpr int OpHello = 0;
	constexpr int OpIdentify = 1;
	constexpr int OpIdentified = 2;
	constexpr int OpEvent = 5;
	constexpr int OpRequest = 6;
	constexpr int OpRequestResponse = 7;

	constexpr int RpcVersion = 1;
	constexpr int EventSubscriptionConfig = 1 << 1;   // CurrentSceneCollectionChanged, ...
	constexpr int EventSubscriptionScenes = 1 << 2;   // CurrentProgramSceneChanged, SceneCreated, SceneRemoved, ...
	constexpr int EventSubscriptionInputs = 1 << 3;   // InputMuteStateChanged, InputCreated, InputRemoved, InputNameChanged, ...
	constexpr int EventSubscriptionOutputs = 1 << 6;  // RecordStateChanged, StreamStateChanged, ...
	constexpr int EventSubscriptionSceneItems = 1 << 7;  // SceneItemCreated, SceneItemRemoved, ...
	constexpr int EventSubscriptionMediaInputs = 1 << 8;  // MediaInputPlaybackStarted, MediaInputPlaybackEnded, MediaInputActionTriggered
	constexpr int EventSubscriptionUi = 1 << 10;  // StudioModeStateChanged, ...

	// OBS_SOURCE_CONTROLLABLE_MEDIA in OBS's source output flags (inputKindCaps): the input can be played, paused and stopped.
	constexpr long long ControllableMediaCap = 1LL << 13;
	// OBS_SOURCE_VIDEO in OBS's source output flags (inputKindCaps): the input has video.
	constexpr long long VideoCap = 1LL << 0;

	constexpr USHORT CloseCodeAuthenticationFailed = 4009;

	// The string member 'key' of a JSON object, or "" when it is missing or not a string.
	std::string StringMember(const json& object, const char* key)
	{
		if (!object.is_object()) return {};
		const auto it = object.find(key);
		return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
	}

	std::wstring Utf8ToWide(const std::string& s)
	{
		if (s.empty()) return {};
		int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring out(len, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len);
		return out;
	}

	std::string WideToUtf8(const std::wstring& s)
	{
		if (s.empty()) return {};
		int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
		std::string out(len, '\0');
		WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len, nullptr, nullptr);
		return out;
	}

	std::wstring WinHttpErrorText(DWORD error)
	{
		wchar_t* buffer = nullptr;
		DWORD len = FormatMessageW(
			FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			GetModuleHandleW(L"winhttp.dll"), error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
		std::wstring text = len ? std::wstring(buffer, len) : L"Error " + std::to_wstring(error);
		if (buffer) LocalFree(buffer);
		while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
			text.pop_back();

		if (error == ERROR_WINHTTP_CANNOT_CONNECT || error == ERROR_WINHTTP_TIMEOUT)
			text += L" - is OBS running with the WebSocket server enabled?";
		return text;
	}

	std::vector<BYTE> Sha256(const std::string& data)
	{
		std::vector<BYTE> hash(32);
		BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
			reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), (ULONG)data.size(),
			hash.data(), (ULONG)hash.size());
		return hash;
	}

	std::string Base64(const std::vector<BYTE>& data)
	{
		DWORD len = 0;
		const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
		CryptBinaryToStringA(data.data(), (DWORD)data.size(), flags, nullptr, &len);
		std::string out(len, '\0');
		CryptBinaryToStringA(data.data(), (DWORD)data.size(), flags, out.data(), &len);
		out.resize(len);
		return out;
	}

	// base64(sha256(base64(sha256(password + salt)) + challenge))
	std::string ComputeAuthentication(const std::string& password, const std::string& salt, const std::string& challenge)
	{
		std::string secret = Base64(Sha256(password + salt));
		return Base64(Sha256(secret + challenge));
	}

	std::wstring FriendlyOutputState(const std::string& state)
	{
		if (state == "OBS_WEBSOCKET_OUTPUT_STARTING") return L"Starting...";
		if (state == "OBS_WEBSOCKET_OUTPUT_STARTED") return L"Recording";
		if (state == "OBS_WEBSOCKET_OUTPUT_STOPPING") return L"Stopping...";
		if (state == "OBS_WEBSOCKET_OUTPUT_STOPPED") return L"Stopped";
		if (state == "OBS_WEBSOCKET_OUTPUT_PAUSED") return L"Paused";
		if (state == "OBS_WEBSOCKET_OUTPUT_RESUMED") return L"Recording";
		return Utf8ToWide(state);
	}

	// The mediaState of a GetMediaInputStatus response in lowercase without its prefix: OBS_MEDIA_STATE_PLAYING ->
	// "playing". Inputs that cannot play media answer OBS_MEDIA_STATE_NONE ("none").
	std::string MediaStateName(const json& data)
	{
		std::string state = StringMember(data, "mediaState");
		const std::string prefix = "OBS_MEDIA_STATE_";
		if (state.compare(0, prefix.size(), prefix) == 0)
			state.erase(0, prefix.size());
		std::transform(state.begin(), state.end(), state.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		return state.empty() ? "none" : state;
	}

	// Whether an inputKind is one of OBS's own media inputs: Media Source, VLC Video Source or Image Slide Show.
	// Versioned kinds such as slideshow_v2 end in _v and a number.
	bool IsMediaKind(std::string kind)
	{
		const size_t v = kind.rfind("_v");
		if (v != std::string::npos && v + 2 < kind.size() &&
			std::all_of(kind.begin() + v + 2, kind.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
			kind.erase(v);
		return kind == "ffmpeg_source" || kind == "vlc_source" || kind == "slideshow";
	}

	// Whether an inputKind only has audio, for obs-websocket versions without inputKindCaps: the audio capture inputs of
	// Windows, macOS and Linux, and any kind with "audio" in its name.
	bool IsAudioOnlyKind(const std::string& kind)
	{
		for (const char* prefix : { "wasapi_", "coreaudio_", "pulse_", "alsa_", "jack_", "sndio_" })
			if (kind.compare(0, strlen(prefix), prefix) == 0)
				return true;
		return kind.find("audio") != std::string::npos;
	}
}

ObsWebSocket::~ObsWebSocket()
{
	Disconnect();
}

void ObsWebSocket::Connect(const std::wstring& host, INTERNET_PORT port, const std::wstring& password)
{
	Disconnect();
	LOG_INFO(L"Connecting to OBS at " + host + L":" + std::to_wstring(port) +
			 L" (password set: " + (password.empty() ? L"no" : L"yes") + L")");
	m_stopping = false;
	m_running = true;
	m_thread = std::thread(&ObsWebSocket::Run, this, host, port, WideToUtf8(password));
}

void ObsWebSocket::Disconnect()
{
	bool wasRunning = m_running;
	if (wasRunning)
		LOG_INFO(L"Disconnecting from OBS");
	m_stopping = true;
	{
		// Closing the handles aborts any blocking WinHTTP call on the worker thread.
		std::lock_guard<std::mutex> lock(m_handleMutex);
		if (m_webSocket)
			WinHttpWebSocketShutdown(m_webSocket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
		CloseHandles();
	}
	if (m_thread.joinable())
		m_thread.join();

	m_identified = false;
	m_running = false;
	if (wasRunning)
		ReportState(ConnectionState::Disconnected, L"Disconnected");
}

bool ObsWebSocket::SendRequest(const std::string& requestType, const json& requestData, std::string* sentRequestId)
{
	if (!m_identified)
	{
		LOG_WARN("Request " + requestType + " not sent: not connected to OBS");
		return false;
	}

	const std::string requestId = std::to_string(m_nextRequestId++);
	json d = {
		{ "requestType", requestType },
		{ "requestId", requestId },
	};
	if (!requestData.is_null())
		d["requestData"] = requestData;

	LOG_DEBUG("Sending request " + requestType + " (id " + requestId + ")" +
			  (requestData.is_null() ? std::string() : " data " + requestData.dump()));
	if (SendJson({ { "op", OpRequest }, { "d", d } }))
	{
		if (sentRequestId)
			*sentRequestId = requestId;
		return true;
	}
	LOG_ERROR("Sending request " + requestType + " failed");
	return false;
}

bool ObsWebSocket::SendRequestWithResponse(const std::string& requestType, const json& requestData, ResponseHandler handler)
{
	if (!m_identified)
	{
		LOG_WARN("Request " + requestType + " not sent: not connected to OBS");
		return false;
	}

	// The handler is registered before sending, so a fast response always finds it.
	const std::string requestId = std::to_string(m_nextRequestId++);
	{
		std::lock_guard<std::mutex> lock(m_responseMutex);
		m_responseHandlers[requestId] = std::move(handler);
	}
	json d = {
		{ "requestType", requestType },
		{ "requestId", requestId },
	};
	if (!requestData.is_null())
		d["requestData"] = requestData;

	LOG_DEBUG("Sending request " + requestType + " (id " + requestId + ", response handled by the caller)" +
			  (requestData.is_null() ? std::string() : " data " + requestData.dump()));
	if (SendJson({ { "op", OpRequest }, { "d", d } }))
		return true;
	LOG_ERROR("Sending request " + requestType + " failed");
	std::lock_guard<std::mutex> lock(m_responseMutex);
	m_responseHandlers.erase(requestId);
	return false;
}

bool ObsWebSocket::HandleResponseCallback(const std::string& requestId, bool succeeded, const json& status, const json& data)
{
	ResponseHandler handler;
	{
		std::lock_guard<std::mutex> lock(m_responseMutex);
		const auto it = m_responseHandlers.find(requestId);
		if (it == m_responseHandlers.end())
			return false;
		handler = std::move(it->second);
		m_responseHandlers.erase(it);
	}
	const int code = status.contains("code") && status["code"].is_number_integer() ? status["code"].get<int>() : 0;
	const std::wstring comment = Utf8ToWide(StringMember(status, "comment"));
	LOG_DEBUG("Response to request id " + requestId + (succeeded ? " succeeded" : " failed with code " + std::to_string(code)));
	if (!handler)
		return true;
	try
	{
		handler(succeeded, code, comment, data.is_object() ? data : json::object());
	}
	catch (const std::exception& e)
	{
		LOG_ERROR("The response handler of request id " + requestId + " failed: " + e.what());
	}
	return true;
}

void ObsWebSocket::Run(std::wstring host, INTERNET_PORT port, std::string password)
{
	LOG_DEBUG(L"WebSocket worker thread started");
	{
		std::lock_guard<std::mutex> lock(m_responseMutex);
		m_responseHandlers.clear();
	}
	m_scanInputs.clear();
	m_audioRequests.clear();
	m_audioPending = 0;
	m_audioScanDone = false;
	m_audioScene.clear();
	m_audioScenesSeen.clear();
	m_audioInputsSeen.clear();
	m_audioOrder.clear();
	m_audioMuted.clear();
	m_mediaAsked.clear();
	m_mediaAnswers.clear();
	m_inputCaps.clear();
	m_mediaOrder.clear();
	m_media.clear();
	m_mediaStatusRequests.clear();
	ReportState(ConnectionState::Connecting, L"Connecting to " + host + L":" + std::to_wstring(port) + L"...");

	std::wstring error;
	if (OpenWebSocket(host, port, error))
	{
		ReceiveLoop(password);
	}
	else if (!m_stopping)
	{
		ReportState(ConnectionState::Error, error);
	}

	m_identified = false;
	{
		std::lock_guard<std::mutex> lock(m_handleMutex);
		CloseHandles();
	}
	{
		std::lock_guard<std::mutex> lock(m_responseMutex);
		if (!m_responseHandlers.empty())
			LOG_DEBUG("Dropped " + std::to_string(m_responseHandlers.size()) + " request(s) still waiting for a response");
		m_responseHandlers.clear();
	}
	m_running = false;
	LOG_DEBUG(L"WebSocket worker thread ended");
}

bool ObsWebSocket::OpenWebSocket(const std::wstring& host, INTERNET_PORT port, std::wstring& error)
{
	HINTERNET request = nullptr;
	{
		std::lock_guard<std::mutex> lock(m_handleMutex);
		if (m_stopping) return false;

		m_session = WinHttpOpen(L"OBS-Talk/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!m_session) { error = WinHttpErrorText(GetLastError()); return false; }

		// Resolve, connect, send, receive. Receive is 0 (infinite) so an idle WebSocket is not dropped.
		WinHttpSetTimeouts(m_session, 5000, 5000, 5000, 0);

		m_connection = WinHttpConnect(m_session, host.c_str(), port, 0);
		if (!m_connection) { error = WinHttpErrorText(GetLastError()); return false; }

		m_request = WinHttpOpenRequest(m_connection, L"GET", L"/", nullptr,
			WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
		if (!m_request) { error = WinHttpErrorText(GetLastError()); return false; }

		if (!WinHttpSetOption(m_request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0))
		{
			error = WinHttpErrorText(GetLastError());
			return false;
		}
		request = m_request;
	}

	// Blocking network calls run without the lock so Disconnect() can abort them.
	LOG_DEBUG(L"Sending the WebSocket upgrade request to " + host + L":" + std::to_wstring(port));
	const wchar_t* headers = L"Sec-WebSocket-Protocol: obswebsocket.json\r\n";
	if (!WinHttpSendRequest(request, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
		!WinHttpReceiveResponse(request, nullptr))
	{
		error = WinHttpErrorText(GetLastError());
		return false;
	}

	DWORD status = 0;
	DWORD statusSize = sizeof(status);
	WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
		WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
	if (status != HTTP_STATUS_SWITCH_PROTOCOLS)
	{
		error = L"Server did not accept the WebSocket upgrade (HTTP " + std::to_wstring(status) + L")";
		return false;
	}

	std::lock_guard<std::mutex> lock(m_handleMutex);
	if (m_stopping || !m_request) return false;

	m_webSocket = WinHttpWebSocketCompleteUpgrade(m_request, 0);
	if (!m_webSocket) { error = WinHttpErrorText(GetLastError()); return false; }

	WinHttpCloseHandle(m_request);
	m_request = nullptr;
	LOG_INFO(L"WebSocket opened (HTTP 101); waiting for OBS Hello");
	return true;
}

void ObsWebSocket::ReceiveLoop(const std::string& password)
{
	HINTERNET webSocket;
	{
		std::lock_guard<std::mutex> lock(m_handleMutex);
		webSocket = m_webSocket;
	}
	if (!webSocket) return;

	std::string message;
	std::vector<BYTE> chunk(16 * 1024);

	while (!m_stopping)
	{
		DWORD bytesRead = 0;
		WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
		DWORD err = WinHttpWebSocketReceive(webSocket, chunk.data(), (DWORD)chunk.size(), &bytesRead, &type);
		if (err == ERROR_WINHTTP_TIMEOUT)
			continue;
		if (err != NO_ERROR)
		{
			if (!m_stopping)
				ReportState(ConnectionState::Error, L"Connection lost: " + WinHttpErrorText(err));
			return;
		}

		if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
		{
			USHORT closeStatus = 0;
			char reason[WINHTTP_WEB_SOCKET_MAX_CLOSE_REASON_LENGTH + 1] = {};
			DWORD reasonLength = 0;
			WinHttpWebSocketQueryCloseStatus(webSocket, &closeStatus, reason, sizeof(reason) - 1, &reasonLength);

			if (!m_stopping)
			{
				std::wstring text = L"OBS closed the connection (" + std::to_wstring(closeStatus) + L")";
				if (reasonLength)
					text += L": " + Utf8ToWide(std::string(reason, reasonLength));
				if (closeStatus == CloseCodeAuthenticationFailed)
					text += L" - check the password from OBS > Tools > WebSocket Server Settings > Show Connect Info.";
				ReportState(ConnectionState::Error, text);
			}
			else
				LOG_DEBUG(L"WebSocket closed during disconnect (" + std::to_wstring(closeStatus) + L")");
			return;
		}

		message.append(reinterpret_cast<const char*>(chunk.data()), bytesRead);
		if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
			continue;

		if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
		{
			json msg = json::parse(message, nullptr, false);
			if (!msg.is_discarded() && msg.is_object())
				HandleMessage(msg, password);
			else
				LOG_WARN(L"Ignored a message from OBS that is not a JSON object (" + std::to_wstring(message.size()) + L" bytes)");
		}
		else
			LOG_DEBUG(L"Ignored a binary message from OBS (" + std::to_wstring(message.size()) + L" bytes)");
		message.clear();
	}
}

void ObsWebSocket::HandleMessage(const json& msg, const std::string& password)
{
	const int op = msg.value("op", -1);
	const json d = msg.value("d", json::object());

	switch (op)
	{
	case OpHello:
	{
		const bool authRequired = d.contains("authentication");
		LOG_INFO("Hello from obs-websocket " + d.value("obsWebSocketVersion", std::string("?")) + " (rpc " +
				 std::to_string(d.value("rpcVersion", 0)) + "); authentication required: " + (authRequired ? "yes" : "no"));
		if (authRequired && password.empty())
			LOG_WARN(L"OBS requires a password but none is set");
		json identify = {
			{ "rpcVersion", RpcVersion },
			{ "eventSubscriptions", EventSubscriptionConfig | EventSubscriptionScenes | EventSubscriptionInputs |
									 EventSubscriptionOutputs | EventSubscriptionSceneItems | EventSubscriptionMediaInputs |
									 EventSubscriptionUi },
		};
		if (d.contains("authentication"))
		{
			const json& auth = d["authentication"];
			identify["authentication"] = ComputeAuthentication(
				password, auth.value("salt", ""), auth.value("challenge", ""));
		}
		if (!SendJson({ { "op", OpIdentify }, { "d", identify } }))
			LOG_ERROR(L"Sending Identify to OBS failed");
		else
			LOG_DEBUG(L"Identify sent");
		break;
	}

	case OpIdentified:
		LOG_DEBUG("Identified by OBS (negotiated rpc " + std::to_string(d.value("negotiatedRpcVersion", 0)) + ")");
		m_identified = true;
		ReportState(ConnectionState::Connected, L"Connected to OBS");
		GetRecordStatus();
		GetStreamStatus();
		GetStudioModeEnabled();
		break;

	case OpEvent:
	{
		const std::string eventType = d.value("eventType", "");
		if (eventType == "RecordStateChanged")
		{
			const json data = d.value("eventData", json::object());
			LOG_INFO("Recording state changed: " + data.value("outputState", std::string("?")) +
					 (data.value("outputPath", json()).is_string() ? " (" + data["outputPath"].get<std::string>() + ")" : std::string()));
			if (OnRecordStateChanged)
				OnRecordStateChanged(data.value("outputActive", false), FriendlyOutputState(data.value("outputState", "")));
		}
		else if (eventType == "StreamStateChanged")
		{
			const json data = d.value("eventData", json::object());
			LOG_INFO("Streaming state changed: " + data.value("outputState", std::string("?")));
			if (OnStreamStateChanged)
				OnStreamStateChanged(data.value("outputActive", false));
		}
		else if (eventType == "StudioModeStateChanged")
		{
			const bool enabled = d.value("eventData", json::object()).value("studioModeEnabled", false);
			LOG_INFO(std::string("Studio mode ") + (enabled ? "enabled" : "disabled"));
			if (OnStudioModeChanged)
				OnStudioModeChanged(enabled);
		}
		else if (eventType == "CurrentProgramSceneChanged")
		{
			const json data = d.value("eventData", json::object());
			const std::string scene = data.value("sceneName", std::string());
			LOG_INFO("Current program scene changed to \"" + scene + "\"");
			if (OnCurrentSceneChanged)
				OnCurrentSceneChanged(Utf8ToWide(scene));
			StartAudioScan(scene, "the program scene changed");
		}
		else if (eventType == "InputMuteStateChanged")
		{
			const json data = d.value("eventData", json::object());
			const std::string input = StringMember(data, "inputName");
			const bool muted = data.contains("inputMuted") && data["inputMuted"].is_boolean() && data["inputMuted"].get<bool>();
			LOG_INFO("Input \"" + input + "\" " + (muted ? "muted" : "unmuted"));
			auto it = m_audioMuted.find(input);
			if (it != m_audioMuted.end() && it->second.first != muted)
			{
				it->second.first = muted;
				PublishAudioSources();
			}
		}
		else if (eventType == "SceneItemCreated" || eventType == "SceneItemRemoved")
		{
			// A source was added to or removed from the current scene, or a scene or group inside it.
			const std::string scene = StringMember(d.value("eventData", json::object()), "sceneName");
			if (m_audioScenesSeen.count(scene))
				StartAudioScan(m_audioScene, "a source was added or removed");
			else
				LOG_DEBUG("OBS event " + eventType + " in scene \"" + scene + "\"");
			StartSourceScan("a source was added to or removed from a scene");
		}
		else if (eventType == "SceneItemListReindexed")
		{
			LOG_DEBUG("OBS event " + eventType + " in scene \"" + StringMember(d.value("eventData", json::object()), "sceneName") + "\"");
			StartSourceScan("the sources of a scene were reordered");
		}
		else if (eventType == "SceneItemEnableStateChanged")
		{
			const json data = d.value("eventData", json::object());
			const std::string scene = StringMember(data, "sceneName");
			const long long itemId = data.contains("sceneItemId") && data["sceneItemId"].is_number_integer()
				? data["sceneItemId"].get<long long>() : -1;
			const bool enabled = data.contains("sceneItemEnabled") && data["sceneItemEnabled"].is_boolean() &&
				data["sceneItemEnabled"].get<bool>();
			std::string source;
			const auto items = m_sourceItems.find(scene);
			if (items != m_sourceItems.end())
				for (SourceScanItem& item : items->second)
					if (item.itemId == itemId)
					{
						item.enabled = enabled;
						source = item.name;
					}
			LOG_INFO("Scene item " + std::to_string(itemId) + (source.empty() ? std::string() : " (\"" + source + "\")") +
					 " in \"" + scene + "\" " + (enabled ? "enabled" : "disabled"));
			if (OnSceneItemEnabled && itemId >= 0)
				OnSceneItemEnabled(Utf8ToWide(scene), itemId, enabled);
		}
		else if (eventType == "InputCreated" || eventType == "InputRemoved" || eventType == "InputNameChanged")
		{
			// A new input may be a global audio device (OBS Settings > Audio), which is in no scene.
			const json data = d.value("eventData", json::object());
			const std::string input = StringMember(data, eventType == "InputNameChanged" ? "oldInputName" : "inputName");
			if (!m_audioScene.empty() && (eventType == "InputCreated" || m_audioInputsSeen.count(input)))
				StartAudioScan(m_audioScene, "an input was created, removed or renamed");
			else
				LOG_DEBUG("OBS event " + eventType + " for input \"" + input + "\"");
			if (eventType != "InputCreated")
				StartSourceScan("an input was removed or renamed");
			if (OnInputChanged)
				OnInputChanged(eventType, Utf8ToWide(input),
							   eventType == "InputNameChanged" ? Utf8ToWide(StringMember(data, "inputName")) : std::wstring());
		}
		else if (eventType == "InputVolumeChanged")
		{
			// Sent many times a second while a volume slider is dragged; not logged.
		}
		else if (eventType == "MediaInputPlaybackStarted" || eventType == "MediaInputPlaybackEnded")
		{
			const std::string input = StringMember(d.value("eventData", json::object()), "inputName");
			const std::string state = eventType == "MediaInputPlaybackStarted" ? "playing" : "ended";
			LOG_INFO("Media input \"" + input + "\" " + (state == "playing" ? "started playing" : "ended"));
			const auto answer = m_mediaAnswers.find(input);
			if (answer != m_mediaAnswers.end())
				answer->second.state = state;
			const auto media = m_media.find(input);
			if (media != m_media.end() && media->second.state != state)
			{
				media->second.state = state;
				PublishMediaSources();
			}
		}
		else if (eventType == "MediaInputActionTriggered")
		{
			// Played, paused, stopped, restarted, next or previous (from OBS-Talk, OBS or anything else): ask for the new state.
			const json data = d.value("eventData", json::object());
			const std::string input = StringMember(data, "inputName");
			LOG_INFO("Media input \"" + input + "\" action " + StringMember(data, "mediaAction"));
			RefreshMediaState(input, "a media action was triggered");
		}
		else if (eventType == "SceneCreated" || eventType == "SceneRemoved" || eventType == "SceneNameChanged" ||
				 eventType == "SceneListChanged" || eventType == "CurrentSceneCollectionChanged")
		{
			// The scenes changed, so the spoken scene names must be matched again.
			LOG_INFO("OBS event " + eventType + "; asking for the scene list again");
			if (!GetSceneList())
				LOG_WARN(L"Could not ask OBS for the scene list after a scene change");
		}
		else
			LOG_DEBUG("OBS event " + eventType);
		break;
	}

	case OpRequestResponse:
	{
		const std::string requestType = d.value("requestType", "");
		const json status = d.value("requestStatus", json::object());
		const json data = d.value("responseData", json::object());

		if (HandleResponseCallback(StringMember(d, "requestId"), status.value("result", false), status, data) ||
			HandleAudioScanResponse(StringMember(d, "requestId"), status.value("result", false), data) ||
			HandleSourceScanResponse(StringMember(d, "requestId"), status.value("result", false), data) ||
			HandleMediaStatusResponse(StringMember(d, "requestId"), status.value("result", false), data))
			break;

		if (!status.value("result", false))
		{
			std::wstring error = Utf8ToWide(status.value("comment", "Request failed"));
			error += L" (code " + std::to_wstring(status.value("code", 0)) + L")";
			LOG_WARN(Utf8ToWide("Request " + requestType + " (id " + d.value("requestId", std::string("?")) + ") failed: ") + error);
			if (OnRequestFailed)
				OnRequestFailed(requestType, error);
		}
		else if (requestType == "GetRecordStatus")
		{
			const bool active = data.value("outputActive", false);
			const bool paused = data.value("outputPaused", false);
			LOG_INFO(std::string("Record status: ") + (active ? (paused ? "paused" : "recording") : "stopped"));
			if (OnRecordStateChanged)
				OnRecordStateChanged(active, active ? (paused ? L"Paused" : L"Recording") : L"Stopped");
		}
		else if (requestType == "GetStreamStatus")
		{
			const bool active = data.value("outputActive", false);
			const bool reconnecting = data.value("outputReconnecting", false);
			LOG_INFO(std::string("Stream status: ") + (active ? (reconnecting ? "reconnecting" : "streaming") : "stopped"));
			if (OnStreamStateChanged)
				OnStreamStateChanged(active);
		}
		else if (requestType == "GetStudioModeEnabled")
		{
			const bool enabled = data.value("studioModeEnabled", false);
			LOG_INFO(std::string("Studio mode: ") + (enabled ? "enabled" : "disabled"));
			if (OnStudioModeChanged)
				OnStudioModeChanged(enabled);
		}
		else if (requestType == "GetSceneList")
		{
			// sceneIndex 0 is the bottom scene in OBS's Scenes list; sort so the top scene comes first.
			std::vector<std::pair<long long, SceneInfo>> indexed;
			const json scenes = data.value("scenes", json::array());
			if (scenes.is_array())
			{
				for (const json& s : scenes)
				{
					if (!s.is_object() || !s.contains("sceneName") || !s["sceneName"].is_string())
						continue;
					SceneInfo info;
					info.name = Utf8ToWide(s["sceneName"].get<std::string>());
					if (s.contains("sceneUuid") && s["sceneUuid"].is_string())
						info.uuid = Utf8ToWide(s["sceneUuid"].get<std::string>());
					const long long index = s.contains("sceneIndex") && s["sceneIndex"].is_number_integer()
						? s["sceneIndex"].get<long long>() : -1;
					indexed.emplace_back(index, std::move(info));
				}
			}
			else
				LOG_WARN(L"GetSceneList response has no scenes array");
			std::stable_sort(indexed.begin(), indexed.end(),
				[](const auto& a, const auto& b) { return a.first > b.first; });
			std::vector<SceneInfo> list;
			list.reserve(indexed.size());
			std::wstring names;
			m_sourceScenes.clear();
			for (auto& entry : indexed)
			{
				names += (names.empty() ? L"\"" : L", \"") + entry.second.name + L"\"";
				m_sourceScenes.push_back(WideToUtf8(entry.second.name));
				list.push_back(std::move(entry.second));
			}
			const json current = data.value("currentProgramSceneName", json());
			LOG_INFO(L"Scene list: " + std::to_wstring(list.size()) + L" scene(s): " + names + L"; current program scene: " +
					 (current.is_string() ? L"\"" + Utf8ToWide(current.get<std::string>()) + L"\"" : std::wstring(L"(none)")));
			if (OnSceneList)
				OnSceneList(list);
			if (current.is_string() && OnCurrentSceneChanged)
				OnCurrentSceneChanged(Utf8ToWide(current.get<std::string>()));
			if (current.is_string())
				StartAudioScan(current.get<std::string>(), "the scene list was read");
			StartSourceScan("the scene list was read");
		}
		else
			LOG_DEBUG("Request " + requestType + " (id " + d.value("requestId", std::string("?")) + ") succeeded");
		if (OnRequestCompleted && d.contains("requestId") && d["requestId"].is_string())
			OnRequestCompleted(d["requestId"].get<std::string>(), status.value("result", false));
		// Record, stream and studio mode state changes arrive through the RecordStateChanged, StreamStateChanged and
		// StudioModeStateChanged events.
		break;
	}

	default:
		LOG_DEBUG("Ignored obs-websocket message with op " + std::to_string(op));
		break;
	}
}

bool ObsWebSocket::SendJson(const json& msg)
{
	const std::string text = msg.dump();
	std::lock_guard<std::mutex> lock(m_handleMutex);
	if (!m_webSocket)
	{
		LOG_WARN(L"Cannot send to OBS: the WebSocket is not open");
		return false;
	}

	// The message itself is not logged: Identify carries the authentication string.
	const DWORD err = WinHttpWebSocketSend(m_webSocket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
		const_cast<char*>(text.data()), (DWORD)text.size());
	if (err != NO_ERROR)
		LOG_ERROR(L"Sending op " + std::to_wstring(msg.value("op", -1)) + L" to OBS failed: " + WinHttpErrorText(err));
	return err == NO_ERROR;
}

// Caller must hold m_handleMutex.
void ObsWebSocket::CloseHandles()
{
	for (HINTERNET* handle : { &m_webSocket, &m_request, &m_connection, &m_session })
	{
		if (*handle)
		{
			WinHttpCloseHandle(*handle);
			*handle = nullptr;
		}
	}
}

void ObsWebSocket::ReportState(ConnectionState state, const std::wstring& message)
{
	switch (state)
	{
	case ConnectionState::Disconnected: LOG_INFO(L"State: Disconnected - " + message); break;
	case ConnectionState::Connecting:   LOG_INFO(L"State: Connecting - " + message); break;
	case ConnectionState::Connected:    LOG_INFO(L"State: Connected - " + message); break;
	case ConnectionState::Error:        LOG_ERROR(L"State: Error - " + message); break;
	}
	if (OnConnectionChanged)
		OnConnectionChanged(state, message);
}

// Finds the inputs with audio in a scene: GetSceneItemList for the scene and for every nested scene,
// GetGroupSceneItemList for every group, GetSpecialInputs for the global audio devices, then GetInputMute for every
// input (it fails for inputs without audio). OnAudioSources is called when every response has arrived.
// The same scan finds the media inputs of the scene: GetMediaInputStatus for every input in it and GetInputList for
// the inputKindCaps of every input; OnMediaSources is called with OnAudioSources.
void ObsWebSocket::StartAudioScan(const std::string& sceneName, const char* reason)
{
	if (sceneName.empty()) return;
	++m_audioScan;
	m_audioPending = 0;
	m_audioScanDone = false;
	m_audioScene = sceneName;
	m_audioScenesSeen = { sceneName };
	m_audioInputsSeen.clear();
	m_audioOrder.clear();
	m_audioMuted.clear();
	m_mediaAsked.clear();
	m_mediaAnswers.clear();
	m_inputCaps.clear();
	m_scanInputs.clear();
	LOG_INFO("Scanning the audio and media sources of scene \"" + sceneName + "\" (" + reason + ")");
	SendAudioScanRequest("GetSceneItemList", json{ { "sceneName", sceneName } }, sceneName, false);
	SendAudioScanRequest("GetSpecialInputs", nullptr, "", true);
	SendAudioScanRequest("GetInputList", nullptr, "", false);
	if (m_audioPending == 0)
		LOG_WARN("Could not scan the audio sources of scene \"" + sceneName + "\": no request was sent");
}

void ObsWebSocket::SendAudioScanRequest(const std::string& requestType, const json& requestData, const std::string& name, bool global,
										const std::string& kind)
{
	std::string requestId;
	if (!SendRequest(requestType, requestData, &requestId))
		return;
	m_audioRequests[requestId] = AudioScanRequest{ requestType, name, global, m_audioScan, kind };
	++m_audioPending;
}

bool ObsWebSocket::HandleAudioScanResponse(const std::string& requestId, bool succeeded, const json& data)
{
	const auto it = m_audioRequests.find(requestId);
	if (it == m_audioRequests.end())
		return false;
	const AudioScanRequest request = it->second;
	m_audioRequests.erase(it);
	if (request.scan != m_audioScan)
	{
		LOG_DEBUG("Dropped the " + request.requestType + " response of an older audio scan");
		return true;
	}

	if (request.requestType == "GetInputMute")
	{
		if (succeeded)
		{
			const bool muted = data.contains("inputMuted") && data["inputMuted"].is_boolean() && data["inputMuted"].get<bool>();
			m_audioOrder.push_back(request.name);
			m_audioMuted[request.name] = { muted, request.global };
		}
		else
			LOG_DEBUG("Input \"" + request.name + "\" has no audio");
	}
	else if (request.requestType == "GetMediaInputStatus")
	{
		if (succeeded)
		{
			m_mediaAsked.push_back(request.name);
			m_mediaAnswers[request.name] = MediaInfo{ request.kind, MediaStateName(data) };
		}
		else
			LOG_DEBUG("GetMediaInputStatus failed for input \"" + request.name + "\"");
	}
	else if (!succeeded)
		LOG_WARN(request.requestType + (request.name.empty() ? std::string() : " for \"" + request.name + "\"") +
				 " failed while scanning the audio sources");
	else if (request.requestType == "GetInputList")
	{
		// inputKindCaps is only sent by newer obs-websocket versions; without it media inputs are found by their kind.
		const json inputs = data.value("inputs", json::array());
		if (inputs.is_array())
			for (const json& input : inputs)
			{
				const std::string name = StringMember(input, "inputName");
				if (!name.empty() && input.contains("inputKindCaps") && input["inputKindCaps"].is_number_integer())
					m_inputCaps[name] = input["inputKindCaps"].get<long long>();
			}
	}
	else if (request.requestType == "GetSpecialInputs")
	{
		for (const char* key : { "desktop1", "desktop2", "mic1", "mic2", "mic3", "mic4" })
		{
			const std::string input = StringMember(data, key);
			if (!input.empty() && m_audioInputsSeen.insert(input).second)
				SendAudioScanRequest("GetInputMute", json{ { "inputName", input } }, input, true);
		}
	}
	else
		HandleAudioScanItems(data);

	if (--m_audioPending <= 0)
	{
		m_audioPending = 0;
		m_audioScanDone = true;
		PublishAudioSources();
		FinishMediaScan();
		FinishVideoScan();
	}
	return true;
}

// A GetSceneItemList or GetGroupSceneItemList response: looks into nested scenes and groups, and asks every input
// whether it is muted and what its media state is.
void ObsWebSocket::HandleAudioScanItems(const json& data)
{
	const json items = data.value("sceneItems", json::array());
	if (!items.is_array())
		return;
	for (const json& item : items)
	{
		const std::string name = StringMember(item, "sourceName");
		if (name.empty())
			continue;
		const std::string type = StringMember(item, "sourceType");
		const bool isGroup = item.contains("isGroup") && item["isGroup"].is_boolean() && item["isGroup"].get<bool>();
		if (isGroup)
		{
			if (m_audioScenesSeen.insert(name).second)
				SendAudioScanRequest("GetGroupSceneItemList", json{ { "sceneName", name } }, name, false);
		}
		else if (type == "OBS_SOURCE_TYPE_SCENE")
		{
			if (m_audioScenesSeen.insert(name).second)
				SendAudioScanRequest("GetSceneItemList", json{ { "sceneName", name } }, name, false);
		}
		else if (m_audioInputsSeen.insert(name).second)
		{
			m_scanInputs.emplace_back(name, StringMember(item, "inputKind"));
			SendAudioScanRequest("GetInputMute", json{ { "inputName", name } }, name, false);
			SendAudioScanRequest("GetMediaInputStatus", json{ { "inputName", name } }, name, false, StringMember(item, "inputKind"));
		}
	}
}

void ObsWebSocket::PublishAudioSources()
{
	if (!m_audioScanDone)
		return;
	std::vector<AudioSource> sources;
	std::string names;
	for (const bool global : { false, true })
		for (const std::string& name : m_audioOrder)
		{
			const auto& [muted, isGlobal] = m_audioMuted[name];
			if (isGlobal != global)
				continue;
			sources.push_back(AudioSource{ Utf8ToWide(name), muted, isGlobal });
			names += (names.empty() ? "\"" : ", \"") + name + "\"" + (muted ? " (muted)" : "") + (isGlobal ? " (global)" : "");
		}
	LOG_INFO("Audio sources of scene \"" + m_audioScene + "\": " + std::to_string(sources.size()) +
			 (names.empty() ? std::string() : ": " + names));
	if (OnAudioSources)
		OnAudioSources(Utf8ToWide(m_audioScene), sources);
}

// Picks the media inputs from the inputs that answered GetMediaInputStatus: those whose inputKindCaps say they are
// controllable media or, with obs-websocket versions without inputKindCaps, OBS's own media kinds and any input that
// reports a media state.
void ObsWebSocket::FinishMediaScan()
{
	m_mediaOrder.clear();
	m_media.clear();
	for (const std::string& name : m_mediaAsked)
	{
		const MediaInfo& info = m_mediaAnswers[name];
		const auto caps = m_inputCaps.find(name);
		const bool media = caps != m_inputCaps.end() ? (caps->second & ControllableMediaCap) != 0
			: IsMediaKind(info.kind) || info.state != "none";
		if (!media)
			continue;
		m_mediaOrder.push_back(name);
		m_media[name] = info;
	}
	PublishMediaSources();
}

// Asks OBS for the media state of a media input of the current scene; HandleMediaStatusResponse publishes it.
void ObsWebSocket::RefreshMediaState(const std::string& input, const char* reason)
{
	if (!m_media.count(input) && !m_mediaAnswers.count(input))
	{
		LOG_DEBUG("Media input \"" + input + "\" is not in the current scene; its state is not followed");
		return;
	}
	std::string requestId;
	if (!SendRequest("GetMediaInputStatus", json{ { "inputName", input } }, &requestId))
	{
		LOG_WARN("Could not ask OBS for the media state of \"" + input + "\" (" + reason + ")");
		return;
	}
	LOG_DEBUG("Asking OBS for the media state of \"" + input + "\" (" + reason + ")");
	m_mediaStatusRequests[requestId] = input;
}

bool ObsWebSocket::HandleMediaStatusResponse(const std::string& requestId, bool succeeded, const json& data)
{
	const auto it = m_mediaStatusRequests.find(requestId);
	if (it == m_mediaStatusRequests.end())
		return false;
	const std::string input = it->second;
	m_mediaStatusRequests.erase(it);
	if (!succeeded)
	{
		LOG_WARN("Could not read the media state of \"" + input + "\"");
		return true;
	}
	const std::string state = MediaStateName(data);
	const auto answer = m_mediaAnswers.find(input);
	if (answer != m_mediaAnswers.end())
		answer->second.state = state;
	const auto media = m_media.find(input);
	if (media == m_media.end() || media->second.state == state)
		return true;
	LOG_INFO("Media input \"" + input + "\" is now " + state);
	media->second.state = state;
	PublishMediaSources();
	return true;
}

void ObsWebSocket::PublishMediaSources()
{
	if (!m_audioScanDone)
		return;
	std::vector<MediaSource> sources;
	std::string names;
	for (const std::string& name : m_mediaOrder)
	{
		const MediaInfo& info = m_media[name];
		sources.push_back(MediaSource{ Utf8ToWide(name), Utf8ToWide(info.kind), Utf8ToWide(info.state) });
		names += (names.empty() ? "\"" : ", \"") + name + "\" (" + info.state + ")";
	}
	LOG_INFO("Media sources of scene \"" + m_audioScene + "\": " + std::to_string(sources.size()) +
			 (names.empty() ? std::string() : ": " + names));
	if (OnMediaSources)
		OnMediaSources(Utf8ToWide(m_audioScene), sources);
}

// Picks the inputs with video from the inputs of the scan: those whose inputKindCaps say they have video or, with
// obs-websocket versions without inputKindCaps, every input whose kind is not an audio capture.
void ObsWebSocket::FinishVideoScan()
{
	std::vector<VideoSource> sources;
	std::string names;
	for (const auto& [name, kind] : m_scanInputs)
	{
		const auto caps = m_inputCaps.find(name);
		const bool video = caps != m_inputCaps.end() ? (caps->second & VideoCap) != 0 : !IsAudioOnlyKind(kind);
		if (!video)
			continue;
		sources.push_back(VideoSource{ Utf8ToWide(name), Utf8ToWide(kind) });
		names += (names.empty() ? "\"" : ", \"") + name + "\" (" + (kind.empty() ? std::string("unknown kind") : kind) + ")";
	}
	LOG_INFO("Video sources of scene \"" + m_audioScene + "\": " + std::to_string(sources.size()) +
			 (names.empty() ? std::string() : ": " + names));
	if (OnVideoSources)
		OnVideoSources(Utf8ToWide(m_audioScene), sources);
}

// Reads the sources of every scene in the last scene list: GetSceneItemList for each scene and GetGroupSceneItemList
// for each group found in them. OnSceneSources is called when every response has arrived.
void ObsWebSocket::StartSourceScan(const char* reason)
{
	++m_sourceScan;
	m_sourcePending = 0;
	m_sourceItems.clear();
	if (m_sourceScenes.empty())
	{
		LOG_DEBUG(std::string("No scenes to scan for sources (") + reason + ")");
		PublishSceneSources();
		return;
	}
	LOG_INFO("Scanning the sources of " + std::to_string(m_sourceScenes.size()) + " scene(s) (" + reason + ")");
	for (const std::string& scene : m_sourceScenes)
		SendSourceScanRequest("GetSceneItemList", scene);
	if (m_sourcePending == 0)
		LOG_WARN("Could not scan the sources of the scenes: no request was sent");
}

void ObsWebSocket::SendSourceScanRequest(const std::string& requestType, const std::string& sceneName)
{
	std::string requestId;
	if (!SendRequest(requestType, json{ { "sceneName", sceneName } }, &requestId))
		return;
	m_sourceRequests[requestId] = SourceScanRequest{ sceneName, m_sourceScan };
	m_sourceItems.emplace(sceneName, std::vector<SourceScanItem>{});
	++m_sourcePending;
}

bool ObsWebSocket::HandleSourceScanResponse(const std::string& requestId, bool succeeded, const json& data)
{
	const auto it = m_sourceRequests.find(requestId);
	if (it == m_sourceRequests.end())
		return false;
	const SourceScanRequest request = it->second;
	m_sourceRequests.erase(it);
	if (request.scan != m_sourceScan)
	{
		LOG_DEBUG("Dropped the sources of \"" + request.sceneName + "\" from an older source scan");
		return true;
	}

	if (!succeeded)
		LOG_WARN("Could not read the sources of \"" + request.sceneName + "\" while scanning the sources of the scenes");
	else
	{
		// sceneItemIndex 0 is the bottom source in OBS's Sources list; sort so the top source comes first.
		std::vector<std::pair<long long, SourceScanItem>> indexed;
		const json items = data.value("sceneItems", json::array());
		if (items.is_array())
			for (const json& item : items)
			{
				SourceScanItem source;
				source.name = StringMember(item, "sourceName");
				source.uuid = StringMember(item, "sourceUuid");
				source.isGroup = item.contains("isGroup") && item["isGroup"].is_boolean() && item["isGroup"].get<bool>();
				source.itemId = item.contains("sceneItemId") && item["sceneItemId"].is_number_integer()
					? item["sceneItemId"].get<long long>() : -1;
				source.enabled = !item.contains("sceneItemEnabled") || !item["sceneItemEnabled"].is_boolean() ||
					item["sceneItemEnabled"].get<bool>();
				if (source.name.empty() || (!source.isGroup && StringMember(item, "sourceType") == "OBS_SOURCE_TYPE_SCENE"))
					continue;
				const long long index = item.contains("sceneItemIndex") && item["sceneItemIndex"].is_number_integer()
					? item["sceneItemIndex"].get<long long>() : -1;
				indexed.emplace_back(index, std::move(source));
			}
		std::stable_sort(indexed.begin(), indexed.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
		std::vector<SourceScanItem>& list = m_sourceItems[request.sceneName];
		list.clear();
		for (auto& entry : indexed)
		{
			if (entry.second.isGroup && !m_sourceItems.count(entry.second.name))
				SendSourceScanRequest("GetGroupSceneItemList", entry.second.name);
			list.push_back(std::move(entry.second));
		}
	}

	if (--m_sourcePending <= 0)
	{
		m_sourcePending = 0;
		PublishSceneSources();
	}
	return true;
}

void ObsWebSocket::PublishSceneSources()
{
	std::map<std::wstring, std::vector<SceneSource>> sources;
	size_t count = 0;
	for (const std::string& scene : m_sourceScenes)
	{
		std::vector<SceneSource>& list = sources[Utf8ToWide(scene)];
		std::string names;
		for (const SourceScanItem& item : m_sourceItems[scene])
		{
			list.push_back(SceneSource{ Utf8ToWide(item.name), Utf8ToWide(item.uuid), item.isGroup, 0, Utf8ToWide(scene),
										item.itemId, item.enabled });
			names += (names.empty() ? "\"" : ", \"") + item.name + "\"" + (item.enabled ? "" : " (disabled)");
			if (!item.isGroup)
				continue;
			for (const SourceScanItem& child : m_sourceItems[item.name])
			{
				list.push_back(SceneSource{ Utf8ToWide(child.name), Utf8ToWide(child.uuid), child.isGroup, 1, Utf8ToWide(item.name),
											child.itemId, child.enabled });
				names += ", \"" + child.name + "\" (in group" + (child.enabled ? ")" : ", disabled)");
			}
		}
		count += list.size();
		LOG_DEBUG("Sources of scene \"" + scene + "\": " + std::to_string(list.size()) + (names.empty() ? std::string() : ": " + names));
	}
	LOG_INFO("Source scan done: " + std::to_string(count) + " source(s) in " + std::to_string(m_sourceScenes.size()) + " scene(s)");
	if (OnSceneSources)
		OnSceneSources(sources);
}
