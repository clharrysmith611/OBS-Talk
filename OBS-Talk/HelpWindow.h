// HelpWindow.h : Help > OBS-Talk Help (F1). The complete user guide for OBS-Talk in one window: a topic tree with a
// search box on the left and the formatted topic on the right, with links between topics, Back and Forward.
// F1 opens the topic for the OBS-Talk window that is active (e.g. the CLIPS Console topic from the console).
// The "Your Speech Commands Right Now" topic is built from the live CLIPS rules each time it is shown.
//
// =====================================================================================================
// DOCUMENT EVERY NEW FEATURE HERE (developers and GitHub Copilot: read before finishing any change)
// =====================================================================================================
// The help window is the user's manual. Whenever you add or change a feature, a speech command or phrase, a CLIPS
// fact or function, a menu item, a window, a button, a setting, a file, a keyboard shortcut or a status/error message
// a user may see, update the topics in kTopics in HelpWindow.cpp in the same change:
//   - Change the topic(s) that describe it (search kTopics for the old wording, button or menu name).
//   - A new window, menu item or area gets its own topic; also add it to "Menu Reference", and to
//     TopicForWindow() when it is a separate window (so F1 opens its topic).
//   - A new speech command goes in the matching "... Commands" topic with every phrase, what it does in OBS and
//     its guards (e.g. "says OBS is already recording"). Keep it in step with "Current speech commands" in
//     ADDING-COMMANDS.md.
//   - A new user workflow (several steps across windows) gets a topic under "Workflows".
//   - A new problem a user can run into gets an entry under "Troubleshooting".
//   - New files or settings go in "Files and Settings"; new shortcuts in "Keyboard Shortcuts".
//   - Make the same change in the online user guide USER-GUIDE.md (and its search index) and add it to
//     CHANGELOG.md; update README.md for a new major feature.
// The markup used by the topics is described above kTopics in HelpWindow.cpp. See also "Help window" in
// ADDING-COMMANDS.md and the "Keeping This Help Up to Date" topic.
// =====================================================================================================
//
// Every function must be called on the UI thread.

#pragma once

#include <windows.h>
#include <string>

namespace HelpWindow
{
	// Opens (or brings forward) the help window and shows 'topic' (a topic title from kTopics, e.g. L"CLIPS Console").
	// With an empty or unknown topic, an open window keeps its topic and a new window shows the first topic.
	void Open(HWND owner, const std::wstring& topic = L"");
	// The topic that describes the OBS-Talk window 'hwnd' belongs to (for F1), or "" when there is none.
	std::wstring TopicForWindow(HWND hwnd);
	// Call from the message loop for every message before TranslateMessage/DispatchMessage. Handles the help
	// window's keys (Tab, Enter, Esc, Ctrl+F, F3, Alt+Left/Right, Backspace) and returns true when it handled
	// 'msg'. Messages for other windows are left alone.
	bool PreTranslateMessage(MSG& msg);
	// Closes the window and frees resources. Call when the main window is destroyed.
	void Shutdown();
}
