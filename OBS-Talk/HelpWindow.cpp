// HelpWindow.cpp : Help > OBS-Talk Help (see HelpWindow.h).
// LOGGING: log opening and closing the window, topic changes (DEBUG), opened links and every failure (see the rules in
// Logger.h). Search keystrokes are not logged.
//
// DOCUMENT EVERY NEW FEATURE in kTopics below (see the instructions in HelpWindow.h and the
// "Keeping This Help Up to Date" topic).

#include "framework.h"
#include "HelpWindow.h"
#include "ClipsEngine.h"
#include "Logger.h"
#include "WakeWord.h"

#include <commctrl.h>
#include <richedit.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <iterator>
#include <sstream>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")

namespace HelpWindow
{
namespace
{
	struct Topic
	{
		int            level;        // 0 = top-level topic; 1 = under the level-0 topic above it
		const wchar_t* title;        // unique; used by links ([[Title]]), Open() and TopicForWindow()
		const wchar_t* body;         // markup (see above kTopics); the title is shown as the heading
		std::wstring (*generate)();  // optional: markup added after the body each time the topic is shown
	};

	std::wstring WakeWordList();
	std::wstring LiveCommandList();

	// =================================================================================================
	// THE HELP TOPICS. Update them with every new or changed feature (see HelpWindow.h).
	// Topics appear in the tree in this order. Titles must be unique.
	//
	// Markup, one paragraph per line (blank lines are ignored, except inside a code block):
	//   ## Heading                 sub-heading (the topic title is added as the main heading)
	//   - text                     bullet
	//     - text                   second-level bullet (two spaces first)
	//   1. text                    numbered step
	//   > text                     note / tip (shaded)
	//       text                   code line (four spaces first), shown exactly as written
	//   anything else              normal paragraph
	// Inside a line:
	//   **bold**   `code`   [[Topic Title]]   [[Topic Title|link text]]   http(s)://web.link
	//   A backslash shows the next * [ ] ` or \ as itself.
	// Keep the text ASCII (this file has no BOM); use the words a user sees on screen.
	// =================================================================================================
	const Topic kTopics[] = {
	{ 0, L"Welcome to OBS-Talk", LR"HELP(
OBS-Talk lets you control OBS Studio with your voice. Say **"OBS start recording"**, **"OBS go live"** or **"OBS switch to game"** and OBS-Talk tells OBS to do it, so your hands can stay on your game, instrument or keyboard.
## What you can do
- Start, stop and toggle recording and streaming by voice. See [[Recording Commands]] and [[Streaming Commands]].
- Turn studio mode on, off or toggle it, such as **"OBS turn on studio mode"**. See [[Studio Mode Commands]].
- Switch OBS scenes by saying their names. See [[Scene Commands]] and [[Spoken Names]].
- Mute and unmute the audio sources of the current scene by name, such as **"OBS mute mic"**. See [[Audio Commands]].
- Enable (show) and disable (hide) the sources of the current scene by name, such as **"OBS hide camera"**. See [[Source Commands]].
- Play, pause, stop and restart the videos, sounds and slide shows of the current scene by name, such as **"OBS play intro video"** or **"OBS stop all media"**. See [[Media Commands]].
- Change the brightness, contrast, hue, saturation, white balance, exposure and other video settings of a camera, video or picture of the current scene, such as **"OBS increase brightness of camera"** or **"OBS reset camera"**. See [[Video Commands]].
- Bring the OBS-Talk window to the front by saying **"OBS talk"**. See [[Window Commands]].
- Add your own voice commands for almost anything OBS can do by editing simple rules. See [[Adding Your Own Voice Command]].
- See a short confirmation on screen when a command works. See [[Command Toasts]].
- Watch exactly what OBS-Talk hears and does. See [[Status Window]].
## Where to start
- New to OBS-Talk? Read [[Quick Start]] and [[First-Time Setup]].
- Want to know what to say? See [[Your Speech Commands Right Now]].
- Something not working? See [[Troubleshooting]].
## Using this help
Choose a topic on the left, or type in the search box to list only the topics that contain your words. Blue underlined text is a link. Press **F1** in any OBS-Talk window to open the help for that window. See [[The Help Window]].
The same guide is online, to read in a web browser or print: https://github.com/clharrysmith611/OBS-Talk/blob/main/USER-GUIDE.md
)HELP", nullptr },

	{ 1, L"Quick Start", LR"HELP(
1. Install OBS Studio (version 28 or later; it includes the obs-websocket remote control that OBS-Talk uses) and OBS-Talk.
2. Start OBS-Talk. It turns on the OBS WebSocket server for you, starts OBS if it is not running and connects to it. The status bar at the bottom of the main window shows each step; **Connected to OBS at 127.0.0.1:4455** means it is ready. See [[Automatic Connection]].
3. If the status bar says **Close and reopen OBS so it loads OBS-Talk's WebSocket settings**, close OBS and start it again. OBS-Talk connects by itself.
4. Check the microphone in **Settings > Microphone...**. The **Input level** meter moves when you speak. Choose another microphone there if needed and click **Save**. See [[Microphone]].
5. Say **"OBS start recording"**. OBS starts recording. Say **"OBS stop recording"** to stop.
6. Optional: turn on **View > Toast Successful Commands** to see a short confirmation each time a command works.
> **Tip:** Every command starts with the wake word **"OBS"**. Without it, OBS-Talk ignores what you say, so normal talking never controls OBS by accident. See [[The Wake Word]].
)HELP", nullptr },

	{ 1, L"How OBS-Talk Works", LR"HELP(
OBS-Talk has three parts that work together:
- **Speech recognition.** The Windows speech recognizer listens to your microphone. It listens closely for the exact command phrases, so "OBS start recording" is not heard as something that only sounds similar, and it also hears other speech.
- **Rules.** Everything you say after the wake word goes to a rules engine called **CLIPS**. The rules decide what a phrase means and what to do. They are a plain text file that you can read and change in the [[CLIPS Rules Window]].
- **The OBS connection.** OBS-Talk talks to OBS through obs-websocket, the remote control server built into OBS. Rules send it requests such as `StartRecord`.
## What happens when you speak
1. You say "OBS, turn off recording."
2. The recognizer writes down what it heard. OBS-Talk makes it lowercase, removes punctuation and checks that it starts with the wake word. Speech without the wake word is ignored.
3. OBS-Talk removes the wake word and gives the rules the fact `(speech-heard "turn off recording")`.
4. The rule `speech-to-command` looks the phrase up in the phrase table and finds that "turn off recording" means the command `stop-recording`.
5. The rule `stop-recording` sends OBS the request `StopRecord` (another rule says "OBS is not recording" instead when OBS is not recording).
6. OBS stops recording and reports it. The **Recording** line of the [[Status Window]] shows the new state and, if toasts are on, **Recording Stopped** appears on screen.
A phrase must match a whole entry in the phrase table (capital letters and punctuation do not matter). A command never fires just because its words are part of a longer sentence.
## Learn more
- [[Speech Commands]] lists what you can say.
- [[Writing Rules]] explains how to change what happens.
- [[Status Window]] shows each step as it happens.
)HELP", nullptr },

	{ 0, L"Workflows", LR"HELP(
Step-by-step guides for common jobs:
- [[First-Time Setup]]: from installing to your first voice command.
- [[Recording Hands-Free]]: record without touching OBS.
- [[Streaming Hands-Free]]: go live and end the stream by voice.
- [[Switching Scenes by Voice]]: give scenes names and switch between them.
- [[Muting Audio by Voice]]: mute and unmute your microphone or any other audio source.
- [[Showing and Hiding Sources by Voice]]: enable and disable a camera, overlay or any other source of the current scene.
- [[Playing Videos and Sounds by Voice]]: play, pause and stop the videos and sounds of the current scene.
- [[Adjusting Video by Voice]]: make a camera, video or picture brighter, darker, more colorful and more, and put it back.
- [[Showing a Web Page by Voice]]: open Google on top of the scene, use it, and close it again.
- [[Adding Your Own Voice Command]]: make OBS do something new when you say a phrase.
- [[Changing What a Command Does]]: change, add or remove phrases and actions.
- [[Testing Rules Without Speaking]]: try rules from the CLIPS Console.
- [[Backing Up and Sharing Rules]]: export, import and merge rules files.
- [[Sending Your Log for Support]]: get help with a problem.
)HELP", nullptr },

	{ 1, L"First-Time Setup", LR"HELP(
1. Run the OBS-Talk installer and choose the options you want: a desktop shortcut, a Start menu shortcut and starting OBS-Talk when you sign in to Windows. See [[Installer]].
2. If you can, close OBS before you start OBS-Talk the first time. OBS-Talk writes the OBS WebSocket settings first and then starts OBS, so OBS loads them.
3. Wait for **Connected to OBS** in the status bar of the main window. If it asks you to close and reopen OBS, do that; OBS-Talk connects by itself. See [[Connection Messages]].
4. The first time OBS-Talk starts, the **Microphone** window opens by itself (later, open it with **Settings > Microphone...**). Choose your microphone, watch the **Input level** meter move as you speak and click **Save**. See [[Microphone]].
5. Optional: open **Settings > Spoken Names...** and give your scenes and sources names that are easy to say. See [[Spoken Names]].
6. Optional: turn on **View > Toast Successful Commands**. See [[Command Toasts]].
7. Try it: say "OBS start recording", then "OBS stop recording".
8. If nothing happens, open **View > Show Status** and look at **Last heard**. See [[OBS-Talk Does Not Hear Me]].
)HELP", nullptr },

	{ 1, L"Recording Hands-Free", LR"HELP(
1. Make sure the status bar of the main window says **Connected to OBS**.
2. Say **"OBS start recording"** (or "OBS begin recording", "OBS turn on recording" and so on; see [[Recording Commands]]).
3. Check that recording started: OBS shows its recording indicator, the **Recording** line of the [[Status Window]] (**View > Show Status**) says **On**, and with toasts on **Recording Started** appears briefly.
4. Say **"OBS stop recording"** when you are done. OBS saves the file to the recording path set in OBS (**Settings > Output** in OBS).
> **Tip:** If you capture your whole display in OBS, the toast is recorded too. Turn toasts off (**View > Toast Successful Commands**) or capture a window instead of the display.
> **Tip:** Want "OBS pause recording"? It is not built in, but [[Adding Your Own Voice Command]] shows how to add it in a few minutes.
)HELP", nullptr },

	{ 1, L"Streaming Hands-Free", LR"HELP(
1. Set up your stream in OBS first (**Settings > Stream** in OBS: service and stream key). OBS-Talk only tells OBS to start and stop.
2. Say **"OBS go live"** or **"OBS start streaming"**. See [[Streaming Commands]] for every phrase.
3. With toasts on, **Stream Started** appears once OBS reports that the stream started.
4. Say **"OBS stop streaming"** or **"OBS end the stream"** to finish.
> **Note:** If OBS cannot start the stream (for example, no stream key), OBS reports an error. It shows in the Status window under **OBS > Last error**. See [[Status Window]].
)HELP", nullptr },

	{ 1, L"Switching Scenes by Voice", LR"HELP(
1. Make sure OBS-Talk is connected to OBS. It reads the list of scenes from OBS as soon as it connects and again whenever you add, rename or remove scenes.
2. Open **Settings > Spoken Names...**. Each OBS scene is listed with a box for its spoken names.
3. Type the names you want to say, separated by commas, for example `opening scene, intro`. Leave a box empty to use the scene's own OBS name. Each spoken name can belong to only one scene.
4. Click **Save**.
5. Say **"OBS switch to"** followed by a spoken name, for example **"OBS switch to intro"**. Other starting words work too: "go to", "change to", "cut to", "show" and more. See [[Scene Commands]].
6. To see every scene phrase OBS-Talk is listening for right now, open [[Your Speech Commands Right Now]].
> **Tip:** Names with numbers work both ways: a scene called "Scene 2" can be called "scene 2" or "scene two".
)HELP", nullptr },

	{ 1, L"Muting Audio by Voice", LR"HELP(
1. Make sure OBS-Talk is connected to OBS. It reads the audio sources of the scene OBS is showing as soon as it connects, and again whenever you switch scenes or add, remove or rename sources.
2. Look at the names in the **Audio Mixer** of OBS. Those are the names you say, in lowercase without punctuation: "Mic/Aux" is "mic aux", "Desktop Audio" is "desktop audio". "Mic/Aux" can also be called "mic" or "microphone", and "Desktop Audio" "desktop" or "desktop sound". To say other names, give the source spoken names in [[Spoken Names]].
3. Say **"OBS mute"** and the name, for example **"OBS mute mic"**. The source is muted in OBS, and with toasts on **Muted: Mic/Aux** appears.
4. Say **"OBS unmute"** and the name, for example **"OBS unmute mic"**, to hear it again.
5. To see every source and phrase OBS-Talk is listening for right now, open [[Your Speech Commands Right Now]].
> **Tip:** A source with a long or hard-to-say name is easier to use with a short spoken name. Open **Settings > Spoken Names...**, click the arrow next to a scene to show its sources, and type a name such as `voice` next to the source. It works as soon as you click **Save**.
> **Note:** Only sources in the current scene (and the global audio devices from OBS **Settings > Audio**) can be muted by voice. Switch to the scene first. See [[Audio Commands]].
)HELP", nullptr },

	{ 1, L"Showing and Hiding Sources by Voice", LR"HELP(
1. Make sure OBS-Talk is connected to OBS. It reads the sources of the scene OBS is showing as soon as it connects, and again whenever you switch scenes or add, remove or rename sources.
2. Look at the names in the **Sources** list of OBS. Those are the names you say, in lowercase without punctuation: "Webcam" is "webcam", "Overlay (Top)" is "overlay top". To say other names, give the sources spoken names in [[Spoken Names]].
3. Say **"OBS hide"** and the name, for example **"OBS hide webcam"**. The source is disabled (its eye icon in OBS is turned off), and with toasts on **Source Disabled** appears.
4. Say **"OBS unhide"** or **"OBS enable"** and the name, for example **"OBS enable webcam"**, to show it again.
5. To see every source and phrase OBS-Talk is listening for right now, open [[Your Speech Commands Right Now]].
> **Note:** Only the sources of the current scene, including the sources inside its groups, can be enabled and disabled by voice. Switch to the scene first. See [[Source Commands]].
)HELP", nullptr },

	{ 1, L"Playing Videos and Sounds by Voice", LR"HELP(
1. Add the video, sound or animation to a scene in OBS as a **Media Source**, **VLC Video Source** or **Image Slide Show**, and switch to that scene. OBS-Talk reads the media sources of the scene OBS is showing as soon as it connects, and again whenever you switch scenes or add, remove or rename sources.
2. Look at the name in the **Sources** list of OBS. That is the name you say, in lowercase without punctuation: "Intro Video" is "intro video". To say another name, give the source a spoken name in [[Spoken Names]].
3. Say **"OBS play"** and the name, for example **"OBS play intro video"**. The media starts from the beginning, and with toasts on **Playing: Intro Video** appears.
4. Say **"OBS pause intro video"** to pause it and **"OBS resume intro video"** to carry on where it was paused.
5. Say **"OBS stop intro video"** to stop it, or **"OBS stop all media"** to stop everything that is playing in the scene.
6. To see every media source and phrase OBS-Talk is listening for right now, open [[Your Speech Commands Right Now]].
> **Note:** Only the media sources of the current scene can be controlled by voice. Switch to the scene first. See [[Media Commands]].
)HELP", nullptr },

	{ 1, L"Adjusting Video by Voice", LR"HELP(
1. Switch OBS to the scene with the camera (**Video Capture Device**), video (**Media Source**), picture (**Image**) or other source you want to change. OBS-Talk reads the video sources of the scene OBS is showing as soon as it connects, and again whenever you switch scenes or add, remove or rename sources.
2. Look at the name in the **Sources** list of OBS. That is the name you say, in lowercase without punctuation: "Logitech C920" is "logitech c920". To say something shorter, give the source a spoken name such as "camera" in [[Spoken Names]].
3. Say **"OBS increase brightness of camera"**. The brightness goes up by 5% of its full range. With toasts on, a check mark and **Camera brightness 55%** appear.
4. Say it again to go further, or **"OBS decrease brightness of camera"** to go back down. The same works for contrast, hue, saturation, white balance, exposure, focus, zoom and the other settings in [[Video Commands]].
5. Say **"OBS reset brightness of camera"** to put only the brightness back to its default, or **"OBS reset camera"** to put every video setting of the camera back.
6. To see every video source, setting and phrase OBS-Talk is listening for right now, open [[Your Speech Commands Right Now]].
> **Note:** A camera's own settings (the ones in **Configure Video** in its properties in OBS) are changed in the camera itself. Videos, pictures and cameras without a setting get the filter **OBS-Talk Color Correction** or **OBS-Talk Sharpen** instead. See [[Video Commands]].
)HELP", nullptr },
	{ 1, L"Showing a Web Page by Voice", LR"HELP(
1. Switch OBS to the scene where the page should appear.
2. Say **"OBS open browser"** (or **"OBS open google"**). Google appears on top of the scene, filling the canvas, and the OBS **Interact** window opens for it. With toasts on, **Browser Opened** appears.
3. Click in the **Interact** window and use the page as usual: search, click links, scroll with the mouse wheel. Your viewers see the page without scroll bars.
4. Say **"OBS open browser"** again if you closed the **Interact** window and need it back. No second browser is added.
5. Say **"OBS close browser"** (or **"OBS close google"**) when you are done. The page and its **Interact** window disappear, and with toasts on, **Browser Closed** appears.
> **Note:** The browser is added to the scene OBS is showing at that moment. See [[Browser Commands]].
)HELP", nullptr },
	{ 1, L"Adding Your Own Voice Command", LR"HELP(
This example adds **"OBS pause recording"** and **"OBS resume recording"**. The same steps work for anything obs-websocket can do: muting an input, starting the replay buffer, saving a replay and more.
1. Click **Settings > CLIPS Rules...** in the main window.
2. Go to the end of the rules in the editor and paste the text below.
3. Click **Check Rules**. Fix any error it reports (usually a missing parenthesis or quote).
4. Click **Save & Apply**. OBS-Talk starts listening for the new phrases at once.
5. Start a recording and say **"OBS pause recording"**.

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

## How it works
- The **deffacts** is the phrase table: each `speech-command` fact links one phrase to a command name. Write phrases in lowercase without punctuation and without the wake word. List every wording people say as its own phrase.
- Each **defrule** waits for its `(command ...)` fact, removes it with `retract` and sends a request to OBS with `obs-request`.
- `obs-request` returns TRUE when the request was sent and FALSE when OBS is not connected. The `printout` text shows in the live view of the [[CLIPS Rules Window]] and in the [[Status Window]].
## Rules of thumb
- Start your own names with `my-` so they never clash with default rules added in a later update.
- One phrase must lead to only one command. Avoid one-word phrases and phrases you say in normal conversation.
- Always `retract` the command fact first. Otherwise the rule `command-not-handled` reports it as not handled.
- Find the request names and their data in the obs-websocket protocol: https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md
- A request with data looks like `(obs-request "SetInputMute" "{\"inputName\":\"Mic/Aux\",\"inputMuted\":true}")`.
See also [[Writing Rules]], [[Facts and Functions Reference]] and [[Using an AI Assistant to Write Rules]].
)HELP", nullptr },

	{ 1, L"Changing What a Command Does", LR"HELP(
All commands, including the built-in ones, are rules in your rules file. You can change them in the [[CLIPS Rules Window]].
## Add another phrase for an existing command
1. Open **Settings > CLIPS Rules...** and search (**Ctrl+F**) for an existing phrase, for example `start recording`.
2. Add a new line next to it with your wording, for example `(speech-command (phrase "roll camera") (command start-recording))`.
3. Click **Save & Apply**, then say "OBS roll camera".
## Remove a phrase
Delete its `speech-command` line (or put a `;` in front of it to turn it into a comment) and click **Save & Apply**.
> **Note:** Remove single phrases rather than a whole default `deffacts` or `defrule`. When an update brings new default rules, OBS-Talk adds back any default construct whose name is missing from your file. Constructs you still have, even changed ones, are never touched.
## Change the action
Edit the defrule for the command, for example `stop-recording`, and click **Save & Apply**. Test it with the [[CLIPS Console]] (see [[Testing Rules Without Speaking]]).
## Start over
**Restore Defaults** in the CLIPS Rules window puts the original rules back into the editor; nothing changes until you click **Save & Apply**. This replaces all of your own rules, so use **Export Rules File...** first. To add back only missing defaults, use **Merge Defaults**. See [[Default Rules and Updates]].
)HELP", nullptr },

	{ 1, L"Testing Rules Without Speaking", LR"HELP(
The [[CLIPS Console]] lets you give the rules the same facts that speech does, so you can test a rule without saying anything.
1. Open **Settings > CLIPS Rules...**, then **CLIPS Console...**.
2. Type the phrase as OBS-Talk would pass it on (lowercase, no wake word) and press Enter:

	(assert (speech-heard "start recording"))

3. Type `(run)` and press Enter. The rules fire; the output shows what they did, for example `Speech command "start recording": start-recording`.
4. To test a command without its phrase, assert the command itself: `(assert (command stop-recording))` then `(run)`.
5. To switch scenes directly: `(assert (switch-scene "Game"))` then `(run)`.
> **Careful:** these really control OBS. "start recording" really starts a recording.
## Useful checks
- `(facts)` lists working memory: the phrase table, `(obs-recording on)`, `(obs-current-scene "...")` and so on.
- `(rules)` lists the rule names; `(ppdefrule start-recording)` shows one rule.
- `(matches my-pause-recording)` shows what a rule is waiting for.
- `(agenda)` lists rules that are ready to fire.
- Tick **Live** to run the last command again every second, for example to watch `(facts)` while you speak.
)HELP", nullptr },

	{ 1, L"Backing Up and Sharing Rules", LR"HELP(
Your rules are one text file: `%APPDATA%\OBS-Talk\OBS-Talk Rules.clp`. All of these buttons are in the [[CLIPS Rules Window]].
- **Export Rules File...** saves the text in the editor to a file you choose. Do this before big changes, and to share your rules.
- **Import Rules File...** replaces the text in the editor with a file you choose. Nothing is saved until you click **Save & Apply**, so you can check it first.
- **Merge Rules From File...** adds the rules from another file to yours, for example a command a friend shared. Rules with a name you already have and rules with errors are skipped and listed. The merged rules are saved and applied.
- **Open Rules Folder** opens the folder in File Explorer, so you can copy the file directly.
> **Tip:** Your spoken scene names, microphone and toast setting are in `Settings.json` in the same folder. See [[Files and Settings]].
)HELP", nullptr },

	{ 1, L"Sending Your Log for Support", LR"HELP(
OBS-Talk keeps a detailed log of what it hears, what the rules do, its connection to OBS and every error. It helps a lot when you report a problem.
1. Make the problem happen again, if you can.
2. Choose **Help > Copy Log to Clipboard**. The most recent part of the log (up to 1 MB) is copied.
3. Paste it into your report, for example a new issue at https://github.com/clharrysmith611/OBS-Talk/issues, together with what you did and what you expected.
The log never contains passwords. It is kept for 28 days in `%APPDATA%\OBS-Talk\OBS-Talk.log`. See [[Files and Settings]].
)HELP", nullptr },
	{ 0, L"Speech Commands", LR"HELP(
Every command is the wake word **"OBS"** followed by a phrase, for example **"OBS start recording"**.
- [[The Wake Word]]: how to say "OBS" and the forms OBS-Talk accepts.
- [[Recording Commands]]: start, stop and toggle recording.
- [[Streaming Commands]]: start, stop and toggle streaming.
- [[Studio Mode Commands]]: turn studio mode on, off or toggle it.
- [[Scene Commands]]: switch to a scene by name.
- [[Audio Commands]]: mute and unmute an audio source of the current scene by name.
- [[Source Commands]]: enable (show) and disable (hide) a source of the current scene by name.
- [[Media Commands]]: play, pause, stop and restart a video, sound or slide show of the current scene by name, and stop or pause all of them.
- [[Video Commands]]: increase, decrease and reset the brightness, contrast, hue, saturation, white balance, exposure and other video settings of a camera, video or picture of the current scene by name.
- [[Browser Commands]]: open a web browser (Google) on top of the current scene, ready to use with the mouse and keyboard, and close it again.
- [[Window Commands]]: bring the OBS-Talk window to the front.
- [[Your Speech Commands Right Now]]: every phrase your current rules listen for, read live from the rules engine.
- [[Tips for Reliable Recognition]]: get better results.
Capital letters and punctuation do not matter, but every word of the phrase must match. The phrases are rules you can change or add to; see [[Adding Your Own Voice Command]] and [[Changing What a Command Does]].
## What you see after a command
- OBS and the [[Status Window]] show the new recording or streaming state.
- With **View > Toast Successful Commands** on, a short confirmation appears once OBS reports success. See [[Command Toasts]].
- The live view of the [[CLIPS Rules Window]] and the Activity list of the [[Status Window]] show the phrase, the command and messages such as "Starting the recording", "OBS is already recording" or "Cannot start recording: not connected to OBS".
)HELP", nullptr },

	{ 1, L"The Wake Word", LR"HELP(
Every command starts with the wake word **"OBS"**: say the letters "O B S", then the command, for example **"OBS stop the stream"**. A short pause after "OBS" is fine.
Speech that does not start with the wake word is ignored and never reaches the rules (the log lists it as `Ignored:`). This is what keeps normal conversation from controlling OBS.
The wake word is not part of the phrases in the rules. When you add a phrase, write only the command, such as "pause recording".
Saying the wake word twice ("OK, OBS start recording") also works.
)HELP", &WakeWordList },

	{ 1, L"Recording Commands", LR"HELP(
Say **"OBS"** and then one of these phrases.
## Start recording
OBS starts recording (request `StartRecord`). If OBS is already recording, nothing is sent and the message is "OBS is already recording".
- start recording
- start the recording
- start a recording
- start recording now
- begin recording
- begin the recording
- turn on recording
- turn on the recording
- turn recording on
## Stop recording
OBS stops recording and saves the file (request `StopRecord`). OBS-Talk first asks **"Are you sure you want to stop recording?"**; recording stops only when you click **Yes** (see [[Confirming a Stop]]). If OBS is not recording, nothing is sent and the message is "OBS is not recording".
- stop recording
- stop the recording
- stop recording now
- end recording
- end the recording
- finish recording
- turn off recording
- turn off the recording
- turn recording off
## Toggle recording
Starts recording when OBS is not recording and stops it when it is (request `ToggleRecord`). Stopping asks you to confirm first, like **Stop recording**.
- toggle recording
- toggle the recording
- toggle record
## Notes
- When OBS-Talk is not connected to OBS, the message is "Cannot start recording: not connected to OBS" (or stop / toggle).
- Pause and resume are not built in; [[Adding Your Own Voice Command]] shows how to add them.
)HELP", nullptr },

	{ 1, L"Streaming Commands", LR"HELP(
Say **"OBS"** and then one of these phrases. Set up the stream service and key in OBS first.
## Start streaming
OBS starts the stream (request `StartStream`). If OBS is already streaming, nothing is sent and the message is "OBS is already streaming".
- start streaming
- start the stream
- start a stream
- start stream
- start streaming now
- begin streaming
- begin the stream
- turn on streaming
- turn on the stream
- turn streaming on
- go live
## Stop streaming
OBS ends the stream (request `StopStream`). OBS-Talk first asks **"Are you sure you want to stop streaming?"**; the stream ends only when you click **Yes** (see [[Confirming a Stop]]). If OBS is not streaming, nothing is sent and the message is "OBS is not streaming".
- stop streaming
- stop the stream
- stop stream
- stop streaming now
- end streaming
- end the stream
- end stream
- finish streaming
- turn off streaming
- turn off the stream
- turn streaming off
## Toggle streaming
Starts the stream when OBS is not streaming and ends it when it is (request `ToggleStream`). Ending the stream asks you to confirm first, like **Stop streaming**.
- toggle streaming
- toggle the stream
- toggle stream
> **Note:** When OBS-Talk is not connected to OBS, the message is "Cannot start streaming: not connected to OBS" (or stop / toggle).
)HELP", nullptr },

	{ 1, L"Confirming a Stop", LR"HELP(
So that a misheard command or a stray click never ends your recording or stream by accident, OBS-Talk asks before it stops either one:
- **"Are you sure you want to stop recording?"** for **Stop recording** and **Toggle recording** while OBS is recording.
- **"Are you sure you want to stop streaming?"** for **Stop streaming** and **Toggle streaming** while OBS is streaming.
## Answering
- Click **Yes** to stop. OBS stops recording or ends the stream (requests `StopRecord` / `StopStream`), and a toast shows if [[Command Toasts]] are on and the stop came from a speech command.
- Click **No**, press **Esc** or close the question to keep going. **No** is the default button, so pressing **Enter** also keeps going.
## Notes
- The question appears on top of other windows, even when OBS-Talk is minimized.
- Saying the stop command again while the question is open does not open a second question.
- The same question is asked for stops sent by your own rules and by the [[CLIPS Console]], for example `(obs-request "StopRecord")`.
- Nothing is asked when OBS-Talk is not connected to OBS, or when OBS is not recording or streaming.
- The [[Status Window]] shows the question and your answer in **OBS > Stop confirmation**.
)HELP", nullptr },

	{ 1, L"Studio Mode Commands", LR"HELP(
Say **"OBS"** and then one of these phrases. In studio mode OBS shows a Preview next to the Program, so you can set up a scene before your viewers see it.
## Turn studio mode on
OBS turns studio mode on (request `SetStudioModeEnabled` with `{"studioModeEnabled": true}`). If OBS is already in studio mode, nothing is sent and the message is "OBS is already in studio mode".
- turn on studio mode
- turn on the studio mode
- turn studio mode on
- studio mode on
- enable studio mode
- start studio mode
- enter studio mode
- open studio mode
## Turn studio mode off
OBS turns studio mode off (request `SetStudioModeEnabled` with `{"studioModeEnabled": false}`). If OBS is not in studio mode, nothing is sent and the message is "OBS is not in studio mode".
- turn off studio mode
- turn off the studio mode
- turn studio mode off
- studio mode off
- disable studio mode
- stop studio mode
- end studio mode
- exit studio mode
- leave studio mode
- close studio mode
## Toggle studio mode
Turns studio mode on when it is off and off when it is on. OBS has no toggle request, so OBS-Talk uses the studio mode state OBS reports (shown in **OBS > Studio mode** in the [[Status Window]]); when the state is not known yet, it turns studio mode on.
- toggle studio mode
- toggle the studio mode
## Notes
- When OBS-Talk is not connected to OBS, the message is "Cannot turn studio mode on: not connected to OBS" (or off / "Cannot toggle studio mode").
- Turning studio mode on or off never changes what your viewers see. With [[Command Toasts]] on, the toast is **Studio Mode On** or **Studio Mode Off**.
)HELP", nullptr },

	{ 1, L"Scene Commands", LR"HELP(
Say **"OBS"**, a starting word, then a spoken scene name. For example, **"OBS switch to game"** switches OBS to the scene whose spoken name is "game" (request `SetCurrentProgramScene`).
## Starting words
- switch to, switch to the, switch to scene, switch scene to
- change to, change to the, change scene to
- go to, go to the, go to scene
- cut to, cut to the
- show, show scene
## Spoken scene names
- By default each scene's spoken name is its OBS name in lowercase without punctuation: the scene "Game" is "game", and "Scene 2" is "scene 2".
- Give scenes names that are easier to say, or several names, in [[Spoken Names]]. Once a scene has spoken names, its OBS name is no longer used for it.
- Names with numbers also work with the number as a word: "scene 2" and "scene two".
- OBS-Talk reads the scenes from OBS when it connects and again whenever you add, rename or remove scenes or switch scene collections.
## Messages
- "Switching to scene Game": the request was sent.
- "OBS is already showing scene Game": nothing was sent, because that scene is already live.
- "Cannot switch to scene Game: not connected to OBS".
> **Tip:** [[Your Speech Commands Right Now]] lists every scene and spoken name OBS-Talk is listening for at the moment.
)HELP", nullptr },

	{ 1, L"Audio Commands", LR"HELP(
Say **"OBS"**, a mute or unmute word, then the name of an audio source. For example, **"OBS mute mic"** mutes the source "Mic/Aux" and **"OBS unmute desktop audio"** unmutes "Desktop Audio" (request `SetInputMute`).
## Which sources
- Every source with audio in the scene OBS is showing (the program scene), including the sources inside scenes and groups placed in it.
- The global audio devices from OBS **Settings > Audio** (such as Desktop Audio and Mic/Aux), which are heard in every scene.
- OBS-Talk reads them when it connects and again whenever you switch scenes, or add, remove or rename sources. A source in another scene cannot be muted by voice until you switch to that scene.
## Spoken source names
- A source's spoken names are the ones you give it in [[Spoken Names]] (click the arrow next to a scene to see its sources). Once a source has spoken names, its OBS name is no longer used for it.
- A source without spoken names is called by its OBS name in lowercase without punctuation: "Mic/Aux" is "mic aux", "Game Capture" is "game capture".
- Names with numbers also work with the number as a word: "mic 2" and "mic two".
- "Mic/Aux" can also be called "mic" or "microphone", and "Desktop Audio" "desktop" or "desktop sound", while they have no spoken names of their own and unless another source already has that name.
- The global audio devices (such as Desktop Audio) are not in any scene, so they are not listed in Spoken Names; rename them in OBS to say another name.
## Mute (NAME is a spoken source name)
- mute NAME, mute the NAME
- mute NAME audio, mute the NAME audio
- silence NAME, silence the NAME
- turn off NAME, turn off the NAME
- turn off NAME audio, turn off the NAME audio
- turn NAME off, turn the NAME off
## Unmute
- unmute NAME, unmute the NAME
- unmute NAME audio, unmute the NAME audio
- un mute NAME, un mute the NAME (how Windows often writes "un-mute")
- un mute NAME audio, un mute the NAME audio
- turn on NAME, turn on the NAME
- turn on NAME audio, turn on the NAME audio
- turn NAME on, turn the NAME on
## Messages
- "Muting Mic/Aux", "Unmuting Mic/Aux": the request was sent.
- "Mic/Aux is already muted", "Mic/Aux is not muted": nothing was sent, because the source is already that way.
- "Cannot mute Mic/Aux: not connected to OBS".
- "No audio source in the current scene matches "mute banjo"": the words after mute or unmute are not the spoken name of an audio source in the current scene. Check the name in the OBS Audio Mixer and the **Audio > Sources** row of the [[Status Window]].
## Notes
- If a source's spoken name is also a phrase of another command (for example a source named "recording", so "turn on recording"), the other command wins. Rename the source in OBS.
- When two sources have the same spoken name, the first one listed in **Audio > Sources** gets it.
- With toasts on, **Muted: Mic/Aux** or **Unmuted: Mic/Aux** appears once OBS reports the change. See [[Command Toasts]].
> **Tip:** [[Your Speech Commands Right Now]] lists every audio source and spoken name OBS-Talk is listening for at the moment.
)HELP", nullptr },

	{ 1, L"Source Commands", LR"HELP(
Say **"OBS"**, an enable or disable word, then the name of a source. For example, **"OBS hide camera"** disables (hides) the source "Camera" and **"OBS enable camera"** enables (shows) it again, just like clicking its eye icon in the OBS **Sources** list (request `SetSceneItemEnabled`).
## Which sources
- The sources and groups of the scene OBS is showing (the program scene), and the sources inside its groups. These are the sources listed under that scene in [[Spoken Names]].
- Scenes placed inside the scene are not included; enable or disable their sources by switching to them.
- OBS-Talk reads them when it connects and again whenever you switch scenes, or add, remove or rename sources. A source in another scene cannot be enabled or disabled by voice until you switch to that scene.
- If the same source is in the scene more than once (for example, also inside one of its groups), every copy is enabled or disabled.
## Spoken source names
- A source's spoken names are the ones you give it in [[Spoken Names]] (click the arrow next to a scene to see its sources). Once a source has spoken names, its OBS name is no longer used for it.
- A source without spoken names is called by its OBS name in lowercase without punctuation: "Game Capture" is "game capture".
- Names with numbers also work with the number as a word: "camera 2" and "camera two".
## Enable (NAME is a spoken source name)
- enable NAME, enable the NAME
- enable NAME source, enable the NAME source
- unhide NAME, unhide the NAME
- un hide NAME, un hide the NAME (how Windows often writes "un-hide")
- make NAME visible, make the NAME visible
## Disable
- disable NAME, disable the NAME
- disable NAME source, disable the NAME source
- hide NAME, hide the NAME
- make NAME invisible, make the NAME invisible
## Messages
- "Enabling Camera", "Disabling Camera": the request was sent.
- "Camera is already enabled", "Camera is already disabled": nothing was sent, because the source is already that way.
- "Cannot enable Camera: not connected to OBS".
- "No source in the current scene matches "hide banjo"": the words after enable, disable, unhide or hide are not the spoken name of a source in the current scene. Check the name in the OBS Sources list and the **Sources > In current scene** row of the [[Status Window]].
## Notes
- "Show" is not an enable word, because "show" switches scenes (see [[Scene Commands]]). "Turn on" and "turn off" are not used either, because they mute and unmute audio (see [[Audio Commands]]).
- If a source's spoken name is also a phrase of another command, the other command wins. Give the source another spoken name.
- When two sources have the same spoken name, the first one listed in **Sources > In current scene** gets it.
- With toasts on, **Source Enabled** or **Source Disabled** appears once OBS reports the change. See [[Command Toasts]].
> **Tip:** [[Your Speech Commands Right Now]] lists every source and spoken name OBS-Talk is listening for at the moment.
)HELP", nullptr },

	{ 1, L"Media Commands", LR"HELP(
Say **"OBS"**, a play, pause, stop or restart word, then the name of a media source. For example, **"OBS play intro video"** plays the source "Intro Video" and **"OBS stop intro video"** stops it, just like the play and stop buttons OBS shows under the preview when the source is selected (request `TriggerMediaInputAction`).
## Which sources
- Every source in the scene OBS is showing (the program scene) that OBS can play, pause and stop: **Media Source** (video and sound files, including animated GIFs and WebM animations), **VLC Video Source** (playlists), **Image Slide Show** and sources from plugins that have media controls. This includes the sources inside scenes and groups placed in the scene.
- OBS-Talk reads them when it connects and again whenever you switch scenes, or add, remove or rename sources. A media source in another scene cannot be controlled by voice until you switch to that scene.
- OBS-Talk follows whether each one is playing, paused, stopped or ended, so a command does nothing when the source is already that way.
## Spoken source names
- A source's spoken names are the ones you give it in [[Spoken Names]] (click the arrow next to a scene to see its sources). Once a source has spoken names, its OBS name is no longer used for it.
- A source without spoken names is called by its OBS name in lowercase without punctuation: "Intro Video" is "intro video", "Song (Loop)" is "song loop".
- Names with numbers also work with the number as a word: "clip 2" and "clip two".
## Play (NAME is a spoken media source name)
- play NAME, play the NAME
- start NAME, start the NAME
- start playing NAME, start playing the NAME
- resume NAME, resume the NAME
- unpause NAME, unpause the NAME, un pause NAME, un pause the NAME (how Windows often writes "un-pause")
A paused source carries on where it was paused. A stopped or ended source (or one that has not played yet) starts from the beginning.
## Pause
- pause NAME, pause the NAME
## Stop
- stop NAME, stop the NAME
- stop playing NAME, stop playing the NAME
- end NAME, end the NAME
## Restart (play again from the beginning, even while it is playing)
- restart NAME, restart the NAME
- replay NAME, replay the NAME
- rewind NAME, rewind the NAME
- play NAME again, play the NAME again
- start NAME over, start the NAME over
## All media of the current scene
- Stop every media source that is playing or paused: stop all media, stop all the media, stop media, stop the media, stop all playback, stop playback, stop all videos
- Pause every media source that is playing: pause all media, pause all the media, pause media, pause the media, pause all playback, pause playback, pause all videos
## Messages
- "Playing Intro Video", "Resuming Intro Video", "Pausing Intro Video", "Stopping Intro Video", "Restarting Intro Video": the request was sent.
- "Intro Video is already playing", "Intro Video is already paused", "Intro Video is not playing": nothing was sent, because the source is already that way.
- "No media is playing in the current scene": stop all or pause all found nothing to stop or pause.
- "Cannot play Intro Video: not connected to OBS".
- "No media source in the current scene matches "play banjo"": the words after play, pause, resume, replay or restart are not the spoken name of a media source in the current scene. Check the name in the OBS Sources list and the **Media > Sources** row of the [[Status Window]].
## Notes
- If a source's spoken name is also a phrase of another command, the other command wins: a media source named "recording" cannot be started with "start recording", because that starts the OBS recording. Give the source another spoken name in [[Spoken Names]].
- When two media sources have the same spoken name, the first one listed in **Media > Sources** gets it.
- A source that OBS hides (disabled) or that is not in the program scene may not play even when asked. Settings of the source in OBS, such as **Restart playback when source becomes active**, still apply.
- With toasts on, **Playing: Intro Video**, **Paused: Intro Video** or **Stopped: Intro Video** appears once OBS reports success. See [[Command Toasts]].
> **Tip:** [[Your Speech Commands Right Now]] lists every media source and spoken name OBS-Talk is listening for at the moment.
)HELP", nullptr },

	{ 1, L"Video Commands", LR"HELP(
Say **"OBS"**, an increase, decrease or reset word, a video setting and the name of a source with video. For example, **"OBS increase brightness of camera"** makes the source "Camera" brighter, **"OBS decrease the contrast of intro video"** lowers the contrast of a video file, **"OBS reset white balance of camera"** puts the white balance back to its default, and **"OBS reset camera"** puts every video setting of the camera back to its default.
## Which sources
- Every source with video in the scene OBS is showing (the program scene): cameras (**Video Capture Device**), video files (**Media Source**, **VLC Video Source**, such as MP4, MOV, MKV and WebM), pictures (**Image**, **Image Slide Show**, such as JPG, PNG and GIF), **Browser** sources, window, game and display captures, **Color Source**, **Text** and sources from plugins. This includes the sources inside scenes and groups placed in the scene.
- OBS-Talk reads them when it connects and again whenever you switch scenes, or add, remove or rename sources. A source in another scene cannot be changed by voice until you switch to that scene.
## Where the setting is changed
- **Cameras**: OBS-Talk changes the setting in the camera itself, through the same DirectShow camera controls that OBS shows when you click **Configure Video** in the camera's properties. Only the settings the camera has can be changed, and the steps and defaults are the camera's own. The camera keeps the change; OBS does not save it in the scene collection.
- **Videos, pictures and other sources**: OBS-Talk adds the filter **OBS-Talk Color Correction** (brightness, contrast, hue, saturation, gamma and opacity) or **OBS-Talk Sharpen** (sharpness) to the source the first time you change a setting, and then changes the filter. You can see and change them under **Filters** in OBS. They are saved in the scene collection like any filter. If you turn a filter off in OBS, the next change turns it back on.
- A camera that has no brightness, contrast, hue, saturation, gamma or sharpness of its own uses those filters too, and so does a camera OBS-Talk cannot find (for example one that is unplugged). Opacity always uses the filter.
## Settings (the words you can say for each)
- **brightness**: brightness (camera or filter)
- **contrast**: contrast (camera or filter)
- **hue**: hue, tint (camera or filter)
- **saturation**: saturation, color saturation, color (camera or filter)
- **sharpness**: sharpness (camera or the OBS-Talk Sharpen filter)
- **gamma**: gamma (camera or filter)
- **opacity**: opacity (filter only; decrease makes the source see-through)
- **white balance**: white balance, color temperature (camera only)
- **backlight compensation**: backlight compensation, backlight (camera only)
- **gain**: gain (camera only)
- **exposure**: exposure (camera only)
- **focus**: focus (camera only)
- **zoom**: zoom (camera only)
- **pan**, **tilt**, **roll**: pan, tilt, roll (camera only; cameras that can turn or that have digital pan and tilt)
- **iris**: iris, aperture (camera only)
## Increase (NAME is a spoken source name, SETTING a setting word)
- increase SETTING of NAME, increase the SETTING of NAME, increase the SETTING of the NAME
- raise SETTING of NAME, raise the SETTING of NAME
- turn up SETTING of NAME, turn up the SETTING of NAME, turn up the SETTING of the NAME
- increase NAME SETTING, turn up NAME SETTING, NAME SETTING up
## Decrease
- decrease SETTING of NAME, decrease the SETTING of NAME, decrease the SETTING of the NAME
- lower SETTING of NAME, lower the SETTING of NAME
- reduce SETTING of NAME, reduce the SETTING of NAME
- turn down SETTING of NAME, turn down the SETTING of NAME, turn down the SETTING of the NAME
- decrease NAME SETTING, lower NAME SETTING, turn down NAME SETTING, NAME SETTING down
## Reset one setting (back to its default)
- reset SETTING of NAME, reset the SETTING of NAME, reset the SETTING of the NAME
- restore SETTING of NAME, restore the SETTING of NAME
- reset NAME SETTING
## Reset every video setting of a source
- reset NAME, reset the NAME
- reset NAME settings, reset the NAME settings, reset all NAME settings
- reset NAME to defaults
- restore NAME defaults, restore the NAME defaults
## How much each step changes
- Increase and decrease change the setting by 5% of its full range, so 20 steps go from the lowest to the highest value. A camera setting moves in the camera's own steps, rounded to the nearest one.
- The filters use the same ranges as OBS shows in the filter: brightness -1 to 1 (0 is unchanged), contrast -4 to 4, hue -180 to 180 degrees, saturation -1 to 5, gamma -3 to 3, opacity 0% to 100% and sharpness 0 to 1 (default 0.08).
- Changing a camera setting that is on automatic (for example automatic exposure, white balance or focus) turns automatic off for that setting. Resetting it turns automatic back on when the camera has it.
## Messages
- "Increasing the brightness of Camera", "Decreasing ...", "Resetting ...": the change was started.
- "Camera brightness 55%": the new value, as a percentage of the setting's full range. With toasts on, it also appears on screen with a check mark.
- "Camera brightness reset (50%)", "Camera exposure reset (automatic)", "Intro Video brightness reset", "Reset Camera settings": the setting or settings are back at their defaults.
- "Camera brightness is already at its maximum", "... minimum", "... default": nothing was changed.
- "Camera "HD Webcam" of Camera has no exposure setting": the camera does not have that setting.
- "Cannot increase the exposure of Intro Video: not connected to OBS, or the source does not have that setting": the source is a video or picture and the setting exists only in cameras, or OBS is not connected.
- "Could not increase the brightness of Camera: ...": the camera or OBS refused the change; the reason follows.
- "No video source and setting in the current scene matches "increase brightness of banjo"": the words do not name a setting and a video source of the current scene. Check the name in the OBS Sources list and the **Video > Sources** row of the [[Status Window]].
## Notes
- Because the camera keeps its own settings, a change also shows in other programs that use the camera, and **Configure Video** in OBS shows the new values.
- "OBS reset camera" resets the camera's own settings and both OBS-Talk filters of the source. Filters you added yourself are not changed.
- If a source's spoken name is also a phrase of another command, the other command wins. Give the source another spoken name in [[Spoken Names]]. When two video sources have the same spoken name, the first one listed in **Video > Sources** gets it.
- Every setting, wording and spoken source name together make many phrases, so the **Command phrases** row of the [[Status Window]] can show several hundred more for a scene with video.
> **Tip:** [[Your Speech Commands Right Now]] lists every video source, its settings and spoken names OBS-Talk is listening for at the moment.
)HELP", nullptr },

	{ 1, L"Browser Commands", LR"HELP(
Say **"OBS"** and then one of these phrases.
## Open the browser
Adds a **Browser** source named **OBS-Talk Browser** to the scene OBS is showing, as the top source, so it covers the scene. It shows https://www.google.com at the size of the OBS canvas (**Settings > Video > Base (Canvas) Resolution**) and is fitted to the canvas. Then the OBS **Interact** window opens for it, so you can click, type and scroll in the page.
- open browser
- open the browser
- open google
Only one browser is open at a time. If it is already open (in any scene), no second one is added; its **Interact** window is shown again instead.
## Close the browser
Removes the **OBS-Talk Browser** source from OBS (from every scene it is in). Its **Interact** window closes with it.
- close browser
- close the browser
- close google
## Messages
- "Opening the browser" / "Closing the browser": OBS-Talk sent the requests to OBS. The result shows in the **Browser** rows and the Activity list of the [[Status Window]], and with toasts on, **Browser Opened** or **Browser Closed** appears.
- "Cannot open the browser: ..." / "Cannot close the browser: ...": OBS is not connected, or the browser is still being opened or closed. Wait a moment and say it again.
- **The browser is already open; showing its Interact window** and **The browser is not open** (in the Status window) mean there was nothing to add or remove.
## Notes
- The page scrolls with the mouse wheel and the keyboard in the **Interact** window, but shows no scroll bars on stream. This is the **Custom CSS** in the source's properties; you can change it there while it is open.
- To change the page, type another address in Google in the **Interact** window, or change the **URL** in the source's properties.
- The browser is meant to come and go: closing it removes the source and anything you changed in its properties. Do not use the name **OBS-Talk Browser** for a source of your own, or "OBS close browser" removes it.
- You can also remove the source in OBS yourself; the **Browser > State** row of the [[Status Window]] follows it.
See [[Showing a Web Page by Voice]].
)HELP", nullptr },

	{ 1, L"Window Commands", LR"HELP(
Say **"OBS"** and then one of these phrases.
## Bring OBS-Talk to the front (talk)
Restores the OBS-Talk [[Main Window]] if it is minimized, brings it in front of the other windows and gives it the keyboard focus, so you can use it right away. This works whether or not OBS is connected; nothing is sent to OBS.
- talk
- talk to me
- foreground
- to the foreground
- bring to foreground
- bring to the foreground
- bring to front
- bring to the front
- bring forward
- come to the front
- come forward
- on top
- bring to top
- bring to the top
- show yourself
- show window
- show the window
- show main window
- show the main window
- open window
- open the window
- restore window
- restore the window
- pop up
- wake up
## Messages
- "Bringing OBS-Talk to the front": the window is being restored and brought forward.
- "Cannot bring OBS-Talk to the front": OBS-Talk could not start the action (the log has the reason).
## Notes
- Windows sometimes does not let a program in the background take over the screen. When that happens, the OBS-Talk button on the taskbar flashes instead; click it to open the window. The [[Status Window]] shows what happened in its Activity list (source **Window**).
- The window does not stay on top: it is brought forward once, like clicking it.
- If a scene's spoken name is one of these words (for example a scene named "window"), saying "OBS show window" runs this command, not the scene switch. Give that scene another name in [[Spoken Names]].
)HELP", nullptr },

	{ 1, L"Your Speech Commands Right Now", LR"HELP(
This list is read from the running rules engine each time you open this topic, so it includes your own commands, the spoken names of your scenes and the audio sources, media sources, video sources and other sources of the current scene. Say **"OBS"** first.
)HELP", &LiveCommandList },

	{ 1, L"Tips for Reliable Recognition", LR"HELP(
- Use a good microphone close to your mouth. A headset or a desk microphone works much better than a laptop's built-in one.
- Choose that microphone in [[Microphone]] and check that the **Input level** meter moves when you speak and stays low when you are quiet.
- Say the whole command as one sentence at a normal pace: "OBS start recording". Do not wait long after "OBS".
- Use the exact phrases in [[Your Speech Commands Right Now]]. "OBS start the recording please" does not match.
- Watch **Speech > Last heard** in the [[Status Window]] to see what Windows actually heard. If it keeps hearing a phrase differently, add that wording as another phrase (see [[Changing What a Command Does]]).
- If the wake word itself is often misheard, the log shows the text that was ignored; report it (see [[Sending Your Log for Support]]) so that form can be added.
- Choose scene names that sound different from each other and from the command phrases. Two or three plain words work best.
- Game audio and voices from speakers can reach the microphone and be heard as speech. Use headphones if that happens.
- If background noise (fans, keyboard, game audio, a TV) makes commands go missing, choose a **Noise reduction** in [[Microphone]]. [[Noise Reduction]] explains which to try first.
- Windows speech recognition works best when Windows has a speech language installed that matches the language you speak (**Windows Settings > Time & language > Speech**).
)HELP", nullptr },
	{ 0, L"Windows and Menus", LR"HELP(
OBS-Talk is one main window with a few more windows you open from its menus:
- [[Main Window]]: the version and the connection.
- [[Menu Reference]]: every menu command.
- [[Microphone]]: choose the microphone OBS-Talk listens to and its [[Noise Reduction]].
- [[Spoken Names]]: the names you say to switch scenes, mute sources and enable or disable sources.
- [[Status Window]]: everything OBS-Talk hears, decides and sends, live.
- [[Command Toasts]]: the on-screen confirmations.
- [[CLIPS Rules Window]] and [[CLIPS Console]]: view, change and test the rules.
- [[The Help Window]]: this help.
> **Tip:** Press **F1** in any of these windows to open its help topic.
)HELP", nullptr },

	{ 1, L"Main Window", LR"HELP(
The main window opens when OBS-Talk starts. Closing it exits OBS-Talk.
- **Version** at the top, in large text, is the version of OBS-Talk you are running.
- **Last updated** below it is the date this version of OBS-Talk was installed or updated on this computer.
- The **status bar** at the bottom shows the connection to OBS: what OBS-Talk is doing, or why it cannot connect. See [[Connection Messages]].
- Open the [[CLIPS Rules Window]] with **Settings > CLIPS Rules...**.
- Say **"OBS talk"** (or "OBS on top", "OBS bring to the foreground" and more) to restore this window and bring it to the front. See [[Window Commands]].
> **Note:** Once OBS-Talk has connected, it closes by itself when you close OBS (the status bar says **OBS closed. Closing OBS-Talk...**).
See [[Menu Reference]] for the menus.
)HELP", nullptr },

	{ 1, L"Menu Reference", LR"HELP(
## Settings
- **Microphone...** chooses the microphone OBS-Talk listens to and its noise reduction. See [[Microphone]] and [[Noise Reduction]].
- **CLIPS Rules...** opens the [[CLIPS Rules Window]], where you view and change the rules behind the speech commands.
- **Spoken Names...** sets the names you say for each OBS scene and for the sources in it. See [[Spoken Names]].
- **Exit** closes OBS-Talk. If the CLIPS Rules window or Spoken Names has unsaved changes, it asks whether to save them first.
## View
- **Show Status** shows or hides the [[Status Window]]. A check mark means it is shown.
- **Toast Successful Commands** turns the on-screen confirmations on or off. A check mark means they are on. See [[Command Toasts]].
## Help
- **OBS-Talk Help** (**F1**) opens this help. Pressed in another OBS-Talk window, F1 opens the topic for that window.
- **Check for Updates...** checks for a newer OBS-Talk and installs it straight away. See [[Updates]].
- **Copy Log to Clipboard** copies the recent log for a support request. See [[Sending Your Log for Support]].
- **About ...** (**Alt+?**) shows the version of OBS-Talk.
)HELP", nullptr },

	{ 1, L"Microphone", LR"HELP(
Open it with **Settings > Microphone...**. Until you click **Save** here once, it also opens by itself every time OBS-Talk starts, and OBS-Talk listens to the **Default Windows recording device**.
- The list shows **Default Windows recording device** and every microphone in Windows. The default follows whatever Windows uses as the default recording device (**Windows Settings > System > Sound > Input**).
- **Noise reduction** chooses how OBS-Talk removes background noise before speech recognition hears it, or **Off**. The box below it explains the selected choice, with its advantages (+) and disadvantages (-), and which one to try first. See [[Noise Reduction]].
- **Strength** (Light, Medium, Strong) is only available for RNNoise and SpeexDSP. Stronger removes more noise but can also remove soft words.
- **Input level** shows how loud the selected microphone is right now. It should move when you speak and stay near the bottom when you are quiet. If it does not move, the microphone is muted, turned down or not the one you are speaking into.
- **After reduction** shows the same microphone after the selected noise reduction and strength, so you can compare them before saving. Stay quiet: the lower it stays, the more noise is removed. Then speak: it should still move clearly.
- **Refresh** reads the list again, for example after you plug in a USB microphone.
- **Save** starts listening to the selected microphone with the selected noise reduction at once and remembers both. **Cancel** closes without changing anything.
The microphone is opened in shared mode, so OBS and other apps can keep using it at the same time, also with noise reduction on. The noise reduction only changes what OBS-Talk hears, not the sound OBS records or streams.
> **Tip:** If the chosen microphone is unplugged, OBS-Talk cannot listen; the [[Status Window]] shows the problem under **Speech > Recognizer**. Plug it back in and click **Save** here again, or choose **Default Windows recording device**.
)HELP", nullptr },

	{ 1, L"Noise Reduction", LR"HELP(
Background noise such as fans, keyboards, game audio or a TV makes Windows speech recognition miss or mishear commands. Choose a **Noise reduction** in **Settings > Microphone...** (see [[Microphone]]) to clean the sound before OBS-Talk listens to it. It only changes what OBS-Talk hears; OBS records and streams your microphone as before.
## Which to try first
1. **Windows voice processing (Voice Clarity)**: free, built into Windows and uses no extra CPU in OBS-Talk.
2. **RNNoise (AI noise suppression)**, if noise still gets through or it changes all the time (keyboard, game audio, music).
3. **SpeexDSP (lightest)**, if your PC is slow or the noise is a steady hum or fan.
4. **Windows Voice Capture DSP**, if none of the above help.
If you have NVIDIA Broadcast, Windows Studio Effects or another noise-cancelling app, its microphone is often the best of all (see **Noise-cancelling app** below).
## How to compare them
1. Open **Settings > Microphone...** and choose a **Noise reduction**.
2. Stay quiet for a few seconds with your usual background noise: **After reduction** should stay low, lower than **Input level**.
3. Speak: **After reduction** should still move clearly.
4. Click **Save**, say a few commands and watch **Speech > Last heard** in the [[Status Window]]. If words go missing or are misheard more often, try a lighter **Strength**, another method or **Off**.
## Off
Speech recognition hears the microphone exactly as Windows delivers it.
- + Nothing added: no extra CPU and no delay.
- + Best in a quiet room or with a headset microphone close to your mouth.
- - No help with background noise.
## Windows voice processing (Voice Clarity)
OBS-Talk opens the microphone as a voice-call stream, so Windows cleans it the way it does for Teams or Phone Link: Voice Clarity on Windows 11, or the noise suppression of your microphone's driver.
- + Built into Windows: nothing to install and no extra CPU in OBS-Talk.
- + Tuned for voices by Microsoft or your device maker; often also removes echo.
- - What it does depends on your PC and microphone; on some it changes nothing. Compare **After reduction** with **Input level** to see.
- - It is turned off if **Audio enhancements** is Off for the microphone in **Windows Settings > System > Sound**.
- - Windows may lower other sounds while it is on, as it does during calls. If it does, open **Control Panel > Sound > Communications** and choose **Do nothing**.
## RNNoise (AI noise suppression)
A small neural network (RNNoise, by Xiph.Org and Mozilla) built into OBS-Talk that keeps voices and removes other sounds.
- + Removes changing noise too: keyboard, mouse clicks, fans, game audio, music, TV.
- + Still light: about 1% of one CPU core and 10 ms of delay.
- - Can clip soft or quiet words, which may lower accuracy; use **Light** or **Medium** if words go missing.
- - Does not remove other people talking.
- **Strength:** Light keeps 40% of the original sound mixed in, Medium 15%, Strong none.
## SpeexDSP (lightest)
Classic noise suppression (SpeexDSP, by Xiph.Org) built into OBS-Talk. It learns the steady background noise and subtracts it.
- + The lightest choice: almost no CPU and 20 ms of delay.
- + Good at steady noise: fans, air conditioning, computer hum, hiss.
- - Weak against changing noise: keyboard, clicks, music, game audio, voices.
- - Strong settings can make your voice sound watery and lower accuracy.
- **Strength:** Light removes up to 15 dB of noise, Medium 25 dB, Strong 40 dB.
## Windows Voice Capture DSP
The noise suppression and automatic gain control that Windows provides for voice-chat programs, used without echo cancellation.
- + Part of every Windows 10 and 11 PC: nothing to install, light on CPU.
- + Automatic gain evens out loud and quiet speech.
- - Older technology: better at steady noise than at keyboard, game audio or voices.
- - The automatic gain can raise background noise between your words.
## Noise-cancelling app (NVIDIA Broadcast, Windows Studio Effects, ...)
Use the clean virtual microphone of an app you already have: NVIDIA Broadcast (NVIDIA RTX graphics), Windows Studio Effects (Copilot+ PCs), Elgato Wave Link, SteelSeries Sonar, Krisp and others. Turn on its noise removal, then choose its microphone (for example **Microphone (NVIDIA Broadcast)**) in the **Microphone** list. OBS-Talk adds no processing of its own.
- + Usually the strongest noise removal, often with the graphics card or an NPU doing the work.
- + OBS can use the same clean microphone.
- - Needs that app or hardware, which must be running while you use OBS-Talk.
- - NVIDIA Broadcast uses the graphics card, which can cost a little game performance.
## If it cannot start
If the selected noise reduction cannot start, OBS-Talk listens to the microphone without it, and **Speech > Recognizer** in the [[Status Window]] says **Listening without noise reduction** with the reason. **After reduction** in the Microphone window shows **Not available** with the reason. Choose another method or **Off**. The log has the details (see [[Sending Your Log for Support]]).
> **Tip:** No noise reduction removes other people talking or voices from speakers well. Headphones and a microphone close to your mouth help most. See [[Tips for Reliable Recognition]].
)HELP", nullptr },

	{ 1, L"Spoken Names", LR"HELP(
Open it with **Settings > Spoken Names...**. It lists the scenes in OBS as a tree, with a box for the names you say for each scene and for each source in it. OBS-Talk must be connected to OBS to list them.
## Scenes and their sources
- Each scene has an arrow next to it. Click the arrow (or double-click the scene's name) to show its sources below it; click again to hide them. With the keyboard, Tab to the arrow and press Space.
- Each source has its own box, indented under its scene. A group is shown as "Name (group)" with its sources indented below it. Scenes placed inside another scene are not repeated as sources.
- A source in several scenes has the same spoken names everywhere: typing in one of its boxes changes the others too.
- Scene names are used to switch scenes ("OBS switch to intro"). Source names are used to mute and unmute audio ("OBS mute voice"), to enable and disable sources ("OBS hide camera"), to play and stop media ("OBS play intro") and to change video settings ("OBS increase brightness of camera"). See [[Scene Commands]], [[Audio Commands]], [[Source Commands]], [[Media Commands]] and [[Video Commands]].

## Typing names
- Type one or more **Spoken names (separate with commas)**, for example `game, gameplay`.
- Use short, plain words that are easy to say and sound different from each other.
- A name can belong to only one scene and to only one source (a scene and a source may share one). **Save** tells you about a name used twice so you can change it, and shows the box.
- Leave a box empty to use the OBS name.
- Click **Refresh** after you add or rename scenes or sources in OBS while the window is open. The list also updates by itself when OBS reports a change.
- Click **Save** to keep the changes. They work at once. Closing the window with unsaved changes asks whether to save them.
Names stay with their scene or source even if you rename it in OBS. Names of scenes and sources that are not in OBS right now (for example, in another scene collection) are kept for when they come back.
See also [[Switching Scenes by Voice]], [[Muting Audio by Voice]], [[Showing and Hiding Sources by Voice]], [[Playing Videos and Sounds by Voice]] and [[Adjusting Video by Voice]].
)HELP", nullptr },

	{ 1, L"Status Window", LR"HELP(
Open it with **View > Show Status**. It stays on top of other windows, so you can watch it while you use OBS. It is the quickest way to see why a command did not work.
## OBS
- **Connection**, **Status**: the connection to OBS.
- **Recording**, **Streaming**: the state OBS reports.
- **Studio mode**: whether OBS is in studio mode (see [[Studio Mode Commands]]).
- **Last request**, **Last error**: the last request sent to OBS and the last error OBS returned.
- **Stop confirmation**: the last "Are you sure?" question before stopping recording or streaming and your answer (see [[Confirming a Stop]]).
## Speech
- **Recognizer**, **Microphone**: whether speech recognition is running and which microphone it uses. **Listening without noise reduction** means the selected noise reduction could not start; the reason follows in brackets.
- **Noise reduction**: the noise reduction and strength chosen in [[Microphone]]. See [[Noise Reduction]].
- **Command phrases**: how many phrases the recognizer listens for.
- **Last heard**: exactly what Windows heard last, including speech that was ignored.
- **Last command**: the last phrase passed to the rules.
## Scenes
- **OBS scenes**, **Current scene**, **Spoken names**, **Switch by name**: the scenes read from OBS and the names you can say.
- **OBS sources**: how many sources were found in the scenes, as listed in [[Spoken Names]].
## Audio
- **Sources**: the audio sources of the current scene and the global audio devices, with "(muted)" after the muted ones. See [[Audio Commands]].
- **Mute by name**: how many spoken source names the mute and unmute commands listen for.
## Sources
- **In current scene**: the sources of the current scene and of its groups, with "(disabled)" after the disabled ones. See [[Source Commands]].
- **Enable by name**: how many spoken source names the enable and disable commands listen for.
## Media
- **Sources**: the media sources of the current scene (videos, sounds, slide shows), each with its state: playing, paused, stopped, ended, opening, buffering, error or none (not started yet). See [[Media Commands]].
- **Play by name**: how many spoken source names the play, pause, stop and restart commands listen for.
## Video
- **Sources**: the sources with video in the current scene, each with where its settings are changed (camera or filters) and how many settings it has. See [[Video Commands]].
- **Adjust by name**: how many spoken source names the increase, decrease and reset commands listen for.
- **Last adjustment**: the last setting changed and its new value, or why it could not be changed.
## Browser
- **State**: whether the OBS-Talk browser is open (and in which scene and size, when OBS-Talk opened it), closed or unknown. See [[Browser Commands]].
- **Last action**: the last open or close of the browser and its result, or why it could not be done.
## Toast
- **Command toasts**, **Last toast**: whether toasts are on and the last one shown.
## CLIPS
- **Engine**, **Rules file**, **Load error**: the rules engine and whether the rules file loaded.
- **Last input**, **Last output**, **Last run**: the last fact given to the rules, the last `printout` text and the last time the rules ran.
## Activity and facts
- The **Activity** list shows recent events with the time (up to 500). **Clear Activity** empties it.
- The facts list shows the rules engine's working memory, refreshed every second.
)HELP", nullptr },

	{ 1, L"Command Toasts", LR"HELP(
A toast is a short confirmation in the middle of the screen, such as **Recording Started**, **Stream Stopped**, **Scene: Game**, **Muted: Mic/Aux**, **Source Disabled** or **Playing: Intro Video**, with a short sound. Turn toasts on or off with **View > Toast Successful Commands**.
- A toast appears only after OBS reports that a request from the rules worked, so it confirms the command really happened.
- It disappears after about two seconds. Click it to close it sooner.
- Requests without their own text show the request name in words, for example **Pause Record**.
> **Note:** If OBS captures your whole display, toasts are recorded and streamed too. Turn them off or capture a window instead. See [[Toasts Do Not Appear]] if they do not show.
)HELP", nullptr },

	{ 1, L"The Help Window", LR"HELP(
- The list on the left shows the topics. Click one to read it.
- Type in **Search help** to list only the topics that contain all of your words. Matches are highlighted. Press **Enter** or **F3** for the next match and **Shift+Enter** or **Shift+F3** for the previous one; at the last match it moves on to the next topic. **Esc** clears the search.
- Blue underlined text is a link to another topic or a web page.
- **Back** and **Forward** (or **Alt+Left** and **Alt+Right**, or **Backspace** for Back) move through the topics you have read.
- **Ctrl+F** jumps to the search box. **Esc** closes the window when the search box is empty.
- Some topics, such as [[Your Speech Commands Right Now]] and [[The Wake Word]], are read from OBS-Talk each time they are shown, so they always match your rules.
- Press **F1** in any OBS-Talk window to open the topic for that window.
)HELP", nullptr },
	{ 0, L"CLIPS Rules", LR"HELP(
What OBS-Talk does with what you say is decided by rules written for **CLIPS**, a rules engine. All rules, including the built-in commands, are in one text file that you can change. You do not need to be a programmer to add a phrase or a simple command.
- [[CLIPS Rules Window]]: edit, check, save and back up the rules.
- [[Searching the Rules]]: find text in the rules.
- [[CLIPS Console]]: type CLIPS commands and test rules.
- [[Writing Rules]]: the basics of the CLIPS language as OBS-Talk uses it.
- [[Facts and Functions Reference]]: the facts OBS-Talk adds and the functions rules can call.
- [[Default Rules and Updates]]: how updates add new built-in rules without losing your changes.
- [[Using an AI Assistant to Write Rules]]: let an AI chat write a rule for you.
CLIPS documentation and examples: https://www.clipsrules.net
)HELP", nullptr },

	{ 1, L"CLIPS Rules Window", LR"HELP(
Open it with **Settings > CLIPS Rules...** in the main window. The editor at the top holds the text of your rules file; the live view below shows what the rules engine is doing.
## Editing and applying
- **Check Rules** checks the editor text for errors without changing anything. It says **The rules are valid.** or shows the first error with its line.
- **Save & Apply** saves the editor text to the rules file and loads it into the engine. If the rules have an error, nothing is saved or changed (**Not saved: the rules have errors.**) and the rules you had before keep working.
- **Reload From File** replaces the editor text with the saved file, throwing away unsaved edits.
- A `*` in the title means there are unsaved changes. Closing the window with unsaved changes asks **Save changes to the CLIPS rules?**.
## Default rules
- **Restore Defaults** replaces the editor text with the original default rules. Nothing is saved until you choose **Save & Apply**; your own rules are lost when you do, so export them first.
- **Merge Defaults** adds any default rules missing from your file and keeps everything you already have. It saves and applies at once. See [[Default Rules and Updates]].
## Files
- **Open Rules Folder** opens `%APPDATA%\OBS-Talk` in File Explorer.
- **Import Rules File...** replaces the editor text with a file you choose (not saved until **Save & Apply**).
- **Export Rules File...** saves the editor text to a file you choose.
- **Merge Rules From File...** adds the constructs from another file, skipping any whose name you already have and any with errors, and tells you what was skipped.
See [[Backing Up and Sharing Rules]].
## Tools
- **CLIPS Console...** opens the [[CLIPS Console]].
- **Search...** (**Ctrl+F**) finds text in the editor. See [[Searching the Rules]].
## Live view
The live view shows a summary of the engine, the current facts and the last 50 messages: phrases heard, commands, `printout` output and errors. **Pause Live View** freezes it so you can read or copy it; **Resume Live View** starts it again.
If the saved rules fail to load (for example after you edit the file in another editor), the status shows **Active rules have an error:** and the error. See [[Rules Have Errors]].
)HELP", nullptr },

	{ 1, L"Searching the Rules", LR"HELP(
Press **Ctrl+F** or click **Search...** in the [[CLIPS Rules Window]].
- Type the text to find. **Enter** or **F3** finds the next match, **Shift+Enter** or **Shift+F3** the previous one. **Next** and **Prev** do the same.
- **In:** limits where to look:
  - **All text**: everything.
  - **Rule names (defrule)**, **Template names**, **Function names**, **Fact set names**: only the names of those constructs.
  - **Comments**: only text after `;`.
  - **Strings**: only text in double quotes, such as phrases.
  - **Code (no comments)**: everything except comments.
- **Match case** and **Whole word** narrow the search. **Wrap around** continues from the top after the last match.
- **Count** tells you how many matches there are.
- **Esc** or **Close** closes the search.
> **Tip:** Search **Strings** for a phrase such as `go live` to find which command it belongs to.
)HELP", nullptr },

	{ 1, L"CLIPS Console", LR"HELP(
Open it with **CLIPS Console...** in the [[CLIPS Rules Window]]. It talks directly to the running rules engine, the same one that handles your speech.
- Type a CLIPS command and press **Enter** (or click **Run**). The result and any output appear above.
- **Up** and **Down** go through the commands you typed before (the last 50 are remembered, even after restarting).
- **Clear** empties the output.
- **Live** runs the last command again every second, so `(facts)` or `(agenda)` keeps itself up to date.
## Useful commands

	(facts)                     list the facts in working memory
	(rules)                     list the rule names
	(ppdefrule start-recording) show one rule
	(agenda)                    rules ready to fire
	(matches start-recording)   what a rule is waiting for
	(list-deftemplates)         list the fact templates
	(assert (speech-heard "start recording"))   pretend you said it
	(run)                       fire the rules
	(reset)                     start over from the rules file's facts
	(+ 2 3)                     any expression

> **Note:** Rules you type here with `defrule` work only until the rules are loaded again (Save & Apply or restarting OBS-Talk). Put lasting rules in the rules file. `(exit)` is disabled.
> **Careful:** `(reset)` removes the facts about OBS and your scenes until OBS-Talk adds them again (when OBS reports a change or reconnects). Use it only for testing.
See [[Testing Rules Without Speaking]].
)HELP", nullptr },
	{ 1, L"Writing Rules", LR"HELP(
The rules file is made of **constructs**, each in parentheses. Text after a `;` is a comment.
- **deffacts**: a named set of facts added whenever the rules load, such as the phrase table.
- **defrule**: a rule. When facts matching everything before `=>` exist, the actions after `=>` run.
- **deftemplate**: describes a fact with named fields (slots), such as `speech-command`.
- **deffunction**: a function you can call from rules.
## Facts
- An ordered fact is a list of values: `(obs-recording on)`, `(command start-recording)`.
- A template fact has named slots: `(speech-command (phrase "go live") (command start-streaming))`.
## A rule, line by line

	(defrule my-say-hello "Prints a greeting and removes the trigger fact."
	   ?f <- (hello ?who)          ; waits for a fact like (hello world); ?f is the fact, ?who the word
	   (not (obs-recording on))    ; ...but only while OBS is not recording
	   =>
	   (retract ?f)                ; remove the trigger so the rule does not fire again
	   (printout t "Hello, " ?who "!" crlf))

Test it in the [[CLIPS Console]] with `(assert (hello world))` then `(run)`.
## Things to know
- The whole file loads as one unit. If any construct has an error, nothing is applied and the rules you had before keep working. **Check Rules** finds errors before you save.
- Every construct name must be unique. Start your own names with `my-`.
- Define a deftemplate before any rule or deffacts that uses it.
- After loading, OBS-Talk runs `(reset)`, which adds every deffacts. CLIPS 6.4 has no `(initial-fact)`, so do not match on it.
- Rules fire whenever OBS-Talk adds a fact (for example when you speak or OBS changes state), or when you type `(run)` in the console.
- Avoid endless loops: a rule that adds a fact it also matches fires again and again. Retract the trigger fact or add a `(not ...)` guard.
- `(declare (salience 10))` makes a rule fire before others; higher fires first. The default rules use salience 10 and 9 to turn phrases into commands and -10 to clean up unhandled facts.
- `(printout t ...)` text appears as **Output:** in the live view, the Status window and the log. `(exit)` is disabled.
- Use only plain ASCII characters, and balance every parenthesis and quote.
See [[Facts and Functions Reference]] for what OBS-Talk provides, and the CLIPS manuals at https://www.clipsrules.net for the full language.
)HELP", nullptr },

	{ 1, L"Facts and Functions Reference", LR"HELP(
## Facts OBS-Talk adds
- `(speech-heard "words")`: each phrase heard after the wake word, without it. Lowercase letters, digits and apostrophes, single spaces: "OBS, Start Recording!" becomes "start recording".
- `(obs-recording on)` or `(obs-recording off)`: the recording state. Absent while not connected.
- `(obs-streaming on)` or `(obs-streaming off)`: the streaming state. Absent while not connected.
- `(obs-studio-mode on)` or `(obs-studio-mode off)`: whether OBS is in studio mode. Absent while not connected. See [[Studio Mode Commands]].
- `(obs-current-scene "Scene")`: the scene OBS is showing. Absent while not connected.
- `(obs-scene "Scene" "spoken name")`: one fact for each spoken name of each scene (see [[Spoken Names]]), written like speech-heard.
- `(obs-audio-source "Source" "spoken name")`: one fact for each spoken name of each audio source in the current scene and each global audio device (see [[Audio Commands]] and [[Spoken Names]]). Absent while not connected.
- `(obs-audio-mute "Source" on)` or `(obs-audio-mute "Source" off)`: whether that audio source is muted. Absent while not connected.
- `(obs-scene-item "Scene or group" 3 "Source" on)`: one fact for each source and group in the current scene and each source in its groups, with the scene (or group) it is in, its scene item id and whether it is enabled (`on`) or disabled (`off`). Absent while not connected.
- `(obs-scene-source "Source" "spoken name")`: one fact for each spoken name of each of those sources (see [[Source Commands]] and [[Spoken Names]]). Absent while not connected.
- `(obs-media-source "Source" "spoken name")`: one fact for each spoken name of each media source (an input OBS can play, such as a Media Source, VLC Video Source or Image Slide Show) in the current scene (see [[Media Commands]] and [[Spoken Names]]). Absent while not connected.
- `(obs-media-state "Source" playing)`: the state of that media source: `playing`, `paused`, `stopped`, `ended`, `opening`, `buffering`, `error` or `none`. Absent while not connected.
- `(obs-video-source "Source" "spoken name")`: one fact for each spoken name of each source with video (camera, video file, picture, browser source, capture, ...) in the current scene (see [[Video Commands]] and [[Spoken Names]]). Absent while not connected.
- `(obs-video-control "Source" brightness hardware)`: one fact for each setting OBS-Talk can change on that source, with `hardware` when the camera itself has it and `filter` when an OBS-Talk filter is used. Settings: `brightness`, `contrast`, `hue`, `saturation`, `sharpness`, `gamma`, `white-balance`, `backlight-compensation`, `gain`, `exposure`, `focus`, `zoom`, `pan`, `tilt`, `roll`, `iris`, `opacity`. Absent while not connected.
## Facts and templates in the default rules
- `(speech-command (phrase "words") (command name))`: the phrase table. The recognizer listens for every phrase.
- `(command name)`: added by `speech-to-command` when a phrase is heard. The rule for that command must retract it; otherwise `command-not-handled` removes it and prints "No rule handles the command name".
- `(scene-switch-prefix "switch to")`: the words said before a scene name.
- `(scene-switch-phrase (phrase "switch to game") (scene "Game"))`: made by `make-scene-switch-phrases` for every prefix and spoken name, and listened for by the recognizer.
- `(switch-scene "Scene")`: assert it to switch OBS to that scene.
- `(audio-mute-wording mute "turn off the" "audio")`: the words said before and after an audio source's spoken name to mute (or `unmute`) it; `""` for none.
- `(audio-mute-phrase (phrase "mute mic") (source "Mic/Aux") (action mute))`: made by `make-audio-mute-phrases` for every wording and spoken source name, and listened for by the recognizer.
- `(mute-audio "Source")`, `(unmute-audio "Source")`: assert one to mute or unmute that OBS audio source.
- `(source-enable-wording disable "hide the" "")`: the words said before and after a source's spoken name to disable (or `enable`) it; `""` for none.
- `(source-enable-phrase (phrase "hide camera") (source "Camera") (action disable))`: made by `make-source-enable-phrases` for every wording and spoken source name, and listened for by the recognizer.
- `(enable-source "Source")`, `(disable-source "Source")`: assert one to enable (show) or disable (hide) that source in the current scene.
- `(media-control-wording play "start playing the" "")`: the words said before and after a media source's spoken name to `play`, `pause`, `stop` or `restart` it; `""` for none.
- `(media-control-phrase (phrase "play intro video") (source "Intro Video") (action play))`: made by `make-media-control-phrases` for every wording and spoken media source name, and listened for by the recognizer.
- `(play-media "Source")`, `(pause-media "Source")`, `(stop-media "Source")`, `(restart-media "Source")`: assert one to play (resume when paused, otherwise from the beginning), pause, stop or restart that media source.
- `(video-setting-name white-balance "color temperature")`: the words said for a video setting.
- `(video-adjust-wording increase setting-first "turn up the" "of" "")`: the words said around a setting and a spoken video source name to `increase`, `decrease` or `reset` the setting: `setting-first` is said as before SETTING between NAME after, `source-first` as before NAME between SETTING after; `""` for none.
- `(video-reset-wording "reset" "to defaults")`: the words said before and after a spoken video source name to reset all its video settings.
- `(video-adjust-phrase (phrase "increase brightness of camera") (source "Camera") (setting brightness) (action increase))`: made by `make-video-adjust-phrases` and `make-video-reset-phrases` (with setting `all`) for every wording, setting and spoken video source name, and listened for by the recognizer.
- `(adjust-video "Source" brightness increase)`: assert it to increase, decrease or reset a video setting of that source (`all` with `reset` resets every setting).
## Functions
- `(obs-request "RequestType")` sends an obs-websocket request, such as `"StartRecord"`. Returns TRUE when it was sent and FALSE when OBS is not connected.
- `(obs-request "RequestType" "json")` sends a request with data, written as a JSON string. For example:

	(obs-request "SetCurrentProgramScene" "{\"sceneName\":\"Game\"}")

- `(obs-json-string ?text)` (in the default rules) returns `?text` as a JSON string in double quotes, with quotes and backslashes escaped, for building request data from a variable.
- `(obs-media-action-json ?source "PLAY")` (in the default rules) returns the data of a `TriggerMediaInputAction` request for that media source and action: `PLAY`, `PAUSE`, `STOP`, `RESTART`, `NEXT` or `PREVIOUS` (next and previous file of a VLC playlist or slide show). For example: `(obs-request "TriggerMediaInputAction" (obs-media-action-json "Slides" "NEXT"))`.
- `(video-adjust "Source" brightness increase)` changes a video setting of a source of the current scene: `increase` or `decrease` by 5% of its full range, or `reset` to its default (setting `all` with `reset` resets every setting). Cameras are changed in the camera, other sources with the OBS-Talk filters. Returns TRUE when the change was started and FALSE when OBS is not connected or the source does not have that setting; the result shows in the **Video > Last adjustment** row of the [[Status Window]]. See [[Video Commands]].
- `(app-action "show-main-window")` restores the OBS-Talk main window, brings it to the front and gives it the keyboard focus. Returns TRUE when OBS-Talk accepted the action and FALSE for an unknown action. See [[Window Commands]].
- `(app-action "open-browser")` adds the browser source **OBS-Talk Browser** (Google, the size of the canvas) to the current scene on top and opens its **Interact** window; when it is already open, it only shows that window again. `(app-action "close-browser")` removes it from OBS. Both return TRUE when started and FALSE when OBS is not connected or an open or close is still in progress; the result shows in the **Browser** rows of the [[Status Window]]. See [[Browser Commands]].
The requests and their data are listed in the obs-websocket protocol: https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md
## Built-in rules
- Speech: `speech-to-command`, `speech-not-a-command`, `command-not-handled`.
- Recording: `start-recording`, `start-recording-already-on`, `stop-recording`, `stop-recording-already-off`, `toggle-recording`.
- Streaming: `start-streaming`, `start-streaming-already-on`, `stop-streaming`, `stop-streaming-already-off`, `toggle-streaming`.
- Scenes: `make-scene-switch-phrases`, `speech-to-scene-switch`, `switch-scene`, `switch-scene-already-current`.
- Audio: `make-audio-mute-phrases`, `speech-to-audio-mute`, `speech-to-audio-unmute`, `audio-mute-source-not-found`, `mute-audio`, `mute-audio-already-muted`, `unmute-audio`, `unmute-audio-already-unmuted` (wordings in the deffacts `audio-mute-wordings`, function `audio-mute-phrase-text`).
- Sources: `make-source-enable-phrases`, `speech-to-source-enable`, `speech-to-source-disable`, `source-enable-source-not-found`, `enable-source-item`, `enable-source`, `enable-source-already-enabled`, `enable-source-not-in-scene`, `disable-source-item`, `disable-source`, `disable-source-already-disabled`, `disable-source-not-in-scene` (wordings in the deffacts `source-enable-wordings`).
- Media: `make-media-control-phrases`, `speech-to-media-control`, `media-control-source-not-found`, `play-media-resume`, `play-media`, `play-media-already-playing`, `pause-media`, `pause-media-already-paused`, `pause-media-not-playing`, `stop-media`, `stop-media-not-playing`, `restart-media`, `stop-all-media-item`, `stop-all-media`, `stop-all-media-nothing-playing`, `pause-all-media-item`, `pause-all-media`, `pause-all-media-nothing-playing` (wordings in the deffacts `media-control-wordings`, phrases in `media-speech-commands`, function `obs-media-action-json`).
- Video: `make-video-adjust-phrases`, `make-video-reset-phrases`, `speech-to-video-adjust`, `video-adjust-source-not-found`, `adjust-video` (setting words in the deffacts `video-setting-names`, wordings in `video-adjust-wordings` and `video-reset-wordings`, functions `obs-join-words`, `video-adjust-words-p` and `video-setting-label`).



- Browser: `open-browser`, `close-browser` (phrases in the deffacts `browser-speech-commands`).
- Window: `talk` (phrases in the deffacts `window-speech-commands`).
)HELP", nullptr },

	{ 1, L"Default Rules and Updates", LR"HELP(
The default rules are the built-in commands: the phrase tables and the rules for recording, streaming, scenes, audio, sources, media, video settings and the window. They live in your rules file like your own rules, so you can change them.
## When OBS-Talk is updated
- When a new version brings changed default rules, OBS-Talk merges them into your rules file the next time it starts. It adds only constructs whose **name** is not in your file yet, so your own rules and your changes to default rules are kept.
- If your rules file has an error at that moment, the merge waits until the file loads again.
- Because the merge goes by name, a default rule you deleted completely comes back with the next update. To turn off a single phrase, comment it out with `;` instead of deleting its whole deffacts.
- Improvements to a default rule that you have changed are not merged in. Compare with **Restore Defaults** (then **Reload From File** to return to your text without saving) if you want to copy them by hand.
## Merge and restore by hand
- **Merge Defaults** in the [[CLIPS Rules Window]] adds missing default rules now, keeping everything you have. It saves and applies at once.
- **Restore Defaults** replaces the whole editor text with the defaults. Nothing changes until you click **Save & Apply**. Your own rules are lost when you do, so use **Export Rules File...** first.
)HELP", nullptr },

	{ 1, L"Using an AI Assistant to Write Rules", LR"HELP(
The top of your rules file contains **INSTRUCTIONS FOR AN AI ASSISTANT**: a short description of OBS-Talk, the facts and functions, and how the answer must look. An AI chat assistant that reads them can write working rules for you.
1. Open **Settings > CLIPS Rules...**, click in the editor and press **Ctrl+A**, then **Ctrl+C** to copy the whole file.
2. In the AI chat, paste it and ask for what you want, for example: "Add a speech command that pauses the recording when I say pause recording, and resumes it when I say resume recording."
3. Paste the answer at the end of the rules in the editor.
4. Click **Check Rules**. If there is an error, paste the error message into the chat and ask for a fix.
5. Click **Save & Apply** and try the new phrase.
> **Tip:** Tell the AI the exact names of your OBS scenes, sources and inputs (as shown in OBS), because requests use them.
> **Note:** Read what you paste. Rules can send any request to OBS, such as stopping the stream.
)HELP", nullptr },
	{ 0, L"Connecting to OBS", LR"HELP(
OBS-Talk controls OBS through **obs-websocket**, the remote control server built into OBS Studio 28 and later. OBS-Talk sets it up and connects by itself; there is nothing to enter.
- [[Automatic Connection]]: what OBS-Talk does when it starts.
- [[Connection Messages]]: what each message in the status bar means.
- [[Cannot Connect to OBS]]: what to do when it does not connect.
)HELP", nullptr },

	{ 1, L"Automatic Connection", LR"HELP(
When OBS-Talk starts:
1. It turns on the OBS WebSocket server in the OBS settings file (`%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json`): enabled, port 4455, with a password of its own.
2. If OBS is not running, it checks for OBS-Talk updates first and then starts OBS.
3. It connects to OBS on this computer (127.0.0.1, port 4455) and keeps trying until OBS accepts.
4. Once connected, it reads the recording and streaming state, the current scene and the scene list, and keeps them up to date.
If the connection drops, OBS-Talk keeps trying to connect again. Once it has connected, closing OBS also closes OBS-Talk.
> **Note:** OBS reads its WebSocket settings only when it starts. If OBS was already running when OBS-Talk changed them, close and reopen OBS once.
> **Note:** Changing the WebSocket port or password in OBS (**Tools > WebSocket Server Settings**) does not help: OBS-Talk sets them again the next time it starts.
)HELP", nullptr },

	{ 1, L"Connection Messages", LR"HELP(
These appear in the status bar of the [[Main Window]] and in the [[Status Window]].
- **Applying the OBS WebSocket settings...**: OBS-Talk is writing the server settings into OBS's settings file.
- **Checking for OBS-Talk updates before starting OBS...**: see [[Updates]].
- **OBS is not running. Waiting for OBS to start...** and **Starting OBS...**: OBS-Talk is starting OBS or waiting for you to start it.
- **Connecting to OBS at 127.0.0.1:4455...**: trying to connect.
- **Waiting for OBS to accept connections...**: OBS is running but its WebSocket server is not answering yet, for example while OBS is still starting. OBS-Talk keeps trying.
- **Connected to OBS at 127.0.0.1:4455**: ready for commands.
- **Close and reopen OBS so it loads OBS-Talk's WebSocket settings.**: OBS was running before OBS-Talk turned on its server. Close and reopen OBS.
- **OBS rejected the password. Close and reopen OBS...**: OBS is still using older settings. Close and reopen OBS.
- **Cannot connect to OBS:** followed by a reason: see [[Cannot Connect to OBS]].
- **Could not start OBS. Start OBS and OBS-Talk will connect automatically.**: OBS-Talk could not find or start OBS. Start it yourself.
- **OBS closed. Closing OBS-Talk...**: OBS-Talk exits together with OBS.
)HELP", nullptr },

	{ 0, L"Installing and Updating", LR"HELP(
- [[Installer]]: installing OBS-Talk and its options.
- [[Updates]]: how OBS-Talk keeps itself up to date.
- [[Uninstalling]]: removing OBS-Talk.
)HELP", nullptr },

	{ 1, L"Installer", LR"HELP(
The installer installs OBS-Talk for your Windows user only, so it does not need administrator rights. You can choose:
- a desktop shortcut,
- a Start menu shortcut,
- starting OBS-Talk when you sign in to Windows,
- running OBS-Talk as soon as the installer finishes (**Run OBS-Talk now**).
OBS-Talk is provided "as is", without warranty of any kind. By installing it you accept the MIT License (see [[Open-Source Software]]).
OBS-Talk needs OBS Studio 28 or later (https://obsproject.com) and Windows speech recognition, which is part of Windows.
)HELP", nullptr },

	{ 1, L"Updates", LR"HELP(
- Each time OBS-Talk starts, it checks GitHub for a newer version. If there is one, it installs it without asking.
- **Help > Check for Updates...** checks now and always tells you the result, even when you already have the latest version.
- While updating, a window in the middle of the screen shows **Updating OBS-Talk to version ...** and the old and new version numbers. It waits 2 seconds so you can read it, then downloads the update (about a second), checks that the download is complete and unchanged, replaces itself and starts again. **Cancel** stops it before it is installed. If OBS-Talk is installed in a folder you cannot write to, Windows asks for permission.
- The main window shows the version you are running and the date it was last updated.
- Your rules, settings and logs are kept. New default rules are merged into your rules file; see [[Default Rules and Updates]].
Release notes and downloads: https://github.com/clharrysmith611/OBS-Talk/releases
)HELP", nullptr },

	{ 1, L"Uninstalling", LR"HELP(
Uninstall OBS-Talk from **Windows Settings > Apps > Installed apps**, or with the **Uninstall** button in the installer.
Tick **Also delete my OBS-Talk settings, rules and logs** to remove the `%APPDATA%\OBS-Talk` folder too. Leave it unticked to keep your rules for a later install; back them up with **Export Rules File...** to be safe.
The OBS WebSocket settings in OBS are left as they are. You can change them in OBS with **Tools > WebSocket Server Settings**.
)HELP", nullptr },

	{ 0, L"Files and Settings", LR"HELP(
OBS-Talk keeps everything in one folder: `%APPDATA%\OBS-Talk` (type it in the File Explorer address bar, or use **Open Rules Folder** in the CLIPS Rules window).
- **OBS-Talk Rules.clp**: your CLIPS rules, including the default commands. Edit it in the [[CLIPS Rules Window]]. If you edit it in another editor, use **Reload From File** and **Save & Apply** (or restart OBS-Talk) to load it.
- **Settings.json**: the microphone and its noise reduction, the spoken scene names and the toast setting.
- **ClipsRules.json**: the size and position of the CLIPS Rules window, the CLIPS Console history and which default rules have been merged.
- **OBS-Talk.log**: the log. Entries older than 28 days are removed. **Help > Copy Log to Clipboard** copies the most recent part. It never contains passwords.
OBS-Talk also writes the WebSocket server settings of OBS in `%APPDATA%\obs-studio\plugin_config\obs-websocket\config.json`. See [[Automatic Connection]].
> **Tip:** To take your commands to another computer, use **Export Rules File...** here and **Import Rules File...** (or **Merge Rules From File...**) there. Choose the microphone and name the scenes again on the new computer, because they belong to that computer's devices and OBS scenes.
)HELP", nullptr },
	{ 0, L"Troubleshooting", LR"HELP(
Start with **View > Show Status**: the [[Status Window]] shows what OBS-Talk heard, what the rules did and what OBS answered. Then pick the problem:
- [[OBS-Talk Does Not Hear Me]]
- [[A Command Is Heard but Nothing Happens]]
- [[Cannot Connect to OBS]]
- [[Rules Have Errors]]
- [[Toasts Do Not Appear]]
Still stuck? See [[Sending Your Log for Support]].
)HELP", nullptr },

	{ 1, L"OBS-Talk Does Not Hear Me", LR"HELP(
1. Open **Settings > Microphone...** and speak. If the **Input level** meter does not move, choose the microphone you are speaking into, check that it is not muted in Windows or on the device, and click **Save**. See [[Microphone]].
2. Open the [[Status Window]] and check **Speech > Recognizer**. If it shows an error, Windows speech recognition could not start; check that a speech language is installed in **Windows Settings > Time & language > Speech**.
3. Say a command and watch **Speech > Last heard**:
  - Nothing changes: the microphone or speech recognition is not working (steps 1 and 2).
  - It shows your words but they are listed as ignored in the log: you did not start with the wake word, or it was heard as something else. Say "OBS" clearly first. See [[The Wake Word]].
  - It shows different words: speak more clearly, move closer to the microphone, or add that wording as a phrase. See [[Tips for Reliable Recognition]].
  - It works in a quiet room but not with background noise: choose a **Noise reduction** in [[Microphone]] (see [[Noise Reduction]]). If it got worse after choosing one, use a lighter **Strength**, another method or **Off**.
4. Check that the phrase is in [[Your Speech Commands Right Now]]. Only exact phrases work.
)HELP", nullptr },

	{ 1, L"A Command Is Heard but Nothing Happens", LR"HELP(
Look at the Activity list in the [[Status Window]] or the live view of the [[CLIPS Rules Window]] right after you speak:
- **Cannot ... not connected to OBS**: OBS-Talk is not connected. See [[Cannot Connect to OBS]].
- **OBS is already recording**, **OBS is not streaming**, **OBS is already showing scene ...**, **... is already muted**, **... is not muted**, **... is already enabled**, **... is already disabled**: OBS is already in that state, so nothing was sent.
- **No audio source in the current scene matches ...**: the name after mute or unmute is not an audio source of the scene OBS is showing. See [[Audio Commands]].
- **No source in the current scene matches ...**, **Cannot enable ...: it is not a source in the current scene**: the name after enable, disable, unhide or hide is not a source of the scene OBS is showing. See [[Source Commands]].
- **No media source in the current scene matches ...**, **... is not playing**, **No media is playing in the current scene**: the name after play, pause, resume or restart is not a media source of the scene OBS is showing, or it is not playing. See [[Media Commands]].
- **No video source and setting in the current scene matches ...**, **... has no ... setting**, **... is already at its maximum**: the words do not name a setting and a video source of the scene OBS is showing, the camera does not have that setting, or it cannot go further. See [[Video Commands]].
- **No rule handles the command ...**: the phrase exists but no rule acts on its command. Check the rule's name and the command name in the phrase (see [[Adding Your Own Voice Command]]).
- No **Speech command** line at all: the phrase did not match. Compare **Speech > Last heard** with [[Your Speech Commands Right Now]].
- The request was sent, but **OBS > Last error** shows an error: OBS refused the request, for example because there is no stream key or the scene no longer exists. The error says why.
- **Active rules have an error** in the CLIPS Rules window, or **Load error** in the Status window: see [[Rules Have Errors]].
)HELP", nullptr },

	{ 1, L"Cannot Connect to OBS", LR"HELP(
- Make sure OBS Studio 28 or later is installed and running.
- Close OBS completely and open it again, so it loads the WebSocket settings OBS-Talk wrote. This fixes **Close and reopen OBS...** and **OBS rejected the password...**.
- If another program uses port 4455, OBS cannot start its WebSocket server. Close that program and restart OBS.
- Firewall or security software can block connections even on the same computer. Allow OBS and OBS-Talk.
- If you use more than one copy or profile of OBS (for example a portable OBS), OBS-Talk sets up the one that uses `%APPDATA%\obs-studio`.
- The status bar message says what is wrong; see [[Connection Messages]]. The log has the details; see [[Sending Your Log for Support]].
)HELP", nullptr },

	{ 1, L"Rules Have Errors", LR"HELP(
If the rules file has an error, OBS-Talk keeps using the rules that last loaded without errors. When OBS-Talk starts with a broken rules file, no rules are loaded, so no voice commands work until you fix it.
1. Open **Settings > CLIPS Rules...**. The status shows **Active rules have an error:** with the message.
2. Click **Check Rules**. The error message names the construct and usually the line.
3. Common causes: a missing or extra `)`, a missing `"`, a name used twice, a deftemplate used before it is defined, or non-ASCII characters such as curly quotes pasted from a web page or a chat.
4. Fix it, click **Check Rules** again until it says **The rules are valid.**, then click **Save & Apply**.
If you cannot find the problem, **Export Rules File...** to keep a copy, then **Restore Defaults** and **Save & Apply** to start again, and add your own rules back one at a time.
)HELP", nullptr },

	{ 1, L"Toasts Do Not Appear", LR"HELP(
- Check that **View > Toast Successful Commands** has a check mark.
- Toasts appear only when OBS reports that a request from the rules worked. Commands that send nothing (for example **OBS is already recording**) and the **Start Recording** / **Stop Recording** button show no toast.
- A full-screen game may cover the toast. Try borderless windowed mode in the game.
- The Status window shows **Toast > Last toast**, so you can see whether OBS-Talk tried to show one.
)HELP", nullptr },
	{ 0, L"Keyboard Shortcuts", LR"HELP(
## Everywhere in OBS-Talk
- **F1**: open the help topic for the window you are in.
## Main window
- **Alt+?** or **Alt+/**: About OBS-Talk.
- **Alt** plus the underlined letter opens a menu, for example **Alt+S** for Settings.
## CLIPS Rules window
- **Ctrl+F**: open the search.
- **F3** / **Shift+F3**: next / previous match.
- In the search box: **Enter** / **Shift+Enter** for next / previous, **Esc** to close it.
## CLIPS Console
- **Enter**: run the command.
- **Up** / **Down**: earlier / later commands.
## Help window
- **Ctrl+F**: search box. **Enter** or **F3**: next match. **Shift+Enter** or **Shift+F3**: previous match.
- **Alt+Left** or **Backspace**: back. **Alt+Right**: forward.
- **Esc**: clear the search, or close the help when the search is empty.
- **Tab**: move between the search box, the topic list, the text and the buttons.
)HELP", nullptr },

	{ 0, L"Open-Source Software", LR"HELP(
OBS-Talk is free software by **Harry Smith** (**ZenPop**, https://youtube.com/zenpop1), released under the MIT License below. You may use, copy, change and share it, at your own risk, as long as you keep the copyright notices and licenses on this page.
Source code and releases: https://github.com/clharrysmith611/OBS-Talk
OBS-Talk includes these open-source libraries:
- **CLIPS** 6.4.2, the rules engine (see [[CLIPS Rules]]), https://www.clipsrules.net, MIT No Attribution license.
- **nlohmann/json** 3.12.0, for reading and writing JSON, https://github.com/nlohmann/json, MIT License.
- **RNNoise** 0.1.1, https://github.com/xiph/rnnoise, and **SpeexDSP** 1.2.1, https://github.com/xiph/speexdsp, for the noise reduction (see [[Noise Reduction]]), BSD 3-clause license.
## OBS-Talk
Copyright (c) 2026 Harry Smith (ZenPop, https://youtube.com/zenpop1)
## nlohmann/json
Copyright (c) 2013-2025 Niels Lohmann
## MIT License (OBS-Talk and nlohmann/json)
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
## CLIPS
Copyright 2025 Secret Society Software, LLC. MIT No Attribution license: the same permissions as the MIT License above, without the condition to keep the notice.
## RNNoise
Copyright (c) 2017, Mozilla
Copyright (c) 2007-2017, Jean-Marc Valin
Copyright (c) 2005-2017, Xiph.Org Foundation
Copyright (c) 2003-2004, Mark Borgerding
## SpeexDSP
Copyright 2002-2008 Xiph.org Foundation
Copyright 2002-2008 Jean-Marc Valin
Copyright 2005-2007 Analog Devices Inc.
Copyright 2005-2008 Commonwealth Scientific and Industrial Research Organisation (CSIRO)
Copyright 1993, 2002, 2006 David Rowe
Copyright 2003 EpicGames
Copyright 1992-1994 Jutta Degener, Carsten Bormann
## License (both libraries)
Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:
- Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.
- Neither the name of the Xiph.Org Foundation nor the names of its contributors may be used to endorse or promote products derived from this software without specific prior written permission.
THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \`\`AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
)HELP", nullptr },

	{ 0, L"Keeping This Help Up to Date", LR"HELP(
This topic is for people who change OBS-Talk.
> **Rule:** Every new or changed feature must be documented in this help in the same change: commands and their phrases, windows, buttons, menus, settings, files, messages users see, and workflows. A feature is not finished until its help is written.
## Where the help lives
- The topics are the `kTopics` table in `OBS-Talk\HelpWindow.cpp`, in the order they appear in the tree. Level 0 topics are top-level; level 1 topics belong to the level 0 topic above them.
- Each topic has a unique title, a body written in the markup below, and optionally a function that adds text generated at the time the topic is shown (see [[Your Speech Commands Right Now]] and [[The Wake Word]]).
- **F1** in a window opens the topic that `TopicForWindow` in `HelpWindow.cpp` maps to its window class. Add every new window there.
- The developer checklist for commands is `ADDING-COMMANDS.md` in the repository; it lists the help as one of its steps.
## Checklist
1. New speech command: add its phrases and messages to [[Recording Commands]], [[Streaming Commands]] or a new topic under **Speech Commands**, and to `ADDING-COMMANDS.md`.
2. New window or dialog: add a topic under **Windows and Menus** (or the right section), link it from [[Windows and Menus]], and map its window class in `TopicForWindow`.
3. New menu command or button: add it to [[Menu Reference]] or the window's topic, and to [[Keyboard Shortcuts]] if it has one.
4. New setting or file: update [[Files and Settings]].
5. New message in the status bar, Status window or rules output: add it to [[Connection Messages]], [[Troubleshooting]] or the command's topic.
6. New fact, function or default rule: update [[Facts and Functions Reference]], and the AI instructions at the top of the default rules.
7. Search the help for the old wording of anything you changed and fix every topic that mentions it.
8. Make the same change in the online user guide, `USER-GUIDE.md` in the repository (and its search index), and add it to `CHANGELOG.md`. Update `README.md` for a new major feature.
9. Build, open **Help > OBS-Talk Help**, read the new topics and click every new link. A link to a missing title is logged as a warning.
## Markup
Each line of a body is one paragraph:

	## Heading                  a sub-heading (the title is added automatically)
	- text                      a bullet
	  - text                    a second-level bullet (two spaces first)
	1. text                     a numbered step
	> text                      a shaded note or tip
		text                    a code line (four spaces first), shown as written
	anything else               a normal paragraph

Inside a line: `**bold**`, a pair of backquotes for code, `[[Topic Title]]` or `[[Topic Title|link text]]` for a link to a topic, and web addresses starting with `https://` become links. A backslash shows the next `*`, `[`, `]`, backquote or backslash as itself. Keep the text ASCII and use the words the user sees on screen.
)HELP", nullptr },
	};

	constexpr int kTopicCount = (int)std::size(kTopics);

	// ---------------------------------------------------------------------------------------------------------
	// Generated topic text
	// ---------------------------------------------------------------------------------------------------------

	// Makes text from CLIPS or Windows safe to put in markup: * [ ] ` \ show as themselves, all on one line.
	std::wstring Escape(const std::wstring& text)
	{
		std::wstring out;
		for (wchar_t c : text)
		{
			if (c == L'\r' || c == L'\n') { out += L' '; continue; }
			if (c == L'\\' || c == L'*' || c == L'[' || c == L']' || c == L'`') out += L'\\';
			out += c;
		}
		return out;
	}

	// "a", "b", "c" (escaped for markup).
	std::wstring QuotedList(const std::vector<std::wstring>& items)
	{
		std::wstring out;
		for (size_t i = 0; i < items.size(); ++i)
			out += (i ? L", \"" : L"\"") + Escape(items[i]) + L"\"";
		return out;
	}

	using Rows = std::vector<std::pair<std::wstring, std::wstring>>;

	// Runs a CLIPS query that prints one "@@first|second" line per row. Other output (the query's own return
	// value, error text) is skipped. Returns false when the query could not run.
	bool QueryRows(const std::wstring& expression, Rows& rows)
	{
		rows.clear();
		std::wstring output;
		if (!ClipsEngine::Query(expression, output)) return false;
		std::wistringstream in(output);
		std::wstring line;
		while (std::getline(in, line))
		{
			if (!line.empty() && line.back() == L'\r') line.pop_back();
			if (line.size() < 2 || line.compare(0, 2, L"@@") != 0) continue;
			const size_t bar = line.find(L'|', 2);
			if (bar == std::wstring::npos) rows.emplace_back(line.substr(2), L"");
			else rows.emplace_back(line.substr(2, bar - 2), line.substr(bar + 1));
		}
		return true;
	}

	// Groups rows by their first value, in the order each first value first appears.
	std::vector<std::pair<std::wstring, std::vector<std::wstring>>> Group(const Rows& rows)
	{
		std::vector<std::pair<std::wstring, std::vector<std::wstring>>> groups;
		for (const auto& [key, value] : rows)
		{
			auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == key; });
			if (it == groups.end())
			{
				groups.emplace_back(key, std::vector<std::wstring>{});
				it = groups.end() - 1;
			}
			it->second.push_back(value);
		}
		return groups;
	}

	std::wstring WakeWordList()
	{
		return L"## Forms of the wake word that are accepted\n"
			L"Windows writes \"OBS\" in different ways and sometimes mishears it, so a command may start with any of these:\n"
			L"- " + QuotedList(WakeWord::Variants()) + L"\n"
			L"Because \"ok\" and \"okay\" are in the list, \"OK, start recording\" works too.\n";
	}

	std::wstring LiveCommandList()
	{
		std::wstring m = L"## Commands\n";
		Rows rows;
		if (!QueryRows(L"(do-for-all-facts ((?f speech-command)) TRUE (printout t \"@@\" ?f:command \"|\" ?f:phrase crlf))", rows))
			m += L"> The commands cannot be listed: the rules are not loaded or have no speech-command template. See [[Rules Have Errors]].\n";
		else if (rows.empty())
			m += L"> Your rules have no speech-command phrases. **Merge Defaults** in the [[CLIPS Rules Window]] adds the default commands back.\n";
		else
		{
			const auto groups = Group(rows);
			for (const auto& [command, phrases] : groups)
				m += L"- **" + Escape(command) + L"**: " + QuotedList(phrases) + L"\n";
			m += L"Commands with their own rules are described in [[Recording Commands]], [[Streaming Commands]], [[Studio Mode Commands]], [[Media Commands]], [[Browser Commands]] and [[Window Commands]]; the others come from your own rules.\n";
		}

		m += L"## Scenes\n";
		Rows prefixes, scenes;
		const bool prefixesOk = QueryRows(
			L"(do-for-all-facts ((?f scene-switch-prefix)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) crlf))", prefixes);
		const bool scenesOk = QueryRows(
			L"(do-for-all-facts ((?f obs-scene)) TRUE (printout t \"@@\" (nth$ 2 ?f:implied) \"|\" (nth$ 1 ?f:implied) crlf))", scenes);
		if (!prefixesOk || !scenesOk || prefixes.empty())
			m += L"> The scene phrases cannot be listed: the rules have no scene-switch prefixes or no scenes have been read from OBS yet. Connect to OBS, and see [[Spoken Names]] and [[Default Rules and Updates]].\n";
		else if (scenes.empty())
			m += L"> No scenes are known yet. OBS-Talk reads them from OBS when it connects. See [[Spoken Names]].\n";
		else
		{
			std::vector<std::wstring> words;
			for (const auto& row : prefixes) words.push_back(row.first);
			m += L"Say a starting word, then a spoken name, for example \"" + Escape(words.front()) + L" " +
				Escape(scenes.front().first) + L"\".\n";
			m += L"- **Starting words**: " + QuotedList(words) + L"\n";
			Rows byScene;
			for (const auto& [spoken, scene] : scenes) byScene.emplace_back(scene, spoken);
			for (const auto& [scene, names] : Group(byScene))
				m += L"- Scene **" + Escape(scene) + L"**: " + QuotedList(names) + L"\n";
		}

		m += L"## Audio sources\n";
		Rows wordings, sources, muted;
		const bool wordingsOk = QueryRows(
			L"(do-for-all-facts ((?f audio-mute-wording)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" "
			L"(nth$ 2 ?f:implied) \" NAME\" (if (eq (nth$ 3 ?f:implied) \"\") then \"\" else (str-cat \" \" (nth$ 3 ?f:implied))) crlf))",
			wordings);
		const bool sourcesOk = QueryRows(
			L"(do-for-all-facts ((?f obs-audio-source)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", sources);
		QueryRows(L"(do-for-all-facts ((?f obs-audio-mute)) (eq (nth$ 2 ?f:implied) on) (printout t \"@@\" (nth$ 1 ?f:implied) crlf))", muted);
		if (!wordingsOk || !sourcesOk || wordings.empty())
			m += L"> The audio phrases cannot be listed: the rules have no audio-mute wordings. See [[Audio Commands]] and [[Default Rules and Updates]].\n";
		else if (sources.empty())
			m += L"> No audio sources are known. OBS-Talk reads the audio sources of the current scene from OBS when it is connected. See [[Audio Commands]].\n";
		else
		{
			m += L"Say a wording with NAME replaced by a spoken source name, for example \"" +
				Escape(wordings.front().second.substr(0, wordings.front().second.find(L"NAME"))) + Escape(sources.front().second) + L"\".\n";
			for (const auto& [action, forms] : Group(wordings))
				m += L"- **" + Escape(action) + L"**: " + QuotedList(forms) + L"\n";
			for (const auto& [source, names] : Group(sources))
			{
				const bool isMuted = std::any_of(muted.begin(), muted.end(), [&](const auto& row) { return row.first == source; });
				m += L"- Source **" + Escape(source) + L"**" + (isMuted ? L" (muted)" : L"") + L": " + QuotedList(names) + L"\n";
			}
		}

		m += L"## Sources to enable and disable\n";
		Rows enableWordings, sceneSources, disabled;
		const bool enableWordingsOk = QueryRows(
			L"(do-for-all-facts ((?f source-enable-wording)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" "
			L"(nth$ 2 ?f:implied) \" NAME\" (if (eq (nth$ 3 ?f:implied) \"\") then \"\" else (str-cat \" \" (nth$ 3 ?f:implied))) crlf))",
			enableWordings);
		const bool sceneSourcesOk = QueryRows(
			L"(do-for-all-facts ((?f obs-scene-source)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", sceneSources);
		QueryRows(L"(do-for-all-facts ((?f obs-scene-item)) (eq (nth$ 4 ?f:implied) off) (printout t \"@@\" (nth$ 3 ?f:implied) crlf))", disabled);
		if (!enableWordingsOk || !sceneSourcesOk || enableWordings.empty())
			m += L"> The source phrases cannot be listed: the rules have no source-enable wordings. See [[Source Commands]] and [[Default Rules and Updates]].\n";
		else if (sceneSources.empty())
			m += L"> No sources are known. OBS-Talk reads the sources of the current scene from OBS when it is connected. See [[Source Commands]].\n";
		else
		{
			m += L"Say a wording with NAME replaced by a spoken source name, for example \"" +
				Escape(enableWordings.front().second.substr(0, enableWordings.front().second.find(L"NAME"))) + Escape(sceneSources.front().second) + L"\".\n";
			for (const auto& [action, forms] : Group(enableWordings))
				m += L"- **" + Escape(action) + L"**: " + QuotedList(forms) + L"\n";
			for (const auto& [source, names] : Group(sceneSources))
			{
				const bool isDisabled = std::any_of(disabled.begin(), disabled.end(), [&](const auto& row) { return row.first == source; });
				m += L"- Source **" + Escape(source) + L"**" + (isDisabled ? L" (disabled)" : L"") + L": " + QuotedList(names) + L"\n";
			}
		}

		m += L"## Media sources\n";
		Rows mediaWordings, mediaSources, mediaStates;
		const bool mediaWordingsOk = QueryRows(
			L"(do-for-all-facts ((?f media-control-wording)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" "
			L"(nth$ 2 ?f:implied) \" NAME\" (if (eq (nth$ 3 ?f:implied) \"\") then \"\" else (str-cat \" \" (nth$ 3 ?f:implied))) crlf))",
			mediaWordings);
		const bool mediaSourcesOk = QueryRows(
			L"(do-for-all-facts ((?f obs-media-source)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", mediaSources);
		QueryRows(L"(do-for-all-facts ((?f obs-media-state)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", mediaStates);
		if (!mediaWordingsOk || !mediaSourcesOk || mediaWordings.empty())
			m += L"> The media phrases cannot be listed: the rules have no media-control wordings. See [[Media Commands]] and [[Default Rules and Updates]].\n";
		else if (mediaSources.empty())
			m += L"> No media sources are known. OBS-Talk reads the media sources of the current scene from OBS when it is connected. See [[Media Commands]].\n";
		else
		{
			m += L"Say a wording with NAME replaced by a spoken media source name, for example \"" +
				Escape(mediaWordings.front().second.substr(0, mediaWordings.front().second.find(L"NAME"))) + Escape(mediaSources.front().second) + L"\".\n";
			for (const auto& [action, forms] : Group(mediaWordings))
				m += L"- **" + Escape(action) + L"**: " + QuotedList(forms) + L"\n";
			for (const auto& [source, names] : Group(mediaSources))
			{
				const auto state = std::find_if(mediaStates.begin(), mediaStates.end(), [&](const auto& row) { return row.first == source; });
				m += L"- Source **" + Escape(source) + L"**" + (state != mediaStates.end() ? L" (" + Escape(state->second) + L")" : L"") +
					L": " + QuotedList(names) + L"\n";
			}
		}

		m += L"## Video sources and settings\n";
		Rows videoWordings, videoResets, videoSettingNames, videoSources, videoControls;
		const bool videoWordingsOk = QueryRows(
			L"(do-for-all-facts ((?f video-adjust-wording)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) \"|\" "
			L"(nth$ 3 ?f:implied) \"|\" (nth$ 4 ?f:implied) \"|\" (nth$ 5 ?f:implied) crlf))",
			videoWordings);
		QueryRows(L"(do-for-all-facts ((?f video-reset-wording)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", videoResets);
		QueryRows(L"(do-for-all-facts ((?f video-setting-name)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", videoSettingNames);
		const bool videoSourcesOk = QueryRows(
			L"(do-for-all-facts ((?f obs-video-source)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) crlf))", videoSources);
		QueryRows(L"(do-for-all-facts ((?f obs-video-control)) TRUE (printout t \"@@\" (nth$ 1 ?f:implied) \"|\" (nth$ 2 ?f:implied) \" (\" (nth$ 3 ?f:implied) \")\" crlf))",
			videoControls);
		if (!videoWordingsOk || !videoSourcesOk || videoWordings.empty())
			m += L"> The video phrases cannot be listed: the rules have no video-adjust wordings. See [[Video Commands]] and [[Default Rules and Updates]].\n";
		else if (videoSources.empty())
			m += L"> No video sources are known. OBS-Talk reads the video sources of the current scene from OBS when it is connected. See [[Video Commands]].\n";
		else
		{
			// Words joined with single spaces, skipping empty ones.
			auto join = [](std::initializer_list<std::wstring> words)
			{
				std::wstring out;
				for (const std::wstring& w : words)
					if (!w.empty()) out += (out.empty() ? L"" : L" ") + w;
				return out;
			};
			// A wording row is "action|order|before|between|after"; it becomes "before SETTING between NAME after".
			Rows forms;
			for (const auto& [action, rest] : videoWordings)
			{
				std::vector<std::wstring> parts;
				size_t from = 0;
				for (size_t bar; (bar = rest.find(L'|', from)) != std::wstring::npos; from = bar + 1)
					parts.push_back(rest.substr(from, bar - from));
				parts.push_back(rest.substr(from));
				if (parts.size() != 4) continue;
				forms.emplace_back(action, parts[0] == L"source-first"
					? join({ parts[1], L"NAME", parts[2], L"SETTING", parts[3] })
					: join({ parts[1], L"SETTING", parts[2], L"NAME", parts[3] }));
			}
			const std::wstring example = !forms.empty() && !videoSettingNames.empty()
				? forms.front().second.substr(0, forms.front().second.find(L"SETTING")) + videoSettingNames.front().second + L" of " +
					videoSources.front().second
				: videoSources.front().second;
			m += L"Say a wording with SETTING replaced by a setting word and NAME by a spoken video source name, for example \"" +
				Escape(example) + L"\". Each step is 5% of the setting's full range.\n";
			for (const auto& [action, wordings] : Group(forms))
				m += L"- **" + Escape(action) + L"**: " + QuotedList(wordings) + L"\n";
			std::vector<std::wstring> resets;
			for (const auto& [before, after] : videoResets)
				resets.push_back(join({ before, L"NAME", after }));
			if (!resets.empty())
				m += L"- **reset all settings**: " + QuotedList(resets) + L"\n";
			for (const auto& [setting, words] : Group(videoSettingNames))
				m += L"- Setting **" + Escape(setting) + L"**: " + QuotedList(words) + L"\n";
			const auto controls = Group(videoControls);
			for (const auto& [source, names] : Group(videoSources))
			{
				const auto it = std::find_if(controls.begin(), controls.end(), [&](const auto& g) { return g.first == source; });
				std::wstring settings;
				if (it != controls.end())
					for (const std::wstring& c : it->second)
						settings += (settings.empty() ? L"" : L", ") + Escape(c);
				m += L"- Source **" + Escape(source) + L"**: " + QuotedList(names) +
					(settings.empty() ? L"" : L"; settings: " + settings) + L"\n";
			}
		}

		SYSTEMTIME now{};
		GetLocalTime(&now);
		wchar_t time[16];
		swprintf_s(time, L"%02u:%02u:%02u", now.wHour, now.wMinute, now.wSecond);
		m += L"Read from the rules at " + std::wstring(time) + L". [[Your Speech Commands Right Now|Refresh the list]]\n";
		return m;
	}

	// ---------------------------------------------------------------------------------------------------------
	// Markup rendering (see the markup description above kTopics)
	// ---------------------------------------------------------------------------------------------------------

	enum class Para { Normal, H1, H2, Bullet, Bullet2, Step, Note, Code };
	enum class Style { Bold, Code, Link };

	struct ParaSpan { LONG start, end; Para kind; bool lastOfGroup; bool firstOfGroup; };
	struct CharSpan { LONG start, end; Style style; std::wstring target; };
	struct Rendered
	{
		std::wstring text;            // paragraphs separated by '\r' (one character in a rich edit control)
		std::vector<ParaSpan> paras;
		std::vector<CharSpan> spans;  // in the order they must be applied (inner spans first)
	};

	bool IsEscapable(wchar_t c) { return c == L'*' || c == L'[' || c == L']' || c == L'`' || c == L'\\'; }

	// The first 'what' in s[from, to) that is not escaped with a backslash, or npos.
	size_t FindUnescaped(const std::wstring& s, const wchar_t* what, size_t from, size_t to)
	{
		const size_t n = wcslen(what);
		for (size_t i = from; i + n <= to; ++i)
		{
			if (s[i] == L'\\' && i + 1 < to && IsEscapable(s[i + 1])) { ++i; continue; }
			if (s.compare(i, n, what) == 0) return i;
		}
		return std::wstring::npos;
	}

	std::wstring Unescape(const std::wstring& s)
	{
		std::wstring out;
		for (size_t i = 0; i < s.size(); ++i)
		{
			if (s[i] == L'\\' && i + 1 < s.size() && IsEscapable(s[i + 1])) ++i;
			out += s[i];
		}
		return out;
	}

	LONG Pos(const Rendered& r) { return (LONG)r.text.size(); }

	// Appends s[from, to) with its inline markup.
	void AddInline(Rendered& r, const std::wstring& s, size_t from, size_t to)
	{
		size_t i = from;
		while (i < to)
		{
			const wchar_t c = s[i];
			if (c == L'\\' && i + 1 < to && IsEscapable(s[i + 1]))
			{
				r.text += s[i + 1];
				i += 2;
				continue;
			}
			if (c == L'*' && i + 1 < to && s[i + 1] == L'*')
			{
				const size_t end = FindUnescaped(s, L"**", i + 2, to);
				if (end != std::wstring::npos)
				{
					const LONG start = Pos(r);
					AddInline(r, s, i + 2, end);
					r.spans.push_back({ start, Pos(r), Style::Bold, L"" });
					i = end + 2;
					continue;
				}
			}
			if (c == L'`')
			{
				const size_t end = FindUnescaped(s, L"`", i + 1, to);
				if (end != std::wstring::npos)
				{
					const LONG start = Pos(r);
					r.text += Unescape(s.substr(i + 1, end - i - 1));
					r.spans.push_back({ start, Pos(r), Style::Code, L"" });
					i = end + 1;
					continue;
				}
			}
			if (c == L'[' && i + 1 < to && s[i + 1] == L'[')
			{
				const size_t end = FindUnescaped(s, L"]]", i + 2, to);
				if (end != std::wstring::npos)
				{
					const std::wstring inner = s.substr(i + 2, end - i - 2);
					const size_t bar = inner.find(L'|');
					const std::wstring target = Unescape(bar == std::wstring::npos ? inner : inner.substr(0, bar));
					const LONG start = Pos(r);
					r.text += Unescape(bar == std::wstring::npos ? inner : inner.substr(bar + 1));
					r.spans.push_back({ start, Pos(r), Style::Link, target });
					i = end + 2;
					continue;
				}
			}
			if ((s.compare(i, 7, L"http://") == 0 || s.compare(i, 8, L"https://") == 0) &&
				(i == from || !iswalnum(s[i - 1])))
			{
				size_t end = i;
				while (end < to && !iswspace(s[end])) ++end;
				while (end > i && wcschr(L".,;:)", s[end - 1])) --end;
				const std::wstring url = s.substr(i, end - i);
				const LONG start = Pos(r);
				r.text += url;
				r.spans.push_back({ start, Pos(r), Style::Link, url });
				i = end;
				continue;
			}
			r.text += c;
			++i;
		}
	}

	bool IsList(Para p) { return p == Para::Bullet || p == Para::Bullet2 || p == Para::Step; }
	bool SameGroup(Para a, Para b) { return a == b || (IsList(a) && IsList(b)); }

	Rendered Render(const std::wstring& markup)
	{
		std::vector<std::wstring> lines;
		{
			std::wistringstream in(markup);
			std::wstring line;
			while (std::getline(in, line))
			{
				if (!line.empty() && line.back() == L'\r') line.pop_back();
				lines.push_back(line);
			}
		}
		auto isCode = [](const std::wstring& l) { return l.compare(0, 4, L"    ") == 0 && l.find_first_not_of(L' ') != std::wstring::npos; };
		auto isBlank = [](const std::wstring& l) { return l.find_first_not_of(L" \t") == std::wstring::npos; };

		Rendered r;
		for (size_t n = 0; n < lines.size(); ++n)
		{
			const std::wstring& line = lines[n];
			Para kind = Para::Normal;
			size_t textStart = 0;
			std::wstring prefix;
			if (isBlank(line))
			{
				// A blank line between two code lines stays in the code block.
				if (r.paras.empty() || r.paras.back().kind != Para::Code) continue;
				size_t next = n + 1;
				while (next < lines.size() && isBlank(lines[next])) ++next;
				if (next >= lines.size() || !isCode(lines[next])) continue;
				kind = Para::Code;
				textStart = line.size();
			}
			else if (isCode(line)) { kind = Para::Code; textStart = 4; }
			else if (line.compare(0, 4, L"  - ") == 0) { kind = Para::Bullet2; textStart = 4; prefix = L"\u25E6\t"; }
			else if (line.compare(0, 2, L"- ") == 0) { kind = Para::Bullet; textStart = 2; prefix = L"\u2022\t"; }
			else if (line.compare(0, 3, L"## ") == 0) { kind = Para::H2; textStart = 3; }
			else if (line.compare(0, 2, L"# ") == 0) { kind = Para::H1; textStart = 2; }
			else if (line.compare(0, 2, L"> ") == 0) { kind = Para::Note; textStart = 2; }
			else
			{
				size_t digits = 0;
				while (digits < line.size() && iswdigit(line[digits])) ++digits;
				if (digits > 0 && line.compare(digits, 2, L". ") == 0)
				{
					kind = Para::Step;
					textStart = digits + 2;
					prefix = line.substr(0, digits) + L".\t";
				}
			}

			if (!r.paras.empty()) r.text += L'\r';
			const LONG start = Pos(r);
			r.text += prefix;
			if (kind == Para::Code) r.text += line.substr(textStart);
			else AddInline(r, line, textStart, line.size());
			r.paras.push_back({ start, Pos(r), kind, false, false });
		}
		for (size_t p = 0; p < r.paras.size(); ++p)
		{
			r.paras[p].firstOfGroup = p == 0 || !SameGroup(r.paras[p - 1].kind, r.paras[p].kind);
			r.paras[p].lastOfGroup = p + 1 == r.paras.size() || !SameGroup(r.paras[p + 1].kind, r.paras[p].kind);
		}
		return r;
	}

	// ---------------------------------------------------------------------------------------------------------
	// Showing rendered text in the rich edit control
	// ---------------------------------------------------------------------------------------------------------

	const COLORREF kTextColor = RGB(30, 30, 30);
	const COLORREF kHeadingColor = RGB(0, 84, 147);
	const COLORREF kLinkColor = RGB(0, 102, 204);
	const COLORREF kNoteBack = RGB(255, 244, 206);
	const COLORREF kCodeBack = RGB(240, 240, 240);
	const COLORREF kMatchBack = RGB(255, 235, 59);

	void Select(HWND view, LONG start, LONG end)
	{
		CHARRANGE cr{ start, end };
		SendMessageW(view, EM_EXSETSEL, 0, (LPARAM)&cr);
	}

	void SetCharFormat(HWND view, LONG start, LONG end, CHARFORMAT2W& cf)
	{
		cf.cbSize = sizeof(cf);
		Select(view, start, end);
		SendMessageW(view, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
	}

	void SetBackColor(HWND view, LONG start, LONG end, COLORREF color)
	{
		CHARFORMAT2W cf{};
		cf.dwMask = CFM_BACKCOLOR;
		cf.crBackColor = color;
		SetCharFormat(view, start, end, cf);
	}

	void SetCodeFont(HWND view, LONG start, LONG end)
	{
		CHARFORMAT2W cf{};
		cf.dwMask = CFM_FACE | CFM_SIZE | CFM_BACKCOLOR | CFM_CHARSET;
		cf.yHeight = 190;
		cf.bCharSet = DEFAULT_CHARSET;
		cf.crBackColor = kCodeBack;
		wcscpy_s(cf.szFaceName, L"Consolas");
		SetCharFormat(view, start, end, cf);
	}

	void Apply(HWND view, const Rendered& r)
	{
		SendMessageW(view, WM_SETREDRAW, FALSE, 0);
		SetWindowTextW(view, r.text.c_str());

		CHARFORMAT2W base{};
		base.cbSize = sizeof(base);
		base.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_LINK |
			CFM_BACKCOLOR | CFM_CHARSET;
		base.dwEffects = CFE_AUTOBACKCOLOR;
		base.yHeight = 200;
		base.bCharSet = DEFAULT_CHARSET;
		base.crTextColor = kTextColor;
		wcscpy_s(base.szFaceName, L"Segoe UI");
		SendMessageW(view, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&base);

		PARAFORMAT2 pf{};
		pf.cbSize = sizeof(pf);
		pf.dwMask = PFM_STARTINDENT | PFM_OFFSET | PFM_RIGHTINDENT | PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_TABSTOPS;
		Select(view, 0, -1);
		SendMessageW(view, EM_SETPARAFORMAT, 0, (LPARAM)&pf);

		for (const ParaSpan& p : r.paras)
		{
			PARAFORMAT2 f{};
			f.cbSize = sizeof(f);
			f.dwMask = PFM_STARTINDENT | PFM_OFFSET | PFM_RIGHTINDENT | PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_TABSTOPS;
			switch (p.kind)
			{
			case Para::H1: f.dySpaceAfter = 120; break;
			case Para::H2: f.dySpaceBefore = 240; f.dySpaceAfter = 80; break;
			case Para::Bullet: f.dxStartIndent = 240; f.dxOffset = 280; f.cTabCount = 1; f.rgxTabs[0] = 520; break;
			case Para::Bullet2: f.dxStartIndent = 700; f.dxOffset = 280; f.cTabCount = 1; f.rgxTabs[0] = 980; break;
			case Para::Step: f.dxStartIndent = 240; f.dxOffset = 360; f.cTabCount = 1; f.rgxTabs[0] = 600; break;
			case Para::Note: f.dxStartIndent = 240; f.dxRightIndent = 240; f.dySpaceBefore = 60; f.dySpaceAfter = 140; break;
			case Para::Code: f.dxStartIndent = 360; break;
			default: f.dySpaceAfter = 120; break;
			}
			if (IsList(p.kind) && p.lastOfGroup) f.dySpaceAfter = 140;
			if (p.kind == Para::Code)
			{
				if (p.firstOfGroup) f.dySpaceBefore = 60;
				if (p.lastOfGroup) f.dySpaceAfter = 140;
			}
			Select(view, p.start, p.end);
			SendMessageW(view, EM_SETPARAFORMAT, 0, (LPARAM)&f);

			if (p.kind == Para::H1 || p.kind == Para::H2)
			{
				CHARFORMAT2W cf{};
				cf.dwMask = CFM_BOLD | CFM_SIZE | CFM_COLOR;
				cf.dwEffects = CFE_BOLD;
				cf.yHeight = p.kind == Para::H1 ? 340 : 260;
				cf.crTextColor = kHeadingColor;
				SetCharFormat(view, p.start, p.end, cf);
			}
			else if (p.kind == Para::Note && p.end > p.start)
				SetBackColor(view, p.start, p.end, kNoteBack);
			else if (p.kind == Para::Code)
				SetCodeFont(view, p.start, p.end);
		}

		for (const CharSpan& s : r.spans)
		{
			if (s.end <= s.start) continue;
			if (s.style == Style::Code)
				SetCodeFont(view, s.start, s.end);
			else
			{
				CHARFORMAT2W cf{};
				if (s.style == Style::Bold)
				{
					cf.dwMask = CFM_BOLD;
					cf.dwEffects = CFE_BOLD;
				}
				else
				{
					cf.dwMask = CFM_LINK | CFM_UNDERLINE | CFM_COLOR;
					cf.dwEffects = CFE_LINK | CFE_UNDERLINE;
					cf.crTextColor = kLinkColor;
				}
				SetCharFormat(view, s.start, s.end, cf);
			}
		}

		Select(view, 0, 0);
		SendMessageW(view, WM_SETREDRAW, TRUE, 0);
		InvalidateRect(view, nullptr, TRUE);
		SendMessageW(view, WM_VSCROLL, SB_TOP, 0);
	}
	// ---------------------------------------------------------------------------------------------------------
	// The window
	// ---------------------------------------------------------------------------------------------------------

	constexpr int ID_SEARCH = 100;
	constexpr int ID_TREE = 101;
	constexpr int ID_VIEW = 102;
	constexpr int ID_BACK = 103;
	constexpr int ID_FORWARD = 104;
	constexpr int ID_INFO = 105;
	constexpr int ID_CLOSE = 106;
	constexpr size_t kMaxHistory = 100;
	const wchar_t kClassName[] = L"ObsTalkHelp";
	const wchar_t kTip[] = L"Tip: press F1 in any OBS-Talk window to open its help topic.";

	HWND g_wnd, g_search, g_tree, g_view, g_back, g_forward, g_info, g_close, g_lastFocus;
	HFONT g_font;
	HMODULE g_richEdit;
	UINT g_dpi = 96;
	bool g_selecting;                                  // the tree selection is being changed by code
	int g_current = -1;                                // topic shown
	std::vector<int> g_history;
	size_t g_historyPos;
	std::vector<std::wstring> g_words;                 // lowercase search words
	std::vector<std::wstring> g_searchText(kTopicCount);  // lowercase title and text of each topic, for searching
	std::vector<HTREEITEM> g_items(kTopicCount);       // tree item of each topic (nullptr when filtered out)
	int g_matchingTopics;
	Rendered g_rendered;                               // the topic shown
	std::vector<CHARRANGE> g_matches;                  // search matches in the topic shown
	int g_match = -1;

	int Scale(int value) { return MulDiv(value, (int)g_dpi, 96); }

	std::wstring Lower(std::wstring text)
	{
		if (!text.empty()) CharLowerBuffW(text.data(), (DWORD)text.size());
		return text;
	}

	std::wstring WindowText(HWND hwnd)
	{
		std::wstring text(GetWindowTextLengthW(hwnd) + 1, L'\0');
		text.resize(GetWindowTextW(hwnd, text.data(), (int)text.size()));
		return text;
	}

	int FindTopic(const std::wstring& title)
	{
		for (int i = 0; i < kTopicCount; ++i)
			if (_wcsicmp(kTopics[i].title, title.c_str()) == 0) return i;
		return -1;
	}

	std::wstring Markup(int index)
	{
		const Topic& t = kTopics[index];
		return L"# " + std::wstring(t.title) + L"\n" + t.body + (t.generate ? t.generate() : L"");
	}

	// Searchable text of a topic. Generated topics are read again whenever a new search starts.
	const std::wstring& SearchText(int index)
	{
		std::wstring& text = g_searchText[index];
		if (text.empty())
			text = Lower(std::wstring(kTopics[index].title) + L"\r" + Render(Markup(index)).text);
		return text;
	}

	bool Matches(int index)
	{
		if (g_words.empty()) return true;
		const std::wstring& text = SearchText(index);
		for (const auto& word : g_words)
			if (text.find(word) == std::wstring::npos) return false;
		return true;
	}

	void UpdateInfo()
	{
		std::wstring info;
		if (g_words.empty())
			info = kTip;
		else if (g_matchingTopics == 0)
			info = L"No topics match \"" + WindowText(g_search) + L"\".";
		else
		{
			const std::wstring topics = std::to_wstring(g_matchingTopics) + (g_matchingTopics == 1 ? L" topic matches" : L" topics match");
			if (g_matches.empty())
				info = L"No match in this topic; " + topics + L". Enter: next topic.";
			else
				info = L"Match " + std::to_wstring(g_match + 1) + L" of " + std::to_wstring(g_matches.size()) +
					L" in this topic; " + topics + L". Enter: next, Shift+Enter: previous.";
		}
		SetWindowTextW(g_info, info.c_str());
	}

	void UpdateButtons()
	{
		EnableWindow(g_back, g_historyPos > 0);
		EnableWindow(g_forward, g_historyPos + 1 < g_history.size());
	}

	void SelectTreeItem()
	{
		g_selecting = true;
		if (g_current >= 0 && g_items[g_current])
		{
			TreeView_SelectItem(g_tree, g_items[g_current]);
			TreeView_EnsureVisible(g_tree, g_items[g_current]);
		}
		else
			TreeView_SelectItem(g_tree, nullptr);
		g_selecting = false;
	}

	HTREEITEM InsertItem(HTREEITEM parent, int index)
	{
		TVINSERTSTRUCTW ins{};
		ins.hParent = parent;
		ins.hInsertAfter = TVI_LAST;
		ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
		ins.item.pszText = const_cast<LPWSTR>(kTopics[index].title);
		ins.item.lParam = index;
		ins.item.stateMask = TVIS_BOLD;
		ins.item.state = kTopics[index].level == 0 ? TVIS_BOLD : 0;
		return TreeView_InsertItem(g_tree, &ins);
	}

	// Lists the topics that match the search (all topics without a search). A top-level topic stays when
	// one of its topics matches.
	void FillTree()
	{
		g_selecting = true;
		SendMessageW(g_tree, WM_SETREDRAW, FALSE, 0);
		TreeView_DeleteAllItems(g_tree);
		std::fill(g_items.begin(), g_items.end(), nullptr);
		g_matchingTopics = 0;
		HTREEITEM parent = nullptr;
		for (int i = 0; i < kTopicCount; ++i)
		{
			const bool match = Matches(i);
			if (match) ++g_matchingTopics;
			if (kTopics[i].level == 0)
			{
				bool show = match;
				for (int j = i + 1; !show && j < kTopicCount && kTopics[j].level > 0; ++j)
					show = Matches(j);
				parent = show ? (g_items[i] = InsertItem(TVI_ROOT, i)) : nullptr;
			}
			else if (match && parent)
				g_items[i] = InsertItem(parent, i);
		}
		for (HTREEITEM item = TreeView_GetRoot(g_tree); item; item = TreeView_GetNextSibling(g_tree, item))
			TreeView_Expand(g_tree, item, TVE_EXPAND);
		SendMessageW(g_tree, WM_SETREDRAW, TRUE, 0);
		InvalidateRect(g_tree, nullptr, TRUE);
		g_selecting = false;
		SelectTreeItem();
	}

	void SelectMatch(int k)
	{
		g_match = k;
		Select(g_view, g_matches[k].cpMin, g_matches[k].cpMax);
		SendMessageW(g_view, EM_SCROLLCARET, 0, 0);
		UpdateInfo();
	}

	// Shows g_rendered with the search matches highlighted; selects the first (or last) match.
	void Display(bool lastMatch)
	{
		Apply(g_view, g_rendered);
		g_matches.clear();
		g_match = -1;
		if (!g_words.empty())
		{
			const std::wstring text = Lower(g_rendered.text);
			for (const auto& word : g_words)
				for (size_t at = text.find(word); at != std::wstring::npos; at = text.find(word, at + word.size()))
					g_matches.push_back({ (LONG)at, (LONG)(at + word.size()) });
			std::sort(g_matches.begin(), g_matches.end(), [](const CHARRANGE& a, const CHARRANGE& b) { return a.cpMin < b.cpMin; });
			SendMessageW(g_view, WM_SETREDRAW, FALSE, 0);
			for (const auto& m : g_matches) SetBackColor(g_view, m.cpMin, m.cpMax, kMatchBack);
			Select(g_view, 0, 0);
			SendMessageW(g_view, WM_SETREDRAW, TRUE, 0);
			InvalidateRect(g_view, nullptr, TRUE);
		}
		if (!g_matches.empty()) SelectMatch(lastMatch ? (int)g_matches.size() - 1 : 0);
		else UpdateInfo();
	}

	void ShowTopic(int index, bool addHistory, bool lastMatch = false)
	{
		if (!g_wnd || index < 0 || index >= kTopicCount) return;
		if (index != g_current)
			LOG_DEBUG(L"Help topic: " + std::wstring(kTopics[index].title));
		g_current = index;
		g_rendered = Render(Markup(index));
		Display(lastMatch);

		if (addHistory && (g_history.empty() || g_history[g_historyPos] != index))
		{
			if (!g_history.empty()) g_history.resize(g_historyPos + 1);
			g_history.push_back(index);
			if (g_history.size() > kMaxHistory) g_history.erase(g_history.begin());
			g_historyPos = g_history.size() - 1;
		}
		SetWindowTextW(g_wnd, (L"OBS-Talk Help - " + std::wstring(kTopics[index].title)).c_str());
		SelectTreeItem();
		UpdateButtons();
	}

	void Back()
	{
		if (g_historyPos == 0) return;
		--g_historyPos;
		ShowTopic(g_history[g_historyPos], false);
	}

	void Forward()
	{
		if (g_historyPos + 1 >= g_history.size()) return;
		++g_historyPos;
		ShowTopic(g_history[g_historyPos], false);
	}

	// Goes to the next (dir > 0) or previous search match; after the last one, to the next matching topic.
	void NextMatch(int dir)
	{
		if (g_words.empty()) return;
		if (!g_matches.empty())
		{
			const int k = g_match + dir;
			if (k >= 0 && k < (int)g_matches.size())
			{
				SelectMatch(k);
				return;
			}
		}
		for (int step = 1; step <= kTopicCount; ++step)
		{
			const int i = ((g_current + dir * step) % kTopicCount + kTopicCount) % kTopicCount;
			if (Matches(i))
			{
				ShowTopic(i, true, dir < 0);
				return;
			}
		}
		MessageBeep(MB_OK);
	}

	void OnSearchChanged()
	{
		std::vector<std::wstring> words;
		std::wistringstream in(Lower(WindowText(g_search)));
		for (std::wstring word; in >> word;) words.push_back(word);
		if (g_words.empty() && !words.empty())
			for (int i = 0; i < kTopicCount; ++i)
				if (kTopics[i].generate) g_searchText[i].clear();
		g_words = std::move(words);
		FillTree();
		if (g_current >= 0 && !Matches(g_current))
		{
			for (int i = 0; i < kTopicCount; ++i)
				if (Matches(i))
				{
					ShowTopic(i, false);
					return;
				}
		}
		Display(false);
	}

	void OpenLink(LONG cp)
	{
		for (const CharSpan& s : g_rendered.spans)
		{
			if (s.style != Style::Link || cp < s.start || cp >= s.end) continue;
			if (s.target.compare(0, 7, L"http://") == 0 || s.target.compare(0, 8, L"https://") == 0)
			{
				const INT_PTR result = (INT_PTR)ShellExecuteW(g_wnd, L"open", s.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
				if (result <= 32)
				{
					LOG_ERROR(L"Could not open " + s.target + L" (ShellExecute returned " + std::to_wstring(result) + L")");
					MessageBoxW(g_wnd, (L"Could not open " + s.target).c_str(), L"OBS-Talk Help", MB_OK | MB_ICONWARNING);
				}
				else
					LOG_INFO(L"Opened " + s.target + L" from the help");
			}
			else
			{
				const int index = FindTopic(s.target);
				if (index < 0)
					LOG_WARN(L"Help link to a missing topic: " + s.target + L" (in " + kTopics[g_current].title + L")");
				else
					ShowTopic(index, true);
			}
			return;
		}
	}

	void Layout(int w, int h)
	{
		const int m = Scale(8), gap = Scale(6), searchH = Scale(24), buttonH = Scale(28), buttonW = Scale(90);
		const int left = std::clamp(w * 28 / 100, Scale(200), Scale(320));
		const int rowY = h - m - buttonH;
		const int viewX = m + left + gap;
		HDWP dwp = BeginDeferWindowPos(7);
		auto place = [&](HWND hwnd, int x, int y, int cx, int cy) {
			if (dwp) dwp = DeferWindowPos(dwp, hwnd, nullptr, x, y, (std::max)(cx, 0), (std::max)(cy, 0), SWP_NOZORDER | SWP_NOACTIVATE);
		};
		place(g_search, m, m, left, searchH);
		place(g_tree, m, m + searchH + gap, left, rowY - gap - (m + searchH + gap));
		place(g_view, viewX, m, w - viewX - m, rowY - gap - m);
		place(g_back, m, rowY, buttonW, buttonH);
		place(g_forward, m + buttonW + gap, rowY, buttonW, buttonH);
		place(g_info, m + 2 * (buttonW + gap), rowY, w - 2 * m - 3 * (buttonW + gap), buttonH);
		place(g_close, w - m - buttonW, rowY, buttonW, buttonH);
		if (dwp) EndDeferWindowPos(dwp);
	}

	HWND Control(HWND parent, DWORD exStyle, const wchar_t* cls, const wchar_t* text, DWORD style, int id)
	{
		HWND hwnd = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
			(HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
		if (!hwnd)
			LOG_ERROR(L"Could not create the help window control " + std::wstring(cls) + L": " + Logger::Win32Error(GetLastError()));
		else
			SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_font, FALSE);
		return hwnd;
	}

	bool CreateControls(HWND hwnd)
	{
		if (!g_font)
		{
			NONCLIENTMETRICSW ncm{ sizeof(ncm) };
			if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
				g_font = CreateFontIndirectW(&ncm.lfMessageFont);
		}
		g_search = Control(hwnd, WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_SEARCH);
		g_tree = Control(hwnd, WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
			WS_TABSTOP | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT, ID_TREE);
		g_view = Control(hwnd, WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"",
			WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_NOHIDESEL, ID_VIEW);
		g_back = Control(hwnd, 0, L"BUTTON", L"&Back", WS_TABSTOP | BS_PUSHBUTTON, ID_BACK);
		g_forward = Control(hwnd, 0, L"BUTTON", L"&Forward", WS_TABSTOP | BS_PUSHBUTTON, ID_FORWARD);
		g_info = Control(hwnd, 0, L"STATIC", kTip, SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, ID_INFO);
		g_close = Control(hwnd, 0, L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, ID_CLOSE);
		if (!g_search || !g_tree || !g_view || !g_back || !g_forward || !g_info || !g_close) return false;

		SendMessageW(g_search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search help");
		SetWindowTheme(g_tree, L"Explorer", nullptr);
		TreeView_SetExtendedStyle(g_tree, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
		SendMessageW(g_view, EM_SETEVENTMASK, 0, ENM_LINK);
		SendMessageW(g_view, EM_SETBKGNDCOLOR, 0, RGB(255, 255, 255));
		SendMessageW(g_view, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Scale(14), Scale(14)));
		return true;
	}

	LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_CREATE:
			g_wnd = hwnd;
			g_dpi = GetDpiForWindow(hwnd);
			if (!CreateControls(hwnd)) return -1;
			g_lastFocus = g_tree;
			FillTree();
			return 0;

		case WM_SIZE:
			if (wParam != SIZE_MINIMIZED) Layout(LOWORD(lParam), HIWORD(lParam));
			return 0;

		case WM_GETMINMAXINFO:
			reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = { Scale(700), Scale(450) };
			return 0;

		case WM_DPICHANGED:
		{
			g_dpi = HIWORD(wParam);
			const RECT* r = reinterpret_cast<const RECT*>(lParam);
			SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		}

		case WM_ACTIVATE:
			if (LOWORD(wParam) == WA_INACTIVE)
			{
				// Not GetFocus(): CLIPS defines a C function with that name.
				GUITHREADINFO gti{ sizeof(gti) };
				if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) && gti.hwndFocus && IsChild(hwnd, gti.hwndFocus))
					g_lastFocus = gti.hwndFocus;
			}
			break;

		case WM_SETFOCUS:
			SetFocus(g_lastFocus && IsWindow(g_lastFocus) ? g_lastFocus : g_tree);
			return 0;

		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case ID_SEARCH:
				if (HIWORD(wParam) == EN_CHANGE) OnSearchChanged();
				return 0;
			case ID_BACK: Back(); return 0;
			case ID_FORWARD: Forward(); return 0;
			case IDOK: NextMatch(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0;
			case ID_CLOSE:
			case IDCANCEL:
				DestroyWindow(hwnd);
				return 0;
			}
			break;

		case WM_NOTIFY:
		{
			const NMHDR* hdr = reinterpret_cast<const NMHDR*>(lParam);
			if (hdr->idFrom == ID_TREE && hdr->code == TVN_SELCHANGEDW && !g_selecting)
			{
				const auto* tv = reinterpret_cast<const NMTREEVIEWW*>(lParam);
				if (tv->itemNew.hItem) ShowTopic((int)tv->itemNew.lParam, true);
				return 0;
			}
			if (hdr->idFrom == ID_VIEW && hdr->code == EN_LINK)
			{
				const auto* link = reinterpret_cast<const ENLINK*>(lParam);
				if (link->msg == WM_LBUTTONUP) OpenLink(link->chrg.cpMin);
				return 0;
			}
			break;
		}

		case WM_APPCOMMAND:
			switch (GET_APPCOMMAND_LPARAM(lParam))
			{
			case APPCOMMAND_BROWSER_BACKWARD: Back(); return TRUE;
			case APPCOMMAND_BROWSER_FORWARD: Forward(); return TRUE;
			}
			break;

		case WM_DESTROY:
			LOG_INFO(L"Closed the help window");
			g_wnd = g_search = g_tree = g_view = g_back = g_forward = g_info = g_close = g_lastFocus = nullptr;
			g_current = -1;
			g_history.clear();
			g_historyPos = 0;
			g_words.clear();
			g_matches.clear();
			g_match = -1;
			g_rendered = {};
			std::fill(g_items.begin(), g_items.end(), nullptr);
			return 0;
		}
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	bool Create(HWND owner)
	{
		if (!g_richEdit)
		{
			g_richEdit = LoadLibraryW(L"Msftedit.dll");
			if (!g_richEdit)
			{
				LOG_ERROR(L"Could not load Msftedit.dll for the help window: " + Logger::Win32Error(GetLastError()));
				MessageBoxW(owner, L"The help window could not be opened because the Windows rich text control is missing.",
					L"OBS-Talk Help", MB_OK | MB_ICONERROR);
				return false;
			}
		}

		const HINSTANCE instance = GetModuleHandleW(nullptr);
		WNDCLASSEXW wc{ sizeof(wc) };
		wc.lpfnWndProc = WndProc;
		wc.hInstance = instance;
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
		wc.lpszClassName = kClassName;
		if (owner)
		{
			wc.hIcon = (HICON)GetClassLongPtrW(owner, GCLP_HICON);
			wc.hIconSm = (HICON)GetClassLongPtrW(owner, GCLP_HICONSM);
		}
		if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		{
			LOG_ERROR(L"Could not register the help window class: " + Logger::Win32Error(GetLastError()));
			return false;
		}

		// About 1040 x 720 (scaled), centered on the owner's monitor and kept inside its work area.
		const UINT dpi = owner ? GetDpiForWindow(owner) : 96;
		MONITORINFO mi{ sizeof(mi) };
		GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
		const RECT& work = mi.rcWork;
		const int w = (std::min)(MulDiv(1040, (int)dpi, 96), (int)(work.right - work.left));
		const int h = (std::min)(MulDiv(720, (int)dpi, 96), (int)(work.bottom - work.top));
		const int x = work.left + (work.right - work.left - w) / 2;
		const int y = work.top + (work.bottom - work.top - h) / 2;

		if (!CreateWindowExW(0, kClassName, L"OBS-Talk Help", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
			x, y, w, h, owner, nullptr, instance, nullptr))
		{
			LOG_ERROR(L"Could not create the help window: " + Logger::Win32Error(GetLastError()));
			g_wnd = nullptr;
			return false;
		}
		// The tree selects an item on its own when it first gets the focus; Open() shows the real topic.
		g_selecting = true;
		ShowWindow(g_wnd, SW_SHOW);
		g_selecting = false;
		return true;
	}
}

void Open(HWND owner, const std::wstring& topic)
{
	const int index = topic.empty() ? -1 : FindTopic(topic);
	if (!topic.empty() && index < 0)
		LOG_WARN(L"Unknown help topic: " + topic);

	if (g_wnd)
	{
		if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
		SetForegroundWindow(g_wnd);
		if (index >= 0)
		{
			// The requested topic may be filtered out by a search, so the search is cleared first.
			if (GetWindowTextLengthW(g_search) > 0) SetWindowTextW(g_search, L"");
			ShowTopic(index, true);
		}
		return;
	}
	if (!Create(owner)) return;
	LOG_INFO(index >= 0 ? L"Opened the help window at " + topic : std::wstring(L"Opened the help window"));
	ShowTopic(index >= 0 ? index : 0, true);
	SetFocus(g_tree);
}

std::wstring TopicForWindow(HWND hwnd)
{
	// The nearest window (the window itself, then its parents and owners) with a topic wins.
	static const struct { const wchar_t* windowClass; const wchar_t* topic; } kWindowTopics[] = {
		{ L"ObsTalkHelp", L"The Help Window" },
		{ L"ObsTalkClipsRulesSearch", L"Searching the Rules" },
		{ L"ObsTalkClipsConsole", L"CLIPS Console" },
		{ L"ObsTalkClipsRules", L"CLIPS Rules Window" },
		{ L"ObsTalkClipsReport", L"CLIPS Rules Window" },
		{ L"ObsTalkStatus", L"Status Window" },
		{ L"ObsTalkSceneNames", L"Spoken Names" },
		{ L"ObsTalkMicrophone", L"Microphone" },
		{ L"OBSTALK", L"Main Window" },   // the main window (IDC_OBSTALK in OBS-Talk.rc)
	};
	for (int depth = 0; hwnd && depth < 32; ++depth, hwnd = GetParent(hwnd))
	{
		wchar_t windowClass[64] = {};
		if (!GetClassNameW(hwnd, windowClass, (int)std::size(windowClass))) continue;
		for (const auto& entry : kWindowTopics)
			if (_wcsicmp(windowClass, entry.windowClass) == 0) return entry.topic;
	}
	return L"";
}

bool PreTranslateMessage(MSG& msg)
{
	if (!g_wnd || (msg.hwnd != g_wnd && !IsChild(g_wnd, msg.hwnd))) return false;
	const bool shift = GetKeyState(VK_SHIFT) < 0;
	const bool ctrl = GetKeyState(VK_CONTROL) < 0;
	if (msg.message == WM_SYSKEYDOWN && (msg.wParam == VK_LEFT || msg.wParam == VK_RIGHT))
	{
		if (msg.wParam == VK_LEFT) Back();
		else Forward();
		return true;
	}
	if (msg.message == WM_KEYDOWN)
	{
		switch (msg.wParam)
		{
		case 'F':
			if (!ctrl) break;
			SetFocus(g_search);
			SendMessageW(g_search, EM_SETSEL, 0, -1);
			return true;
		case VK_F3:
			NextMatch(shift ? -1 : 1);
			return true;
		case VK_RETURN:
			if (msg.hwnd != g_search) break;
			NextMatch(shift ? -1 : 1);
			return true;
		case VK_ESCAPE:
			if (msg.hwnd == g_search && GetWindowTextLengthW(g_search) > 0) SetWindowTextW(g_search, L"");
			else DestroyWindow(g_wnd);
			return true;
		case VK_BACK:
			if (msg.hwnd == g_search) break;
			Back();
			return true;
		case VK_TAB:
			// The rich edit control keeps Tab for itself; move on like the other controls do.
			if (msg.hwnd != g_view || ctrl) break;
			SetFocus(GetNextDlgTabItem(g_wnd, g_view, shift));
			return true;
		}
	}
	return IsDialogMessageW(g_wnd, &msg) != FALSE;
}

void Shutdown()
{
	if (g_wnd) DestroyWindow(g_wnd);
	if (g_font) DeleteObject(g_font);
	g_font = nullptr;
	if (g_richEdit) FreeLibrary(g_richEdit);
	g_richEdit = nullptr;
}
}
