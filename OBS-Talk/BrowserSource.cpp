// BrowserSource.cpp : the OBS-Talk browser, an OBS Browser source opened and closed by voice (see BrowserSource.h).
// LOGGING: log every open and close, each step's failure and the browser's state changes (see the rules in Logger.h).

#include "framework.h"
#include "BrowserSource.h"
#include "Logger.h"
#include "StatusWindow.h"
#include "Toast.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>

using nlohmann::json;

namespace BrowserSource
{
namespace
{
	constexpr char kName[] = "OBS-Talk Browser";
	constexpr wchar_t kNameW[] = L"OBS-Talk Browser";
	constexpr char kKind[] = "browser_source";
	constexpr char kUrl[] = "https://www.google.com";
	constexpr int kResourceNotFound = 600;       // obs-websocket RequestStatus::ResourceNotFound
	constexpr int kResourceAlreadyExists = 601;  // obs-websocket RequestStatus::ResourceAlreadyExists
	constexpr int kAlignTopLeft = 5;             // OBS_ALIGN_TOP | OBS_ALIGN_LEFT

	// The Custom CSS of the browser source (it replaces OBS's default CSS). The page fills the source without margins
	// and still scrolls up and down with the mouse wheel and keyboard in the Interact window, but never shows a scroll
	// bar or scrolls sideways, and scrolling past the end does not bounce or scroll the page behind it.
	constexpr char kCss[] = R"CSS(html, body {
  margin: 0 !important;
  padding: 0 !important;
  height: 100%;
  overflow-x: hidden !important;
  overflow-y: auto !important;
  overscroll-behavior: none;
  scrollbar-width: none !important;
}

::-webkit-scrollbar {
  display: none !important;
  width: 0 !important;
  height: 0 !important;
}
)CSS";

	std::atomic<HWND> g_postWindow{ nullptr };
	ObsWebSocket* g_obs = nullptr;
	bool g_initialized = false;
	bool g_busy = false;  // an open or close is in progress (UI thread)

	std::wstring FromUtf8(const std::string& s)
	{
		if (s.empty()) return {};
		const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring out(len, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), len);
		return out;
	}

	std::wstring Reason(const std::wstring& comment, int code)
	{
		return (comment.empty() ? std::wstring(L"OBS reported an error") : comment) + L" (code " + std::to_wstring(code) + L")";
	}

	// Runs a function on the UI thread (through the main window), from any thread.
	void Post(std::function<void()> task)
	{
		const HWND window = g_postWindow.load();
		if (!window)
			return;
		auto payload = new std::function<void()>(std::move(task));
		if (!PostMessageW(window, WM_APP_BROWSER_TASK, 0, (LPARAM)payload))
		{
			LOG_WARN(L"Posting a browser result to the main window failed: " + Logger::Win32Error(GetLastError()));
			delete payload;
		}
	}

	void SetState(const std::wstring& state)
	{
		StatusWindow::SetValue(L"Browser", L"State", state, true);
	}

	// Ends an open or close (on the UI thread): the log, the Status window and, when it worked, a toast.
	void Finish(bool ok, const std::wstring& text, const std::wstring& toast, const std::wstring& state)
	{
		if (!g_initialized) return;
		g_busy = false;
		if (ok) LOG_INFO(L"Browser: " + text);
		else LOG_WARN(L"Browser: " + text);
		StatusWindow::SetValue(L"Browser", L"Last action", text, true);
		StatusWindow::AddEvent(L"Browser", text);
		if (!state.empty())
			SetState(state);
		if (ok && !toast.empty() && Toast::IsEnabled())
		{
			const std::wstring shown = L"\u2713 " + toast;
			Toast::Show(shown);
			StatusWindow::SetValue(L"Toast", L"Last toast", L"\"" + shown + L"\"", true);
			StatusWindow::AddEvent(L"Toast", L"Showed \"" + shown + L"\"");
		}
	}

	void PostFinish(bool ok, const std::wstring& text, const std::wstring& toast, const std::wstring& state)
	{
		Post([ok, text, toast, state] { Finish(ok, text, toast, state); });
	}

	// The steps below run on the ObsWebSocket worker thread (in response handlers), one request after another.

	// Opens OBS's Interact window for the browser, then reports 'text'.
	void OpenInteract(const std::wstring& text, const std::wstring& toast, const std::wstring& state)
	{
		const bool sent = g_obs->SendRequestWithResponse("OpenInputInteractDialog", json{ { "inputName", kName } },
			[text, toast, state](bool ok, int code, const std::wstring& comment, const json&)
			{
				if (ok)
				{
					LOG_INFO(L"Opened the Interact window of \"" + std::wstring(kNameW) + L"\"");
					PostFinish(true, text, toast, state);
				}
				else
					PostFinish(true, text + L", but its Interact window could not be opened: " + Reason(comment, code), toast, state);
			});
		if (!sent)
			PostFinish(false, text + L", but its Interact window could not be opened: not connected to OBS", L"", state);
	}

	// Moves the new scene item above every other source of the scene (in obs-websocket, the highest index is the top).
	void MoveToTop(const std::string& scene, long long itemId, std::function<void()> then)
	{
		const bool sent = g_obs->SendRequestWithResponse("GetSceneItemList", json{ { "sceneName", scene } },
			[scene, itemId, then](bool ok, int code, const std::wstring& comment, const json& data)
			{
				if (!ok)
				{
					LOG_WARN(L"Could not read the sources of scene \"" + FromUtf8(scene) + L"\" to put the browser on top: " + Reason(comment, code));
					then();
					return;
				}
				long long top = -1, current = -1;
				for (const json& item : data.value("sceneItems", json::array()))
				{
					const long long index = item.value("sceneItemIndex", -1LL);
					top = (std::max)(top, index);
					if (item.value("sceneItemId", -1LL) == itemId)
						current = index;
				}
				if (top < 0 || current == top)
				{
					LOG_DEBUG(L"The browser is already the top source of scene \"" + FromUtf8(scene) + L"\"");
					then();
					return;
				}
				const bool moved = g_obs->SendRequestWithResponse("SetSceneItemIndex",
					json{ { "sceneName", scene }, { "sceneItemId", itemId }, { "sceneItemIndex", top } },
					[scene, then](bool ok, int code, const std::wstring& comment, const json&)
					{
						if (ok) LOG_INFO(L"Moved the browser to the top of scene \"" + FromUtf8(scene) + L"\"");
						else LOG_WARN(L"Could not move the browser to the top of scene \"" + FromUtf8(scene) + L"\": " + Reason(comment, code));
						then();
					});
				if (!moved)
					then();
			});
		if (!sent)
			then();
	}

	// Fits the new scene item to the canvas: top left corner at 0,0, scaled to fit inside the canvas.
	void FitToCanvas(const std::string& scene, long long itemId, int width, int height, std::function<void()> then)
	{
		const json transform = {
			{ "positionX", 0.0 }, { "positionY", 0.0 }, { "rotation", 0.0 }, { "alignment", kAlignTopLeft },
			{ "boundsType", "OBS_BOUNDS_SCALE_INNER" }, { "boundsAlignment", 0 },
			{ "boundsWidth", (double)width }, { "boundsHeight", (double)height },
		};
		const bool sent = g_obs->SendRequestWithResponse("SetSceneItemTransform",
			json{ { "sceneName", scene }, { "sceneItemId", itemId }, { "sceneItemTransform", transform } },
			[then, width, height](bool ok, int code, const std::wstring& comment, const json&)
			{
				if (ok) LOG_INFO(L"Fitted the browser to the " + std::to_wstring(width) + L"x" + std::to_wstring(height) + L" canvas");
				else LOG_WARN(L"Could not fit the browser to the canvas: " + Reason(comment, code));
				then();
			});
		if (!sent)
			then();
	}

	// Adds the browser source to the scene, fits it to the canvas, puts it on top and opens its Interact window.
	void Create(const std::string& scene, int width, int height)
	{
		const json settings = { { "url", kUrl }, { "width", width }, { "height", height }, { "css", kCss } };
		const std::wstring size = std::to_wstring(width) + L"x" + std::to_wstring(height);
		const bool sent = g_obs->SendRequestWithResponse("CreateInput",
			json{ { "sceneName", scene }, { "inputName", kName }, { "inputKind", kKind }, { "inputSettings", settings },
				  { "sceneItemEnabled", true } },
			[scene, width, height, size](bool ok, int code, const std::wstring& comment, const json& data)
			{
				if (!ok && code == kResourceAlreadyExists)
				{
					OpenInteract(L"The browser is already open; showing its Interact window", L"", L"Open");
					return;
				}
				if (!ok)
				{
					PostFinish(false, L"Could not open the browser: " + Reason(comment, code), L"", L"");
					return;
				}
				const long long itemId = data.value("sceneItemId", -1LL);
				const std::wstring sceneW = FromUtf8(scene);
				LOG_INFO(L"Added the browser source \"" + std::wstring(kNameW) + L"\" (" + FromUtf8(kUrl) + L", " + size +
						 L") to scene \"" + sceneW + L"\" as scene item " + std::to_wstring(itemId));
				const std::wstring text = L"Opened the browser in scene \"" + sceneW + L"\" (" + size + L")";
				const std::wstring state = L"Open in \"" + sceneW + L"\" (" + size + L")";
				auto interact = [text, state] { OpenInteract(text, L"Browser Opened", state); };
				if (itemId < 0)
				{
					LOG_WARN(L"OBS did not return the scene item of the browser; it is not fitted or moved to the top");
					interact();
					return;
				}
				FitToCanvas(scene, itemId, width, height, [scene, itemId, interact] { MoveToTop(scene, itemId, interact); });
			});
		if (!sent)
			PostFinish(false, L"Could not open the browser: not connected to OBS", L"", L"");
	}

	// Reads the canvas size and the current program scene, then creates the browser there.
	void CreateInCurrentScene()
	{
		const bool sent = g_obs->SendRequestWithResponse("GetVideoSettings", json::object(),
			[](bool ok, int code, const std::wstring& comment, const json& data)
			{
				int width = data.value("baseWidth", 0), height = data.value("baseHeight", 0);
				if (!ok || width <= 0 || height <= 0)
				{
					LOG_WARN(L"Could not read the OBS canvas size (" + (ok ? std::wstring(L"no size in the response") : Reason(comment, code)) +
							 L"); using 1920x1080");
					width = 1920;
					height = 1080;
				}
				const bool asked = g_obs->SendRequestWithResponse("GetCurrentProgramScene", json::object(),
					[width, height](bool ok, int code, const std::wstring& comment, const json& data)
					{
						// sceneName is newer; currentProgramSceneName is the deprecated name older obs-websocket versions send.
						std::string scene = data.value("sceneName", std::string());
						if (scene.empty())
							scene = data.value("currentProgramSceneName", std::string());
						if (!ok || scene.empty())
						{
							PostFinish(false, L"Could not open the browser: the current scene is unknown (" +
									   (ok ? std::wstring(L"no scene in the response") : Reason(comment, code)) + L")", L"", L"");
							return;
						}
						Create(scene, width, height);
					});
				if (!asked)
					PostFinish(false, L"Could not open the browser: not connected to OBS", L"", L"");
			});
		if (!sent)
			PostFinish(false, L"Could not open the browser: not connected to OBS", L"", L"");
	}

	// Whether an open or close can start now (UI thread); logs why not.
	bool CanStart(const wchar_t* what)
	{
		if (!g_initialized || !g_obs || !g_obs->IsConnected())
		{
			LOG_WARN(std::wstring(L"Cannot ") + what + L" the browser: not connected to OBS");
			StatusWindow::SetValue(L"Browser", L"Last action", std::wstring(L"Cannot ") + what + L" the browser: not connected to OBS", true);
			return false;
		}
		if (g_busy)
		{
			LOG_INFO(std::wstring(L"Cannot ") + what + L" the browser: it is already being opened or closed");
			StatusWindow::AddEvent(L"Browser", std::wstring(L"Ignored ") + what + L": the browser is already being opened or closed");
			return false;
		}
		return true;
	}
}

