// OBS-Talk.cpp : Defines the entry point for the application.
//
// LOGGING: Every edit to OBS-Talk must log all appropriate functions and events (startup, shutdown,
// user actions, connections, state changes, file I/O and every failure) to the detailed log file
// %APPDATA%\OBS-Talk\OBS-Talk.log with the LOG_* macros. Read the rules in Logger.h before editing.

#include "framework.h"
#include "OBS-Talk.h"
#include "BrowserSource.h"
#include "Logger.h"
#include "ObsWebSocket.h"
#include "ClipsEngine.h"
#include "HelpWindow.h"
#include "ObsConnection.h"
#include "AudioSettings.h"
#include "SceneNames.h"
#include "SpeechRecognizer.h"
#include "StatusWindow.h"
#include "Toast.h"
#include "Updater.h"
#include "Version.h"
#include "VideoSettings.h"

#include <commctrl.h>
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#define MAX_LOADSTRING 100

// Messages posted from the ObsWebSocket worker thread; lParam is a heap-allocated std::wstring.
#define WM_APP_OBS_CONNECTION       (WM_APP + 1)    // wParam = ObsWebSocket::ConnectionState
#define WM_APP_OBS_RECORDING        (WM_APP + 2)    // wParam = recording active (0/1)
#define WM_APP_OBS_REQUEST_FAILED   (WM_APP + 3)
#define WM_APP_SPEECH_RECOGNIZED    (WM_APP + 4)    // posted by the SpeechRecognizer thread
#define WM_APP_OBS_STREAMING        (WM_APP + 5)    // wParam = streaming active (0/1); no lParam payload
#define WM_APP_SPEECH_STATUS        (WM_APP + 6)    // posted by the SpeechRecognizer thread
#define WM_APP_OBS_SCENES           (WM_APP + 7)    // lParam is a heap-allocated std::vector<ObsWebSocket::SceneInfo>
#define WM_APP_OBS_CURRENT_SCENE    (WM_APP + 8)    // lParam is a heap-allocated std::wstring (the program scene name)
#define WM_APP_OBS_REQUEST_DONE     (WM_APP + 9)    // wParam = succeeded (0/1); lParam is a heap-allocated std::string (requestId)
// WM_APP + 10 is Updater::WM_APP_UPDATE_CHECKED.
#define WM_APP_CONFIRM_STOP         (WM_APP + 11)   // lParam is a heap-allocated PendingStop; posted so the question is asked outside the CLIPS run
#define WM_APP_SHOW_MAIN_WINDOW     (WM_APP + 12)   // no payload; posted by (app-action "show-main-window") so it runs outside the CLIPS run
#define WM_APP_OBS_AUDIO_SOURCES    (WM_APP + 13)   // lParam is a heap-allocated AudioSourcesUpdate
#define WM_APP_OBS_SCENE_SOURCES    (WM_APP + 14)   // lParam is a heap-allocated std::map<std::wstring, std::vector<ObsWebSocket::SceneSource>>
#define WM_APP_OBS_SCENE_ITEM_ENABLED (WM_APP + 15) // lParam is a heap-allocated SceneItemEnabledUpdate
#define WM_APP_OBS_MEDIA_SOURCES    (WM_APP + 16)   // lParam is a heap-allocated MediaSourcesUpdate
// WM_APP + 17 is VideoSettings::WM_APP_VIDEO_TASK.
// WM_APP + 18 is BrowserSource::WM_APP_BROWSER_TASK.
#define WM_APP_OBS_STUDIO_MODE      (WM_APP + 19)   // wParam = studio mode enabled (0/1); no lParam payload

constexpr UINT_PTR ObsStatusTimer = 1;

// Global Variables:
HINSTANCE hInst;                                // current instance
WCHAR szTitle[MAX_LOADSTRING];                  // The title bar text
WCHAR szWindowClass[MAX_LOADSTRING];            // the main window class name
HWND g_hWnd = nullptr;
HWND g_hStatus = nullptr;                       // status bar along the bottom of the main window
HFONT g_hFont = nullptr;
HFONT g_hVersionFont = nullptr;                 // large text of the version number in the main window
HFONT g_hUpdatedFont = nullptr;                 // slightly smaller text of the last-updated date below it
constexpr int MainClientWidth = 410;            // client size of the main window without the status bar
constexpr int MainClientHeight = 88;
ObsWebSocket g_obs;
SpeechRecognizer g_speech;
std::atomic<bool> g_closing{ false };
// Toast text for each obs-request sent by a CLIPS rule while toasts are on, by requestId; shown when OBS reports success.
std::map<std::string, std::wstring> g_pendingToasts;
// Whether OBS is recording / streaming; empty while not connected or not yet reported.
std::optional<bool> g_recordingActive;
std::optional<bool> g_streamingActive;
// Outputs ("record", "stream") whose stop is waiting for the user's Yes/No, so a repeated stop does not ask twice.
std::set<std::string> g_stopsAwaitingConfirm;
// The audio sources of the current scene from the last scan of OBS; empty while not connected.
std::wstring g_audioScene;
std::vector<ObsWebSocket::AudioSource> g_audioSources;
// The program scene and the sources of every scene from the last scan of OBS, for the source enable / disable
// commands; empty while not connected.
std::wstring g_currentScene;
std::map<std::wstring, std::vector<ObsWebSocket::SceneSource>> g_sceneSources;
// The media sources of the current scene and their play state from OBS, for the media commands; empty while not connected.
std::wstring g_mediaScene;
std::vector<ObsWebSocket::MediaSource> g_mediaSources;

// The audio sources of a scene, posted by the ObsWebSocket worker thread.
struct AudioSourcesUpdate
{
    std::wstring scene;
    std::vector<ObsWebSocket::AudioSource> sources;
};

// The media sources of a scene, posted by the ObsWebSocket worker thread.
struct MediaSourcesUpdate
{
    std::wstring scene;
    std::vector<ObsWebSocket::MediaSource> sources;
};

// A source in a scene or group was enabled or disabled, posted by the ObsWebSocket worker thread.
struct SceneItemEnabledUpdate
{
    std::wstring scene;     // the scene or group the source is in
    long long itemId = -1;
    bool enabled = false;
};

// A stop of recording or streaming waiting for the user to confirm it.
struct PendingStop
{
    std::string output;         // "record" or "stream"
    std::string requestType;    // the request that asked for it, e.g. "StopRecord" or "ToggleRecord"
    std::wstring source;        // shown after the request in the Status window (empty for requests from the CLIPS rules)
    bool toast = false;         // show a toast when OBS reports the stop worked (requests from the CLIPS rules)
};

// Forward declarations of functions included in this code module:
ATOM                MyRegisterClass(HINSTANCE hInstance);
BOOL                InitInstance(HINSTANCE, int);
LRESULT CALLBACK    WndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK    About(HWND, UINT, WPARAM, LPARAM);
void                CreateControls(HWND);
void                UpdateConnectionUi(HWND);
void                CopyLogToClipboard(HWND);
void                SetShowStatusCheck(HWND, bool);
void                SetToastCheck(HWND, bool);

static std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// Sends an OBS request (jsonData: requestData as a JSON object string, or empty) and shows it in the Status window.
// When toast is true and toasts are on, a toast is shown once OBS reports success. Returns whether it was sent.
static bool SendObsRequest(const std::string& requestType, const std::string& jsonData, const std::wstring& source, bool toast)
{
    const std::wstring request = Utf8ToWide(requestType) + (jsonData.empty() ? L"" : L" " + Utf8ToWide(jsonData)) + source;
    nlohmann::json data = nullptr;
    if (!jsonData.empty())
    {
        data = nlohmann::json::parse(jsonData, nullptr, false);
        if (!data.is_object())
        {
            LOG_WARN("obs-request " + requestType + " not sent: requestData is not a JSON object: " + jsonData);
            StatusWindow::SetValue(L"OBS", L"Last request", request + L" (not sent: requestData is not a JSON object)", true);
            return false;
        }
    }
    std::string requestId;
    const bool sent = g_obs.SendRequest(requestType, data, &requestId);
    StatusWindow::SetValue(L"OBS", L"Last request", request + (sent ? L" (sent)" : L" (not sent: not connected)"), true);
    if (sent && toast && Toast::IsEnabled())
        g_pendingToasts[requestId] = Toast::CommandText(requestType, jsonData);
    return sent;
}

