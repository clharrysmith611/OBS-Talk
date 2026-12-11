#pragma once

#include <windows.h>
#include <string>

#include "ObsWebSocket.h"

// Automatic connection to OBS Studio; there are no connection settings for the user to edit.
// At startup the obs-websocket server settings (enabled, port 4455, password "Password") are written
// to %APPDATA%\obs-studio\plugin_config\obs-websocket\config.json, which OBS reads when it starts.
// OBS is started if it is not running, and OBS-Talk keeps trying to connect to 127.0.0.1:4455 until it
// succeeds, and again whenever the connection is lost. Progress is shown in the main window's status bar.
// Once connected, OBS-Talk closes itself when OBS exits.
// Every function must be called on the UI thread.
namespace ObsConnection
{
	using State = ObsWebSocket::ConnectionState;

	// Writes OBS's WebSocket settings, starts OBS if needed and starts connecting.
	// statusBar is the main window's status bar control, where progress and errors are shown.
	void Initialize(HWND mainWnd, HWND statusBar, ObsWebSocket& obs);
	// Stops pending retries. Call when the main window is destroyed.
	void Shutdown();

	// The main window forwards ObsWebSocket connection changes here.
	void OnStateChanged(State state, const std::wstring& text);
	State CurrentState();
}