void Initialize(HWND window, ObsWebSocket& obs)
{
	g_postWindow = window;
	g_obs = &obs;
	g_initialized = true;
	LOG_INFO(L"Browser commands ready (source \"" + std::wstring(kNameW) + L"\", " + FromUtf8(kUrl) + L")");
}

void Shutdown()
{
	if (!g_initialized) return;
	LOG_INFO(L"Stopping the browser commands");
	g_initialized = false;
	g_postWindow = nullptr;
	g_busy = false;
}

void RunPosted(LPARAM lParam)
{
	std::unique_ptr<std::function<void()>> task(reinterpret_cast<std::function<void()>*>(lParam));
	if (task && *task && g_initialized)
		(*task)();
}

void OnConnectionChanged(bool connected)
{
	if (!g_initialized) return;
	if (!connected)
	{
		// Response handlers still waiting are dropped when the connection ends, so the work in progress never finishes.
		if (g_busy)
			LOG_INFO(L"The browser open or close in progress was abandoned: OBS disconnected");
		g_busy = false;
		SetState(L"Unknown (not connected)");
		return;
	}
	const bool sent = g_obs->SendRequestWithResponse("GetInputSettings", json{ { "inputName", kName } },
		[](bool ok, int code, const std::wstring& comment, const json&)
		{
			if (ok || code == kResourceNotFound)
			{
				LOG_INFO(std::wstring(L"The browser \"") + kNameW + (ok ? L"\" is open in OBS" : L"\" is not open in OBS"));
				Post([ok] { SetState(ok ? L"Open" : L"Closed"); });
			}
			else
				LOG_WARN(L"Could not check whether the browser is open: " + Reason(comment, code));
		});
	if (!sent)
		LOG_WARN(L"Could not check whether the browser is open: not connected to OBS");
}