// Gives the CLIPS rules the audio sources of the current scene, so they can be muted and unmuted by name:
// (obs-audio-source "OBS input name" "spoken name") for each spoken name and (obs-audio-mute "OBS input name" on|off).
// The spoken names of a source in a scene are its names in Settings > Spoken Names (its OBS name when none are set; the
// global audio devices are in no scene, so they always use their OBS name), normalized like heard speech, also with
// their numbers in words; the audio devices OBS creates by default get easier names too while they have no spoken
// names. A spoken name used by two sources belongs to the first one.
static void PublishAudioSources(const std::wstring& scene, const std::vector<ObsWebSocket::AudioSource>& sources)
{
    static const std::pair<const wchar_t*, std::vector<const wchar_t*>> kAliases[] = {
        { L"mic aux",       { L"mic", L"microphone" } },
        { L"desktop audio", { L"desktop", L"desktop sound" } },
    };

    bool listChanged = scene != g_audioScene || sources.size() != g_audioSources.size();
    for (const auto& s : sources)
    {
        const auto old = std::find_if(g_audioSources.begin(), g_audioSources.end(),
            [&](const ObsWebSocket::AudioSource& o) { return o.name == s.name; });
        if (old == g_audioSources.end())
            listChanged = true;
        else if (old->muted != s.muted)
        {
            LOG_INFO(L"Audio source \"" + s.name + L"\" is now " + (s.muted ? L"muted" : L"unmuted"));
            StatusWindow::AddEvent(L"OBS", L"Audio source \"" + s.name + L"\" " + (s.muted ? L"muted" : L"unmuted"));
        }
    }
    g_audioScene = scene;
    g_audioSources = sources;

    std::vector<std::wstring> sourceFacts, muteFacts;
    std::map<std::wstring, std::wstring> owners;  // spoken name -> OBS input name
    auto addName = [&](const std::wstring& spoken, const std::wstring& source)
    {
        const auto [it, added] = owners.emplace(spoken, source);
        if (!added)
        {
            if (it->second != source)
                LOG_WARN(L"The spoken name \"" + spoken + L"\" of audio source \"" + source + L"\" is also a name of \"" +
                         it->second + L"\"; saying it mutes or unmutes \"" + it->second + L"\"");
            return;
        }
        sourceFacts.push_back(L"(obs-audio-source " + ClipsEngine::StringLiteral(source) + L" " + ClipsEngine::StringLiteral(spoken) + L")");
    };
    std::wstring list;
    std::vector<bool> defaultNames;  // per source: it has no spoken names of its own, so it gets the kAliases
    for (const auto& s : sources)
    {
        muteFacts.push_back(L"(obs-audio-mute " + ClipsEngine::StringLiteral(s.name) + (s.muted ? L" on)" : L" off)"));
        list += (list.empty() ? L"" : L", ") + s.name + (s.muted ? L" (muted)" : L"");
        const std::vector<std::wstring> names = SceneNames::SourceSpokenNames(s.name);
        defaultNames.push_back(names.size() == 1 && names[0] == s.name);
        for (const std::wstring& name : names)
        {
            const std::wstring spoken = ClipsEngine::NormalizePhrase(name);
            if (spoken.empty())
            {
                LOG_WARN(L"The spoken name \"" + name + L"\" of audio source \"" + s.name + L"\" has no letters or digits; it cannot be said");
                continue;
            }
            addName(spoken, s.name);
            addName(SceneNames::NumbersInWords(spoken), s.name);
        }
    }
    for (size_t i = 0; i < sources.size(); ++i)
        for (const auto& [name, aliases] : kAliases)
            if (defaultNames[i] && ClipsEngine::NormalizePhrase(sources[i].name) == name)
                for (const wchar_t* alias : aliases)
                    if (!owners.count(alias))
                        addName(alias, sources[i].name);

    if (listChanged)
    {
        LOG_INFO(L"Giving the rules " + std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " +
                 std::to_wstring(sources.size()) + L" audio source(s) of scene \"" + scene + L"\"");
        StatusWindow::AddEvent(L"OBS", L"Audio sources in scene \"" + scene + L"\": " +
                               (list.empty() ? std::wstring(L"none") : list));
    }
    StatusWindow::SetValue(L"Audio", L"Sources", std::to_wstring(sources.size()) + L" in \"" + scene + L"\"" +
                           (list.empty() ? L"" : L": " + list), true);
    StatusWindow::SetValue(L"Audio", L"Mute by name", std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " +
                           std::to_wstring(sources.size()) + L" source(s)", true);
    ClipsEngine::SetStateFacts(L"obs-audio-mute", muteFacts);
    ClipsEngine::SetStateFacts(L"obs-audio-source", sourceFacts);
}

// Gives the CLIPS rules the sources of the current program scene (the ones listed under it in Settings > Spoken Names:
// its sources and groups and the sources inside those groups), so they can be enabled and disabled by name:
// (obs-scene-item "scene or group" sceneItemId "OBS source name" on|off) for each of them, and
// (obs-scene-source "OBS source name" "spoken name") for each spoken name (SceneNames::SourceSpokenNames, normalized
// like heard speech, also with its numbers in words). A spoken name used by two sources belongs to the first one.
static void PublishSceneItems()
{
    static std::wstring s_lastList;
    static std::vector<std::wstring> s_lastSourceFacts;

    std::vector<std::wstring> itemFacts, sourceFacts, warnings;
    std::map<std::wstring, std::wstring> owners;  // spoken name -> OBS source name
    std::set<std::wstring> named;
    std::wstring list;
    size_t count = 0;
    auto addName = [&](const std::wstring& spoken, const std::wstring& source)
    {
        const auto [it, added] = owners.emplace(spoken, source);
        if (!added)
        {
            if (it->second != source)
                warnings.push_back(L"The spoken name \"" + spoken + L"\" of source \"" + source + L"\" is also a name of \"" +
                                   it->second + L"\"; saying it enables or disables \"" + it->second + L"\"");
            return;
        }
        sourceFacts.push_back(L"(obs-scene-source " + ClipsEngine::StringLiteral(source) + L" " + ClipsEngine::StringLiteral(spoken) + L")");
    };
    const auto scene = g_sceneSources.find(g_currentScene);
    if (scene != g_sceneSources.end())
        for (const ObsWebSocket::SceneSource& s : scene->second)
        {
            if (s.itemId < 0 || s.parent.empty())
                continue;
            ++count;
            itemFacts.push_back(L"(obs-scene-item " + ClipsEngine::StringLiteral(s.parent) + L" " + std::to_wstring(s.itemId) + L" " +
                                ClipsEngine::StringLiteral(s.name) + (s.enabled ? L" on)" : L" off)"));
            list += (list.empty() ? L"" : L", ") + s.name + (s.enabled ? L"" : L" (disabled)");
            if (!named.insert(s.name).second)
                continue;
            for (const std::wstring& name : SceneNames::SourceSpokenNames(s.name))
            {
                const std::wstring spoken = ClipsEngine::NormalizePhrase(name);
                if (spoken.empty())
                {
                    warnings.push_back(L"The spoken name \"" + name + L"\" of source \"" + s.name + L"\" has no letters or digits; it cannot be said");
                    continue;
                }
                addName(spoken, s.name);
                addName(SceneNames::NumbersInWords(spoken), s.name);
            }
        }

    if (sourceFacts != s_lastSourceFacts)
    {
        for (const std::wstring& warning : warnings)
            LOG_WARN(warning);
        LOG_INFO(L"Giving the rules " + std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " + std::to_wstring(named.size()) +
                 L" source(s) of scene \"" + g_currentScene + L"\" to enable and disable");
        s_lastSourceFacts = sourceFacts;
    }
    if (list != s_lastList && !g_currentScene.empty() && scene != g_sceneSources.end())
        StatusWindow::AddEvent(L"OBS", L"Sources in scene \"" + g_currentScene + L"\": " + (list.empty() ? std::wstring(L"none") : list));
    s_lastList = list;
    if (scene == g_sceneSources.end())
    {
        StatusWindow::SetValue(L"Sources", L"In current scene", g_currentScene.empty() ? L"Unknown (not connected)" :
                               L"Waiting for the sources of \"" + g_currentScene + L"\" from OBS", true);
        StatusWindow::SetValue(L"Sources", L"Enable by name", L"Waiting for the sources from OBS", true);
    }
    else
    {
        StatusWindow::SetValue(L"Sources", L"In current scene", std::to_wstring(count) + L" in \"" + g_currentScene + L"\"" +
                               (list.empty() ? L"" : L": " + list), true);
        StatusWindow::SetValue(L"Sources", L"Enable by name", std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " +
                               std::to_wstring(named.size()) + L" source(s)", true);
    }
    ClipsEngine::SetStateFacts(L"obs-scene-item", itemFacts);
    ClipsEngine::SetStateFacts(L"obs-scene-source", sourceFacts);
}

