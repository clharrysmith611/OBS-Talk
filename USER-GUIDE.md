# OBS-Talk User Guide

**OBS-Talk** is a free, open-source Windows app that lets you **control OBS Studio with your voice**. Say **"OBS start recording"**, **"OBS go live"**, **"OBS switch to game"**, **"OBS mute mic"** or **"OBS increase brightness of camera"** and OBS-Talk tells OBS to do it, hands-free.

This guide covers everything: installing, first-time setup, every voice command, every window and menu, noise reduction, custom commands with CLIPS rules, troubleshooting and a FAQ. The same information is built into the app: press **F1** in any OBS-Talk window.

> **Search tip:** press **Ctrl+F** in your browser and type a word such as *mute*, *scene*, *microphone*, *noise*, *webcam*, *stream key*, *wake word* or *not connected*. The [Search index](#search-index) at the end lists common words and where to find them.

- **Download:** [OBS-Talk-Installer.exe](https://github.com/clharrysmith611/OBS-Talk/releases/latest/download/OBS-Talk-Installer.exe) ([all releases](https://github.com/clharrysmith611/OBS-Talk/releases))
- **Overview:** [README](README.md)
- **Report a problem or ask for a feature:** [Issues](https://github.com/clharrysmith611/OBS-Talk/issues)

---

## Contents

- [What OBS-Talk does](#what-obs-talk-does)
- [Requirements](#requirements)
- [Installing](#installing)
- [First-time setup](#first-time-setup)
- [How OBS-Talk works](#how-obs-talk-works)
- [The wake word "OBS"](#the-wake-word-obs)
- [Voice command reference](#voice-command-reference)
  - [Recording commands](#recording-commands)
  - [Streaming commands](#streaming-commands)
  - [Confirming a stop](#confirming-a-stop)
  - [Studio mode commands](#studio-mode-commands)
  - [Scene commands](#scene-commands)
  - [Audio commands (mute and unmute)](#audio-commands-mute-and-unmute)
  - [Source commands (show and hide)](#source-commands-show-and-hide)
  - [Media commands (play, pause, stop, restart)](#media-commands-play-pause-stop-restart)
  - [Video commands (brightness, contrast, color, camera settings)](#video-commands-brightness-contrast-color-camera-settings)
  - [Browser commands (web page on stream)](#browser-commands-web-page-on-stream)
  - [Window commands (bring OBS-Talk to the front)](#window-commands-bring-obs-talk-to-the-front)
  - [Your speech commands right now](#your-speech-commands-right-now)
- [Workflows (step by step)](#workflows-step-by-step)
- [Spoken names](#spoken-names)
- [Microphone](#microphone)
- [Noise reduction](#noise-reduction)
- [Tips for reliable recognition](#tips-for-reliable-recognition)
- [Main window and menus](#main-window-and-menus)
- [Status window](#status-window)
- [Command toasts](#command-toasts)
- [The help window](#the-help-window)
- [Keyboard shortcuts](#keyboard-shortcuts)
- [Custom voice commands (CLIPS rules)](#custom-voice-commands-clips-rules)
  - [Adding your own voice command](#adding-your-own-voice-command)
  - [Changing what a command does](#changing-what-a-command-does)
  - [CLIPS Rules window](#clips-rules-window)
  - [Searching the rules](#searching-the-rules)
  - [CLIPS Console and testing without speaking](#clips-console-and-testing-without-speaking)
  - [Writing rules](#writing-rules)
  - [Facts and functions reference](#facts-and-functions-reference)
  - [Default rules and updates](#default-rules-and-updates)
  - [Backing up and sharing rules](#backing-up-and-sharing-rules)
  - [Using an AI assistant to write rules](#using-an-ai-assistant-to-write-rules)
- [Connecting to OBS](#connecting-to-obs)
- [Updates](#updates)
- [Uninstalling](#uninstalling)
- [Files and settings](#files-and-settings)
- [Troubleshooting](#troubleshooting)
- [Frequently asked questions](#frequently-asked-questions)
- [Glossary](#glossary)
- [Search index](#search-index)

---

## What OBS-Talk does

- **Recording and streaming:** start, stop and toggle by voice. Stopping asks "Are you sure?" first, so a misheard word never ends your recording or stream.
- **Studio mode:** turn OBS studio mode on, off or toggle it.
- **Scenes:** switch scenes by saying their names, with your own easy-to-say spoken names.
- **Audio:** mute and unmute your microphone, desktop audio, music or any audio source of the current scene.
- **Sources:** show (enable) and hide (disable) a camera, overlay, webcam or any other source of the current scene.
- **Media:** play, pause, resume, stop and restart videos, sounds and slide shows, or stop all media at once.
- **Video settings:** change the brightness, contrast, hue, saturation, sharpness, gamma, opacity, white balance, exposure, gain, focus, zoom, pan, tilt and more of a webcam, video or picture, and reset them.
- **Browser:** open a Google web page on top of the scene, use it with the mouse and keyboard, and close it again.
- **Window:** say "OBS talk" to bring OBS-Talk to the front.
- **Your own commands:** almost anything obs-websocket can do can become a voice command by editing simple text rules (CLIPS).
- **Noise reduction:** Windows Voice Clarity, RNNoise (AI), SpeexDSP or the Windows Voice Capture DSP clean your microphone for speech recognition without changing what OBS records.
- **Feedback:** on-screen confirmations (toasts) and a live Status window showing what was heard and done.
- **Automatic setup:** OBS-Talk turns on the OBS WebSocket server, starts OBS and connects by itself. No password or port to type.
- **Automatic updates** from GitHub releases, and built-in help (**F1**).

OBS-Talk runs entirely on your PC. It uses the speech recognition built into Windows (no cloud service, no account) and talks to OBS on `127.0.0.1` (this computer only).

## Requirements

| Requirement | Details |
|---|---|
| Windows | 64-bit Windows 10 or Windows 11 |
| Speech recognition | Windows speech recognition (part of Windows). A speech language matching the language you speak should be installed in **Windows Settings > Time & language > Speech**. |
| OBS Studio | [OBS Studio](https://obsproject.com) **28 or later**, which includes **obs-websocket** 5 |
| Microphone | Any Windows microphone: headset, USB, XLR interface, webcam mic or a virtual microphone (NVIDIA Broadcast and similar) |
| Rights | No administrator rights needed |

OBS-Talk understands **English** voice commands.

## Installing

1. Download **[OBS-Talk-Installer.exe](https://github.com/clharrysmith611/OBS-Talk/releases/latest/download/OBS-Talk-Installer.exe)** from the [latest release](https://github.com/clharrysmith611/OBS-Talk/releases/latest).
2. Run it. It installs OBS-Talk for your Windows user only (no administrator rights), to `%APPDATA%\OBS-Talk` by default. You can choose another folder.
3. Choose your options:
   - a **desktop shortcut**,
   - a **Start menu shortcut**,
   - **start OBS-Talk when you sign in to Windows** (run at startup),
   - **Run OBS-Talk now** when the installer finishes.

The installer always downloads the newest `OBS-Talk.exe` from GitHub and checks it against its SHA-256 checksum, so the installer itself never goes out of date. Running the installer again **repairs**, **updates** or **moves** an existing installation, or removes it with the **Uninstall** button. The installer writes a log to `%TEMP%\OBS-Talk Installer.log`.

OBS-Talk is provided **"as is", without warranty of any kind**. By installing or using it you accept the [MIT License](LICENSE).

## First-time setup

1. If you can, **close OBS** before you start OBS-Talk the first time. OBS-Talk writes the OBS WebSocket settings first and then starts OBS, so OBS loads them.
2. Start OBS-Talk. Wait for **Connected to OBS at 127.0.0.1:4455** in the status bar of the main window.
3. If it says **Close and reopen OBS so it loads OBS-Talk's WebSocket settings**, close OBS and start it again. OBS-Talk reconnects by itself.
4. The first time OBS-Talk starts, the **Microphone** window opens by itself. Choose your microphone, watch the **Input level** meter move as you speak and click **Save**. (Later, open it with **Settings > Microphone...**.)
5. Optional: open **Settings > Spoken Names...** and give your scenes and sources names that are easy to say.
6. Optional: turn on **View > Toast Successful Commands** to see a confirmation each time a command works.
7. Try it: say **"OBS start recording"**, then **"OBS stop recording"** (click **Yes** to confirm).
8. If nothing happens, open **View > Show Status** and look at **Speech > Last heard**, then see [OBS-Talk does not hear me](#obs-talk-does-not-hear-me).

## How OBS-Talk works

OBS-Talk has three parts:

1. **Speech recognition.** The Windows speech recognizer (SAPI) listens to your microphone. It listens closely for the exact command phrases, so "OBS start recording" is not mistaken for something that only sounds similar.
2. **Rules.** Everything you say after the wake word goes to a rules engine called **CLIPS**. The rules decide what a phrase means and what to do. They are a plain text file you can read and change.
3. **The OBS connection.** OBS-Talk controls OBS through **obs-websocket**, the remote control server built into OBS. Rules send it requests such as `StartRecord`.

What happens when you say "OBS, turn off recording":

1. Windows writes down what it heard. OBS-Talk makes it lowercase, removes punctuation and checks that it starts with the wake word. Speech without the wake word is ignored.
2. OBS-Talk removes the wake word and gives the rules the fact `(speech-heard "turn off recording")`.
3. The rule `speech-to-command` finds in the phrase table that "turn off recording" means the command `stop-recording`.
4. The rule `stop-recording` asks you to confirm and sends OBS the request `StopRecord` (or says "OBS is not recording" if it isn't).
5. OBS stops recording. The Status window shows the new state and, if toasts are on, **Recording Stopped** appears.

A phrase must match a **whole** entry in the phrase table. Capital letters and punctuation do not matter, but a command never fires just because its words are part of a longer sentence.

## The wake word "OBS"

Every command starts with the wake word **"OBS"**: say the letters "O B S", then the command, for example **"OBS stop the stream"**. A short pause after "OBS" is fine. Saying it twice ("OK, OBS start recording") also works.

Speech that does not start with the wake word is ignored and never reaches the rules (the log lists it as `Ignored:`). This keeps normal conversation, game chat and commentary from controlling OBS by accident.

Because Windows sometimes writes "OBS" differently, these forms are all accepted as the wake word: *obs, o b s, ob s, o bs, ob's, o b's, oh b s, oh bs, oh be s, o be s, o bee ess, oh bee ess, abs, ops, ok, okay, o k, oh k, oh kay*.

When you add your own phrases, do **not** include the wake word: write only "pause recording".

---

## Voice command reference

Say **"OBS"** and then one of the phrases below. In the lists, **NAME** is the spoken name of a scene or source (see [Spoken names](#spoken-names)) and **SETTING** is a video setting word.

### Recording commands

| Action | Phrases | OBS request |
|---|---|---|
| **Start recording** | start recording, start the recording, start a recording, start recording now, begin recording, begin the recording, turn on recording, turn on the recording, turn recording on | `StartRecord` |
| **Stop recording** (asks to confirm) | stop recording, stop the recording, stop recording now, end recording, end the recording, finish recording, turn off recording, turn off the recording, turn recording off | `StopRecord` |
| **Toggle recording** | toggle recording, toggle the recording, toggle record | `ToggleRecord` |

- If OBS is already recording, nothing is sent and the message is "OBS is already recording" (or "OBS is not recording" for stop).
- When OBS-Talk is not connected the message is "Cannot start recording: not connected to OBS".
- The file is saved to the recording path set in OBS (**Settings > Output** in OBS).
- **Pause and resume recording** are not built in; [Adding your own voice command](#adding-your-own-voice-command) shows how to add them in a few minutes.

### Streaming commands

Set up the stream service and **stream key** in OBS first (**Settings > Stream** in OBS). OBS-Talk only tells OBS to start and stop.

| Action | Phrases | OBS request |
|---|---|---|
| **Start streaming / go live** | start streaming, start the stream, start a stream, start stream, start streaming now, begin streaming, begin the stream, turn on streaming, turn on the stream, turn streaming on, **go live** | `StartStream` |
| **Stop streaming** (asks to confirm) | stop streaming, stop the stream, stop stream, stop streaming now, end streaming, end the stream, end stream, finish streaming, turn off streaming, turn off the stream, turn streaming off | `StopStream` |
| **Toggle streaming** | toggle streaming, toggle the stream, toggle stream | `ToggleStream` |

Works with any service OBS streams to: Twitch, YouTube, Kick, Facebook, custom RTMP and others. If OBS cannot start the stream (for example no stream key), the error shows in the Status window under **OBS > Last error**.

### Confirming a stop

So that a misheard command or a stray click never ends your recording or stream by accident, OBS-Talk asks first:

- **"Are you sure you want to stop recording?"** for stop or toggle recording while recording.
- **"Are you sure you want to stop streaming?"** for stop or toggle streaming while streaming.

Click **Yes** to stop. Click **No**, press **Esc** or close the question to keep going (**No** is the default, so **Enter** also keeps going). The question appears on top of other windows, even when OBS-Talk is minimized; saying the command again does not open a second question. The same question is asked for stops sent by your own rules and the CLIPS Console. The Status window shows the question and your answer in **OBS > Stop confirmation**.

### Studio mode commands

In studio mode OBS shows a Preview next to the Program, so you can set up a scene before viewers see it.

| Action | Phrases |
|---|---|
| **Studio mode on** | turn on studio mode, turn on the studio mode, turn studio mode on, studio mode on, enable studio mode, start studio mode, enter studio mode, open studio mode |
| **Studio mode off** | turn off studio mode, turn off the studio mode, turn studio mode off, studio mode off, disable studio mode, stop studio mode, end studio mode, exit studio mode, leave studio mode, close studio mode |
| **Toggle studio mode** | toggle studio mode, toggle the studio mode |

Uses the request `SetStudioModeEnabled`. Messages: "OBS is already in studio mode", "OBS is not in studio mode". Toasts: **Studio Mode On** / **Studio Mode Off**. Turning studio mode on or off never changes what viewers see.

### Scene commands

Say **"OBS"**, a starting word, then a scene's spoken name: **"OBS switch to game"** (request `SetCurrentProgramScene`).

**Starting words:** switch to, switch to the, switch to scene, switch scene to, change to, change to the, change scene to, go to, go to the, go to scene, cut to, cut to the, show, show scene.

- By default a scene's spoken name is its OBS name in lowercase without punctuation: "Game" is "game", "Scene 2" is "scene 2".
- Names with numbers also work with the number as a word: "scene 2" and "scene two".
- Give scenes easier or extra names in [Spoken names](#spoken-names). Once a scene has spoken names, its OBS name is no longer used for it.
- OBS-Talk re-reads scenes whenever you add, rename or remove scenes or switch scene collections.
- Messages: "Switching to scene Game", "OBS is already showing scene Game", "Cannot switch to scene Game: not connected to OBS".

### Audio commands (mute and unmute)

Say **"OBS"**, a mute or unmute word, then the name of an audio source: **"OBS mute mic"**, **"OBS unmute desktop audio"** (request `SetInputMute`).

| Action | Phrases |
|---|---|
| **Mute** | mute NAME, mute the NAME, mute NAME audio, mute the NAME audio, silence NAME, silence the NAME, turn off NAME, turn off the NAME, turn off NAME audio, turn off the NAME audio, turn NAME off, turn the NAME off |
| **Unmute** | unmute NAME, unmute the NAME, unmute NAME audio, unmute the NAME audio, un mute NAME, un mute the NAME, un mute NAME audio, un mute the NAME audio, turn on NAME, turn on the NAME, turn on NAME audio, turn on the NAME audio, turn NAME on, turn the NAME on |

**Which sources:** every source with audio in the scene OBS is showing (including sources inside nested scenes and groups) plus the global audio devices from OBS **Settings > Audio** (Desktop Audio, Mic/Aux), which are heard in every scene. A source in another scene can't be muted by voice until you switch to that scene.

**Names:** a source's OBS name in lowercase without punctuation ("Mic/Aux" is "mic aux", "Game Capture" is "game capture"), or the spoken names you give it. "Mic/Aux" can also be called **"mic"** or **"microphone"**, and "Desktop Audio" **"desktop"** or **"desktop sound"**. Global audio devices aren't in any scene, so rename them in OBS to say another name.

Messages: "Muting Mic/Aux", "Mic/Aux is already muted", "No audio source in the current scene matches "mute banjo"". Toasts: **Muted: Mic/Aux** / **Unmuted: Mic/Aux**. If a source's name is also a phrase of another command (a source named "recording"), the other command wins.

### Source commands (show and hide)

Say **"OBS"**, an enable or disable word, then the name of a source: **"OBS hide camera"**, **"OBS enable camera"**. It's the same as clicking the eye icon in the OBS **Sources** list (request `SetSceneItemEnabled`).

| Action | Phrases |
|---|---|
| **Enable (show)** | enable NAME, enable the NAME, enable NAME source, enable the NAME source, unhide NAME, unhide the NAME, un hide NAME, un hide the NAME, make NAME visible, make the NAME visible |
| **Disable (hide)** | disable NAME, disable the NAME, disable NAME source, disable the NAME source, hide NAME, hide the NAME, make NAME invisible, make the NAME invisible |

- Works on the sources and groups of the current scene and the sources inside its groups. Nested scenes are not included; switch to them first.
- If the same source is in the scene more than once, every copy changes.
- "Show" is not an enable word because "show" switches scenes; "turn on / turn off" are used for audio.
- Messages: "Enabling Camera", "Camera is already disabled", "No source in the current scene matches "hide banjo"". Toasts: **Source Enabled** / **Source Disabled**.

### Media commands (play, pause, stop, restart)

Say **"OBS"**, a play, pause, stop or restart word, then the name of a media source: **"OBS play intro video"**, **"OBS stop all media"** (request `TriggerMediaInputAction`).

Works with **Media Source** (video and sound files, animated GIFs, WebM), **VLC Video Source** (playlists), **Image Slide Show** and plugin sources with media controls in the current scene.

| Action | Phrases |
|---|---|
| **Play / resume** | play NAME, play the NAME, start NAME, start the NAME, start playing NAME, start playing the NAME, resume NAME, resume the NAME, unpause NAME, unpause the NAME, un pause NAME, un pause the NAME |
| **Pause** | pause NAME, pause the NAME |
| **Stop** | stop NAME, stop the NAME, stop playing NAME, stop playing the NAME, end NAME, end the NAME |
| **Restart** (from the beginning) | restart NAME, restart the NAME, replay NAME, replay the NAME, rewind NAME, rewind the NAME, play NAME again, play the NAME again, start NAME over, start the NAME over |
| **Stop all media** | stop all media, stop all the media, stop media, stop the media, stop all playback, stop playback, stop all videos |
| **Pause all media** | pause all media, pause all the media, pause media, pause the media, pause all playback, pause playback, pause all videos |

A paused source carries on where it was paused; a stopped or ended source starts from the beginning. OBS-Talk follows each source's state (playing, paused, stopped, ended, opening, buffering, error, none), so a command does nothing when the source is already that way. Toasts: **Playing: Intro Video**, **Paused: ...**, **Stopped: ...**.

### Video commands (brightness, contrast, color, camera settings)

Say **"OBS"**, an increase, decrease or reset word, a setting and the name of a source with video:

- **"OBS increase brightness of camera"**
- **"OBS decrease the contrast of intro video"**
- **"OBS reset white balance of camera"**
- **"OBS reset camera"** (every video setting back to default)

**Which sources:** cameras and webcams (**Video Capture Device**), video files (**Media Source**, **VLC Video Source**: MP4, MOV, MKV, WebM), pictures (**Image**, **Image Slide Show**: JPG, PNG, GIF), **Browser** sources, window, game and display captures, **Color Source**, **Text** and plugin sources in the current scene.

**Where the change is made:**

- **Cameras:** in the camera itself, through the same DirectShow camera controls as **Configure Video** in the camera's properties in OBS. The camera keeps the change (it also shows in other apps).
- **Videos, pictures and other sources:** OBS-Talk adds the filter **OBS-Talk Color Correction** (brightness, contrast, hue, saturation, gamma, opacity) or **OBS-Talk Sharpen** (sharpness) the first time, then changes the filter. You can see them under **Filters** in OBS.
- A camera without a setting of its own (or one that is unplugged) uses the filters too. Opacity always uses the filter.

**Settings and the words you can say:**

| Setting | Words | Where |
|---|---|---|
| Brightness | brightness | camera or filter |
| Contrast | contrast | camera or filter |
| Hue | hue, tint | camera or filter |
| Saturation | saturation, color saturation, color | camera or filter |
| Sharpness | sharpness | camera or OBS-Talk Sharpen filter |
| Gamma | gamma | camera or filter |
| Opacity / transparency | opacity | filter only (decrease makes it see-through) |
| White balance | white balance, color temperature | camera only |
| Backlight compensation | backlight compensation, backlight | camera only |
| Gain | gain | camera only |
| Exposure | exposure | camera only |
| Focus | focus | camera only |
| Zoom | zoom | camera only |
| Pan, tilt, roll | pan, tilt, roll | camera only (PTZ or digital pan/tilt) |
| Iris | iris, aperture | camera only |

**Phrases:**

| Action | Phrases |
|---|---|
| **Increase** | increase SETTING of NAME, increase the SETTING of NAME, increase the SETTING of the NAME, raise SETTING of NAME, raise the SETTING of NAME, turn up SETTING of NAME, turn up the SETTING of NAME, turn up the SETTING of the NAME, increase NAME SETTING, turn up NAME SETTING, NAME SETTING up |
| **Decrease** | decrease SETTING of NAME, decrease the SETTING of NAME, decrease the SETTING of the NAME, lower SETTING of NAME, lower the SETTING of NAME, reduce SETTING of NAME, reduce the SETTING of NAME, turn down SETTING of NAME, turn down the SETTING of NAME, turn down the SETTING of the NAME, decrease NAME SETTING, lower NAME SETTING, turn down NAME SETTING, NAME SETTING down |
| **Reset one setting** | reset SETTING of NAME, reset the SETTING of NAME, reset the SETTING of the NAME, restore SETTING of NAME, restore the SETTING of NAME, reset NAME SETTING |
| **Reset everything** | reset NAME, reset the NAME, reset NAME settings, reset the NAME settings, reset all NAME settings, reset NAME to defaults, restore NAME defaults, restore the NAME defaults |

**Step size:** each increase or decrease changes the setting by **5% of its full range** (20 steps from lowest to highest). Camera settings move in the camera's own steps. Filter ranges match OBS: brightness -1 to 1, contrast -4 to 4, hue -180 to 180 degrees, saturation -1 to 5, gamma -3 to 3, opacity 0% to 100%, sharpness 0 to 1 (default 0.08). Changing a camera setting that is on **automatic** (auto exposure, auto white balance, autofocus) turns automatic off; resetting turns it back on.

Messages: "Camera brightness 55%", "Camera brightness reset (50%)", "Camera brightness is already at its maximum", "Camera "HD Webcam" of Camera has no exposure setting". "OBS reset camera" resets the camera's own settings and both OBS-Talk filters; filters you added yourself are not changed.

### Browser commands (web page on stream)

| Action | Phrases |
|---|---|
| **Open the browser** | open browser, open the browser, open google |
| **Close the browser** | close browser, close the browser, close google |

**Open** adds a **Browser** source named **OBS-Talk Browser** to the current scene, on top, showing https://www.google.com at the size of the OBS canvas, and opens the OBS **Interact** window so you can click, type and scroll. Viewers see the page without scroll bars (set by the source's **Custom CSS**). Only one browser is open at a time; saying "open browser" again just shows the Interact window again. **Close** removes the source (from every scene) and its Interact window. Don't name a source of your own **OBS-Talk Browser**, or "close browser" removes it. Toasts: **Browser Opened** / **Browser Closed**.

### Window commands (bring OBS-Talk to the front)

Restores the OBS-Talk main window if minimized, brings it to the front and gives it keyboard focus. Works whether or not OBS is connected.

Phrases: talk, talk to me, foreground, to the foreground, bring to foreground, bring to the foreground, bring to front, bring to the front, bring forward, come to the front, come forward, on top, bring to top, bring to the top, show yourself, show window, show the window, show main window, show the main window, open window, open the window, restore window, restore the window, pop up, wake up.

If Windows doesn't let a background app take over the screen, the OBS-Talk taskbar button flashes instead; click it.

### Your speech commands right now

Open **Help > OBS-Talk Help** and choose **Your Speech Commands Right Now**. It is read live from the running rules, so it lists every phrase OBS-Talk is listening for at this moment, including your own commands and the spoken names of your scenes and of the audio, media, video and other sources in the current scene.

---

## Workflows (step by step)

### Recording hands-free

1. Make sure the status bar says **Connected to OBS**.
2. Say **"OBS start recording"**.
3. Check: OBS shows its recording indicator, the Status window says **Recording: On**, and with toasts on **Recording Started** appears.
4. Say **"OBS stop recording"** and click **Yes**.

> If OBS captures your whole display, toasts are recorded too. Turn toasts off or capture a window instead.

### Streaming hands-free

1. Set up your stream in OBS (**Settings > Stream**: service and stream key).
2. Say **"OBS go live"**. With toasts on, **Stream Started** appears once OBS reports it.
3. Say **"OBS end the stream"** and click **Yes** to finish.

### Switching scenes by voice

1. Open **Settings > Spoken Names...**. Each OBS scene has a box for spoken names.
2. Type names separated by commas, for example `opening scene, intro`. Leave empty to use the OBS name.
3. Click **Save**, then say **"OBS switch to intro"**.

### Muting audio by voice

1. Look at the names in the OBS **Audio Mixer**; say them in lowercase without punctuation.
2. Say **"OBS mute mic"**; say **"OBS unmute mic"** to hear it again.
3. For long names, give the source a short spoken name such as `voice` in **Settings > Spoken Names...** (click the arrow next to a scene to show its sources).

### Showing and hiding sources by voice

1. Look at the names in the OBS **Sources** list.
2. Say **"OBS hide webcam"**; say **"OBS enable webcam"** to show it again.

### Playing videos and sounds by voice

1. Add the clip to a scene as a **Media Source**, **VLC Video Source** or **Image Slide Show** and switch to that scene.
2. Say **"OBS play intro video"**, **"OBS pause intro video"**, **"OBS resume intro video"**, **"OBS stop intro video"** or **"OBS stop all media"**.

### Adjusting your webcam or video by voice

1. Switch to the scene with the camera, video or picture.
2. Give it a short spoken name such as "camera" in **Settings > Spoken Names...**.
3. Say **"OBS increase brightness of camera"**. Repeat to go further; say **"OBS decrease brightness of camera"** to go back.
4. Say **"OBS reset camera"** to put every setting back.

### Showing a web page by voice

1. Switch to the scene where the page should appear.
2. Say **"OBS open browser"**. Use the page in the **Interact** window.
3. Say **"OBS close browser"** when you are done.

---

## Spoken names

Open **Settings > Spoken Names...** (OBS-Talk must be connected to OBS). It lists your OBS scenes as a tree with a box for the names you say for each scene and each source.

- Click the arrow next to a scene (or double-click its name) to show its sources. Groups are shown as "Name (group)" with their sources below.
- Type one or more **spoken names separated by commas**, for example `game, gameplay`. Leave a box empty to use the OBS name.
- Scene names switch scenes. Source names are used to mute/unmute, enable/disable, play/stop media and change video settings.
- A source in several scenes shares the same spoken names everywhere.
- A name can belong to only one scene and one source (a scene and a source may share one). **Save** warns about duplicates.
- Click **Refresh** after changing scenes in OBS while the window is open (it also updates by itself when OBS reports a change).
- **Save** applies the changes immediately. Closing with unsaved changes asks whether to save.
- Names stay with their scene or source even if you rename it in OBS, and names for scenes in another scene collection are kept for when they come back.

**Tips:** use short, plain words that sound different from each other and from command phrases. Avoid names like "recording" or "window" that are also command words.

## Microphone

Open **Settings > Microphone...**. Until you click **Save** once, it opens automatically at every start and OBS-Talk uses the default Windows recording device.

- **Microphone list:** **Default Windows recording device** (follows **Windows Settings > System > Sound > Input**) and every microphone in Windows.
- **Noise reduction:** Off, Windows voice processing (Voice Clarity), RNNoise, SpeexDSP or Windows Voice Capture DSP. The box below explains each one. See [Noise reduction](#noise-reduction).
- **Strength:** Light, Medium or Strong (RNNoise and SpeexDSP only).
- **Input level:** live level meter of the selected microphone. It should move when you speak.
- **After reduction:** the same microphone after noise reduction. Stay quiet: lower is better. Then speak: it should still move clearly.
- **Refresh** re-reads the device list (after plugging in a USB mic). **Save** applies at once; **Cancel** closes without changes.

The microphone is opened in **shared mode**, so OBS, Discord and other apps can keep using it at the same time. Noise reduction only changes what OBS-Talk hears, **not** what OBS records or streams.

## Noise reduction

Background noise (fans, keyboards, game audio, a TV) makes speech recognition miss commands. Choose a **Noise reduction** in **Settings > Microphone...**.

**Which to try first:**

1. **Windows voice processing (Voice Clarity)**: built into Windows, no extra CPU in OBS-Talk.
2. **RNNoise (AI noise suppression)**: if noise still gets through or keeps changing (keyboard, game audio, music).
3. **SpeexDSP (lightest)**: on a slow PC, or for a steady hum or fan.
4. **Windows Voice Capture DSP**: if none of the above help.

If you have **NVIDIA Broadcast**, **Windows Studio Effects**, **Elgato Wave Link**, **SteelSeries Sonar**, **Krisp** or another noise-cancelling app, choosing its virtual microphone is often best of all.

| Method | Good at | Watch out for | Strength |
|---|---|---|---|
| **Off** | Quiet room, headset mic. No CPU, no delay. | No help with noise. | - |
| **Windows voice processing (Voice Clarity)** | Tuned for voices; often removes echo. Nothing to install. | Depends on PC and mic; off if **Audio enhancements** is Off. Windows may lower other sounds as in a call (set **Control Panel > Sound > Communications** to **Do nothing**). | - |
| **RNNoise** | Changing noise: keyboard, clicks, fans, game audio, music, TV. About 1% of a CPU core, 10 ms delay. | Can clip soft words; does not remove other voices. | Light keeps 40% of the original sound, Medium 15%, Strong 0% |
| **SpeexDSP** | Steady noise: fans, air conditioning, hum, hiss. Almost no CPU, 20 ms delay. | Weak against changing noise; strong settings sound watery. | Light up to 15 dB, Medium 25 dB, Strong 40 dB |
| **Windows Voice Capture DSP** | Automatic gain evens out loud and quiet speech. | Older technology; gain can raise noise between words. | - |

**Compare them:** choose a method, stay quiet (After reduction should stay below Input level), then speak (it should still move). Click **Save** and watch **Speech > Last heard** in the Status window. If words go missing, use a lighter Strength, another method or Off.

If the selected method can't start, OBS-Talk listens without it and the Status window says **Listening without noise reduction** with the reason.

## Tips for reliable recognition

- Use a good microphone close to your mouth. A headset or desk mic is much better than a laptop's built-in mic.
- Say the whole command as one sentence at a normal pace: "OBS start recording". Don't wait long after "OBS".
- Use the exact phrases. "OBS start the recording please" does not match.
- Watch **Speech > Last heard** in the Status window. If Windows keeps hearing a phrase differently, add that wording as a phrase ([Changing what a command does](#changing-what-a-command-does)).
- Choose scene names that sound different from each other and from commands. Two or three plain words work best.
- Use headphones if game audio or voices from speakers are heard as speech.
- Install a Windows speech language that matches the language you speak (**Windows Settings > Time & language > Speech**).

---

## Main window and menus

The main window opens when OBS-Talk starts; closing it exits OBS-Talk. It shows the **version**, the **Last updated** date and, in the **status bar**, the connection to OBS. Once connected, OBS-Talk closes by itself when you close OBS.

| Menu | Command | What it does |
|---|---|---|
| **Settings** | Microphone... | Choose the microphone and noise reduction |
| | CLIPS Rules... | View and edit the rules behind the commands |
| | Spoken Names... | Names you say for scenes and sources |
| | Exit | Close OBS-Talk (asks to save unsaved changes) |
| **View** | Show Status | Show or hide the Status window |
| | Toast Successful Commands | Turn on-screen confirmations on or off |
| **Help** | OBS-Talk Help (**F1**) | Built-in help; F1 in any window opens its topic |
| | Check for Updates... | Check now and install a newer version |
| | Copy Log to Clipboard | Copy the recent log for a support request |
| | About ... (**Alt+?**) | Version and license |

## Status window

Open it with **View > Show Status**. It stays on top so you can watch it while using OBS, and it's the quickest way to see why a command didn't work.

| Section | Rows |
|---|---|
| **OBS** | Connection, Status, Recording, Streaming, Studio mode, Last request, Last error, Stop confirmation |
| **Speech** | Recognizer, Microphone, Noise reduction, Command phrases (how many phrases are listened for), **Last heard** (exactly what Windows heard), Last command |
| **Scenes** | OBS scenes, Current scene, Spoken names, Switch by name, OBS sources |
| **Audio** | Sources (with "(muted)"), Mute by name |
| **Sources** | In current scene (with "(disabled)"), Enable by name |
| **Media** | Sources with their state (playing, paused, stopped, ended, ...), Play by name |
| **Video** | Sources (camera or filters, number of settings), Adjust by name, Last adjustment |
| **Browser** | State, Last action |
| **Toast** | Command toasts, Last toast |
| **CLIPS** | Engine, Rules file, Load error, Last input, Last output, Last run |

Below these, the **Activity** list shows up to 500 recent events with times (**Clear Activity** empties it) and the facts list shows the rules engine's working memory, refreshed every second.

## Command toasts

A toast is a short confirmation in the middle of the screen, such as **Recording Started**, **Stream Stopped**, **Scene: Game**, **Muted: Mic/Aux**, **Source Disabled** or **Playing: Intro Video**, with a short sound. Turn them on or off with **View > Toast Successful Commands**.

- A toast appears only after OBS reports that the request worked, so it confirms the command really happened.
- It disappears after about two seconds; click it to close it sooner.
- If OBS captures your whole display, toasts are recorded and streamed too.

## The help window

**Help > OBS-Talk Help** (**F1**) has every topic in this guide. Type in **Search help** to list only topics containing all your words; matches are highlighted. Blue underlined text is a link. **Back** / **Forward** move through topics you've read. **Your Speech Commands Right Now** and **The Wake Word** are generated live from the running app.

## Keyboard shortcuts

| Where | Keys | Action |
|---|---|---|
| Everywhere | **F1** | Help for the current window |
| Main window | **Alt+?** or **Alt+/** | About OBS-Talk |
| Main window | **Alt** + underlined letter | Open a menu (for example **Alt+S** for Settings) |
| CLIPS Rules window | **Ctrl+F** | Search |
| CLIPS Rules window | **F3** / **Shift+F3** | Next / previous match |
| CLIPS Rules search box | **Enter** / **Shift+Enter** / **Esc** | Next / previous / close |
| CLIPS Console | **Enter** | Run the command |
| CLIPS Console | **Up** / **Down** | Earlier / later commands |
| Help window | **Ctrl+F** | Search box |
| Help window | **Enter** or **F3** / **Shift+Enter** or **Shift+F3** | Next / previous match |
| Help window | **Alt+Left** or **Backspace** / **Alt+Right** | Back / forward |
| Help window | **Esc** | Clear the search, or close when the search is empty |

---

## Custom voice commands (CLIPS rules)

Everything OBS-Talk does with what you say is decided by rules written for **[CLIPS](https://www.clipsrules.net)**, a rules engine. All rules, including the built-in commands, are in one text file you can change: `%APPDATA%\OBS-Talk\OBS-Talk Rules.clp`. You don't need to be a programmer to add a phrase or a simple command.

Rules call `(obs-request "RequestType" "json")` to send **any** [obs-websocket request](https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md): replay buffer, virtual camera, transitions, filters, input volume, screenshots, hotkeys and more.

### Adding your own voice command

This example adds **"OBS pause recording"** and **"OBS resume recording"**.

1. Click **Settings > CLIPS Rules...**.
2. Go to the end of the rules in the editor and paste:

   ```clips
   ; Phrases for pausing and resuming the recording.
   (deffacts my-pause-speech-commands "My pause and resume phrases."
	  (speech-command (phrase "pause recording") (command pause-recording))
	  (speech-command (phrase "pause the recording") (command pause-recording))
	  (speech-command (phrase "resume recording") (command resume-recording))
	  (speech-command (phrase "resume the recording") (command resume-recording)))

   ; Pauses the recording in OBS.
   (defrule my-pause-recording "Pauses the recording in OBS."
	  ?c <- (command pause-recording)
	  =>
	  (retract ?c)
	  (if (obs-request "PauseRecord")
		 then (printout t "Pausing the recording" crlf)
		 else (printout t "Cannot pause recording: not connected to OBS" crlf)))

   ; Resumes the paused recording in OBS.
   (defrule my-resume-recording "Resumes the paused recording in OBS."
	  ?c <- (command resume-recording)
	  =>
	  (retract ?c)
	  (if (obs-request "ResumeRecord")
		 then (printout t "Resuming the recording" crlf)
		 else (printout t "Cannot resume recording: not connected to OBS" crlf)))
   ```

3. Click **Check Rules** and fix any error (usually a missing parenthesis or quote).
4. Click **Save & Apply**. OBS-Talk listens for the new phrases at once.
5. Start a recording and say **"OBS pause recording"**.

**How it works:** the `deffacts` is the phrase table, linking each phrase (lowercase, no punctuation, no wake word) to a command name. Each `defrule` waits for its `(command ...)` fact, removes it with `retract` and sends a request with `obs-request`, which returns TRUE when sent and FALSE when OBS is not connected.

**Rules of thumb:**

- Start your own names with `my-` so they never clash with future default rules.
- One phrase must lead to only one command. Avoid one-word phrases and phrases you say in normal conversation.
- Always `retract` the command fact first, or `command-not-handled` reports it as not handled.
- A request with data looks like `(obs-request "SetInputMute" "{\"inputName\":\"Mic/Aux\",\"inputMuted\":true}")`.

**More ideas** (request names from the obs-websocket protocol): `StartReplayBuffer`, `SaveReplayBuffer`, `StartVirtualCam`, `StopVirtualCam`, `SetInputVolume`, `SetCurrentSceneTransition`, `SetSourceFilterEnabled`, `TriggerStudioModeTransition`, `SaveSourceScreenshot`, `TriggerHotkeyByName`.

### Changing what a command does

- **Add a phrase to an existing command:** search (**Ctrl+F**) for an existing phrase such as `start recording` and add a line next to it, for example `(speech-command (phrase "roll camera") (command start-recording))`. Click **Save & Apply** and say "OBS roll camera".
- **Remove a phrase:** delete its `speech-command` line or put `;` in front of it. Remove single phrases rather than a whole default `deffacts` or `defrule`, because updates add back default constructs whose name is missing.
- **Change the action:** edit the `defrule` for the command (for example `stop-recording`) and click **Save & Apply**.
- **Start over:** **Restore Defaults** (export your rules first) or **Merge Defaults** to add back only missing defaults.

### CLIPS Rules window

Open **Settings > CLIPS Rules...**. The editor holds your rules file; the live view below shows what the engine is doing.

| Button | What it does |
|---|---|
| **Check Rules** | Checks the editor text for errors without changing anything |
| **Save & Apply** | Saves and loads the rules. If they have an error nothing is saved and the old rules keep working |
| **Reload From File** | Replaces the editor text with the saved file |
| **Restore Defaults** | Replaces the editor text with the default rules (not saved until Save & Apply) |
| **Merge Defaults** | Adds missing default rules, keeps everything you have; saves and applies |
| **Open Rules Folder** | Opens `%APPDATA%\OBS-Talk` in File Explorer |
| **Import Rules File...** | Replaces the editor text with a file (not saved until Save & Apply) |
| **Export Rules File...** | Saves the editor text to a file |
| **Merge Rules From File...** | Adds rules from another file, skipping names you already have and rules with errors |
| **CLIPS Console...** | Opens the console |
| **Search...** (**Ctrl+F**) | Finds text in the editor |
| **Pause / Resume Live View** | Freezes the live view so you can read or copy it |

A `*` in the title means unsaved changes. The live view shows the engine summary, the current facts and the last 50 messages.

### Searching the rules

Press **Ctrl+F**. **In:** limits where to look: All text, Rule names (defrule), Template names, Function names, Fact set names, Comments, Strings (such as phrases) or Code (no comments). **Match case**, **Whole word** and **Wrap around** narrow the search; **Count** counts matches. Tip: search **Strings** for `go live` to find which command a phrase belongs to.

### CLIPS Console and testing without speaking

Open **CLIPS Console...** in the CLIPS Rules window. It talks directly to the running engine. Type a command and press **Enter**; **Up**/**Down** recall the last 50 commands; **Live** re-runs the last command every second.

```clips
(assert (speech-heard "start recording"))   ; pretend you said it
(run)                                       ; fire the rules
(assert (command stop-recording)) (run)     ; run a command directly
(assert (switch-scene "Game")) (run)        ; switch scenes directly
(facts)                                     ; list working memory
(rules)                                     ; list rule names
(ppdefrule start-recording)                 ; show one rule
(matches my-pause-recording)                ; what a rule is waiting for
(agenda)                                    ; rules ready to fire
(list-deftemplates)                         ; list fact templates
```

> **Careful:** these really control OBS. `(reset)` removes the facts about OBS until OBS-Talk adds them again. Rules typed here last only until the rules are loaded again; `(exit)` is disabled.

### Writing rules

- The file is made of **constructs** in parentheses; text after `;` is a comment.
- **deffacts:** a named set of facts added when the rules load (such as the phrase table). **defrule:** a rule; when facts matching everything before `=>` exist, the actions after it run. **deftemplate:** a fact with named slots. **deffunction:** a function.
- The whole file loads as one unit. If anything has an error, nothing is applied and the previous rules keep working.
- Every construct name must be unique. Define a deftemplate before it is used.
- After loading, OBS-Talk runs `(reset)`. CLIPS 6.4 has no `(initial-fact)`, so don't match on it.
- Avoid endless loops: retract the trigger fact or add a `(not ...)` guard.
- `(declare (salience 10))` makes a rule fire before others (default rules use 10 and 9 for phrases and -10 for cleanup).
- `(printout t ...)` text shows as **Output:** in the live view, the Status window and the log.
- Use plain ASCII only (no curly quotes) and balance every parenthesis and quote.

```clips
(defrule my-say-hello "Prints a greeting and removes the trigger fact."
   ?f <- (hello ?who)          ; waits for a fact like (hello world)
   (not (obs-recording on))    ; ...but only while OBS is not recording
   =>
   (retract ?f)
   (printout t "Hello, " ?who "!" crlf))
```

### Facts and functions reference

**Facts OBS-Talk adds** (absent while not connected to OBS):

| Fact | Meaning |
|---|---|
| `(speech-heard "words")` | Each phrase heard after the wake word, normalized |
| `(obs-recording on\|off)` | Recording state |
| `(obs-streaming on\|off)` | Streaming state |
| `(obs-studio-mode on\|off)` | Studio mode state |
| `(obs-current-scene "Scene")` | The scene OBS is showing |
| `(obs-scene "Scene" "spoken name")` | Each spoken name of each scene |
| `(obs-audio-source "Source" "spoken name")` | Each spoken name of each audio source in the current scene and each global audio device |
| `(obs-audio-mute "Source" on\|off)` | Whether that audio source is muted |
| `(obs-scene-item "Scene or group" 3 "Source" on\|off)` | Each source in the current scene with its scene item id and enabled state |
| `(obs-scene-source "Source" "spoken name")` | Each spoken name of those sources |
| `(obs-media-source "Source" "spoken name")` | Each spoken name of each media source |
| `(obs-media-state "Source" playing)` | playing, paused, stopped, ended, opening, buffering, error or none |
| `(obs-video-source "Source" "spoken name")` | Each spoken name of each source with video |
| `(obs-video-control "Source" brightness hardware\|filter)` | Each video setting OBS-Talk can change on that source |

**Facts you can assert** (in the default rules): `(command name)`, `(switch-scene "Scene")`, `(mute-audio "Source")`, `(unmute-audio "Source")`, `(enable-source "Source")`, `(disable-source "Source")`, `(play-media "Source")`, `(pause-media "Source")`, `(stop-media "Source")`, `(restart-media "Source")`, `(adjust-video "Source" brightness increase)`.

**Phrase templates and wordings** (in the default rules): `speech-command`, `scene-switch-prefix`, `scene-switch-phrase`, `audio-mute-wording`, `audio-mute-phrase`, `source-enable-wording`, `source-enable-phrase`, `media-control-wording`, `media-control-phrase`, `video-setting-name`, `video-adjust-wording`, `video-reset-wording`, `video-adjust-phrase`.

**Functions:**

| Function | What it does |
|---|---|
| `(obs-request "RequestType")` | Sends an obs-websocket request. TRUE when sent, FALSE when not connected |
| `(obs-request "RequestType" "json")` | Sends a request with JSON data, for example `(obs-request "SetCurrentProgramScene" "{\"sceneName\":\"Game\"}")` |
| `(obs-json-string ?text)` | Returns `?text` as a quoted, escaped JSON string |
| `(obs-media-action-json ?source "PLAY")` | Data for `TriggerMediaInputAction`: PLAY, PAUSE, STOP, RESTART, NEXT, PREVIOUS |
| `(video-adjust "Source" brightness increase)` | Increase, decrease or reset a video setting (`all` with `reset` resets everything) |
| `(app-action "show-main-window")` | Brings the OBS-Talk window to the front |
| `(app-action "open-browser")` / `(app-action "close-browser")` | Opens or closes the OBS-Talk Browser source |

The complete list of built-in rule names is in the in-app help topic **Facts and Functions Reference**.

### Default rules and updates

The built-in commands live in your rules file like your own rules, so you can change them. When an update brings changed default rules, OBS-Talk **merges** them the next time it starts: it adds only constructs whose **name** is not in your file yet, so your rules and your edits are kept. A default rule you deleted completely comes back with the next update, so comment out single phrases with `;` instead. **Merge Defaults** adds missing defaults now; **Restore Defaults** replaces everything (export first).

### Backing up and sharing rules

Your rules are one text file: `%APPDATA%\OBS-Talk\OBS-Talk Rules.clp`. Use **Export Rules File...** to back up or share, **Import Rules File...** to replace, and **Merge Rules From File...** to add a command a friend shared. Spoken names, microphone and toast settings are in `Settings.json` in the same folder.

### Using an AI assistant to write rules

The top of your rules file contains **INSTRUCTIONS FOR AN AI ASSISTANT**. Copy the whole file (**Ctrl+A**, **Ctrl+C** in the editor), paste it into an AI chat (such as ChatGPT or Copilot) and ask for what you want, for example: *"Add a speech command that starts the replay buffer when I say start replay and saves it when I say save replay."* Paste the answer at the end, click **Check Rules** (paste any error back into the chat) and **Save & Apply**. Tell the AI the exact names of your scenes and sources, and read what you paste: rules can send any request to OBS.

---

## Connecting to OBS

OBS-Talk controls OBS through **obs-websocket**, built into OBS Studio 28 and later. There is nothing to enter.

When OBS-Talk starts it:

1. Turns on the OBS WebSocket server in `%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json`: enabled, **port 4455**, with a password of its own.
2. If OBS is not running, checks for OBS-Talk updates and then **starts OBS**.
3. Connects to `127.0.0.1:4455` and keeps trying until OBS accepts.
4. Reads the recording and streaming state, scenes and sources and keeps them up to date.

If the connection drops, OBS-Talk reconnects by itself. Once connected, closing OBS also closes OBS-Talk.

> OBS reads its WebSocket settings only when it starts. If OBS was already running, close and reopen it once. Changing the port or password in OBS (**Tools > WebSocket Server Settings**) doesn't help: OBS-Talk sets them again at its next start.

**Status bar messages:**

| Message | Meaning |
|---|---|
| Applying the OBS WebSocket settings... | Writing the server settings into OBS's settings file |
| Checking for OBS-Talk updates before starting OBS... | Update check (see [Updates](#updates)) |
| OBS is not running. Waiting for OBS to start... / Starting OBS... | Starting OBS or waiting for you to start it |
| Connecting to OBS at 127.0.0.1:4455... | Trying to connect |
| Waiting for OBS to accept connections... | OBS is running but its WebSocket server isn't answering yet |
| **Connected to OBS at 127.0.0.1:4455** | Ready for commands |
| Close and reopen OBS so it loads OBS-Talk's WebSocket settings. | OBS was running before OBS-Talk turned on its server |
| OBS rejected the password. Close and reopen OBS... | OBS is still using older settings |
| Cannot connect to OBS: *reason* | See [Cannot connect to OBS](#cannot-connect-to-obs) |
| Could not start OBS. Start OBS and OBS-Talk will connect automatically. | OBS-Talk couldn't find or start OBS |
| OBS closed. Closing OBS-Talk... | OBS-Talk exits together with OBS |

## Updates

- Each time OBS-Talk starts it checks [GitHub releases](https://github.com/clharrysmith611/OBS-Talk/releases) for a newer version and installs it **automatically**.
- **Help > Check for Updates...** checks now and always tells you the result.
- While updating, a window shows **Updating OBS-Talk to version ...** for 2 seconds, then downloads the update, verifies its **SHA-256** checksum, replaces itself and restarts. **Cancel** stops it before it is installed.
- Your rules, settings and logs are kept; new default rules are merged in.

## Uninstalling

Uninstall from **Windows Settings > Apps > Installed apps**, or with the **Uninstall** button in the installer. Tick **Also delete my OBS-Talk settings, rules and logs** to remove `%APPDATA%\OBS-Talk` too; leave it unticked to keep your rules. The OBS WebSocket settings in OBS are left as they are. Silent uninstall: `"OBS-Talk Uninstall.exe" /quiet` in the install folder.

## Files and settings

Everything is in `%APPDATA%\OBS-Talk` (type it in the File Explorer address bar, or use **Open Rules Folder**):

| File | Contents |
|---|---|
| `OBS-Talk.exe` | The app (default install location) |
| `OBS-Talk Rules.clp` | Your CLIPS rules, including the default commands |
| `Settings.json` | Microphone, noise reduction, spoken names and the toast setting |
| `ClipsRules.json` | CLIPS Rules window layout, console history and merged default rules |
| `OBS-Talk.log` | The log, kept 28 days. Never contains passwords |

OBS-Talk also writes `%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json` (the OBS WebSocket server settings).

**Moving to another computer:** export your rules and import or merge them there. Choose the microphone and spoken names again, because they belong to that computer's devices and OBS scenes.

---

## Troubleshooting

Start with **View > Show Status**: the Status window shows what OBS-Talk heard, what the rules did and what OBS answered.

### OBS-Talk does not hear me

1. Open **Settings > Microphone...** and speak. If **Input level** doesn't move, choose the right microphone, check it isn't muted in Windows or on the device, and click **Save**.
2. Check **Speech > Recognizer** in the Status window. An error means Windows speech recognition couldn't start: install a speech language in **Windows Settings > Time & language > Speech**.
3. Say a command and watch **Speech > Last heard**:
   - Nothing changes: microphone or speech recognition problem (steps 1 and 2).
   - Your words appear but are ignored: start with the wake word "OBS" clearly.
   - Different words appear: speak more clearly, move closer, or add that wording as a phrase.
   - Works when quiet but not with noise: choose a [noise reduction](#noise-reduction).
4. Check the phrase is in **Your Speech Commands Right Now**. Only exact phrases work.

### A command is heard but nothing happens

Look at the Activity list in the Status window or the CLIPS Rules live view:

| Message | What to do |
|---|---|
| Cannot ... not connected to OBS | See [Cannot connect to OBS](#cannot-connect-to-obs) |
| OBS is already recording / is not streaming / is already showing scene ... / ... is already muted / ... is already enabled | OBS is already in that state; nothing was sent |
| No audio source in the current scene matches ... | Not an audio source of the current scene; check the OBS Audio Mixer name |
| No source in the current scene matches ... | Not a source of the current scene; check the OBS Sources list |
| No media source in the current scene matches ... / No media is playing | Not a media source of the current scene, or nothing playing |
| No video source and setting in the current scene matches ... / ... has no ... setting / ... already at its maximum | Wrong name or setting, the camera lacks that setting, or it can't go further |
| No rule handles the command ... | The phrase exists but no rule acts on its command; check names |
| No **Speech command** line at all | The phrase didn't match; compare **Last heard** with your commands |
| **OBS > Last error** shows an error | OBS refused the request (for example no stream key, or the scene no longer exists) |
| **Active rules have an error** / **Load error** | See [Rules have errors](#rules-have-errors) |

### Cannot connect to OBS

- Make sure **OBS Studio 28 or later** is installed and running.
- Close OBS completely and open it again so it loads OBS-Talk's WebSocket settings (fixes **Close and reopen OBS** and **OBS rejected the password**).
- If another program uses **port 4455**, OBS can't start its WebSocket server. Close it and restart OBS.
- Firewall or security software can block local connections. Allow OBS and OBS-Talk.
- With a **portable OBS** or several OBS copies, OBS-Talk sets up the one that uses `%APPDATA%\obs-studio`.

### Rules have errors

If the rules file has an error, OBS-Talk keeps using the rules that last loaded. If it starts with a broken file, no voice commands work until it's fixed.

1. Open **Settings > CLIPS Rules...**; the status shows **Active rules have an error:**.
2. Click **Check Rules**. The message names the construct and usually the line.
3. Common causes: a missing or extra `)`, a missing `"`, a name used twice, a deftemplate used before it's defined, or curly quotes pasted from a web page or chat.
4. Fix it until **The rules are valid.**, then **Save & Apply**.

If you can't find it: **Export Rules File...**, **Restore Defaults**, **Save & Apply**, then add your rules back one at a time.

### Toasts do not appear

- Check **View > Toast Successful Commands** has a check mark.
- Toasts appear only when OBS reports that a request worked; "already" messages show no toast.
- A full-screen game may cover the toast; try borderless windowed mode.
- **Toast > Last toast** in the Status window shows whether one was tried.

### Sending your log for support

1. Make the problem happen again.
2. Choose **Help > Copy Log to Clipboard** (up to 1 MB of the most recent log).
3. Paste it into a [new issue](https://github.com/clharrysmith611/OBS-Talk/issues/new/choose) with what you did and what you expected. The log never contains passwords.

---

## Frequently asked questions

**Is OBS-Talk free?**
Yes. It's free and open source under the MIT License.

**Does it work on Mac or Linux?**
No. OBS-Talk uses Windows speech recognition and runs on 64-bit Windows 10 and 11 only.

**Does it send my voice to the internet / the cloud?**
No. Speech recognition is done by Windows on your PC, and OBS-Talk connects to OBS on `127.0.0.1` only. OBS-Talk itself goes online only to check GitHub for updates (the "open browser" command makes OBS load Google).

**Is it an OBS plugin?**
No. It's a separate small app that controls OBS through obs-websocket, which is built into OBS 28 and later. Nothing is installed into OBS.

**Do I need to set a WebSocket password or port?**
No. OBS-Talk configures the OBS WebSocket server (port 4455, its own password) automatically.

**Can I use it while gaming?**
Yes, that's what it's for. Use headphones so game audio isn't heard as speech, and a borderless window if you want to see toasts.

**Will normal talking or my stream chat trigger commands?**
No. Every command must start with the wake word "OBS" and match a whole phrase exactly.

**Does noise reduction change my recorded or streamed audio?**
No. It only cleans what OBS-Talk hears. OBS records your microphone as before.

**Can OBS and OBS-Talk use the same microphone?**
Yes. OBS-Talk opens it in shared mode.

**Can I change the wake word?**
Not in the settings; "OBS" (and its common mishearings) is built in.

**Does it understand languages other than English?**
The built-in phrases are English. You can add phrases in your own rules, but recognition depends on the Windows speech language installed.

**How do I add a voice command for the replay buffer, virtual camera or a hotkey?**
Add a rule that calls `obs-request` with the right request (`StartReplayBuffer`, `SaveReplayBuffer`, `StartVirtualCam`, `TriggerHotkeyByName`). See [Adding your own voice command](#adding-your-own-voice-command).

**Can I pause and resume a recording by voice?**
Yes, by adding the example rule in [Adding your own voice command](#adding-your-own-voice-command).

**Why does "OBS show window" bring up OBS-Talk instead of my scene called "window"?**
Window commands win over scene names. Give that scene another spoken name.

**Where are my settings and rules?**
In `%APPDATA%\OBS-Talk`. See [Files and settings](#files-and-settings).

**Will updates overwrite my custom commands?**
No. Updates only add default rules whose names are missing from your file.

**How do I stop it from starting with Windows?**
Run the installer again and untick **start OBS-Talk when you sign in**, or disable it in **Task Manager > Startup apps**.

---

## Glossary

| Term | Meaning |
|---|---|
| **Wake word** | "OBS", said before every command |
| **Phrase** | The words after the wake word, such as "start recording" |
| **Spoken name** | The name you say for a scene or source |
| **Program scene** / **current scene** | The scene OBS is showing to viewers |
| **Source** | Anything in an OBS scene: camera, capture, image, media, browser, text, audio input |
| **Global audio device** | Desktop Audio or Mic/Aux from OBS Settings > Audio, heard in every scene |
| **Toast** | A short on-screen confirmation |
| **obs-websocket** | The remote control server built into OBS Studio 28+ |
| **Request** | A command sent to obs-websocket, such as `StartRecord` |
| **CLIPS** | The rules engine that decides what phrases mean |
| **Fact** | A piece of information in the rules engine, such as `(obs-recording on)` |
| **Rule (defrule)** | An "if these facts exist, do this" instruction |
| **deffacts** | A named set of facts, such as the phrase table |
| **SAPI** | Microsoft Speech API, the Windows speech recognizer |
| **Noise reduction / noise suppression** | Removing background noise before speech recognition |

---

## Search index

Common words and where to find them:

- **AI, ChatGPT, Copilot:** [Using an AI assistant to write rules](#using-an-ai-assistant-to-write-rules)
- **Auto start, startup, sign in, run at login:** [Installing](#installing), [FAQ](#frequently-asked-questions)
- **Automatic exposure, autofocus, auto white balance:** [Video commands](#video-commands-brightness-contrast-color-camera-settings)
- **Brightness, contrast, hue, tint, saturation, color, gamma, sharpness, opacity, transparency:** [Video commands](#video-commands-brightness-contrast-color-camera-settings)
- **Browser, Google, web page, Interact window, Custom CSS:** [Browser commands](#browser-commands-web-page-on-stream)
- **Camera, webcam, Video Capture Device, Configure Video, DirectShow, PTZ, zoom, focus, exposure, gain, white balance, pan, tilt, iris:** [Video commands](#video-commands-brightness-contrast-color-camera-settings)
- **CLIPS, rules, deffacts, defrule, deftemplate, facts:** [Custom voice commands](#custom-voice-commands-clips-rules)
- **Confirm, are you sure, accidental stop:** [Confirming a stop](#confirming-a-stop)
- **Console, test, assert, run:** [CLIPS Console](#clips-console-and-testing-without-speaking)
- **Desktop audio, Mic/Aux, microphone mute, Audio Mixer:** [Audio commands](#audio-commands-mute-and-unmute)
- **Download, install, installer, setup, repair:** [Installing](#installing)
- **Error, not working, problem, bug, log:** [Troubleshooting](#troubleshooting)
- **Hide, show, enable, disable, eye icon, overlay, visible, invisible:** [Source commands](#source-commands-show-and-hide)
- **Hotkey, replay buffer, virtual camera, transition, filter, volume, screenshot:** [Adding your own voice command](#adding-your-own-voice-command)
- **Keyboard shortcuts, F1, Ctrl+F:** [Keyboard shortcuts](#keyboard-shortcuts)
- **Media, video, sound, music, GIF, VLC, slide show, play, pause, stop, restart, replay, rewind:** [Media commands](#media-commands-play-pause-stop-restart)
- **Microphone, mic, input level, headset, USB mic:** [Microphone](#microphone)
- **Mishears, misrecognition, accuracy, recognition:** [Tips for reliable recognition](#tips-for-reliable-recognition)
- **Noise, noise suppression, noise cancelling, RNNoise, SpeexDSP, Voice Clarity, NVIDIA Broadcast, Krisp:** [Noise reduction](#noise-reduction)
- **Not connected, port 4455, password, WebSocket, firewall, portable OBS:** [Connecting to OBS](#connecting-to-obs), [Cannot connect to OBS](#cannot-connect-to-obs)
- **Pause recording, resume recording:** [Adding your own voice command](#adding-your-own-voice-command)
- **Recording, record, start recording, stop recording:** [Recording commands](#recording-commands)
- **Scene, switch scene, change scene, cut to, scene collection:** [Scene commands](#scene-commands)
- **Settings, files, AppData, Settings.json, log, backup:** [Files and settings](#files-and-settings)
- **Spoken names, nickname, alias, rename:** [Spoken names](#spoken-names)
- **Status, last heard, activity, diagnostics:** [Status window](#status-window)
- **Streaming, go live, Twitch, YouTube, Kick, stream key, end stream:** [Streaming commands](#streaming-commands)
- **Studio mode, preview, program:** [Studio mode commands](#studio-mode-commands)
- **Talk, foreground, bring to front, show window:** [Window commands](#window-commands-bring-obs-talk-to-the-front)
- **Toast, notification, confirmation, popup:** [Command toasts](#command-toasts)
- **Uninstall, remove, delete:** [Uninstalling](#uninstalling)
- **Update, upgrade, new version, release:** [Updates](#updates)
- **Wake word, OBS, OK, hotword, trigger word:** [The wake word "OBS"](#the-wake-word-obs)

---

OBS-Talk is made by **Harry Smith** ([ZenPop on YouTube](https://youtube.com/zenpop1)) and released under the [MIT License](LICENSE). It is not affiliated with or endorsed by the OBS Project. Third-party notices: [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