void PostInputChanged(const std::string& eventType, const std::wstring& inputName, const std::wstring& newName)
{
	const bool renamed = eventType == "InputNameChanged";
	const bool wasBrowser = inputName == kNameW;
	const bool isBrowser = renamed ? newName == kNameW : wasBrowser;
	if (!wasBrowser && !isBrowser)
		return;
	Post([eventType, inputName, newName, renamed, isBrowser]
	{
		if (g_busy)
			return;  // our own open or close: Finish sets the state
		LOG_INFO(L"OBS event " + FromUtf8(eventType) + L" for the browser \"" + (renamed ? inputName + L"\" -> \"" + newName : inputName) + L"\"");
		const bool open = renamed ? isBrowser : eventType == "InputCreated";
		SetState(open ? L"Open" : L"Closed");
		StatusWindow::AddEvent(L"Browser", open ? L"The browser was added in OBS" : L"The browser was removed or renamed in OBS");
	});
}

bool Open()
{
	if (!CanStart(L"open"))
		return false;
	g_busy = true;
	LOG_INFO(L"Opening the browser \"" + std::wstring(kNameW) + L"\" (" + FromUtf8(kUrl) + L")");
	StatusWindow::SetValue(L"Browser", L"Last action", L"Opening the browser (working)", true);
	// Only one browser at a time: when it already exists (in any scene), only show its Interact window again.
	const bool sent = g_obs->SendRequestWithResponse("GetInputSettings", json{ { "inputName", kName } },
		[](bool ok, int code, const std::wstring& comment, const json&)
		{
			if (ok)
				OpenInteract(L"The browser is already open; showing its Interact window", L"", L"Open");
			else if (code == kResourceNotFound)
				CreateInCurrentScene();
			else
				PostFinish(false, L"Could not open the browser: " + Reason(comment, code), L"", L"");
		});
	if (!sent)
	{
		g_busy = false;
		LOG_WARN(L"Cannot open the browser: not connected to OBS");
		StatusWindow::SetValue(L"Browser", L"Last action", L"Cannot open the browser: not connected to OBS", true);
		return false;
	}
	return true;
}

bool Close()
{
	if (!CanStart(L"close"))
		return false;
	g_busy = true;
	LOG_INFO(L"Closing the browser \"" + std::wstring(kNameW) + L"\"");
	StatusWindow::SetValue(L"Browser", L"Last action", L"Closing the browser (working)", true);
	// Removing the input removes it from every scene and closes its Interact window.
	const bool sent = g_obs->SendRequestWithResponse("RemoveInput", json{ { "inputName", kName } },
		[](bool ok, int code, const std::wstring& comment, const json&)
		{
			if (ok)
				PostFinish(true, L"Closed the browser", L"Browser Closed", L"Closed");
			else if (code == kResourceNotFound)
				PostFinish(true, L"The browser is not open", L"", L"Closed");
			else
				PostFinish(false, L"Could not close the browser: " + Reason(comment, code), L"", L"");
		});
	if (!sent)
	{
		g_busy = false;
		LOG_WARN(L"Cannot close the browser: not connected to OBS");
		StatusWindow::SetValue(L"Browser", L"Last action", L"Cannot close the browser: not connected to OBS", true);
		return false;
	}
	return true;
}
}