// Gives the CLIPS rules the media sources of the current scene (Media Source, VLC Video Source, Image Slide Show and
// any other input OBS can play), so they can be played, paused, stopped and restarted by name:
// (obs-media-source "OBS input name" "spoken name") for each spoken name (SceneNames::SourceSpokenNames, normalized like
// heard speech, also with its numbers in words) and (obs-media-state "OBS input name" playing|paused|stopped|ended|
// opening|buffering|error|none). A spoken name used by two sources belongs to the first one.
static void PublishMediaSources(const std::wstring& scene, const std::vector<ObsWebSocket::MediaSource>& sources)
{
    bool listChanged = scene != g_mediaScene || sources.size() != g_mediaSources.size();
    for (const auto& s : sources)
    {
        const auto old = std::find_if(g_mediaSources.begin(), g_mediaSources.end(),
            [&](const ObsWebSocket::MediaSource& o) { return o.name == s.name; });
        if (old == g_mediaSources.end())
            listChanged = true;
        else if (old->state != s.state)
        {
            LOG_INFO(L"Media source \"" + s.name + L"\" is now " + s.state);
            StatusWindow::AddEvent(L"OBS", L"Media source \"" + s.name + L"\" " + s.state);
        }
    }
    g_mediaScene = scene;
    g_mediaSources = sources;

    std::vector<std::wstring> sourceFacts, stateFacts;
    std::map<std::wstring, std::wstring> owners;  // spoken name -> OBS input name
    auto addName = [&](const std::wstring& spoken, const std::wstring& source)
    {
        const auto [it, added] = owners.emplace(spoken, source);
        if (!added)
        {
            if (it->second != source && listChanged)
                LOG_WARN(L"The spoken name \"" + spoken + L"\" of media source \"" + source + L"\" is also a name of \"" +
                         it->second + L"\"; saying it plays or stops \"" + it->second + L"\"");
            return;
        }
        sourceFacts.push_back(L"(obs-media-source " + ClipsEngine::StringLiteral(source) + L" " + ClipsEngine::StringLiteral(spoken) + L")");
    };
    std::wstring list;
    for (const auto& s : sources)
    {
        stateFacts.push_back(L"(obs-media-state " + ClipsEngine::StringLiteral(s.name) + L" " + (s.state.empty() ? L"none" : s.state) + L")");
        list += (list.empty() ? L"" : L", ") + s.name + L" (" + s.state + L")";
        for (const std::wstring& name : SceneNames::SourceSpokenNames(s.name))
        {
            const std::wstring spoken = ClipsEngine::NormalizePhrase(name);
            if (spoken.empty())
            {
                if (listChanged)
                    LOG_WARN(L"The spoken name \"" + name + L"\" of media source \"" + s.name + L"\" has no letters or digits; it cannot be said");
                continue;
            }
            addName(spoken, s.name);
            addName(SceneNames::NumbersInWords(spoken), s.name);
        }
    }

    if (listChanged)
    {
        LOG_INFO(L"Giving the rules " + std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " +
                 std::to_wstring(sources.size()) + L" media source(s) of scene \"" + scene + L"\"");
        StatusWindow::AddEvent(L"OBS", L"Media sources in scene \"" + scene + L"\": " +
                               (list.empty() ? std::wstring(L"none") : list));
    }
    StatusWindow::SetValue(L"Media", L"Sources", std::to_wstring(sources.size()) + L" in \"" + scene + L"\"" +
                           (list.empty() ? L"" : L": " + list), true);
    StatusWindow::SetValue(L"Media", L"Play by name", std::to_wstring(sourceFacts.size()) + L" spoken name(s) for " +
                           std::to_wstring(sources.size()) + L" source(s)", true);
    ClipsEngine::SetStateFacts(L"obs-media-state", stateFacts);
    ClipsEngine::SetStateFacts(L"obs-media-source", sourceFacts);
}

// Updates the enabled state of a scene item from the SceneItemEnableStateChanged event. A group's sources are listed
// under every scene that holds the group, so every copy is updated.
static void OnSceneItemEnabled(const SceneItemEnabledUpdate& update)
{
    std::wstring source;
    for (auto& [scene, sources] : g_sceneSources)
        for (ObsWebSocket::SceneSource& s : sources)
            if (s.parent == update.scene && s.itemId == update.itemId)
            {
                s.enabled = update.enabled;
                source = s.name;
            }
    if (source.empty())
    {
        LOG_DEBUG(L"Scene item " + std::to_wstring(update.itemId) + L" in \"" + update.scene + L"\" is not a known source");
        return;
    }
    LOG_INFO(L"Source \"" + source + L"\" in \"" + update.scene + L"\" is now " + (update.enabled ? L"enabled" : L"disabled"));
    StatusWindow::AddEvent(L"OBS", L"Source \"" + source + L"\" in \"" + update.scene + L"\" " + (update.enabled ? L"enabled" : L"disabled"));
    PublishSceneItems();
}

// The output ("record" or "stream") a request would stop, or nullptr when it stops nothing. Toggles stop only while
// the output is known to be on.
static const char* OutputStoppedBy(const std::string& requestType)
{
    if (requestType == "StopRecord" || (requestType == "ToggleRecord" && g_recordingActive.value_or(false)))
        return "record";
    if (requestType == "StopStream" || (requestType == "ToggleStream" && g_streamingActive.value_or(false)))
        return "stream";
    return nullptr;
}

// Asks "Are you sure?" before stopping recording or streaming, so a misheard command or a stray click does not
// stop it. Must run on the UI thread outside a CLIPS run (the message box runs a message loop).
static void ConfirmStop(const PendingStop& stop)
{
    const bool record = stop.output == "record";
    const std::wstring what = record ? L"recording" : L"streaming";
    LOG_INFO(L"Asking the user to confirm stopping " + what + L" (" + Utf8ToWide(stop.requestType) + stop.source + L")");
    StatusWindow::SetValue(L"OBS", L"Stop confirmation", L"Asking: stop " + what + L"?", true);
    StatusWindow::AddEvent(L"OBS", L"Asking the user to confirm stopping " + what);

    // No owner and MB_TASKMODAL so the question shows even while the main window is minimized; No is the default.
    const int answer = MessageBoxW(nullptr,
        record ? L"Are you sure you want to stop recording?" : L"Are you sure you want to stop streaming?",
        record ? L"OBS-Talk - Stop Recording" : L"OBS-Talk - Stop Streaming",
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TASKMODAL | MB_TOPMOST | MB_SETFOREGROUND);
    g_stopsAwaitingConfirm.erase(stop.output);
    if (answer == 0)
        LOG_ERROR(L"Showing the stop " + what + L" confirmation failed: " + Logger::Win32Error(GetLastError()));
    if (answer != IDYES)
    {
        LOG_INFO(L"User answered No; " + what + L" was not stopped");
        StatusWindow::SetValue(L"OBS", L"Stop confirmation", L"No: " + what + L" not stopped", true);
        StatusWindow::AddEvent(L"OBS", L"Stop " + what + L" cancelled by the user");
        return;
    }
    if (g_closing)
        return;
    LOG_INFO(L"User answered Yes; stopping " + what);
    StatusWindow::SetValue(L"OBS", L"Stop confirmation", L"Yes: stopping " + what, true);
    StatusWindow::AddEvent(L"OBS", L"Stop " + what + L" confirmed by the user");
    // A confirmed toggle is sent as a stop so it cannot start the output if OBS stopped it while the question was open.
    if (!SendObsRequest(record ? "StopRecord" : "StopStream", "", stop.source, stop.toast))
    {
        LOG_WARN(L"Cannot stop " + what + L": not connected to OBS");
        StatusWindow::AddEvent(L"OBS", L"Cannot stop " + what + L": not connected to OBS");
    }
}

