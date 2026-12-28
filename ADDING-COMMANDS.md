# Adding speech commands and CLIPS rules

Read this every time you are asked to add or change a speech command or a CLIPS rule in OBS-Talk.
Make every file change yourself; never ask the user to edit or add files.

**Every new feature, command or function may need a status element in the Status window** (View > Show
Status). Decide what a user or developer would want to watch while it runs and add it; see
[Status window](#status-window-view--show-status) below.

**Every new or changed feature, command, phrase, window, menu item, setting, file or shortcut must be documented in
the Help window** (Help > OBS-Talk Help, F1) in the same change: the topics in `kTopics` in
`OBS-Talk\HelpWindow.cpp`. See [Help window](#help-window-help--obs-talk-help) below. Make the same change in the
online [User Guide](USER-GUIDE.md) (including its search index) and add it to [CHANGELOG.md](CHANGELOG.md).

## How a speech command flows

1. `SpeechRecognizer` (SAPI, background thread) recognizes a phrase and calls `OnRecognized`. It listens with one
   grammar holding two rules: the wake word followed by any `speech-command`, `scene-switch-phrase`,
   `audio-mute-phrase`, `source-enable-phrase`, `media-control-phrase` or `video-adjust-phrase` phrase in
   working memory (phrases
   sent by `ClipsEngine::SetCommandPhrasesHandler` whenever they change) and free speech (dictation words). So
   "OBS start recording" is heard exactly rather than as a near miss like "star reporting", and other speech still
   comes through. The log shows `Recognized command:` for command-rule results and `Recognized:` for free speech.
2. `OBS-Talk.cpp` posts `WM_APP_SPEECH_RECOGNIZED` to the UI thread, which calls `ClipsEngine::Heard(text)`.
3. `Heard` normalizes the text (lowercase; letters, digits and apostrophes only; single spaces), so
   `"OBS, Turn off  Recording."` becomes `obs turn off recording`. It then requires and removes the **wake word**
   (`WakeWord::Strip`, `OBS-Talk\WakeWord.h`): phrases that do not start with it are logged as `Ignored:` and
   never reach CLIPS. Then it asserts `(speech-heard "turn off recording")` and runs the rules.
4. The `speech-to-command` rule (salience 10) finds a matching
   `(speech-command (phrase "turn off recording") (command stop-recording))` fact, retracts the heard fact
   and asserts `(command stop-recording)`.
5. A command rule (for example `stop-recording`) matches `?c <- (command stop-recording)`, retracts `?c` and
   calls `(obs-request "StopRecord")`. That goes through `obstalk_bridge.c` -> `ClipsEngine` -> the handler in
   `OBS-Talk.cpp` -> `ObsWebSocket::SendRequest`.
6. Clean-up rules (salience -10): `speech-not-a-command` removes unmatched phrases; `command-not-handled`
   removes commands that no rule handled and prints a message.

Matching is **exact on the whole normalized phrase** (no substring matching), so ordinary talk never
triggers a command by accident. Every wording a user might say must be listed as its own phrase.

**Wake word.** Every spoken command starts with "OBS", e.g. "OBS start recording" or "O B S start recording".
The recognizer may write it in other ways ("o b s", "ob s", "oh b s", "ok", "okay", ...); all accepted forms are
listed in `WakeWord::Variants()` in `OBS-Talk\WakeWord.h`, which feeds both the SAPI grammar and `Heard`. Add a
new mishearing there (normalized: lowercase, single spaces). `speech-command` phrases never include the wake word.

## What CLIPS rules can use

| Item | Meaning |
|------|---------|
| `(speech-heard "words")` | Asserted by OBS-Talk for every recognized phrase. |
| `(speech-command (phrase "words") (command name))` | Phrase-to-command table (deftemplate `speech-command`). |
| `(command name)` | Asserted by `speech-to-command`; the command rule must retract it. |
| `(obs-recording on)` / `(obs-recording off)` | OBS recording state; no fact while disconnected. Kept by `ClipsEngine::SetStateFact`. |
| `(obs-streaming on)` / `(obs-streaming off)` | OBS streaming state; no fact while disconnected. Kept by `ClipsEngine::SetStateFact`. |
| `(obs-studio-mode on)` / `(obs-studio-mode off)` | Whether OBS is in studio mode (`GetStudioModeEnabled` on connect, `StudioModeStateChanged` event); no fact while disconnected. Kept by `ClipsEngine::SetStateFact`. |
| `(obs-current-scene "Scene")` | The program scene OBS is showing; no fact while disconnected. Kept by `ClipsEngine::SetStateFact`. |
| `(obs-scene "Scene" "spoken name")` | One fact per spoken name of each scene in OBS (Settings > Spoken Names; a scene without spoken names uses its OBS name), normalized like `speech-heard`; a name with numbers is also given in words (`"scene 2"` and `"scene two"`). Kept by `ClipsEngine::SetStateFacts` from `SceneNames` (`PublishSceneFacts`) after every scan of OBS and every save. |
| `(scene-switch-prefix "switch to")` | Words said before a spoken scene name to switch to it (deffacts `scene-switch-prefixes`). |
| `(scene-switch-phrase (phrase "switch to game") (scene "Game"))` | Made by `make-scene-switch-phrases` (logical support) for every prefix and `obs-scene` name; the recognizer listens for these phrases too. |
| `(switch-scene "Scene")` | Switches OBS to that scene (`SetCurrentProgramScene`); asserted by `speech-to-scene-switch` or by any rule / the console. |
| `(obs-audio-source "Input" "spoken name")` | One fact per spoken name of each audio source (an input that answers `GetInputMute`) in the current program scene, including nested scenes and groups, plus the global audio devices (`GetSpecialInputs`). The names are the source's spoken names from Settings > Spoken Names (`SceneNames::SourceSpokenNames()`; its OBS name when it has none, and always for the global audio devices, which are in no scene), normalized like `speech-heard`, with a number-words variant; "Mic/Aux" also gets "mic" / "microphone" and "Desktop Audio" "desktop" / "desktop sound" when free and the source has no spoken names of its own. Kept by `ClipsEngine::SetStateFacts` from `PublishAudioSources()` in `OBS-Talk.cpp` (called again when spoken source names are saved or the source scan changes); none while disconnected. |
| `(obs-audio-mute "Input" on)` / `(obs-audio-mute "Input" off)` | Mute state of each of those audio sources, updated from `InputMuteStateChanged`; none while disconnected. |
| `(audio-mute-wording mute "turn off the" "audio")` | Words said before and after a spoken audio source name to `mute` or `unmute` it (deffacts `audio-mute-wordings`). |
| `(audio-mute-phrase (phrase "mute mic") (source "Mic/Aux") (action mute))` | Made by `make-audio-mute-phrases` (logical support) for every wording and `obs-audio-source` name; the recognizer listens for these phrases too. |
| `(mute-audio "Input")` / `(unmute-audio "Input")` | Mutes / unmutes that input (`SetInputMute`); asserted by `speech-to-audio-mute` / `speech-to-audio-unmute` or by any rule / the console. |
| `(obs-scene-item "Scene or group" 3 "Source" on\|off)` | One fact per scene item of the current program scene: its top-level sources and groups and the sources inside those groups (nested scenes excluded), with the scene or group it is in (the `sceneName` for scene item requests), its `sceneItemId` and whether it is enabled. Kept by `ClipsEngine::SetStateFacts` from `PublishSceneItems()` in `OBS-Talk.cpp` (from the source scan, the current scene and `SceneItemEnableStateChanged`); none while disconnected. |
| `(obs-scene-source "Source" "spoken name")` | One fact per spoken name (`SceneNames::SourceSpokenNames()`, normalized, with a number-words variant) of each distinct source in those `obs-scene-item` facts; a name used twice belongs to the first source. Also from `PublishSceneItems()`; none while disconnected. |
| `(source-enable-wording disable "hide the" "")` | Words said before and after a spoken source name to `enable` or `disable` it (deffacts `source-enable-wordings`). |
| `(source-enable-phrase (phrase "hide camera") (source "Camera") (action disable))` | Made by `make-source-enable-phrases` (logical support) for every wording and `obs-scene-source` name; the recognizer listens for these phrases too. |
| `(enable-source "Source")` / `(disable-source "Source")` | Enables / disables every item of that source in the current scene (`SetSceneItemEnabled` per `obs-scene-item`); asserted by `speech-to-source-enable` / `speech-to-source-disable` or by any rule / the console. |
| `(obs-media-source "Input" "spoken name")` | One fact per spoken name (`SceneNames::SourceSpokenNames()`, normalized, with a number-words variant) of each media source in the current program scene, including nested scenes and groups: an input whose `inputKindCaps` (from `GetInputList`) has `OBS_SOURCE_CONTROLLABLE_MEDIA`, or, on obs-websocket versions without caps, an `ffmpeg_source` / `vlc_source` / `slideshow` or an input whose `GetMediaInputStatus` state is not none. A name used twice belongs to the first source. Kept by `ClipsEngine::SetStateFacts` from `PublishMediaSources()` in `OBS-Talk.cpp` (from the audio scan, media events and saved spoken source names); none while disconnected. |
| `(obs-media-state "Input" playing\|paused\|stopped\|ended\|opening\|buffering\|error\|none)` | The playback state of each of those media sources (`GetMediaInputStatus`, updated on `MediaInputPlaybackStarted` / `MediaInputPlaybackEnded` / `MediaInputActionTriggered`). Also from `PublishMediaSources()`; none while disconnected. |
| `(media-control-wording play "start the" "")` | Words said before and after a spoken media source name to `play`, `pause`, `stop` or `restart` it (deffacts `media-control-wordings`). |
| `(media-control-phrase (phrase "play intro") (source "Intro") (action play))` | Made by `make-media-control-phrases` (logical support) for every wording and `obs-media-source` name; the recognizer listens for these phrases too. |
| `(play-media "Input")` / `(pause-media ...)` / `(stop-media ...)` / `(restart-media ...)` | Sends `TriggerMediaInputAction` (data from `obs-media-action-json`): play resumes a paused source (`PLAY`) and otherwise starts it from the beginning (`RESTART`, because `PLAY` does not restart stopped or ended media); pause, stop and restart use `PAUSE`, `STOP` and `RESTART`. Guards use `obs-media-state`. Asserted by `speech-to-media-control` or by any rule / the console. |
| `(obs-video-source "Input" "spoken name")` | One fact per spoken name (like `obs-media-source`) of each input with video in the current program scene (`inputKindCaps` has `OBS_SOURCE_VIDEO`, or, without caps, a kind that is not audio-only). Kept by `VideoSettings::Publish` (`OBS-Talk\VideoSettings.cpp`) from `ObsWebSocket::OnVideoSources` (`FinishVideoScan()`); none while disconnected. |
| `(obs-video-control "Input" brightness hardware\|filter)` | Each setting OBS-Talk can change on that input: `hardware` for a DirectShow `IAMVideoProcAmp` / `IAMCameraControl` property the camera (`dshow_input`, matched by `video_device_id`) supports, `filter` for a setting of the `OBS-Talk Color Correction` (`color_filter_v2`) or `OBS-Talk Sharpen` (`sharpness_filter_v2`) filter. Settings are the `kSettings` table in `VideoSettings.cpp`. |
| `(video-setting-name setting "words")` / `(video-adjust-wording increase setting-first "turn up the" "of" "")` / `(video-reset-wording "reset" "to defaults")` | Setting words and the wordings around SETTING and NAME (deffacts `video-setting-names`, `video-adjust-wordings`, `video-reset-wordings`). |
| `(video-adjust-phrase (phrase "increase brightness of camera") (source "Camera") (setting brightness) (action increase))` | Made by `make-video-adjust-phrases` / `make-video-reset-phrases` (setting `all`, logical support); `speech-to-video-adjust` (salience 9) turns a heard one into `(adjust-video "Input" setting action)`, which the `adjust-video` rule passes to `video-adjust`. |
| `(obs-request "Type")` | Sends an obs-websocket v5 request; returns TRUE when sent, FALSE when not connected. |
| `(obs-request "Type" "{json}")` | Same, with `requestData` as a JSON object string, e.g. `"{\"sceneName\":\"Game\"}"`. |
| `(app-action "show-main-window")` | Runs an OBS-Talk action (not an OBS request). `show-main-window` restores the main window, brings it to the front and focuses it. Returns TRUE when accepted, FALSE for an unknown action. |
| `(app-action "open-browser")` / `(app-action "close-browser")` | `open-browser` adds the browser source "OBS-Talk Browser" (https://www.google.com, canvas size, custom CSS) to the current program scene, fits it to the canvas, moves it to the top and opens its Interact window (`OpenInputInteractDialog`); when it already exists in any scene it only opens that window again (one at a time). `close-browser` removes it (`RemoveInput`). Both run asynchronously in `BrowserSource` and return TRUE when started, FALSE when not connected or another open / close is in progress; the result goes to the log, the `Browser` Status rows and a toast. |
| `(video-adjust "Input" setting increase\|decrease\|reset)` | Changes a video setting by 5% of its full range or resets it (`all` with `reset` resets the camera and both OBS-Talk filters). Runs asynchronously (camera on the DirectShow worker thread, filters through `SendRequestWithResponse`); returns TRUE when started. The result goes to the log, the `Video` Status rows and a toast. |
| `(printout t "text" crlf)` | Shows as an `Output:` line in the CLIPS Rules window live view (and in the log). |

Request names and their `requestData`:
https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md

## Where things live

| What | Where |
|------|-------|
| Default rules shipped with the app | `DefaultRuleConstructs()` in `OBS-Talk\ClipsEngine.cpp` |
| Instructions comment at the top of a new rules file | `DefaultRulesText()` in `OBS-Talk\ClipsEngine.cpp` |
| Default-rules fingerprint (auto-merge for existing users) | `Fingerprint(DefaultRuleConstructs())` in `OBS-Talk\ClipsEngine.cpp`; stored as `defaultRulesHash` in `%APPDATA%\OBS-Talk\ClipsRules.json` |
| `obs-request` CLIPS function, `ot_replace_fact`, `ot_fact_slot_strings` | `OBS-Talk\clips\obstalk_bridge.c` / `.h` |
| Command phrases for the recognizer's grammar | `NotifyCommandPhrases()` in `OBS-Talk\ClipsEngine.cpp` (`speech-command`, `scene-switch-phrase`, `audio-mute-phrase`, `source-enable-phrase` and `media-control-phrase` / `video-adjust-phrase` phrases) -> `SpeechRecognizer::LoadCommandGrammar` |
| Wake word and its accepted variants | `WakeWord::Variants()` / `WakeWord::Strip()` in `OBS-Talk\WakeWord.h` |
| `obs-request` handler (JSON parse, send) | `WM_CREATE` and `SendObsRequest()` in `OBS-Talk\OBS-Talk.cpp` |
| `app-action` CLIPS function (OBS-Talk actions, e.g. `show-main-window`) | `OtAppAction` / `ot_set_action_handler` in `OBS-Talk\clips\obstalk_bridge.c` -> `ClipsEngine::SetAppActionHandler` -> the handler in `WM_CREATE` in `OBS-Talk\OBS-Talk.cpp`, which posts `WM_APP_SHOW_MAIN_WINDOW` so `BringMainWindowToFront()` runs outside the CLIPS run. Add a new action name there (and post a message for any UI work) |
| "Are you sure?" before stopping recording / streaming | `OutputStoppedBy()`, `ConfirmStop()` and `WM_APP_CONFIRM_STOP` in `OBS-Talk\OBS-Talk.cpp`: every `StopRecord` / `StopStream` (and `ToggleRecord` / `ToggleStream` while on) from any rule, the console or the record button waits for Yes; the `obs-request` returns TRUE while it waits. A new request that stops an output should be added to `OutputStoppedBy()` |
| State facts from OBS (`obs-recording`, `obs-streaming`, `obs-studio-mode`, `obs-current-scene`) | `WM_APP_OBS_RECORDING`, `WM_APP_OBS_STREAMING`, `WM_APP_OBS_STUDIO_MODE`, `WM_APP_OBS_CURRENT_SCENE` and `UpdateConnectionUi` in `OBS-Talk\OBS-Talk.cpp` |
| OBS events received | `ObsWebSocket::HandleMessage` in `OBS-Talk\ObsWebSocket.cpp` (subscribed: `EventSubscriptionConfig`, `EventSubscriptionScenes`, `EventSubscriptionInputs`, `EventSubscriptionOutputs`, `EventSubscriptionSceneItems`, `EventSubscriptionUi`; scene and scene collection changes ask for the scene list again) |
| Audio sources of the current scene and their mute state | The audio scan at the end of `OBS-Talk\ObsWebSocket.cpp` (`StartAudioScan`: `GetSceneItemList` / `GetGroupSceneItemList` recursively plus `GetSpecialInputs`, then `GetInputMute` per input; the scan's own requests never reach `OnRequestCompleted` / `OnRequestFailed`). It reruns on a program scene change, scene item / input create, remove and rename; `InputMuteStateChanged` updates the mute state. `OnAudioSources` -> `WM_APP_OBS_AUDIO_SOURCES` -> `PublishAudioSources()` in `OBS-Talk\OBS-Talk.cpp` (spoken names, aliases, `obs-audio-source` / `obs-audio-mute` facts, Status rows) |
| Media sources of the current scene and their playback state (media commands) | The same audio scan also sends `GetMediaInputStatus` per input and `GetInputList` (for `inputKindCaps`); `FinishMediaScan()` picks the media inputs. `MediaInputPlaybackStarted` / `MediaInputPlaybackEnded` set the state and `MediaInputActionTriggered` re-queries it (`RefreshMediaState`; requires the `MediaInputs` event subscription). `OnMediaSources` -> `WM_APP_OBS_MEDIA_SOURCES` -> `PublishMediaSources()` in `OBS-Talk\OBS-Talk.cpp` (`obs-media-source` / `obs-media-state` facts, `Media` Status rows; again when spoken source names are saved) |
| Video sources of the current scene and their settings (video commands) | `FinishVideoScan()` in `OBS-Talk\ObsWebSocket.cpp` (same scan) -> `OnVideoSources` -> `VideoSettings::PostVideoSources` -> `WM_APP_VIDEO_TASK`. `OBS-Talk\VideoSettings.h` / `.cpp`: camera probe and changes on a DirectShow worker thread (COM STA; `GetInputSettings` for `video_device_id`), filter changes with `GetSourceFilter` / `CreateSourceFilter` / `SetSourceFilterSettings`, results posted back to the UI thread (`Report`). `video-adjust` UDF: `ot_set_video_handler` in `obstalk_bridge.c` -> `ClipsEngine::SetVideoAdjustHandler` -> `VideoSettings::Adjust` |
| Status window (View > Show Status): rows, activity, CLIPS facts | `OBS-Talk\StatusWindow.h` / `.cpp` (`kDefaultRows`, `RefreshPolled()`) |
| The OBS-Talk browser (open / close browser commands) | `OBS-Talk\BrowserSource.h` / `.cpp`: `Open()` / `Close()` from the `open-browser` / `close-browser` app-actions; a chain of `SendRequestWithResponse` calls (`GetInputSettings`, `GetVideoSettings`, `GetCurrentProgramScene`, `CreateInput`, `SetSceneItemTransform`, `GetSceneItemList` / `SetSceneItemIndex`, `OpenInputInteractDialog`; `RemoveInput`) whose results are posted back with `WM_APP_BROWSER_TASK`. The URL and the custom CSS are `kUrl` / `kCss`. `ObsWebSocket::OnInputChanged` (InputCreated / InputRemoved / InputNameChanged) keeps the `Browser` Status row right when the source is changed in OBS |
| Toast after a successful command (View > Toast Successful Commands, `"toast"` in `Settings.json`) | `OBS-Talk\Toast.h` / `.cpp` (`Toast::CommandText()` maps a request type to the short text, e.g. `StartRecord` -> "Recording Started"); `g_pendingToasts` and `WM_APP_OBS_REQUEST_DONE` in `OBS-Talk\OBS-Talk.cpp` show it when OBS reports the `obs-request` succeeded |
| Spoken scene and source names (Settings > Spoken Names window, a tree of scenes with expandable sources; `"scenes"` and `"sources"` in `Settings.json`), scene list and scene sources from OBS | `OBS-Talk\SceneNames.h` / `.cpp`: `SceneForSpokenName()`, `SpokenNames()`, `SourceSpokenNames()`, `Scenes()`, `PublishSceneFacts()` (the `obs-scene` facts), `SetOnSourceNamesChanged()` (republishes the audio source names); `GetSceneList` parsed in `ObsWebSocket::HandleMessage` (`OnSceneList` -> `WM_APP_OBS_SCENES`, `OnCurrentSceneChanged` -> `WM_APP_OBS_CURRENT_SCENE`); the source scan at the end of `OBS-Talk\ObsWebSocket.cpp` (`StartSourceScan`: `GetSceneItemList` per scene and `GetGroupSceneItemList` per group, after every scene list and on scene item create / remove / reindex and input remove / rename; `OnSceneSources` -> `WM_APP_OBS_SCENE_SOURCES` -> `SceneNames::OnSceneSources()`) |
| Enabled state of the current scene's sources (enable / disable source commands) | The source scan records each `SceneSource`'s `parent` (scene or group), `itemId` and `enabled` (`sceneItemId` / `sceneItemEnabled` from `GetSceneItemList` / `GetGroupSceneItemList`); `SceneItemEnableStateChanged` -> `OnSceneItemEnabled` -> `WM_APP_OBS_SCENE_ITEM_ENABLED` updates it. `OBS-Talk.cpp` keeps `g_sceneSources` / `g_currentScene` and `PublishSceneItems()` makes the `obs-scene-item` / `obs-scene-source` facts and the `Sources` Status rows (again on a scene change, a new scan and saved spoken source names) |
| The user's live rules file | `%APPDATA%\OBS-Talk\OBS-Talk Rules.clp` |
| User help (Help > OBS-Talk Help, F1): topics, F1 topic per window | `kTopics` and `TopicForWindow()` in `OBS-Talk\HelpWindow.cpp`; instructions in `OBS-Talk\HelpWindow.h` |

## Checklist: add a speech command for an existing OBS request

Usually only `DefaultRuleConstructs()` changes; no C++ logic is needed.

1. **Pick names** (lowercase-with-hyphens, unique in the whole file):
   - command symbol: verb-object, e.g. `pause-recording`, `switch-to-game-scene`;
   - command rule: same as the command; guard rules add a suffix (`-already-on`, `-already-off`);
   - phrase table: a **new** `deffacts` named `<area>-speech-commands` (e.g. `scene-speech-commands`).
	 If that name already exists, use a new one (e.g. `recording-speech-commands-2`); see "Existing users".
2. **Write the phrases**: lowercase, no punctuation, apostrophes allowed (`don't`). Cover the common
   wordings, each as its own fact:
   - `start X`, `start the X`, `start a X`, `begin X`, `turn on X`, `turn on the X`, `turn X on`
   - `stop X`, `stop the X`, `end X`, `end the X`, `finish X`, `turn off X`, `turn off the X`, `turn X off`
   - `toggle X`, `toggle the X`; optionally `... now`
   - Numbers: dictation may write `scene 2` or `scene two`; list both.
   - Avoid one-word phrases and phrases common in normal speech; one phrase must map to only one command.
3. **Write the command rule(s)** using this pattern; add guard rules when a state fact makes the action
   pointless (see `start-recording` / `start-recording-already-on`):

   ```clips
   ; Pauses the recording in OBS.
   (defrule pause-recording "Pauses the recording in OBS."
	  ?c <- (command pause-recording)
	  =>
	  (retract ?c)
	  (if (obs-request "PauseRecord")
		 then (printout t "Pausing the recording" crlf)
		 else (printout t "Cannot pause recording: not connected to OBS" crlf)))
   ```

   - Always retract `?c` first, or `command-not-handled` also fires and the fact may loop.
   - Guard on state with `(not (obs-recording on))` rather than `(obs-recording off)` when the action
	 should still be tried while the state is unknown (no fact yet).
   - Start each construct with a one-line `;` comment and give it a doc string.
   - ASCII only; balance every parenthesis and quote.
4. **Add it to `DefaultRuleConstructs()`** in its section (add a new `; ====` section header for a new area).
   Every CLIPS line is a `L"...\n"` literal; escape `"` as `\"` and `\` as `\\`. A CLIPS string containing
   `\"` therefore becomes `\\\"` in C++.
5. Nothing to bump: any change to `DefaultRuleConstructs()` is merged, saved and applied automatically for
   existing users at their next start (e.g. after an update).
6. If you add new facts or CLIPS functions, document them in the instructions comment in
   `DefaultRulesText()` and in the table above.
7. **Build** (`run_build` on `OBS-Talk\OBS-Talk.vcxproj`) and **test the rules** (below).
8. Follow the logging rules in `OBS-Talk\Logger.h` for any C++ you add.
9. **Status window**: decide whether the command needs a status element (see
   [Status window](#status-window-view--show-status)). A command that only uses existing state facts and
   `obs-request` is already shown (text heard, CLIPS input/output, OBS requests); new state or C++ usually needs a row.
10. **Toast text**: a new OBS request type gets a toast made from its name (`PauseRecord` -> "Pause Record");
   add a short, friendlier text (two or three words) to `kKnown` in `Toast::CommandText()` (`OBS-Talk\Toast.cpp`).
11. **Help**: add the command, every phrase, what it does in OBS and its guards to the matching `... Commands` topic
   in `kTopics` (`OBS-Talk\HelpWindow.cpp`), or a new topic under "Speech Commands" for a new area, and update
   [Current speech commands](#current-speech-commands) below. See [Help window](#help-window-help--obs-talk-help).
12. **User Guide and changelog**: add the phrases to the matching section of
   [Voice command reference](USER-GUIDE.md#voice-command-reference) in `USER-GUIDE.md` (and the search index), and
   add the change to `CHANGELOG.md`.

## Checklist: a command that needs something new in C++

- **New OBS state** (e.g. current scene): receive it in `ObsWebSocket::HandleMessage`
  (add the event subscription bit in `ObsWebSocket.cpp` if needed), post it to the UI thread like
  `WM_APP_OBS_RECORDING` / `WM_APP_OBS_STREAMING`, and call `ClipsEngine::SetStateFact(L"relation", L"(relation value)")`.
  Pass `L""` to remove the fact (e.g. on disconnect, in `UpdateConnectionUi`). For a relation with many facts use
  `ClipsEngine::SetStateFacts(L"relation", facts)`; build string slots with `ClipsEngine::StringLiteral(text)`.
  State facts survive reloads and resets; the rules run after every reload and reset, so rules that derive facts
  from them (like `make-scene-switch-phrases`) fire at once.
- **New CLIPS function**: register it with `AddUDF` in `ot_create` in `obstalk_bridge.c` (every environment,
  so validation of rules that call it passes) and route it to C++ through a callback like
  `ot_set_request_handler`. Never call Windows headers from `obstalk_bridge.c`.
- Everything in `ClipsEngine` runs on the UI thread; marshal from worker threads with `PostMessageW` and a
  heap-allocated payload, like the existing `WM_APP_*` messages.
- **Status**: show the new state, setting or result in the Status window (next section), e.g. a new OBS state
  gets an `OBS` row updated where the state fact is set.
- **Commands that name a scene**: the user gives each OBS scene one or more spoken names in Settings > Spoken Names
  (a scene without any uses its OBS name). The rules already get them as `(obs-scene "Scene" "spoken name")` facts,
  so a scene command is usually CLIPS only: follow `make-scene-switch-phrases` (a template with a `phrase` slot made
  with `logical` support from `obs-scene` facts) and `speech-to-scene-switch`. A new phrase template must also be
  added to `NotifyCommandPhrases()` so the recognizer listens for it. In C++, resolve what was said with
  `SceneNames::SceneForSpokenName(text)`, which returns the OBS scene name (case and extra spaces ignored) or `""`.
- **Commands that name a source**: sources listed under their scene in Settings > Spoken Names have their own spoken
  names (shared by every scene the source is in). The audio commands get them through `obs-audio-source` facts and the enable / disable
  source commands through `obs-scene-source` facts (with `obs-scene-item` for the scene item ids), the media
  commands through `obs-media-source` facts (with `obs-media-state` for the playback state), the video commands
  through `obs-video-source` facts (with `obs-video-control` for the settings); in
  C++ use `SceneNames::SourceSpokenNames(sourceName)` (the OBS name when none are set).
- **Help**: document new facts and CLIPS functions in the "Facts and Functions Reference" help topic, new
  windows, menu items and settings in their own topics (see the next sections).

## Status window (View > Show Status)

**View > Show Status** in the main window opens an always-on-top window (`OBS-Talk\StatusWindow.cpp`) with the
detailed status of OBS-Talk and OBS. The menu item is a check box; closing the window clears the check mark
(`StatusWindow::SetOnClosed` -> `SetShowStatusCheck` in `OBS-Talk.cpp`). It shows:

- **Status** rows grouped by area: `OBS` (connection, status text, recording, streaming, studio mode, last request, stop confirmation, last error),
  `Speech` (recognizer, microphone, command phrases, last heard, last command), `Scenes` (OBS scenes found, OBS sources
  found in them, current
  scene, spoken names, spoken names available to switch by name), `Audio` (audio sources of the current scene with
  their mute state, spoken source names available to mute by name), `Sources` (sources of the current scene and its
    groups with "(disabled)" after the disabled ones, spoken source names available to enable / disable by name), `Media` (media sources of the current scene with
  their playback state, spoken source names available to play / stop by name), `Video` (video sources of the current scene with camera or
  filters and their number of settings, spoken source names available to adjust by name, last adjustment), `Browser` (whether the
    OBS-Talk browser is open, last open / close), `CLIPS` (engine, rules file, load error, last input,
  last output, last run), `Toast` (command toasts on/off, last toast).
- **Activity**: a time-stamped list (newest 500) of text heard, CLIPS input (`CLIPS in`: asserts, state facts,
  console commands), CLIPS output (`CLIPS out`: `obs-request` calls; `CLIPS`: printout `Output:` lines, errors and
  engine messages from `AddLog`) and OBS events.
- **CLIPS facts**: working memory, refreshed every second while the window is open.

The status is kept while the window is closed, so it shows the current values when opened. All calls are UI-thread only.

**When you add a feature, command or function, it may need a status element.** Ask what someone watching it
run would need to see, then:

| You have | Do |
|----------|----|
| A value that changes (state, setting in use, last result) | `StatusWindow::SetValue(L"Area", L"Item", value, stamp)` where it changes, and add the row to `kDefaultRows` in `StatusWindow.cpp` (fixed place + initial value). Use an existing area or a new one. |
| Something that happens (request, result, error) | `StatusWindow::AddEvent(L"Source", text)` |
| Something that must be read rather than reported | add it to `RefreshPolled()` in `StatusWindow.cpp` (runs every second while open) |
| Data from a worker thread | post it to the UI thread first (a `WM_APP_*` message in `OBS-Talk.cpp`, like `WM_APP_SPEECH_STATUS`) |

Keep the values short (one line; line breaks are shown as spaces) and never show secrets (passwords, tokens).

## Help window (Help > OBS-Talk Help)

**Help > OBS-Talk Help** (or **F1** in any OBS-Talk window) opens the user guide (`OBS-Talk\HelpWindow.cpp`): a
topic tree with a search box, the formatted topic with links, Back and Forward. F1 opens the topic for the active
window (`TopicForWindow()`). The "Your Speech Commands Right Now" topic is read from the live rules each time it
is shown (`ClipsEngine::Query`), so user-added commands and scene names appear without any help change.

**Document every new or changed feature here, in the same change.** The topics are the `kTopics` table in
`HelpWindow.cpp` (in tree order; level 0 = top-level, level 1 = under the level-0 topic above it; titles are unique
and used by links, `HelpWindow::Open` and `TopicForWindow`). The markup is described in the comment above `kTopics`
(`##` heading, `-` bullet, `1.` step, `>` note, four-space code line, `**bold**`, backquoted code,
`[[Topic Title]]` links). Keep the text ASCII and use the words the user sees on screen.

| You added or changed | Update |
|----------------------|--------|
| A speech command or phrase | The matching `... Commands` topic (every phrase, what it does, its guards) and [Current speech commands](#current-speech-commands) |
| A CLIPS fact, template or function | "Facts and Functions Reference" (and "Writing Rules" if it changes how rules are written) |
| A window | A new topic, "Menu Reference", and a row in `TopicForWindow()` mapping its window class to the topic (F1) |
| A menu item, button or setting | The topic of its window, "Menu Reference", and "Files and Settings" for anything saved |
| A keyboard shortcut | "Keyboard Shortcuts" and the topic of its window |
| A file or folder | "Files and Settings" |
| A multi-step task for users | A topic under "Workflows" |
| A new error or problem users can hit | "Troubleshooting" (and "Connection Messages" for OBS connection text) |

Link new topics from related ones with `[[Title]]`; a link to a missing title does nothing and logs a warning, so
check every link target matches a title exactly. Build, then open Help > OBS-Talk Help and read the changed topics.

## Existing users (merge behavior)

- New installs get `DefaultRulesText()` (instructions + all default constructs) when the rules file is created.
- Existing users get `DefaultRuleConstructs()` merged, saved and applied automatically at startup whenever its
  text differs from the last merged defaults (fingerprint `defaultRulesHash`), e.g. after an update, and also
  when they click **Merge Defaults** in the CLIPS Rules window.
- The merge **skips any construct whose name already exists** in the user's file. Changing an existing
  `deffacts` or `defrule` therefore does **not** reach existing users; add new constructs with new names.
  If an existing default must change, tell the user they need **Restore Defaults** (replaces their file)
  or a manual edit of their `OBS-Talk Rules.clp`.
- If the user's rules file has errors at startup, the merge is postponed to the next start.

## Testing

**Quick check in the app**: open CLIPS Rules > CLIPS Console and type
`(assert (speech-heard "turn off recording"))` then `(run)`. The live view shows the `Output:` lines.

**Automated check (no app, no OBS)**: compile the CLIPS sources with a small harness in the session
folder (never in the repo):

1. Extract the rules: a Python script that reads `OBS-Talk\ClipsEngine.cpp`, takes the bodies of
   `DefaultRulesText()` and `DefaultRuleConstructs()`, joins every `L"..."` literal
   (`re.findall(r'L"((?:[^"\\]|\\.)*)"', body)`), decodes escapes (`.encode().decode("unicode_escape")`)
   and writes `rules.clp`.
2. `test.c`: `#include "obstalk_bridge.h"`; set `ot_set_request_handler` to a function that records the
   request type; `ot_create`, `ot_load` (fail on 0), `ot_reset`; for each phrase `ot_assert`
   `(speech-heard "...")`, `ot_run(env, -1)` and compare the recorded request with the expected one.
   Use `ot_replace_fact(env, "obs-recording", "(obs-recording on)")` to test the guards, and check with
   `ot_eval_int` that no `speech-heard` or `command` facts are left.
3. Build and run (VS 2026 Community path):

   ```powershell
   & $env:ComSpec /c 'call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul && cd /d <session-folder> && cl /nologo /w /O1 /I<repo>\OBS-Talk\clips test.c <repo>\OBS-Talk\clips\*.c /Fe:test.exe >build.txt 2>&1 && .\test.exe rules.clp'
   ```

Test every new phrase, each guard (state on, off and absent), the not-connected path, and an unrelated
phrase that must do nothing.

## Current speech commands

Say the wake word first, e.g. "OBS start recording".

| Command | Phrases | OBS request |
|---------|---------|-------------|
| `start-recording` | start recording, start the recording, start a recording, start recording now, begin recording, begin the recording, turn on recording, turn on the recording, turn recording on | `StartRecord` (says "OBS is already recording" when on) |
| `stop-recording` | stop recording, stop the recording, stop recording now, end recording, end the recording, finish recording, turn off recording, turn off the recording, turn recording off | `StopRecord` after the user confirms (says "OBS is not recording" when off) |
| `toggle-recording` | toggle recording, toggle the recording, toggle record | `ToggleRecord` (confirmed and sent as `StopRecord` when on) |
| `start-streaming` | start streaming, start the stream, start a stream, start stream, start streaming now, begin streaming, begin the stream, turn on streaming, turn on the stream, turn streaming on, go live | `StartStream` (says "OBS is already streaming" when on) |
| `stop-streaming` | stop streaming, stop the stream, stop stream, stop streaming now, end streaming, end the stream, end stream, finish streaming, turn off streaming, turn off the stream, turn streaming off | `StopStream` after the user confirms (says "OBS is not streaming" when off) |
| `toggle-streaming` | toggle streaming, toggle the stream, toggle stream | `ToggleStream` (confirmed and sent as `StopStream` when on) |
| `enable-studio-mode` | turn on studio mode, turn on the studio mode, turn studio mode on, studio mode on, enable studio mode, start studio mode, enter studio mode, open studio mode | `SetStudioModeEnabled` with `{"studioModeEnabled": true}` (says "OBS is already in studio mode" when on) |
| `disable-studio-mode` | turn off studio mode, turn off the studio mode, turn studio mode off, studio mode off, disable studio mode, stop studio mode, end studio mode, exit studio mode, leave studio mode, close studio mode | `SetStudioModeEnabled` with `{"studioModeEnabled": false}` (says "OBS is not in studio mode" when off) |
| `toggle-studio-mode` | toggle studio mode, toggle the studio mode | `SetStudioModeEnabled` with the opposite of `obs-studio-mode` (`true` when unknown); obs-websocket has no toggle request |
| `switch-scene` | any `scene-switch-prefix` followed by a spoken scene name: switch to, switch to the, switch to scene, switch scene to, change to, change to the, change scene to, go to, go to the, go to scene, cut to, cut to the, show, show scene; e.g. "switch to game" | `SetCurrentProgramScene` with `{"sceneName": ...}` (says "OBS is already showing scene ..." when it is the current scene) |
| `mute-audio` | an `audio-mute-wording mute` around a spoken audio source name: mute NAME, mute the NAME, mute (the) NAME audio, silence (the) NAME, turn off (the) NAME, turn off (the) NAME audio, turn (the) NAME off; e.g. "mute mic" | `SetInputMute` with `{"inputName": ..., "inputMuted": true}` (says "... is already muted"; "No audio source in the current scene matches ..." for an unknown name after mute / silence) |
| `unmute-audio` | an `audio-mute-wording unmute`: unmute (the) NAME, unmute (the) NAME audio, un mute (the) NAME, un mute (the) NAME audio, turn on (the) NAME, turn on (the) NAME audio, turn (the) NAME on; e.g. "unmute mic" | `SetInputMute` with `"inputMuted": false` (says "... is not muted"; the same not-found message after unmute / un mute) |
| `enable-source` | a `source-enable-wording enable` around a spoken source name of the current scene: enable (the) NAME, enable (the) NAME source, unhide (the) NAME, un hide (the) NAME, make (the) NAME visible; e.g. "enable camera" | `SetSceneItemEnabled` with `{"sceneName": ..., "sceneItemId": ..., "sceneItemEnabled": true}` for each disabled item of the source (says "... is already enabled"; "No source in the current scene matches ..." for an unknown name after enable / unhide) |
| `disable-source` | a `source-enable-wording disable`: disable (the) NAME, disable (the) NAME source, hide (the) NAME, make (the) NAME invisible; e.g. "hide camera" | `SetSceneItemEnabled` with `"sceneItemEnabled": false` for each enabled item (says "... is already disabled"; the same not-found message after disable / hide) |
| `play-media` | a `media-control-wording play` around a spoken media source name of the current scene: play (the) NAME, start (the) NAME, start playing (the) NAME, resume (the) NAME, unpause (the) NAME, un pause (the) NAME; e.g. "play intro video" | `TriggerMediaInputAction` with `{"inputName": ..., "mediaAction": "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_PLAY"}` when paused, otherwise `..._RESTART` (says "... is already playing"; "No media source in the current scene matches ..." for an unknown name after play / pause / resume / replay / restart) |
| `pause-media` | a `media-control-wording pause`: pause (the) NAME | `TriggerMediaInputAction` `..._PAUSE` (says "... is already paused" / "... is not playing") |
| `stop-media` | a `media-control-wording stop`: stop (the) NAME, stop playing (the) NAME, end (the) NAME | `TriggerMediaInputAction` `..._STOP` (says "... is not playing" when stopped or ended) |
| `restart-media` | a `media-control-wording restart`: restart (the) NAME, replay (the) NAME, rewind (the) NAME, play (the) NAME again, start (the) NAME over | `TriggerMediaInputAction` `..._RESTART` |
| `stop-all-media` | stop all media, stop all the media, stop media, stop the media, stop all playback, stop playback, stop all videos | `TriggerMediaInputAction` `..._STOP` for each playing or paused media source (says "No media is playing in the current scene" when none) |
| `pause-all-media` | pause all media, pause all the media, pause media, pause the media, pause all playback, pause playback, pause all videos | `TriggerMediaInputAction` `..._PAUSE` for each playing media source (the same message when none) |
| `adjust-video` | a `video-adjust-wording` around a setting word and a spoken video source name: increase / raise / turn up (the) SETTING of (the) NAME, decrease / lower / reduce / turn down (the) SETTING of (the) NAME, reset / restore (the) SETTING of (the) NAME, increase / turn up / decrease / lower / turn down / reset NAME SETTING, NAME SETTING up / down; a `video-reset-wording` around NAME: reset (the) NAME, reset (all) (the) NAME settings, reset NAME to defaults, restore (the) NAME defaults. Settings: brightness, contrast, hue / tint, saturation / color saturation / color, sharpness, gamma, white balance / color temperature, backlight compensation / backlight, gain, exposure, focus, zoom, pan, tilt, roll, iris / aperture, opacity | `(video-adjust ...)`: camera settings through DirectShow, other sources through `CreateSourceFilter` / `SetSourceFilterSettings` on the OBS-Talk filters ("No video source and setting in the current scene matches ..." for an unknown name after increase / decrease / raise / lower / reduce / turn up / turn down / reset / restore) |
| `open-browser` | open browser, open the browser, open google | none directly: `(app-action "open-browser")` creates the browser source "OBS-Talk Browser" (Google, canvas size, custom CSS) in the current scene with `CreateInput`, fits it to the canvas, puts it on top and opens its Interact window (`OpenInputInteractDialog`); when it already exists it only opens its Interact window again |
| `close-browser` | close browser, close the browser, close google | none directly: `(app-action "close-browser")` sends `RemoveInput` for "OBS-Talk Browser" ("The browser is not open" in the Status window when it does not exist) |
| `talk` | talk, talk to me, foreground, to the foreground, bring to foreground, bring to the foreground, bring to front, bring to the front, bring forward, come to the front, come forward, on top, bring to top, bring to the top, show yourself, show window, show the window, show main window, show the main window, open window, open the window, restore window, restore the window, pop up, wake up | none: `(app-action "show-main-window")` restores the OBS-Talk main window, brings it to the front and focuses it (flashes the taskbar button when Windows refuses) |

Keep this table, the Recording, Streaming, Studio Mode, Scene, Audio, Source, Media, Video, Browser and Window Commands topics in the Help window (`kTopics` in
`OBS-Talk\HelpWindow.cpp`) and the [Voice command reference](USER-GUIDE.md#voice-command-reference) in `USER-GUIDE.md` up to date when you add or change commands.
