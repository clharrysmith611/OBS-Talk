# OBS-Talk: Voice Control for OBS Studio

**Control OBS Studio with your voice.** Say **"OBS start recording"**, **"OBS go live"**, **"OBS switch to game"**, **"OBS mute mic"** or **"OBS hide camera"**, and OBS-Talk tells OBS to do it, so your hands can stay on your game, instrument, keyboard or camera.

[![Latest release](https://img.shields.io/github/v/release/clharrysmith611/OBS-Talk)](https://github.com/clharrysmith611/OBS-Talk/releases/latest)
[![Release build](https://github.com/clharrysmith611/OBS-Talk/actions/workflows/release.yml/badge.svg)](https://github.com/clharrysmith611/OBS-Talk/actions/workflows/release.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platform: Windows 10 | 11](https://img.shields.io/badge/platform-Windows%2010%20%7C%2011-0078d4)
![OBS Studio 28+](https://img.shields.io/badge/OBS%20Studio-28%2B-302e31)

**[Download OBS-Talk-Installer.exe](https://github.com/clharrysmith611/OBS-Talk/releases/latest/download/OBS-Talk-Installer.exe)** · **[User Guide](USER-GUIDE.md)** · **[Releases](https://github.com/clharrysmith611/OBS-Talk/releases)** · **[Changelog](CHANGELOG.md)** · **[Report a problem](https://github.com/clharrysmith611/OBS-Talk/issues/new/choose)**

Made by **Harry Smith** ([ZenPop on YouTube](https://youtube.com/zenpop1)). Free and open source under the [MIT License](LICENSE).

OBS-Talk is a small, free Windows app for streamers, YouTubers, podcasters, musicians, gamers, teachers and anyone who records or streams with OBS and wants **hands-free OBS control**. It listens to your microphone with the speech recognition built into Windows, decides what a phrase means with an editable rules engine ([CLIPS](https://www.clipsrules.net/)), and controls OBS through **obs-websocket**, the remote control server built into OBS Studio 28 and later. No cloud service, no account, no stream deck, no hotkeys to remember.

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Install](#install)
- [Quick start](#quick-start)
- [Example voice commands](#example-voice-commands)
- [Customizing commands](#customizing-commands)
- [Documentation](#documentation)
- [Files](#files)
- [FAQ](#faq)
- [Building from source](#building-from-source)
- [Contributing](#contributing)
- [License](#license)

## Features

- **Recording and streaming:** start, stop and toggle by voice ("OBS start recording", "OBS go live", "OBS stop the stream"). Stopping asks "Are you sure?" first, so a misheard word never ends your stream.
- **Studio mode:** turn OBS studio mode on, off or toggle it ("OBS turn on studio mode").
- **Scenes:** switch scenes by saying their names ("OBS switch to intro"), with your own spoken names for hard-to-say scenes.
- **Audio:** mute and unmute the microphone, desktop audio or any audio source of the current scene by name ("OBS mute mic").
- **Sources:** show and hide (enable and disable) a webcam, overlay or any source of the current scene ("OBS hide camera").
- **Media:** play, pause, resume, stop and restart videos, sounds and slide shows by name ("OBS play intro video", "OBS stop all media").
- **Camera and video settings:** brightness, contrast, hue, saturation, sharpness, gamma, opacity, white balance, exposure, gain, focus, zoom, pan, tilt and more for webcams, videos and pictures, with reset ("OBS increase brightness of camera", "OBS reset camera").
- **Browser on stream:** open a Google web page on top of the scene and use it, then close it ("OBS open browser").
- **Wake word:** every command starts with **"OBS"**, so normal talking never controls OBS by accident.
- **Your own commands:** almost anything obs-websocket can do (replay buffer, virtual camera, transitions, filters, hotkeys...) can become a voice command by editing simple rules in the built-in CLIPS Rules window, with a live view and a console for testing. An AI assistant can write them for you.
- **Noise reduction:** Windows Voice Clarity, RNNoise (AI), SpeexDSP or the Windows Voice Capture DSP clean the microphone before speech recognition, without changing what OBS records.
- **Feedback:** optional on-screen confirmations ("toasts") when a command works, and a Status window that shows what OBS-Talk heard and did.
- **Automatic setup:** OBS-Talk turns on the OBS WebSocket server, starts OBS if needed and connects by itself. No port or password to type.
- **Automatic updates** from this repository's releases, verified with SHA-256.
- **Built-in help:** press **F1** in any window.
- **Private and local:** speech recognition runs in Windows on your PC; OBS-Talk talks to OBS on 127.0.0.1 only.

## Requirements

- 64-bit **Windows 10 or 11** with Windows speech recognition (part of Windows).
- [OBS Studio](https://obsproject.com) **28 or later**.
- A microphone (headset, USB mic, audio interface, webcam mic or a virtual mic such as NVIDIA Broadcast).
- No administrator rights.

## Install

1. Download **[OBS-Talk-Installer.exe](https://github.com/clharrysmith611/OBS-Talk/releases/latest/download/OBS-Talk-Installer.exe)** from the [latest release](https://github.com/clharrysmith611/OBS-Talk/releases/latest).
2. Run it. It installs OBS-Talk for your Windows user only (no administrator rights needed), to `%APPDATA%\OBS-Talk` by default. You can choose desktop and Start menu shortcuts and whether to start OBS-Talk when you sign in.

The installer always downloads the newest `OBS-Talk.exe` and checks it against its SHA-256 checksum. Run the installer again to repair, update, move or uninstall OBS-Talk. You can also uninstall it from **Windows Settings > Apps > Installed apps**.

OBS-Talk is provided **"as is", without warranty of any kind**. By installing or using it you accept the [MIT License](LICENSE).

## Quick start

1. Start OBS-Talk. It turns on the OBS WebSocket server, starts OBS if it is not running and connects. **Connected to OBS at 127.0.0.1:4455** in the status bar means it is ready.
2. If it says **Close and reopen OBS so it loads OBS-Talk's WebSocket settings**, close OBS and start it again.
3. Check your microphone in **Settings > Microphone...** (it opens by itself the first time): the **Input level** meter should move when you speak.
4. Say **"OBS start recording"**, then **"OBS stop recording"**.
5. Optional: turn on **View > Toast Successful Commands** to see a confirmation each time a command works.

Open **Help > OBS-Talk Help** and choose **Your Speech Commands Right Now** to see every phrase OBS-Talk is listening for, including the names of your scenes and sources. The [User Guide](USER-GUIDE.md#first-time-setup) walks through setup in detail.

## Example voice commands

Say **"OBS"** first. Capital letters and punctuation do not matter, but every word must match. The [User Guide](USER-GUIDE.md#voice-command-reference) lists every phrase.

| What you want | What to say (after "OBS") |
|---|---|
| Start / stop recording | "start recording", "stop recording", "toggle recording" |
| Start / stop streaming | "start streaming", "go live", "stop the stream" |
| Studio mode | "turn on studio mode", "studio mode off", "toggle studio mode" |
| Switch scenes | "switch to game", "go to intro", "cut to camera", "show starting soon" |
| Mute / unmute audio | "mute mic", "unmute desktop audio", "turn off the music" |
| Hide / show a source | "hide camera", "enable webcam", "make the overlay visible" |
| Play / stop media | "play intro video", "pause the song", "stop all media", "replay the clip" |
| Camera and video settings | "increase brightness of camera", "lower the contrast of camera", "reset white balance of camera", "reset camera" |
| Web page on stream | "open browser", "close browser" |
| Bring OBS-Talk to the front | "talk", "show window" |

Scenes and sources are called by their OBS names in lowercase without punctuation ("Mic/Aux" is "mic aux"). You can give them easier spoken names in **Settings > Spoken Names...**.

## Customizing commands

All commands are CLIPS rules in `%APPDATA%\OBS-Talk\OBS-Talk Rules.clp`. Open **Settings > CLIPS Rules...** to edit, search, test and apply them, and to import, export or merge rules files. Rules call `(obs-request "RequestType" "json")` to send any [obs-websocket request](https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md). New default rules from updates are merged into your rules file without overwriting your changes.

A complete example (pause and resume recording by voice) is in the User Guide: [Adding your own voice command](USER-GUIDE.md#adding-your-own-voice-command). The rules file also contains instructions so an AI chat assistant can [write rules for you](USER-GUIDE.md#using-an-ai-assistant-to-write-rules).

## Documentation

| Document | What's in it |
|---|---|
| **[User Guide](USER-GUIDE.md)** | Everything for users: setup, every voice command, windows and menus, spoken names, microphone and noise reduction, custom rules, troubleshooting, FAQ, glossary and a search index |
| Built-in help (**F1**) | The same information inside the app, with live lists of your current commands |
| [CHANGELOG.md](CHANGELOG.md) | What changed in each version |
| [ADDING-COMMANDS.md](ADDING-COMMANDS.md) | Developer guide: how a speech command flows through the code and the checklist for adding one |
| [RELEASING.md](RELEASING.md) | How to publish a release |
| [CONTRIBUTING.md](CONTRIBUTING.md), [SUPPORT.md](SUPPORT.md), [SECURITY.md](SECURITY.md) | How to contribute, get help and report security issues |

## Files

OBS-Talk keeps everything in `%APPDATA%\OBS-Talk`:

| File | Contents |
|---|---|
| `OBS-Talk Rules.clp` | Your CLIPS rules, including the default commands |
| `Settings.json` | Microphone, noise reduction, spoken names and toast setting |
| `ClipsRules.json` | CLIPS Rules window layout, console history and merged default rules |
| `OBS-Talk.log` | The log (28 days; never contains passwords). **Help > Copy Log to Clipboard** copies it for support. |

OBS-Talk also writes the OBS WebSocket server settings in `%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json` (enabled, port 4455, with its own password).

## FAQ

- **Is it free?** Yes, free and open source (MIT).
- **Is it an OBS plugin?** No. It is a separate app that uses obs-websocket, which is built into OBS 28+. Nothing is installed into OBS.
- **Mac or Linux?** No, Windows 10 and 11 only (it uses Windows speech recognition).
- **Does my voice go to the cloud?** No. Recognition runs in Windows on your PC.
- **Will talking on stream trigger commands?** No. Every command starts with the wake word "OBS" and must match a whole phrase.
- **Does noise reduction change my recorded audio?** No. It only cleans what OBS-Talk hears.
- **It doesn't hear me / doesn't connect.** See [Troubleshooting](USER-GUIDE.md#troubleshooting).

More answers in the [User Guide FAQ](USER-GUIDE.md#frequently-asked-questions).

## Building from source

1. Install **Visual Studio 2026** with the **Desktop development with C++** workload (platform toolset v145).
2. Clone the repository and open `OBS-Talk.sln`.
3. Build **Release | x64** (or **Debug | x64**). The output is `x64\Release\OBS-Talk.exe`.

Or from a Developer Command Prompt:

```
msbuild OBS-Talk.sln /m /p:Configuration=Release /p:Platform=x64
```

The solution has two projects:

| Project | Folder | What it is |
|---|---|---|
| OBS-Talk | `OBS-Talk\` | The app (Win32 C++). CLIPS is in `OBS-Talk\clips`, and RNNoise, SpeexDSP and nlohmann/json are in `OBS-Talk\third_party`. |
| OBS-Talk Installer | `OBS-Talk Installer\` | The per-user installer and uninstaller. A copy is committed at `Installer\OBS-Talk-Installer.exe`. |

Debug builds never check for updates automatically.

## Contributing

Bug reports, phrase suggestions and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

- [ADDING-COMMANDS.md](ADDING-COMMANDS.md) describes how a speech command flows through OBS-Talk, the facts the rules get, where everything lives in the code and the checklist for adding a command.
- Every new or changed feature must be documented in the built-in help (`kTopics` in `OBS-Talk\HelpWindow.cpp`) and in the [User Guide](USER-GUIDE.md) in the same change.
- [RELEASING.md](RELEASING.md) describes how to publish a release: raise the version in `OBS-Talk\Version.h`, commit, push and push a `v<version>` tag. The [Release workflow](.github/workflows/release.yml) builds and publishes `OBS-Talk.exe`, `OBS-Talk.exe.sha256` and `OBS-Talk-Installer.exe`.

## License

OBS-Talk is Copyright (c) 2026 Harry Smith ([ZenPop](https://youtube.com/zenpop1)) and released under the [MIT License](LICENSE). You may use, copy, change and share it, including in commercial projects, at your own risk and without warranty, as long as you keep the copyright notice and license, including the notices of the third-party software below.

### Third-party software

OBS-Talk includes the following, each under its own license, whose notices must be kept too (see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)):

- **[CLIPS](https://www.clipsrules.net/)** 6.4.2: MIT No Attribution license (`OBS-Talk\clips\CLIPS-readme.txt`).
- **[RNNoise](https://github.com/xiph/rnnoise)** 0.1.1 and **[SpeexDSP](https://github.com/xiph/speexdsp)** 1.2.1: BSD 3-clause license.
- **[nlohmann/json](https://github.com/nlohmann/json)** 3.12.0: MIT license (`OBS-Talk\third_party\nlohmann\LICENSE.MIT`).

OBS-Talk is not affiliated with or endorsed by the OBS Project.

<sub>Keywords: OBS voice control, voice commands for OBS Studio, speech recognition OBS, hands-free streaming, hands-free recording, OBS remote control, obs-websocket client, OBS automation, voice activated OBS, talk to OBS, switch scenes by voice, mute mic by voice, webcam brightness voice control, Twitch, YouTube, Kick, streaming tool, accessibility, Windows speech recognition, SAPI, CLIPS rules engine, RNNoise noise suppression, stream deck alternative.</sub>