// Restores the main window (when minimized or hidden), brings it to the front and gives it the keyboard focus, for
// the "talk" speech command. Windows only lets the app the user is using change the foreground window, so when the
// plain request is refused this sends an empty mouse input (making OBS-Talk the app that received the last input)
// and then joins the foreground window's input queue. When all of that fails, the taskbar button flashes instead.
static void BringMainWindowToFront(HWND hWnd)
{
    LOG_INFO(L"Bringing the main window to the front");
    if (IsIconic(hWnd))
        ShowWindow(hWnd, SW_RESTORE);
    else if (!IsWindowVisible(hWnd))
        ShowWindow(hWnd, SW_SHOW);

    bool front = SetForegroundWindow(hWnd) && GetForegroundWindow() == hWnd;
    if (!front)
    {
        LOG_DEBUG(L"SetForegroundWindow was refused; retrying after an empty mouse input");
        INPUT input = {};
        input.type = INPUT_MOUSE;
        if (SendInput(1, &input, sizeof(input)) != 1)
            LOG_DEBUG(L"SendInput failed: " + Logger::Win32Error(GetLastError()));
        front = SetForegroundWindow(hWnd) && GetForegroundWindow() == hWnd;
    }
    if (!front)
    {
        const HWND foreground = GetForegroundWindow();
        const DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
        const DWORD thisThread = GetCurrentThreadId();
        LOG_DEBUG(L"SetForegroundWindow was refused again; retrying attached to the foreground window's input");
        if (foregroundThread && foregroundThread != thisThread && AttachThreadInput(thisThread, foregroundThread, TRUE))
        {
            BringWindowToTop(hWnd);
            SetForegroundWindow(hWnd);
            SetActiveWindow(hWnd);
            AttachThreadInput(thisThread, foregroundThread, FALSE);
        }
        front = GetForegroundWindow() == hWnd;
    }
    BringWindowToTop(hWnd);

    // Keep the focus on a control the user already chose in the main window; otherwise give it to the window itself.
    GUITHREADINFO gti = { sizeof(gti) };
    const HWND focus = GetGUIThreadInfo(GetCurrentThreadId(), &gti) ? gti.hwndFocus : nullptr;
    if (front && focus != hWnd && !(focus && IsChild(hWnd, focus)))
        SetFocus(hWnd);

    if (front)
    {
        LOG_INFO(L"The main window is in the foreground with the focus");
        StatusWindow::AddEvent(L"Window", L"Main window brought to the front");
    }
    else
    {
        LOG_WARN(L"Windows did not let OBS-Talk take the foreground; flashing the taskbar button instead");
        StatusWindow::AddEvent(L"Window", L"Windows did not let OBS-Talk come to the front; flashing its taskbar button");
        FLASHWINFO flash = { sizeof(flash), hWnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0 };
        FlashWindowEx(&flash);
    }
}

int APIENTRY wWinMain(_In_ HINSTANCE hInstance,
                     _In_opt_ HINSTANCE hPrevInstance,
                     _In_ LPWSTR    lpCmdLine,
                     _In_ int       nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

    // The log must start before anything else so startup problems are recorded.
    Logger::Initialize();

    int updateExitCode = 0;
    if (Updater::HandleCommandLine(updateExitCode))
    {
        LOG_INFO(L"Update installer finished with code " + std::to_wstring(updateExitCode));
        Logger::Shutdown();
        return updateExitCode;
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    if (!InitCommonControlsEx(&icc))
        LOG_ERROR(L"InitCommonControlsEx failed; the status bar may be missing");

    // Initialize global strings
    LoadStringW(hInstance, IDS_APP_TITLE, szTitle, MAX_LOADSTRING);
    LoadStringW(hInstance, IDC_OBSTALK, szWindowClass, MAX_LOADSTRING);
    if (!MyRegisterClass(hInstance))
        LOG_CRITICAL(L"Registering the main window class failed: " + Logger::Win32Error(GetLastError()));

    // Perform application initialization:
    if (!InitInstance (hInstance, nCmdShow))
    {
        LOG_CRITICAL(L"Initialization failed; OBS-Talk is closing.");
        Logger::Shutdown();
        return FALSE;
    }

    HACCEL hAccelTable = LoadAccelerators(hInstance, MAKEINTRESOURCE(IDC_OBSTALK));

    MSG msg;

    // Main message loop:
    while (GetMessage(&msg, nullptr, 0, 0))
    {
        HWND micWnd = AudioSettings::Window();
        HWND scenesWnd = SceneNames::Window();
        if (!TranslateAccelerator(g_hWnd, hAccelTable, &msg) && !HelpWindow::PreTranslateMessage(msg) &&
            !IsDialogMessage(g_hWnd, &msg) &&
            !(micWnd && IsDialogMessage(micWnd, &msg)) && !(scenesWnd && IsDialogMessage(scenesWnd, &msg)))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

    LOG_INFO(L"Message loop ended; exit code " + std::to_wstring((int)msg.wParam));
    Updater::RestartIfInstalled();
    Logger::Shutdown();
    return (int) msg.wParam;
}



//
//  FUNCTION: MyRegisterClass()
//
//  PURPOSE: Registers the window class.
//
ATOM MyRegisterClass(HINSTANCE hInstance)
{
    WNDCLASSEXW wcex;

    wcex.cbSize = sizeof(WNDCLASSEX);

    wcex.style          = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc    = WndProc;
    wcex.cbClsExtra     = 0;
    wcex.cbWndExtra     = 0;
    wcex.hInstance      = hInstance;
    wcex.hIcon          = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_OBSTALK));
    wcex.hCursor        = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground  = (HBRUSH)(COLOR_BTNFACE+1);
    wcex.lpszMenuName   = MAKEINTRESOURCEW(IDC_OBSTALK);
    wcex.lpszClassName  = szWindowClass;
    wcex.hIconSm        = LoadIcon(wcex.hInstance, MAKEINTRESOURCE(IDI_SMALL));

    return RegisterClassExW(&wcex);
}

