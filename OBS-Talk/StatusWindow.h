// StatusWindow.h : The View > Show Status window, an always-on-top window with the detailed status of
// OBS-Talk and OBS: a table of status rows grouped by area (OBS, Speech, CLIPS, ...), a time-stamped activity
// list (text heard, CLIPS input and output, OBS requests, errors) and the CLIPS working memory (facts).
//
// The status is kept whether or not the window is open, so opening it shows the current values and the
// recent activity. Every function must be called on the UI thread; marshal from worker threads with
// PostMessageW first (see the WM_APP_* messages in OBS-Talk.cpp).
//
// ADDING STATUS FOR A NEW FEATURE (developers and GitHub Copilot): when you add a command, a function or a
// subsystem, consider what a user or developer would want to see while it runs, and add it here:
//   - A value that changes (a state, a setting in use, the last result): call SetValue(area, item, value).
//     Add the row to kDefaultRows in StatusWindow.cpp so it has a fixed place and an initial value.
//   - Something that happens (a request, a result, an error): call AddEvent(source, text).
//   - Something that must be polled while the window is open: add it to RefreshPolled() in StatusWindow.cpp.
// See "Status window" in ADDING-COMMANDS.md.

#pragma once

#include <windows.h>
#include <functional>
#include <string>

namespace StatusWindow
{
	// Sets the value shown for 'item' in 'area' (e.g. L"OBS", L"Recording"). A row that is not in kDefaultRows
	// is added after the last row of its area (or at the end for a new area). With 'stamp', the current
	// time is appended, e.g. "\"start recording\"  (at 12:01:05)". Line breaks are shown as spaces.
	void SetValue(const std::wstring& area, const std::wstring& item, const std::wstring& value, bool stamp = false);
	// Adds a time-stamped line to the activity list, e.g. AddEvent(L"CLIPS in", L"(speech-heard \"start recording\")").
	// The newest 500 events are kept.
	void AddEvent(const std::wstring& source, const std::wstring& text);

	// Called after the window closes (closed by the user or by Close()), e.g. to clear the View > Show Status check mark.
	void SetOnClosed(std::function<void()> handler);
	// Opens (or brings forward) the window, always on top of other windows.
	void Open(HWND owner);
	void Close();
	bool IsOpen();
	// Closes the window without calling the closed handler and frees resources. Call when the main window is destroyed.
	void Shutdown();
}
