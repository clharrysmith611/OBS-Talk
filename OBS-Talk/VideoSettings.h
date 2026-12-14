#pragma once

#include <windows.h>
#include <string>
#include <vector>

#include "ObsWebSocket.h"

// Video and image settings of the sources of the current OBS scene, changed by voice ("OBS increase brightness of
// camera", "OBS reset camera"). See "Video Commands" in the help and ADDING-COMMANDS.md.
//
// - Cameras (Video Capture Device, inputKind dshow_input) are changed in the camera itself through DirectShow
//   (IAMVideoProcAmp: brightness, contrast, hue, saturation, sharpness, gamma, white balance, backlight compensation,
//   gain; IAMCameraControl: exposure, focus, zoom, pan, tilt, roll, iris), like OBS's Configure Video dialog. Only the
//   settings the camera supports are offered. OBS connects at 127.0.0.1, so its cameras are this PC's cameras.
// - Every other source with video (media files such as MP4, images such as JPG, browser sources, captures, ...), and
//   the settings a camera does not support itself, use two OBS filters that OBS-Talk adds to the source when first
//   needed: "OBS-Talk Color Correction" (brightness, contrast, hue, saturation, gamma, opacity) and "OBS-Talk Sharpen"
//   (sharpness).
// - Increase and decrease change a setting by 5% of its full range; reset restores its default. Resetting "all"
//   restores every camera setting and the OBS-Talk filters of the source.
//
// The rules get (obs-video-source "OBS input name" "spoken name") and (obs-video-control "OBS input name" setting
// hardware|filter) facts, and call (video-adjust "OBS input name" setting increase|decrease|reset), which calls Adjust.
// Every function must be called on the UI thread, except PostVideoSources.
namespace VideoSettings
{
	// Posted to the main window with a heap-allocated std::function<void()> in lParam; pass lParam to RunPosted.
	constexpr UINT WM_APP_VIDEO_TASK = WM_APP + 17;

	// Starts the DirectShow worker thread. 'window' is the main window, which receives WM_APP_VIDEO_TASK.
	void Initialize(HWND window, ObsWebSocket& obs);
	// Stops the worker thread and drops work still waiting. Call when the main window is destroyed.
	void Shutdown();
	// Runs (and frees) the task of a WM_APP_VIDEO_TASK message.
	void RunPosted(LPARAM lParam);

	// The video sources of the current scene (ObsWebSocket::OnVideoSources); may be called on any thread.
	void PostVideoSources(const std::wstring& scene, const std::vector<ObsWebSocket::VideoSource>& sources);
	// Clears the video sources and their facts when OBS is no longer connected.
	void OnConnectionChanged(bool connected);
	// Gives the rules the spoken names again (call when the spoken source names changed).
	void RepublishNames();

	// (video-adjust "OBS input name" setting action) from a rule: setting is a setting symbol such as brightness or
	// white-balance, or all (reset only); action is increase, decrease or reset. Starts the change and returns true, or
	// returns false when it cannot be started (not connected, not a video source of the current scene, or a setting the
	// source does not have). The result is reported later in the Status window, the log and a toast.
	bool Adjust(const std::string& source, const std::string& setting, const std::string& action);
}