//
//   FUNCTION: InitInstance(HINSTANCE, int)
//
//   PURPOSE: Saves instance handle and creates main window
//
//   COMMENTS:
//
//        In this function, we save the instance handle in a global variable and
//        create and display the main program window.
//
BOOL InitInstance(HINSTANCE hInstance, int nCmdShow)
{
   hInst = hInstance; // Store instance handle in our global variable

   const DWORD style = WS_OVERLAPPEDWINDOW;
   RECT rc = { 0, 0, MainClientWidth, MainClientHeight };
   AdjustWindowRect(&rc, style, TRUE);

   HWND hWnd = CreateWindowW(szWindowClass, szTitle, style,
      CW_USEDEFAULT, 0, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInstance, nullptr);

   if (!hWnd)
   {
      LOG_CRITICAL(L"Creating the main window failed: " + Logger::Win32Error(GetLastError()));
      return FALSE;
   }
   g_hWnd = hWnd;

   // Make room for the status bar below the controls.
   if (g_hStatus)
   {
      RECT sb;
      GetWindowRect(g_hStatus, &sb);
      RECT wr = { 0, 0, MainClientWidth, MainClientHeight + (sb.bottom - sb.top) };
      AdjustWindowRect(&wr, style, TRUE);
      SetWindowPos(hWnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
   }
   LOG_INFO(L"Main window shown");

   ShowWindow(hWnd, nCmdShow);
   UpdateWindow(hWnd);

   // First run: no microphone chosen yet, so ask for one straight away.
   if (!AudioSettings::IsInputDeviceSaved())
   {
      LOG_INFO(L"No microphone saved yet; opening the Microphone window");
      if (IsIconic(hWnd))
         ShowWindow(hWnd, SW_RESTORE);
      AudioSettings::OpenWindow(hWnd);
   }

   return TRUE;
}

//
//  FUNCTION: WndProc(HWND, UINT, WPARAM, LPARAM)
//
//  PURPOSE: Processes messages for the main window.
//
//  WM_COMMAND  - process the application menu
//  WM_PAINT    - Paint the main window
//  WM_DESTROY  - post a quit message and return
//
//
LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        LOG_INFO(L"Main window created; starting the CLIPS engine and the OBS connection");
        CreateControls(hWnd);
        // View > Show Status is unchecked whenever the Status window closes.
        StatusWindow::SetOnClosed([hWnd] { SetShowStatusCheck(hWnd, false); });
        ClipsEngine::Initialize();
        g_obs.OnConnectionChanged = [hWnd](ObsWebSocket::ConnectionState state, const std::wstring& text)
        {
            if (g_closing) return;
            auto payload = new std::wstring(text);
            if (!PostMessageW(hWnd, WM_APP_OBS_CONNECTION, (WPARAM)state, (LPARAM)payload))
                delete payload;
        };
        g_obs.OnRecordStateChanged = [hWnd](bool active, const std::wstring& state)
        {
            if (g_closing) return;
            auto payload = new std::wstring(state);
            if (!PostMessageW(hWnd, WM_APP_OBS_RECORDING, active ? 1 : 0, (LPARAM)payload))
                delete payload;
        };
        g_obs.OnStreamStateChanged = [hWnd](bool active)
        {
            if (g_closing) return;
            if (!PostMessageW(hWnd, WM_APP_OBS_STREAMING, active ? 1 : 0, 0))
                LOG_WARN(L"Posting the streaming state to the main window failed: " + Logger::Win32Error(GetLastError()));
        };
        g_obs.OnStudioModeChanged = [hWnd](bool enabled)
        {
            if (g_closing) return;
            if (!PostMessageW(hWnd, WM_APP_OBS_STUDIO_MODE, enabled ? 1 : 0, 0))
                LOG_WARN(L"Posting the studio mode state to the main window failed: " + Logger::Win32Error(GetLastError()));
        };
        g_obs.OnRequestFailed = [hWnd](const std::string& requestType, const std::wstring& error)
        {
            if (g_closing) return;
            auto payload = new std::wstring(std::wstring(requestType.begin(), requestType.end()) + L" failed: " + error);
            if (!PostMessageW(hWnd, WM_APP_OBS_REQUEST_FAILED, 0, (LPARAM)payload))
                delete payload;
        };
        g_obs.OnSceneList = [hWnd](const std::vector<ObsWebSocket::SceneInfo>& scenes)
        {
            if (g_closing) return;
            auto payload = new std::vector<ObsWebSocket::SceneInfo>(scenes);
            if (!PostMessageW(hWnd, WM_APP_OBS_SCENES, 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting the scene list to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        g_obs.OnCurrentSceneChanged = [hWnd](const std::wstring& sceneName)
        {
            if (g_closing) return;
            auto payload = new std::wstring(sceneName);
            if (!PostMessageW(hWnd, WM_APP_OBS_CURRENT_SCENE, 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting the current scene to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        g_obs.OnRequestCompleted = [hWnd](const std::string& requestId, bool succeeded)
        {
            if (g_closing) return;
            auto payload = new std::string(requestId);
            if (!PostMessageW(hWnd, WM_APP_OBS_REQUEST_DONE, succeeded ? 1 : 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting a request result to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        g_obs.OnAudioSources = [hWnd](const std::wstring& sceneName, const std::vector<ObsWebSocket::AudioSource>& sources)
        {
            if (g_closing) return;
            auto payload = new AudioSourcesUpdate{ sceneName, sources };
            if (!PostMessageW(hWnd, WM_APP_OBS_AUDIO_SOURCES, 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting the audio sources to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        g_obs.OnMediaSources = [hWnd](const std::wstring& sceneName, const std::vector<ObsWebSocket::MediaSource>& sources)
        {
            if (g_closing) return;
            auto payload = new MediaSourcesUpdate{ sceneName, sources };
            if (!PostMessageW(hWnd, WM_APP_OBS_MEDIA_SOURCES, 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting the media sources to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        VideoSettings::Initialize(hWnd, g_obs);
        BrowserSource::Initialize(hWnd, g_obs);
        g_obs.OnInputChanged = [](const std::string& eventType, const std::wstring& inputName, const std::wstring& newInputName)
        {
            if (g_closing) return;
            BrowserSource::PostInputChanged(eventType, inputName, newInputName);
        };
        g_obs.OnVideoSources = [](const std::wstring& sceneName, const std::vector<ObsWebSocket::VideoSource>& sources)
        {
            if (g_closing) return;
            VideoSettings::PostVideoSources(sceneName, sources);
        };
        g_obs.OnSceneSources = [hWnd](const std::map<std::wstring, std::vector<ObsWebSocket::SceneSource>>& sources)
        {
            if (g_closing) return;
            auto payload = new std::map<std::wstring, std::vector<ObsWebSocket::SceneSource>>(sources);
            if (!PostMessageW(hWnd, WM_APP_OBS_SCENE_SOURCES, 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting the scene sources to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        g_obs.OnSceneItemEnabled = [hWnd](const std::wstring& sceneName, long long itemId, bool enabled)
        {
            if (g_closing) return;
            auto payload = new SceneItemEnabledUpdate{ sceneName, itemId, enabled };
            if (!PostMessageW(hWnd, WM_APP_OBS_SCENE_ITEM_ENABLED, 0, (LPARAM)payload))
            {
                LOG_WARN(L"Posting a source enable state to the main window failed: " + Logger::Win32Error(GetLastError()));
                delete payload;
            }
        };
        SetToastCheck(hWnd, Toast::IsEnabled());
        StatusWindow::SetValue(L"Toast", L"Command toasts", Toast::IsEnabled() ? L"On" : L"Off");
        SceneNames::SetSceneListRequester([] { return g_obs.GetSceneList(); });
        // New spoken source names change the names the audio mute, source enable and media commands listen for.
        SceneNames::SetOnSourceNamesChanged([]
        {
            if (ObsConnection::CurrentState() != ObsWebSocket::ConnectionState::Connected)
                return;
            if (!g_audioScene.empty())
                PublishAudioSources(g_audioScene, g_audioSources);
            if (!g_mediaScene.empty())
                PublishMediaSources(g_mediaScene, g_mediaSources);
            VideoSettings::RepublishNames();
            PublishSceneItems();
        });
        StatusWindow::SetValue(L"Scenes", L"Spoken names", SceneNames::Summary());
        ObsConnection::Initialize(hWnd, g_hStatus, g_obs);
        Updater::Initialize(hWnd, [] { ObsConnection::StartObsIfNotRunning(); });

        // CLIPS rules send OBS requests with (obs-request "Type" ["{json}"]).
        // Requests that stop recording or streaming wait for the user's Yes (WM_APP_CONFIRM_STOP); the rule sees TRUE.
        ClipsEngine::SetObsRequestHandler([hWnd](const std::string& requestType, const std::string& jsonData)
        {
            const char* output = g_obs.IsConnected() ? OutputStoppedBy(requestType) : nullptr;
            if (!output)
                return SendObsRequest(requestType, jsonData, L"", true);
            const std::wstring request = Utf8ToWide(requestType) + (jsonData.empty() ? L"" : L" " + Utf8ToWide(jsonData));
            if (!g_stopsAwaitingConfirm.insert(output).second)
            {
                LOG_INFO(L"obs-request " + request + L" ignored: already asking the user to confirm that stop");
                StatusWindow::SetValue(L"OBS", L"Last request", request + L" (ignored: already asking to confirm)", true);
                return true;
            }
            auto payload = new PendingStop{ output, requestType, L"", true };
            if (!PostMessageW(hWnd, WM_APP_CONFIRM_STOP, 0, (LPARAM)payload))
            {
                LOG_ERROR(L"Posting the stop confirmation to the main window failed: " + Logger::Win32Error(GetLastError()));
                g_stopsAwaitingConfirm.erase(output);
                delete payload;
                StatusWindow::SetValue(L"OBS", L"Last request", request + L" (not sent: could not ask to confirm)", true);
                return false;
            }
            StatusWindow::SetValue(L"OBS", L"Last request", request + L" (waiting for the user to confirm)", true);
            return true;
        });

        // CLIPS rules run OBS-Talk actions with (app-action "name"); the work is posted so it runs after the CLIPS run.
        // The browser actions only send requests to OBS; their results arrive later on the UI thread.
        ClipsEngine::SetAppActionHandler([hWnd](const std::string& action)
        {
            if (action == "open-browser")
                return BrowserSource::Open();
            if (action == "close-browser")
                return BrowserSource::Close();
            if (action != "show-main-window")
            {
                LOG_WARN("Unknown app-action \"" + action + "\"");
                return false;
            }
            if (!PostMessageW(hWnd, WM_APP_SHOW_MAIN_WINDOW, 0, 0))
            {
                LOG_ERROR(L"Posting show-main-window to the main window failed: " + Logger::Win32Error(GetLastError()));
                return false;
            }
            return true;
        });

        // CLIPS rules change video settings with (video-adjust "Source" setting action).
        ClipsEngine::SetVideoAdjustHandler([](const std::string& source, const std::string& setting, const std::string& action)
        {
            return VideoSettings::Adjust(source, setting, action);
        });

        // Speech commands: each recognized phrase goes to the CLIPS rules (ClipsEngine::Heard).
        g_speech.OnRecognized = [hWnd](const std::wstring& text)
        {
            if (g_closing) return;
            auto payload = new std::wstring(text);
            if (!PostMessageW(hWnd, WM_APP_SPEECH_RECOGNIZED, 0, (LPARAM)payload))
                delete payload;
        };
        g_speech.OnStatusChanged = [hWnd](const std::wstring& status)
        {
            if (g_closing) return;
            auto payload = new std::wstring(status);
            if (!PostMessageW(hWnd, WM_APP_SPEECH_STATUS, 0, (LPARAM)payload))
                delete payload;
        };
        g_speech.SetInputDevice(AudioSettings::InputDeviceId());
        StatusWindow::SetValue(L"Speech", L"Microphone", AudioSettings::InputDeviceName());
        AudioSettings::SetOnInputDeviceChanged([](const std::wstring& endpointId)
        {
            StatusWindow::SetValue(L"Speech", L"Microphone", AudioSettings::InputDeviceName());
            StatusWindow::AddEvent(L"Speech", L"Microphone changed to " + AudioSettings::InputDeviceName());
            g_speech.SetInputDevice(endpointId);
        });
        g_speech.SetNoiseReduction(AudioSettings::NoiseReductionMethod(), AudioSettings::NoiseReductionStrength());
        StatusWindow::SetValue(L"Speech", L"Noise reduction",
                               NoiseReduction::Describe(AudioSettings::NoiseReductionMethod(), AudioSettings::NoiseReductionStrength()));
        AudioSettings::SetOnNoiseReductionChanged([](NoiseReduction::Method method, NoiseReduction::Strength strength)
        {
            StatusWindow::SetValue(L"Speech", L"Noise reduction", NoiseReduction::Describe(method, strength));
            StatusWindow::AddEvent(L"Speech", L"Noise reduction changed to " + NoiseReduction::Describe(method, strength));
            g_speech.SetNoiseReduction(method, strength);
        });
        // The speech-command phrases in the CLIPS rules become the recognizer's command grammar.
        ClipsEngine::SetCommandPhrasesHandler([](const std::vector<std::wstring>& phrases) { g_speech.SetCommandPhrases(phrases); });
        g_speech.Start();
        break;
    case WM_APP_OBS_CONNECTION:
        {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
            const auto state = static_cast<ObsWebSocket::ConnectionState>(wParam);
            ObsConnection::OnStateChanged(state, *text);
            const wchar_t* stateName = state == ObsWebSocket::ConnectionState::Connected ? L"Connected" :
                state == ObsWebSocket::ConnectionState::Connecting ? L"Connecting" :
                state == ObsWebSocket::ConnectionState::Error ? L"Error" : L"Disconnected";
            StatusWindow::SetValue(L"OBS", L"Connection", text->empty() ? std::wstring(stateName) : std::wstring(stateName) + L": " + *text);
            StatusWindow::AddEvent(L"OBS", std::wstring(L"Connection: ") + stateName + (text->empty() ? L"" : L": " + *text));
            UpdateConnectionUi(hWnd);
            SceneNames::OnConnectionChanged(state == ObsWebSocket::ConnectionState::Connected);
            BrowserSource::OnConnectionChanged(state == ObsWebSocket::ConnectionState::Connected);
            if (state != ObsWebSocket::ConnectionState::Connected)
                g_pendingToasts.clear();
        }
        break;
    case WM_APP_CONFIRM_STOP:
        {
            std::unique_ptr<PendingStop> stop(reinterpret_cast<PendingStop*>(lParam));
            ConfirmStop(*stop);
        }
        break;
    case WM_APP_SHOW_MAIN_WINDOW:
        BringMainWindowToFront(hWnd);
        break;
    case WM_APP_OBS_SCENES:
        {
            std::unique_ptr<std::vector<ObsWebSocket::SceneInfo>> scenes(reinterpret_cast<std::vector<ObsWebSocket::SceneInfo>*>(lParam));
            SceneNames::OnSceneList(*scenes);
        }
        break;
    case WM_APP_OBS_SCENE_SOURCES:
        {
            std::unique_ptr<std::map<std::wstring, std::vector<ObsWebSocket::SceneSource>>> sources(
                reinterpret_cast<std::map<std::wstring, std::vector<ObsWebSocket::SceneSource>>*>(lParam));
            if (ObsConnection::CurrentState() == ObsWebSocket::ConnectionState::Connected)
            {
                // SceneNames calls the source names handler, which publishes the sources of the current scene.
                g_sceneSources = *sources;
                SceneNames::OnSceneSources(*sources);
            }
            else
                LOG_DEBUG(L"Ignored the scene sources: not connected to OBS");
        }
        break;
    case WM_APP_OBS_SCENE_ITEM_ENABLED:
        {
            std::unique_ptr<SceneItemEnabledUpdate> update(reinterpret_cast<SceneItemEnabledUpdate*>(lParam));
            if (ObsConnection::CurrentState() == ObsWebSocket::ConnectionState::Connected)
                OnSceneItemEnabled(*update);
            else
                LOG_DEBUG(L"Ignored a source enable state: not connected to OBS");
        }
        break;
    case WM_APP_OBS_CURRENT_SCENE:
        {
            std::unique_ptr<std::wstring> scene(reinterpret_cast<std::wstring*>(lParam));
            StatusWindow::SetValue(L"Scenes", L"Current scene", L"\"" + *scene + L"\"", true);
            StatusWindow::AddEvent(L"OBS", L"Current scene: \"" + *scene + L"\"");
            ClipsEngine::SetStateFact(L"obs-current-scene", L"(obs-current-scene " + ClipsEngine::StringLiteral(*scene) + L")");
            if (ObsConnection::CurrentState() == ObsWebSocket::ConnectionState::Connected)
            {
                g_currentScene = *scene;
                PublishSceneItems();
            }
        }
        break;
    case WM_APP_OBS_AUDIO_SOURCES:
        {
            std::unique_ptr<AudioSourcesUpdate> update(reinterpret_cast<AudioSourcesUpdate*>(lParam));
            if (ObsConnection::CurrentState() == ObsWebSocket::ConnectionState::Connected)
                PublishAudioSources(update->scene, update->sources);
            else
                LOG_DEBUG(L"Ignored the audio sources of scene \"" + update->scene + L"\": not connected to OBS");
        }
        break;
    case WM_APP_OBS_MEDIA_SOURCES:
        {
            std::unique_ptr<MediaSourcesUpdate> update(reinterpret_cast<MediaSourcesUpdate*>(lParam));
            if (ObsConnection::CurrentState() == ObsWebSocket::ConnectionState::Connected)
                PublishMediaSources(update->scene, update->sources);
            else
                LOG_DEBUG(L"Ignored the media sources of scene \"" + update->scene + L"\": not connected to OBS");
        }
        break;
    case VideoSettings::WM_APP_VIDEO_TASK:
        VideoSettings::RunPosted(lParam);
        break;
    case BrowserSource::WM_APP_BROWSER_TASK:
        BrowserSource::RunPosted(lParam);
        break;
    case WM_APP_OBS_REQUEST_DONE:
        {
            std::unique_ptr<std::string> requestId(reinterpret_cast<std::string*>(lParam));
            auto it = g_pendingToasts.find(*requestId);
            if (it == g_pendingToasts.end())
                break;
            const std::wstring text = it->second;
            g_pendingToasts.erase(it);
            if (!wParam)
                LOG_DEBUG(L"No toast for \"" + text + L"\": OBS reported that the request failed");
            else if (Toast::IsEnabled())
            {
                Toast::Show(text);
                StatusWindow::SetValue(L"Toast", L"Last toast", L"\"" + text + L"\"", true);
                StatusWindow::AddEvent(L"Toast", L"Showed \"" + text + L"\"");
            }
        }
        break;
    case WM_APP_OBS_RECORDING:
        {
            std::unique_ptr<std::wstring> state(reinterpret_cast<std::wstring*>(lParam));
            g_recordingActive = wParam != 0;
            StatusWindow::SetValue(L"OBS", L"Recording", (wParam ? L"On: " : L"Off: ") + *state);
            StatusWindow::AddEvent(L"OBS", L"Recording " + std::wstring(wParam ? L"on" : L"off") + L": " + *state);
            ClipsEngine::SetStateFact(L"obs-recording", wParam ? L"(obs-recording on)" : L"(obs-recording off)");
        }
        break;
    case WM_APP_OBS_STREAMING:
        g_streamingActive = wParam != 0;
        StatusWindow::SetValue(L"OBS", L"Streaming", wParam ? L"On" : L"Off");
        StatusWindow::AddEvent(L"OBS", wParam ? L"Streaming on" : L"Streaming off");
        ClipsEngine::SetStateFact(L"obs-streaming", wParam ? L"(obs-streaming on)" : L"(obs-streaming off)");
        break;
    case WM_APP_OBS_STUDIO_MODE:
        StatusWindow::SetValue(L"OBS", L"Studio mode", wParam ? L"On" : L"Off");
        StatusWindow::AddEvent(L"OBS", wParam ? L"Studio mode on" : L"Studio mode off");
        ClipsEngine::SetStateFact(L"obs-studio-mode", wParam ? L"(obs-studio-mode on)" : L"(obs-studio-mode off)");
        break;
    case WM_APP_SPEECH_RECOGNIZED:
        {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
            StatusWindow::SetValue(L"Speech", L"Last heard", L"\"" + *text + L"\"", true);
            StatusWindow::AddEvent(L"Speech", L"Heard \"" + *text + L"\"");
            ClipsEngine::Heard(*text);
        }
        break;
    case WM_APP_SPEECH_STATUS:
        {
            std::unique_ptr<std::wstring> status(reinterpret_cast<std::wstring*>(lParam));
            StatusWindow::SetValue(L"Speech", L"Recognizer", *status);
            StatusWindow::AddEvent(L"Speech", L"Recognizer: " + *status);
        }
        break;
    case WM_APP_OBS_REQUEST_FAILED:
        {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
            StatusWindow::SetValue(L"OBS", L"Last error", *text, true);
            StatusWindow::AddEvent(L"OBS", *text);
            if (text->rfind(L"GetSceneList ", 0) == 0)
            {
                SceneNames::OnSceneListFailed(text->substr(wcslen(L"GetSceneList failed: ")));
                break;
            }
            // OBS accepts connections before it finishes starting; ask again until it is ready.
            if ((text->rfind(L"GetRecordStatus ", 0) == 0 || text->rfind(L"GetStreamStatus ", 0) == 0 ||
                 text->rfind(L"GetStudioModeEnabled ", 0) == 0) &&
                text->find(L"(code 207)") != std::wstring::npos)
            {
                LOG_INFO(L"OBS is still starting (code 207); asking for the record and stream status again in 1 second");
                SetTimer(hWnd, ObsStatusTimer, 1000, nullptr);
            }
        }
        break;
    case Updater::WM_APP_UPDATE_CHECKED:
        Updater::OnMessage(wParam, lParam);
        break;
    case WM_TIMER:
        if (wParam == ObsStatusTimer)
        {
            KillTimer(hWnd, ObsStatusTimer);
            LOG_DEBUG(L"Asking OBS for the record, stream and studio mode status again");
            g_obs.GetRecordStatus();
            g_obs.GetStreamStatus();
            g_obs.GetStudioModeEnabled();
        }
        break;
    case WM_SIZE:
        if (g_hStatus)
            SendMessageW(g_hStatus, WM_SIZE, 0, 0);
        break;
    case WM_COMMAND:
        {
            int wmId = LOWORD(wParam);
            // Parse the menu selections:
            switch (wmId)
            {
            case IDM_MICROPHONE:
                LOG_INFO(L"User opened File > Microphone");
                AudioSettings::OpenWindow(hWnd);
                break;
            case IDM_NAME_SCENES:
                LOG_INFO(L"User opened Settings > Spoken Names");
                SceneNames::OpenWindow(hWnd);
                break;
            case IDM_SHOW_STATUS:
                if (StatusWindow::IsOpen())
                {
                    LOG_INFO(L"User unchecked View > Show Status");
                    StatusWindow::Close();
                }
                else
                {
                    LOG_INFO(L"User checked View > Show Status");
                    StatusWindow::Open(hWnd);
                }
                SetShowStatusCheck(hWnd, StatusWindow::IsOpen());
                break;
            case IDM_TOAST_COMMANDS:
                {
                    const bool enable = !Toast::IsEnabled();
                    LOG_INFO(std::wstring(L"User ") + (enable ? L"checked" : L"unchecked") + L" View > Toast Successful Commands");
                    const bool saved = Toast::SetEnabled(enable);
                    SetToastCheck(hWnd, enable);
                    StatusWindow::SetValue(L"Toast", L"Command toasts", enable ? L"On" : L"Off");
                    if (!enable)
                        g_pendingToasts.clear();
                    if (!saved)
                        MessageBoxW(hWnd, L"The setting could not be saved; it applies until OBS-Talk closes.",
                            L"Toast Successful Commands", MB_OK | MB_ICONWARNING);
                }
                break;
            case IDM_CLIPS_RULES:
                LOG_INFO(L"User opened Settings > CLIPS Rules");
                ClipsEngine::OpenEditor(hWnd);
                break;
            case IDM_HELP_CONTENTS:
                {
                    // F1 (accelerator) opens the topic of the window that has the focus; the menu opens the help as it was.
                    std::wstring topic;
                    if (HIWORD(wParam) == 1)
                    {
                        GUITHREADINFO gti{ sizeof(gti) };  // not GetFocus(): CLIPS defines a C function with that name
                        if (GetGUIThreadInfo(GetCurrentThreadId(), &gti))
                            topic = HelpWindow::TopicForWindow(gti.hwndFocus ? gti.hwndFocus : gti.hwndActive);
                    }
                    LOG_INFO(L"User opened Help > OBS-Talk Help" + (topic.empty() ? std::wstring() : L" (F1: " + topic + L")"));
                    HelpWindow::Open(hWnd, topic);
                }
                break;
            case IDM_CHECK_UPDATES:
                LOG_INFO(L"User chose Help > Check for Updates");
                Updater::CheckNow();
                break;
            case IDM_COPY_LOG:
                LOG_INFO(L"User chose Help > Copy Log to Clipboard");
                CopyLogToClipboard(hWnd);
                break;
            case IDM_ABOUT:
                LOG_DEBUG(L"User opened Help > About");
                DialogBox(hInst, MAKEINTRESOURCE(IDD_ABOUTBOX), hWnd, About);
                break;
            case IDM_EXIT:
                LOG_INFO(L"User chose File > Exit");
                if (ClipsEngine::ConfirmClose() && SceneNames::ConfirmClose())
                    DestroyWindow(hWnd);
                else
                    LOG_INFO(L"Exit cancelled by the user (unsaved changes)");
                break;
            default:
                return DefWindowProc(hWnd, message, wParam, lParam);
            }
        }
        break;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            BeginPaint(hWnd, &ps);
            // TODO: Add any drawing code here...
            EndPaint(hWnd, &ps);
        }
        break;
    case WM_CLOSE:
        LOG_INFO(L"Main window close requested");
        if (ClipsEngine::ConfirmClose() && SceneNames::ConfirmClose())
            DestroyWindow(hWnd);
        else
            LOG_INFO(L"Close cancelled by the user (unsaved changes)");
        break;
    case WM_DESTROY:
        LOG_INFO(L"Main window closing; shutting down all subsystems");
        g_closing = true;
        HelpWindow::Shutdown();
        StatusWindow::Shutdown();
        Toast::Shutdown();
        g_speech.Stop();
        Updater::Shutdown();
        ObsConnection::Shutdown();
        AudioSettings::Shutdown();
        SceneNames::Shutdown();
        VideoSettings::Shutdown();
        BrowserSource::Shutdown();
        g_obs.Disconnect();
        ClipsEngine::Shutdown();
        if (g_hFont)
            DeleteObject(g_hFont);
        if (g_hVersionFont)
            DeleteObject(g_hVersionFont);
        if (g_hUpdatedFont)
            DeleteObject(g_hUpdatedFont);
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

// "Last updated: <long date>" from the newer of the exe's creation and last-write times: the updater and the installer
// create a new OBS-Talk.exe, and a rebuild or repair rewrites it.
static std::wstring LastUpdatedText()
{
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
    path.resize(n < path.size() ? n : 0);

    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
    {
        LOG_WARN(L"Could not read the date of OBS-Talk.exe for the main window: " + Logger::Win32Error(GetLastError()));
        return L"Last updated: unknown";
    }
    const FILETIME& latest = CompareFileTime(&data.ftCreationTime, &data.ftLastWriteTime) > 0
        ? data.ftCreationTime : data.ftLastWriteTime;

    SYSTEMTIME utc = {}, local = {};
    wchar_t date[128] = {};
    if (!FileTimeToSystemTime(&latest, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) ||
        !GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &local, nullptr, date, (int)std::size(date), nullptr))
    {
        LOG_WARN(L"Could not format the date of " + path + L": " + Logger::Win32Error(GetLastError()));
        return L"Last updated: unknown";
    }
    return std::wstring(L"Last updated: ") + date;
}

void CreateControls(HWND hWnd)
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
    {
        g_hFont = CreateFontIndirectW(&ncm.lfMessageFont);

        LOGFONTW large = ncm.lfMessageFont;
        large.lfHeight = ncm.lfMessageFont.lfHeight * 12 / 5;
        large.lfWeight = FW_SEMIBOLD;
        g_hVersionFont = CreateFontIndirectW(&large);

        LOGFONTW medium = ncm.lfMessageFont;
        medium.lfHeight = ncm.lfMessageFont.lfHeight * 3 / 2;
        g_hUpdatedFont = CreateFontIndirectW(&medium);
    }

    auto add = [hWnd](LPCWSTR cls, LPCWSTR text, DWORD style, DWORD exStyle, int x, int y, int w, int h, int id, HFONT font)
    {
        HWND ctl = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
            x, y, w, h, hWnd, (HMENU)(INT_PTR)id, hInst, nullptr);
        if (font)
            SendMessageW(ctl, WM_SETFONT, (WPARAM)font, FALSE);
        return ctl;
    };

    add(L"STATIC", L"Version " _CRT_WIDE(OBSTALK_VERSION_STRING), SS_NOPREFIX, 0, 15, 10, 380, 40, IDC_VERSION_TEXT,
        g_hVersionFont ? g_hVersionFont : g_hFont);
    add(L"STATIC", LastUpdatedText().c_str(), SS_NOPREFIX | SS_ENDELLIPSIS, 0, 15, 50, 380, 26, IDC_UPDATED_TEXT,
        g_hUpdatedFont ? g_hUpdatedFont : g_hFont);

    // OBS connection progress and errors are shown here by ObsConnection.
    g_hStatus = CreateWindowExW(0, STATUSCLASSNAMEW, L"Starting...", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, hWnd, (HMENU)(INT_PTR)IDC_STATUS_BAR, hInst, nullptr);
    if (!g_hStatus)
        LOG_ERROR(L"Creating the status bar failed: " + Logger::Win32Error(GetLastError()));
}

void UpdateConnectionUi(HWND hWnd)
{
    const bool connected = ObsConnection::CurrentState() == ObsWebSocket::ConnectionState::Connected;
    if (!connected)
    {
        g_recordingActive.reset();
        g_streamingActive.reset();
        ClipsEngine::SetStateFact(L"obs-recording", L"");
        ClipsEngine::SetStateFact(L"obs-streaming", L"");
        ClipsEngine::SetStateFact(L"obs-studio-mode", L"");
        ClipsEngine::SetStateFact(L"obs-current-scene", L"");
        g_audioScene.clear();
        g_audioSources.clear();
        ClipsEngine::SetStateFact(L"obs-audio-source", L"");
        ClipsEngine::SetStateFact(L"obs-audio-mute", L"");
        g_currentScene.clear();
        g_sceneSources.clear();
        ClipsEngine::SetStateFact(L"obs-scene-source", L"");
        ClipsEngine::SetStateFact(L"obs-scene-item", L"");
        g_mediaScene.clear();
        g_mediaSources.clear();
        ClipsEngine::SetStateFact(L"obs-media-source", L"");
        ClipsEngine::SetStateFact(L"obs-media-state", L"");
        VideoSettings::OnConnectionChanged(false);
        StatusWindow::SetValue(L"OBS", L"Recording", L"Unknown (not connected)");
        StatusWindow::SetValue(L"OBS", L"Streaming", L"Unknown (not connected)");
        StatusWindow::SetValue(L"OBS", L"Studio mode", L"Unknown (not connected)");
        StatusWindow::SetValue(L"Scenes", L"Current scene", L"Unknown (not connected)");
        StatusWindow::SetValue(L"Audio", L"Sources", L"Unknown (not connected)");
        StatusWindow::SetValue(L"Audio", L"Mute by name", L"Waiting for the audio sources from OBS");
        StatusWindow::SetValue(L"Sources", L"In current scene", L"Unknown (not connected)");
        StatusWindow::SetValue(L"Sources", L"Enable by name", L"Waiting for the sources from OBS");
        StatusWindow::SetValue(L"Media", L"Sources", L"Unknown (not connected)");
        StatusWindow::SetValue(L"Media", L"Play by name", L"Waiting for the media sources from OBS");
    }
}

// Keeps the View > Show Status check mark in step with the Status window.
void SetShowStatusCheck(HWND hWnd, bool checked)
{
    HMENU menu = GetMenu(hWnd);
    if (!menu || CheckMenuItem(menu, IDM_SHOW_STATUS, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED)) == (DWORD)-1)
        LOG_WARN(L"Could not update the View > Show Status check mark");
}

void SetToastCheck(HWND hWnd, bool checked)
{
    HMENU menu = GetMenu(hWnd);
    if (!menu || CheckMenuItem(menu, IDM_TOAST_COMMANDS, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED)) == (DWORD)-1)
        LOG_WARN(L"Could not update the View > Toast Successful Commands check mark");
}

// Help > Copy Log to Clipboard: copies the newest 1 MB of the log so the user can paste it into an email.
void CopyLogToClipboard(HWND hWnd)
{
    constexpr size_t MaxLogBytes = 1024 * 1024;
    const wchar_t* title = L"Copy Log to Clipboard";

    std::wstring log, error;
    bool truncated = false;
    if (!Logger::ReadRecent(MaxLogBytes, log, truncated, error))
    {
        MessageBoxW(hWnd, (L"OBS-Talk could not read its log file.\n\n" + error).c_str(), title, MB_OK | MB_ICONERROR);
        return;
    }

    const std::wstring text = L"OBS-Talk " _CRT_WIDE(OBSTALK_VERSION_STRING) L" log: " + Logger::LogPath() +
        (truncated ? L" (last 1 MB)" : L"") + L"\r\n\r\n" + log;
    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);

    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem)
    {
        LOG_ERROR(L"GlobalAlloc of " + std::to_wstring(bytes) + L" bytes for the clipboard failed: " +
            Logger::Win32Error(GetLastError()));
        MessageBoxW(hWnd, L"There is not enough memory to copy the log.", title, MB_OK | MB_ICONERROR);
        return;
    }
    void* p = GlobalLock(mem);
    if (!p)
    {
        LOG_ERROR(L"GlobalLock for the clipboard failed: " + Logger::Win32Error(GetLastError()));
        GlobalFree(mem);
        MessageBoxW(hWnd, L"OBS-Talk could not copy the log to the clipboard.", title, MB_OK | MB_ICONERROR);
        return;
    }
    memcpy(p, text.c_str(), bytes);
    GlobalUnlock(mem);

    DWORD err = 0;
    const wchar_t* step = nullptr;
    if (!OpenClipboard(hWnd))
    {
        err = GetLastError();
        step = L"OpenClipboard";
    }
    else
    {
        if (!EmptyClipboard())
        {
            err = GetLastError();
            step = L"EmptyClipboard";
        }
        else if (SetClipboardData(CF_UNICODETEXT, mem))
            mem = nullptr;   // the clipboard owns it now
        else
        {
            err = GetLastError();
            step = L"SetClipboardData";
        }
        CloseClipboard();
    }
    if (mem)
        GlobalFree(mem);

    if (step)
    {
        LOG_ERROR(std::wstring(L"Copying the log to the clipboard failed: ") + step + L": " + Logger::Win32Error(err));
        MessageBoxW(hWnd, L"OBS-Talk could not copy the log to the clipboard. Another program may be using "
            L"the clipboard; please try again.", title, MB_OK | MB_ICONERROR);
        return;
    }

    LOG_INFO(L"Copied " + std::to_wstring(text.size()) + L" characters of the log to the clipboard");
    MessageBoxW(hWnd, (std::wstring(truncated ? L"The last 1 MB of the OBS-Talk log" : L"The OBS-Talk log") +
        L" was copied to the clipboard.\n\nPaste it (Ctrl+V) into an email to send it to us.").c_str(),
        title, MB_OK | MB_ICONINFORMATION);
}

// Message handler for about box.
INT_PTR CALLBACK About(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);
    switch (message)
    {
    case WM_INITDIALOG:
        SetDlgItemTextW(hDlg, IDC_ABOUT_VERSION, L"OBS-Talk, Version " _CRT_WIDE(OBSTALK_VERSION_STRING));
        return (INT_PTR)TRUE;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
        {
            EndDialog(hDlg, LOWORD(wParam));
            return (INT_PTR)TRUE;
        }
        break;
    }
    return (INT_PTR)FALSE;
}
