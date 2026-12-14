// InstallerApp.cpp : OBS-Talk Installer - downloads the latest OBS-Talk release from GitHub and installs it.
//
// OBS-Talk-Installer.exe                       Installer window: options -> progress -> finish. When
//                                              OBS-Talk is already installed it also offers Uninstall.
// "OBS-Talk Uninstall.exe" /uninstall [/quiet]  Uninstaller (a copy of this program in the install folder,
//                                              registered in Settings > Apps; see Setup.h).
// Exit codes: 0 success, ERROR_CANCELLED (1223) cancelled, anything else a failure.
// Log: %TEMP%\OBS-Talk Installer.log (see Log.h).

#include "framework.h"
#include "Resource.h"
#include "InstallerVersion.h"
#include "Version.h"
#include "GitHubRelease.h"
#include "Log.h"
#include "Setup.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <thread>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr wchar_t kTitle[] = L"OBS-Talk Installer";

	constexpr UINT WM_APP_RELEASE_CHECKED = WM_APP + 1;     // lParam: ReleaseCheck* (receiver deletes)
	constexpr UINT WM_APP_INSTALL_STATUS = WM_APP + 2;      // wParam: Step, lParam: std::wstring* (receiver deletes)
	constexpr UINT WM_APP_DOWNLOAD_PROGRESS = WM_APP + 3;   // read g.received / g.total
	constexpr UINT WM_APP_INSTALL_DONE = WM_APP + 4;        // lParam: InstallResult* (receiver deletes)
	constexpr UINT WM_APP_REFRESH_FONTS = WM_APP + 5;

	enum class Page { Options, Progress, Finish };
	enum class Step { CheckingRelease, Downloading, Installing };

	struct ReleaseCheck
	{
		bool ok = false;
		GitHubRelease::Release release;
		std::wstring error;
	};

	struct InstallResult
	{
		bool ok = false;
		bool cancelled = false;
		std::wstring error;
		std::wstring version;
		std::wstring warnings;
	};

	struct App
	{
		HINSTANCE instance = nullptr;
		HWND dlg = nullptr;
		Page page = Page::Options;
		HFONT titleFont = nullptr;
		HFONT bannerFont = nullptr;
		HFONT bannerSmallFont = nullptr;
		HICON artwork = nullptr;
		int artworkSize = 0;
		HICON bigIcon = nullptr;
		HICON smallIcon = nullptr;

		Setup::ExistingInstall existing;
		std::optional<GitHubRelease::Release> latest;   // UI thread only
		std::thread checkThread;
		std::unique_ptr<GitHubRelease::CancelToken> checkCancel;
		bool checking = false;

		std::thread installThread;
		std::unique_ptr<GitHubRelease::CancelToken> installCancel;
		bool installing = false;
		bool cancelRequested = false;
		Setup::Options options;                           // of the install that ran
		std::wstring installedVersion;

		std::atomic<ULONGLONG> received{ 0 };
		std::atomic<ULONGLONG> total{ 0 };
		std::atomic<bool> progressPending{ false };
	};
	App g;

	constexpr int kOptionsControls[] = { IDC_OPT_INTRO, IDC_OPT_VERSION, IDC_OPT_EXISTING, IDC_OPT_FOLDER_LABEL,
		IDC_OPT_FOLDER, IDC_OPT_BROWSE, IDC_OPT_DEFAULT, IDC_OPT_DESKTOP, IDC_OPT_STARTMENU, IDC_OPT_STARTUP, IDC_OPT_LICENSE };
	constexpr int kProgressControls[] = { IDC_PROG_STATUS, IDC_PROGRESS, IDC_PROG_DETAIL };
	constexpr int kFinishControls[] = { IDC_FIN_TEXT, IDC_FIN_RUN };

	std::wstring FromUtf8(const char* s)
	{
		const int len = (int)strlen(s);
		if (!len) return {};
		int n = MultiByteToWideChar(CP_UTF8, 0, s, len, nullptr, 0);
		std::wstring w(n, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s, len, w.data(), n);
		return w;
	}

	std::wstring GetItemText(int id)
	{
		HWND item = GetDlgItem(g.dlg, id);
		std::wstring text(GetWindowTextLengthW(item) + 1, L'\0');
		GetWindowTextW(item, text.data(), (int)text.size());
		text.resize(wcslen(text.c_str()));
		return text;
	}

	bool IsChecked(int id) { return IsDlgButtonChecked(g.dlg, id) == BST_CHECKED; }

	// TaskDialog; returns the button clicked (IDCANCEL if the dialog could not be shown).
	int Ask(HWND owner, PCWSTR icon, const std::wstring& instruction, const std::wstring& content,
			TASKDIALOG_COMMON_BUTTON_FLAGS buttons, int defaultButton = 0,
			const wchar_t* verification = nullptr, BOOL* verified = nullptr)
	{
		TASKDIALOGCONFIG config = { sizeof(config) };
		config.hwndParent = owner;
		config.hInstance = g.instance;
		config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | (owner ? TDF_POSITION_RELATIVE_TO_WINDOW : 0);
		config.pszWindowTitle = kTitle;
		config.pszMainIcon = icon;
		config.pszMainInstruction = instruction.c_str();
		config.pszContent = content.empty() ? nullptr : content.c_str();
		config.dwCommonButtons = buttons;
		config.nDefaultButton = defaultButton;
		config.pszVerificationText = verification;
		int button = IDCANCEL;
		const HRESULT hr = TaskDialogIndirect(&config, &button, nullptr, verified);
		if (FAILED(hr))
		{
			LOG_ERROR(L"Could not show the message \"" + instruction + L"\": " + Log::HResult(hr));
			return IDCANCEL;
		}
		return button;
	}

	void ShowError(const std::wstring& instruction, const std::wstring& content)
	{
		std::wstring text = content;
		const std::wstring log = Log::Path();
		if (!log.empty())
			text += L"\n\nDetails are in the log file:\n" + log;
		Ask(g.dlg, TD_ERROR_ICON, instruction, text, TDCBF_OK_BUTTON);
	}

	// ---- Fonts, artwork and pages -------------------------------------------------------------------

	void RefreshFonts()
	{
		for (HFONT* font : { &g.titleFont, &g.bannerFont, &g.bannerSmallFont })
		{
			if (*font) DeleteObject(*font);
			*font = nullptr;
		}
		LOGFONTW base = {};
		HFONT dialogFont = (HFONT)SendMessageW(g.dlg, WM_GETFONT, 0, 0);
		if (!dialogFont || !GetObjectW(dialogFont, sizeof(base), &base))
			return;

		LOGFONTW lf = base;
		lf.lfHeight = base.lfHeight * 3 / 2;
		lf.lfWeight = FW_SEMIBOLD;
		g.titleFont = CreateFontIndirectW(&lf);
		lf.lfHeight = base.lfHeight * 2;
		lf.lfWeight = FW_BOLD;
		g.bannerFont = CreateFontIndirectW(&lf);
		lf = base;
		g.bannerSmallFont = CreateFontIndirectW(&lf);
		SendDlgItemMessageW(g.dlg, IDC_TITLE, WM_SETFONT, (WPARAM)g.titleFont, TRUE);
		InvalidateRect(GetDlgItem(g.dlg, IDC_BANNER), nullptr, TRUE);
	}

	void RefreshWindowIcons()
	{
		const UINT dpi = GetDpiForWindow(g.dlg);
		HICON largeIcon = nullptr, smallIcon = nullptr;
		LoadIconWithScaleDown(g.instance, MAKEINTRESOURCEW(IDI_INSTALLER),
			GetSystemMetricsForDpi(SM_CXICON, dpi), GetSystemMetricsForDpi(SM_CYICON, dpi), &largeIcon);
		LoadIconWithScaleDown(g.instance, MAKEINTRESOURCEW(IDI_INSTALLER),
			GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), &smallIcon);
		SendMessageW(g.dlg, WM_SETICON, ICON_BIG, (LPARAM)largeIcon);
		SendMessageW(g.dlg, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);
		if (g.bigIcon) DestroyIcon(g.bigIcon);
		if (g.smallIcon) DestroyIcon(g.smallIcon);
		g.bigIcon = largeIcon;
		g.smallIcon = smallIcon;
	}

	// The artwork panel on the left: OBS-Talk's icon on a dark gradient.
	void DrawBanner(const DRAWITEMSTRUCT* dis)
	{
		const RECT rc = dis->rcItem;
		HDC dc = dis->hDC;
		TRIVERTEX vertices[2] = {
			{ rc.left, rc.top, 0x1C00, 0x1F00, 0x2E00, 0xFF00 },
			{ rc.right, rc.bottom, 0x3A00, 0x4000, 0x6200, 0xFF00 },
		};
		GRADIENT_RECT gradient = { 0, 1 };
		GradientFill(dc, vertices, 2, &gradient, 1, GRADIENT_FILL_RECT_V);

		const int width = rc.right - rc.left;
		const UINT dpi = GetDpiForWindow(g.dlg);
		const int size = (std::min)(width * 7 / 10, MulDiv(128, dpi, 96));
		if (size != g.artworkSize || !g.artwork)
		{
			if (g.artwork) DestroyIcon(g.artwork);
			g.artwork = nullptr;
			LoadIconWithScaleDown(g.instance, MAKEINTRESOURCEW(IDI_ARTWORK), size, size, &g.artwork);
			g.artworkSize = size;
		}
		const int top = rc.top + MulDiv(28, dpi, 96);
		if (g.artwork)
			DrawIconEx(dc, rc.left + (width - size) / 2, top, g.artwork, size, size, 0, nullptr, DI_NORMAL);

		SetBkMode(dc, TRANSPARENT);
		RECT text = { rc.left, top + size + MulDiv(14, dpi, 96), rc.right, rc.bottom };
		HGDIOBJ old = SelectObject(dc, g.bannerFont ? g.bannerFont : GetStockObject(DEFAULT_GUI_FONT));
		SetTextColor(dc, RGB(255, 255, 255));
		DrawTextW(dc, L"OBS-Talk", -1, &text, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
		TEXTMETRICW tm = {};
		GetTextMetricsW(dc, &tm);
		text.top += tm.tmHeight + MulDiv(2, dpi, 96);
		if (g.bannerSmallFont) SelectObject(dc, g.bannerSmallFont);
		SetTextColor(dc, RGB(190, 198, 228));
		DrawTextW(dc, L"Installer", -1, &text, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
		SelectObject(dc, old);
	}

	void ShowControls(const int* ids, size_t count, bool show)
	{
		for (size_t i = 0; i < count; ++i)
			ShowWindow(GetDlgItem(g.dlg, ids[i]), show ? SW_SHOW : SW_HIDE);
	}

	void ShowPage(Page page)
	{
		g.page = page;
		ShowControls(kOptionsControls, ARRAYSIZE(kOptionsControls), page == Page::Options);
		ShowControls(kProgressControls, ARRAYSIZE(kProgressControls), page == Page::Progress);
		ShowControls(kFinishControls, ARRAYSIZE(kFinishControls), page == Page::Finish);
		ShowWindow(GetDlgItem(g.dlg, IDC_OPT_UNINSTALL), page == Page::Options && g.existing.found ? SW_SHOW : SW_HIDE);

		HWND ok = GetDlgItem(g.dlg, IDOK);
		HWND cancel = GetDlgItem(g.dlg, IDCANCEL);
		switch (page)
		{
		case Page::Options:
			SetDlgItemTextW(g.dlg, IDC_TITLE, g.existing.found ? L"Update or repair OBS-Talk" : L"Install OBS-Talk");
			if (GetItemText(IDC_OPT_EXISTING).empty())
				ShowWindow(GetDlgItem(g.dlg, IDC_OPT_EXISTING), SW_HIDE);
			SetWindowTextW(ok, L"&Install");
			ShowWindow(ok, SW_SHOW);
			EnableWindow(ok, TRUE);
			SetWindowTextW(cancel, L"Cancel");
			ShowWindow(cancel, SW_SHOW);
			EnableWindow(cancel, TRUE);
			SendMessageW(g.dlg, WM_NEXTDLGCTL, (WPARAM)ok, TRUE);
			break;
		case Page::Progress:
			SetDlgItemTextW(g.dlg, IDC_TITLE, L"Installing OBS-Talk");
			ShowWindow(ok, SW_HIDE);
			ShowWindow(cancel, SW_SHOW);
			EnableWindow(cancel, TRUE);
			SendMessageW(g.dlg, WM_NEXTDLGCTL, (WPARAM)cancel, TRUE);
			break;
		case Page::Finish:
			SetDlgItemTextW(g.dlg, IDC_TITLE, L"OBS-Talk is installed");
			SetWindowTextW(ok, L"&Finish");
			ShowWindow(ok, SW_SHOW);
			EnableWindow(ok, TRUE);
			ShowWindow(cancel, SW_HIDE);
			SendMessageW(g.dlg, WM_NEXTDLGCTL, (WPARAM)ok, TRUE);
			break;
		}
		SendMessageW(g.dlg, DM_SETDEFID, IDOK, 0);
	}

	// ---- Latest release check (options page) --------------------------------------------------------

	void CheckThread(HWND dlg, GitHubRelease::CancelToken* cancel)
	{
		LOG_DEBUG(L"Release check thread started");
		auto check = std::make_unique<ReleaseCheck>();
		check->ok = GitHubRelease::GetLatest(check->release, *cancel, check->error);
		if (PostMessageW(dlg, WM_APP_RELEASE_CHECKED, 0, (LPARAM)check.get()))
			check.release();
		LOG_DEBUG(L"Release check thread exiting");
	}

	void StartReleaseCheck()
	{
		if (g.checkThread.joinable())
			g.checkThread.join();
		g.checking = true;
		SetDlgItemTextW(g.dlg, IDC_OPT_VERSION, L"Checking GitHub for the latest version...");
		g.checkCancel = std::make_unique<GitHubRelease::CancelToken>();
		g.checkThread = std::thread(CheckThread, g.dlg, g.checkCancel.get());
	}

	void OnReleaseChecked(std::unique_ptr<ReleaseCheck> check)
	{
		g.checking = false;
		if (g.checkThread.joinable())
			g.checkThread.join();
		if (check->ok)
		{
			g.latest = check->release;
			std::wstring text = L"Version to install: " + check->release.version;
			if (!check->release.pageUrl.empty())
				text += L"   <a id=\"notes\">What's new</a>";
			SetDlgItemTextW(g.dlg, IDC_OPT_VERSION, text.c_str());
		}
		else
			SetDlgItemTextW(g.dlg, IDC_OPT_VERSION, L"Could not check GitHub for the latest version.   <a id=\"retry\">Try again</a>");
	}

	// ---- Install (progress page) --------------------------------------------------------------------

	void PostStatus(HWND dlg, Step step, const std::wstring& text)
	{
		auto message = std::make_unique<std::wstring>(text);
		if (PostMessageW(dlg, WM_APP_INSTALL_STATUS, (WPARAM)step, (LPARAM)message.get()))
			message.release();
	}

	void RunInstall(HWND dlg, const Setup::Options& options, std::optional<GitHubRelease::Release> release,
					GitHubRelease::CancelToken& cancel, InstallResult& result)
	{
		if (!release)
		{
			PostStatus(dlg, Step::CheckingRelease, L"Checking GitHub for the latest release...");
			GitHubRelease::Release latest;
			if (!GitHubRelease::GetLatest(latest, cancel, result.error))
				return;
			release = latest;
		}
		result.version = release->version;

		const std::wstring download = Setup::ExePath(options.folder) + L".download";
		PostStatus(dlg, Step::Downloading, L"Downloading OBS-Talk " + release->version + L"...");
		auto progress = [dlg](ULONGLONG received, ULONGLONG total)
		{
			g.received = received;
			g.total = total;
			if (!g.progressPending.exchange(true))
				PostMessageW(dlg, WM_APP_DOWNLOAD_PROGRESS, 0, 0);
		};
		if (!GitHubRelease::DownloadExe(*release, download, cancel, progress, result.error))
			return;

		// Past this point the install is not cancelled; the remaining steps are quick.
		PostStatus(dlg, Step::Installing, L"Installing files...");
		DWORD error = Setup::InstallFiles(download, options.folder);
		if (error != ERROR_SUCCESS)
		{
			result.error = L"The files could not be copied to " + options.folder + L".\n\n" + Log::Win32Error(error);
			if (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED)
				result.error += L"\n\nMake sure OBS-Talk is not running, then try again.";
			return;
		}

		PostStatus(dlg, Step::Installing, L"Creating shortcuts...");
		const HRESULT hr = Setup::UpdateShortcuts(options);
		if (FAILED(hr))
			result.warnings += L"\r\nSome shortcuts could not be created (" + Log::HResult(hr) + L")";

		PostStatus(dlg, Step::Installing, L"Registering OBS-Talk with Windows...");
		error = Setup::Register(options, release->version);
		if (error != ERROR_SUCCESS)
			result.warnings += L"\r\nOBS-Talk could not be fully registered with Windows (" + Log::Win32Error(error) + L")";

		if (!options.previousFolder.empty())
		{
			PostStatus(dlg, Step::Installing, L"Removing the copy in the previous folder...");
			Setup::RemoveProgramFiles(options.previousFolder);
		}
		result.ok = true;
	}

	void InstallThread(HWND dlg, Setup::Options options, std::optional<GitHubRelease::Release> release,
					   GitHubRelease::CancelToken* cancel)
	{
		LOG_INFO(L"Install thread started: folder " + options.folder +
			L", desktop shortcut " + (options.desktopShortcut ? L"yes" : L"no") +
			L", Start menu " + (options.startMenuShortcut ? L"yes" : L"no") +
			L", start at sign-in " + (options.runAtSignIn ? L"yes" : L"no") +
			(options.previousFolder.empty() ? L"" : L", moving from " + options.previousFolder));
		const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		if (FAILED(co))
			LOG_WARN(L"CoInitializeEx failed: " + Log::HResult(co));

		auto result = std::make_unique<InstallResult>();
		RunInstall(dlg, options, std::move(release), *cancel, *result);
		result->cancelled = !result->ok && cancel->IsCancelled();
		if (result->ok)
			LOG_INFO(L"OBS-Talk " + result->version + L" installed in " + options.folder + result->warnings);
		else if (result->cancelled)
			LOG_INFO(L"Installation cancelled");
		else
			LOG_ERROR(L"Installation failed: " + result->error);

		if (SUCCEEDED(co))
			CoUninitialize();
		if (PostMessageW(dlg, WM_APP_INSTALL_DONE, 0, (LPARAM)result.get()))
			result.release();
		LOG_DEBUG(L"Install thread exiting");
	}

	void OnInstallStatus(Step step, const std::wstring& text)
	{
		SetDlgItemTextW(g.dlg, IDC_PROG_STATUS, text.c_str());
		HWND bar = GetDlgItem(g.dlg, IDC_PROGRESS);
		const LONG_PTR style = GetWindowLongPtrW(bar, GWL_STYLE);
		if (step == Step::CheckingRelease)
		{
			SetWindowLongPtrW(bar, GWL_STYLE, style | PBS_MARQUEE);
			SendMessageW(bar, PBM_SETMARQUEE, TRUE, 30);
			SetDlgItemTextW(g.dlg, IDC_PROG_DETAIL, L"");
			return;
		}
		SendMessageW(bar, PBM_SETMARQUEE, FALSE, 0);
		SetWindowLongPtrW(bar, GWL_STYLE, style & ~PBS_MARQUEE);
		SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
		if (step == Step::Downloading)
			SendMessageW(bar, PBM_SETPOS, 0, 0);
		else
		{
			SendMessageW(bar, PBM_SETPOS, 1000, 0);
			EnableWindow(GetDlgItem(g.dlg, IDCANCEL), FALSE);
		}
	}

	void OnDownloadProgress()
	{
		g.progressPending = false;
		const ULONGLONG received = g.received, total = g.total;
		wchar_t done[32] = {}, all[32] = {};
		StrFormatByteSizeW((LONGLONG)received, done, ARRAYSIZE(done));
		std::wstring detail = done;
		if (total)
		{
			StrFormatByteSizeW((LONGLONG)total, all, ARRAYSIZE(all));
			const int permille = (int)(std::min)(1000ull, received * 1000 / total);
			SendDlgItemMessageW(g.dlg, IDC_PROGRESS, PBM_SETPOS, permille, 0);
			detail += std::wstring(L" of ") + all + L"  (" + std::to_wstring(permille / 10) + L"%)";
		}
		SetDlgItemTextW(g.dlg, IDC_PROG_DETAIL, detail.c_str());
	}

	void OnInstallDone(std::unique_ptr<InstallResult> result)
	{
		if (g.installThread.joinable())
			g.installThread.join();
		g.installing = false;

		if (result->ok)
		{
			g.installedVersion = result->version;
			std::wstring text = L"OBS-Talk " + result->version + L" has been installed in:\r\n" + g.options.folder +
				L"\r\n\r\nOBS-Talk checks GitHub for updates each time it starts. You can remove it from "
				L"Settings > Apps > Installed apps.";
			if (!result->warnings.empty())
				text += L"\r\n\r\nWarning:" + result->warnings;
			SetDlgItemTextW(g.dlg, IDC_FIN_TEXT, text.c_str());
			CheckDlgButton(g.dlg, IDC_FIN_RUN, BST_CHECKED);
			g.existing = Setup::FindExistingInstall();
			ShowPage(Page::Finish);
			return;
		}
		if (result->cancelled || g.cancelRequested)
		{
			LOG_INFO(L"Closing the installer after the user cancelled");
			EndDialog(g.dlg, ERROR_CANCELLED);
			return;
		}
		ShowPage(Page::Options);
		ShowError(L"OBS-Talk could not be installed", result->error);
	}

	// ---- Options page actions -----------------------------------------------------------------------

	void BrowseForFolder()
	{
		ComPtr<IFileOpenDialog> dialog;
		HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
		if (FAILED(hr))
		{
			LOG_ERROR(L"Could not create the folder picker: " + Log::HResult(hr));
			return;
		}
		DWORD flags = 0;
		dialog->GetOptions(&flags);
		dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
		dialog->SetTitle(L"Choose where to install OBS-Talk");

		// Start in the nearest existing folder of what is typed.
		std::wstring start;
		std::wstring error;
		if (Setup::NormalizeFolder(GetItemText(IDC_OPT_FOLDER), start, error))
		{
			while (!start.empty() && GetFileAttributesW(start.c_str()) == INVALID_FILE_ATTRIBUTES)
			{
				const size_t slash = start.find_last_of(L'\\');
				start = slash == std::wstring::npos || slash < 2 ? L"" : start.substr(0, slash);
			}
			ComPtr<IShellItem> item;
			if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item))))
				dialog->SetFolder(item.Get());
		}

		hr = dialog->Show(g.dlg);
		if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
		{
			LOG_DEBUG(L"Folder picker cancelled");
			return;
		}
		ComPtr<IShellItem> result;
		PWSTR path = nullptr;
		if (FAILED(hr) || FAILED(hr = dialog->GetResult(&result)) || FAILED(hr = result->GetDisplayName(SIGDN_FILESYSPATH, &path)))
		{
			LOG_ERROR(L"The folder picker failed: " + Log::HResult(hr));
			return;
		}
		std::wstring folder = path;
		CoTaskMemFree(path);
		// Like other installers, install in an "OBS-Talk" folder inside the chosen one.
		const size_t slash = folder.find_last_of(L'\\');
		const std::wstring leaf = slash == std::wstring::npos ? folder : folder.substr(slash + 1);
		if (_wcsicmp(leaf.c_str(), L"OBS-Talk") != 0)
			folder = Setup::Join(folder, L"OBS-Talk");
		LOG_INFO(L"User chose the install folder " + folder);
		SetDlgItemTextW(g.dlg, IDC_OPT_FOLDER, folder.c_str());
	}

	void StartInstall()
	{
		std::wstring folder, error;
		if (!Setup::NormalizeFolder(GetItemText(IDC_OPT_FOLDER), folder, error))
		{
			LOG_WARN(L"Install folder \"" + GetItemText(IDC_OPT_FOLDER) + L"\" rejected: " + error);
			Ask(g.dlg, TD_WARNING_ICON, L"Choose another install folder", error, TDCBF_OK_BUTTON);
			SendMessageW(g.dlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(g.dlg, IDC_OPT_FOLDER), TRUE);
			return;
		}
		SetDlgItemTextW(g.dlg, IDC_OPT_FOLDER, folder.c_str());

		Setup::Options options;
		options.folder = folder;
		options.desktopShortcut = IsChecked(IDC_OPT_DESKTOP);
		options.startMenuShortcut = IsChecked(IDC_OPT_STARTMENU);
		options.runAtSignIn = IsChecked(IDC_OPT_STARTUP);
		LOG_INFO(L"User clicked Install");

		if (g.existing.found && !Setup::SamePath(g.existing.folder, folder))
		{
			const int answer = Ask(g.dlg, TD_INFORMATION_ICON, L"Move OBS-Talk to the new folder?",
				L"OBS-Talk is already installed in:\n" + g.existing.folder + L"\n\nIt will be installed in:\n" + folder +
				L"\n\nThe program in the old folder will be removed. Your settings and rules are kept.",
				TDCBF_YES_BUTTON | TDCBF_NO_BUTTON, IDYES);
			if (answer != IDYES)
			{
				LOG_INFO(L"User chose not to move the existing install");
				return;
			}
			options.previousFolder = g.existing.folder;
		}

		for (;;)
		{
			const bool running = Setup::IsAppRunning(folder) ||
				(!options.previousFolder.empty() && Setup::IsAppRunning(options.previousFolder));
			if (!running)
				break;
			const int answer = Ask(g.dlg, TD_WARNING_ICON, L"Close OBS-Talk to continue",
				L"OBS-Talk is running. Close it, then click Retry.", TDCBF_RETRY_BUTTON | TDCBF_CANCEL_BUTTON, IDRETRY);
			if (answer != IDRETRY)
			{
				LOG_INFO(L"User cancelled while OBS-Talk was running");
				return;
			}
		}

		const DWORD prepare = Setup::PrepareFolder(folder);
		if (prepare != ERROR_SUCCESS)
		{
			std::wstring text = L"OBS-Talk cannot be installed in:\n" + folder + L"\n\n" + Log::Win32Error(prepare);
			if (prepare == ERROR_ACCESS_DENIED)
				text += L"\n\nYou do not have permission to write to this folder. Choose a folder you can write to, "
					L"such as the default folder, or run the installer as administrator.";
			ShowError(L"Choose another install folder", text);
			return;
		}

		g.options = options;
		g.installing = true;
		g.cancelRequested = false;
		g.received = 0;
		g.total = 0;
		g.progressPending = false;
		if (g.checking && g.checkCancel)
			g.checkCancel->Cancel();   // the install thread reads the release itself

		SetDlgItemTextW(g.dlg, IDC_PROG_STATUS, L"Preparing...");
		SetDlgItemTextW(g.dlg, IDC_PROG_DETAIL, L"");
		SendDlgItemMessageW(g.dlg, IDC_PROGRESS, PBM_SETPOS, 0, 0);
		ShowPage(Page::Progress);

		std::optional<GitHubRelease::Release> release = g.checking ? std::nullopt : g.latest;
		g.installCancel = std::make_unique<GitHubRelease::CancelToken>();
		g.installThread = std::thread(InstallThread, g.dlg, options, release, g.installCancel.get());
	}

	void RunOBSTalk()
	{
		const std::wstring exe = Setup::ExePath(g.options.folder);
		LOG_INFO(L"Starting " + exe);
		SHELLEXECUTEINFOW sei = { sizeof(sei) };
		sei.fMask = SEE_MASK_NOASYNC;
		sei.hwnd = g.dlg;
		sei.lpVerb = L"open";
		sei.lpFile = exe.c_str();
		sei.lpDirectory = g.options.folder.c_str();
		sei.nShow = SW_SHOWNORMAL;
		if (!ShellExecuteExW(&sei))
		{
			const DWORD error = GetLastError();
			LOG_ERROR(L"Could not start " + exe + L": " + Log::Win32Error(error));
			ShowError(L"OBS-Talk could not be started", Log::Win32Error(error));
		}
	}

	// Cancel button, Esc and the close box.
	void OnCancel()
	{
		switch (g.page)
		{
		case Page::Options:
			if (Ask(g.dlg, TD_WARNING_ICON, L"Exit the installer?", L"OBS-Talk has not been installed.",
				TDCBF_YES_BUTTON | TDCBF_NO_BUTTON, IDNO) == IDYES)
			{
				LOG_INFO(L"User exited the installer from the options page");
				EndDialog(g.dlg, ERROR_CANCELLED);
			}
			break;
		case Page::Progress:
			if (!g.installing || g.cancelRequested || !IsWindowEnabled(GetDlgItem(g.dlg, IDCANCEL)))
				break;
			if (Ask(g.dlg, TD_WARNING_ICON, L"Cancel the installation?", L"OBS-Talk will not be installed.",
				TDCBF_YES_BUTTON | TDCBF_NO_BUTTON, IDNO) == IDYES && g.installing)
			{
				LOG_INFO(L"User cancelled the installation");
				g.cancelRequested = true;
				EnableWindow(GetDlgItem(g.dlg, IDCANCEL), FALSE);
				SetDlgItemTextW(g.dlg, IDC_PROG_STATUS, L"Cancelling...");
				g.installCancel->Cancel();
			}
			break;
		case Page::Finish:
			LOG_INFO(L"Installer closed from the finish page without starting OBS-Talk");
			EndDialog(g.dlg, 0);
			break;
		}
	}

	void InitDialog(HWND dlg)
	{
		g.dlg = dlg;
		RefreshWindowIcons();
		RefreshFonts();

		SetDlgItemTextW(dlg, IDC_FOOTER, (L"OBS-Talk Installer " + FromUtf8(INSTALLER_VERSION_STRING)).c_str());
		SendDlgItemMessageW(dlg, IDC_OPT_FOLDER, EM_LIMITTEXT, MAX_PATH, 0);
		SHAutoComplete(GetDlgItem(dlg, IDC_OPT_FOLDER), SHACF_FILESYS_DIRS);

		const Setup::ExistingInstall& e = g.existing;
		SetDlgItemTextW(dlg, IDC_OPT_FOLDER, (e.found ? e.folder : Setup::DefaultInstallFolder()).c_str());
		if (e.found)
		{
			const std::wstring text = L"OBS-Talk " + (e.version.empty() ? std::wstring() : e.version + L" ") +
				L"is already installed in " + e.folder + L". Installing again updates or repairs it; "
				L"your settings and rules are kept.";
			SetDlgItemTextW(dlg, IDC_OPT_EXISTING, text.c_str());
		}
		CheckDlgButton(dlg, IDC_OPT_DESKTOP, !e.found || e.desktopShortcut ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(dlg, IDC_OPT_STARTMENU, !e.found || e.startMenuShortcut ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(dlg, IDC_OPT_STARTUP, e.found && e.runAtSignIn ? BST_CHECKED : BST_UNCHECKED);

		ShowPage(Page::Options);
		StartReleaseCheck();
	}

	int RunUninstall(bool quiet, HWND owner = nullptr);

	// Uninstall button on the options page; closes the installer once OBS-Talk has been removed.
	void UninstallFromInstaller()
	{
		LOG_INFO(L"User clicked Uninstall");
		if (RunUninstall(false, g.dlg) == 0)
			EndDialog(g.dlg, 0);
	}

	INT_PTR CALLBACK DialogProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_INITDIALOG:
			InitDialog(dlg);
			return FALSE;   // focus was set by ShowPage

		case WM_DRAWITEM:
			if (wParam == IDC_BANNER)
			{
				DrawBanner(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
				return TRUE;
			}
			break;

		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case IDOK:
				if (g.page == Page::Options)
					StartInstall();
				else if (g.page == Page::Finish)
				{
					const bool run = IsChecked(IDC_FIN_RUN);
					LOG_INFO(std::wstring(L"User clicked Finish; run OBS-Talk now: ") + (run ? L"yes" : L"no"));
					if (run)
						RunOBSTalk();
					EndDialog(dlg, 0);
				}
				return TRUE;
			case IDCANCEL:
				OnCancel();
				return TRUE;
			case IDC_OPT_BROWSE:
				BrowseForFolder();
				return TRUE;
			case IDC_OPT_UNINSTALL:
				if (g.page == Page::Options && g.existing.found)
					UninstallFromInstaller();
				return TRUE;
			case IDC_OPT_DESKTOP:
			case IDC_OPT_STARTMENU:
			case IDC_OPT_STARTUP:
				if (HIWORD(wParam) == BN_CLICKED)
					LOG_INFO(L"Option " + std::to_wstring(LOWORD(wParam)) + L" set to " + (IsChecked(LOWORD(wParam)) ? L"on" : L"off"));
				return TRUE;
			}
			break;

		case WM_NOTIFY:
		{
			const NMHDR* hdr = reinterpret_cast<const NMHDR*>(lParam);
			if (hdr->code != NM_CLICK && hdr->code != NM_RETURN)
				break;
			const NMLINK* link = reinterpret_cast<const NMLINK*>(lParam);
			if (hdr->idFrom == IDC_OPT_DEFAULT)
			{
				LOG_INFO(L"User chose the default install folder");
				SetDlgItemTextW(dlg, IDC_OPT_FOLDER, Setup::DefaultInstallFolder().c_str());
				return TRUE;
			}
			if (hdr->idFrom == IDC_OPT_LICENSE)
			{
				const std::wstring url = L"https://github.com/" + FromUtf8(OBSTALK_GITHUB_OWNER) + L"/" +
					FromUtf8(OBSTALK_GITHUB_REPO) + L"/blob/main/LICENSE";
				LOG_INFO(L"Opening the license " + url);
				ShellExecuteW(dlg, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
				return TRUE;
			}
			if (hdr->idFrom == IDC_OPT_VERSION)
			{
				if (wcscmp(link->item.szID, L"retry") == 0)
				{
					LOG_INFO(L"User asked to check for the latest version again");
					StartReleaseCheck();
				}
				else if (g.latest && !g.latest->pageUrl.empty())
				{
					LOG_INFO(L"Opening the release page " + g.latest->pageUrl);
					ShellExecuteW(dlg, L"open", g.latest->pageUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
				}
				return TRUE;
			}
			break;
		}

		case WM_APP_RELEASE_CHECKED:
			OnReleaseChecked(std::unique_ptr<ReleaseCheck>(reinterpret_cast<ReleaseCheck*>(lParam)));
			return TRUE;

		case WM_APP_INSTALL_STATUS:
		{
			std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
			if (!g.cancelRequested)
				OnInstallStatus((Step)wParam, *text);
			return TRUE;
		}

		case WM_APP_DOWNLOAD_PROGRESS:
			OnDownloadProgress();
			return TRUE;

		case WM_APP_INSTALL_DONE:
			OnInstallDone(std::unique_ptr<InstallResult>(reinterpret_cast<InstallResult*>(lParam)));
			return TRUE;

		case WM_DPICHANGED:
			// The dialog manager rescales the dialog and its font; the extra fonts follow afterwards.
			PostMessageW(dlg, WM_APP_REFRESH_FONTS, 0, 0);
			break;

		case WM_APP_REFRESH_FONTS:
			RefreshFonts();
			RefreshWindowIcons();
			return TRUE;
		}
		return FALSE;
	}

	int RunInstaller()
	{
		g.existing = Setup::FindExistingInstall();
		const INT_PTR result = DialogBoxParamW(g.instance, MAKEINTRESOURCEW(IDD_INSTALLER), nullptr, DialogProc, 0);
		if (result == -1)
			LOG_ERROR(L"Could not show the installer window: " + Log::Win32Error(GetLastError()));

		if (g.checkCancel) g.checkCancel->Cancel();
		if (g.installCancel) g.installCancel->Cancel();
		if (g.checkThread.joinable()) g.checkThread.join();
		if (g.installThread.joinable()) g.installThread.join();

		for (HFONT font : { g.titleFont, g.bannerFont, g.bannerSmallFont })
			if (font) DeleteObject(font);
		for (HICON icon : { g.artwork, g.bigIcon, g.smallIcon })
			if (icon) DestroyIcon(icon);
		return result == -1 ? 1 : (int)result;
	}

	// ---- Uninstall ---------------------------------------------------------------------------------

	// 'owner' is the installer window when started from its Uninstall button, otherwise nullptr.
	int RunUninstall(bool quiet, HWND owner)
	{
		const Setup::ExistingInstall existing = Setup::FindExistingInstall();
		const std::wstring self = Setup::SelfPath();
		std::wstring folder = existing.folder;
		if (folder.empty())
		{
			const size_t slash = self.find_last_of(L'\\');
			folder = slash == std::wstring::npos ? L"" : self.substr(0, slash);
		}
		LOG_INFO(L"Uninstall requested for " + folder + (quiet ? L" (quiet)" : L""));
		if (folder.empty())
			return ERROR_FILE_NOT_FOUND;

		BOOL removeData = FALSE;
		if (!quiet)
		{
			const int answer = Ask(owner, TD_WARNING_ICON, L"Uninstall OBS-Talk?",
				L"OBS-Talk will be removed from:\n" + folder, TDCBF_YES_BUTTON | TDCBF_NO_BUTTON, IDNO,
				L"Also delete my OBS-Talk settings, rules and logs", &removeData);
			if (answer != IDYES)
			{
				LOG_INFO(L"User cancelled the uninstall");
				return ERROR_CANCELLED;
			}
		}

		while (Setup::IsAppRunning(folder))
		{
			if (quiet)
			{
				LOG_ERROR(L"Cannot uninstall quietly while OBS-Talk is running");
				return ERROR_SHARING_VIOLATION;
			}
			if (Ask(owner, TD_WARNING_ICON, L"Close OBS-Talk to continue", L"OBS-Talk is running. Close it, then click Retry.",
				TDCBF_RETRY_BUTTON | TDCBF_CANCEL_BUTTON, IDRETRY) != IDRETRY)
			{
				LOG_INFO(L"User cancelled the uninstall while OBS-Talk was running");
				return ERROR_CANCELLED;
			}
		}

		Setup::Uninstall(folder, removeData != FALSE);
		if (Setup::SamePath(self, Setup::UninstallerPath(folder)))
			Setup::DeleteSelfAfterExit(folder);
		LOG_INFO(L"OBS-Talk uninstalled");
		if (!quiet)
			Ask(owner, TD_INFORMATION_ICON, L"OBS-Talk has been uninstalled", L"", TDCBF_OK_BUTTON);
		return 0;
	}
}

int APIENTRY wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int)
{
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	Log::Initialize();
	LOG_INFO(L"OBS-Talk Installer " + FromUtf8(INSTALLER_VERSION_STRING) + L" started: " + GetCommandLineW());
	g.instance = instance;

	bool uninstall = false, quiet = false;
	int argc = 0;
	if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc))
	{
		for (int i = 1; i < argc; ++i)
		{
			const wchar_t* arg = argv[i];
			while (*arg == L'/' || *arg == L'-')
				++arg;
			if (_wcsicmp(arg, L"uninstall") == 0)
				uninstall = true;
			else if (_wcsicmp(arg, L"quiet") == 0 || _wcsicmp(arg, L"silent") == 0 || _wcsicmp(arg, L"s") == 0)
				quiet = true;
			else
				LOG_WARN(std::wstring(L"Ignoring unknown command-line argument ") + argv[i]);
		}
		LocalFree(argv);
	}
	// The copy installed as the uninstaller always uninstalls, even when started without arguments.
	const std::wstring self = Setup::SelfPath();
	const size_t slash = self.find_last_of(L'\\');
	if (_wcsicmp(self.c_str() + (slash == std::wstring::npos ? 0 : slash + 1), Setup::kUninstallerName) == 0)
		uninstall = true;

	const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
	if (FAILED(co))
		LOG_WARN(L"CoInitializeEx failed: " + Log::HResult(co));
	INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_LINK_CLASS };
	if (!InitCommonControlsEx(&icc))
		LOG_WARN(L"InitCommonControlsEx failed");

	int exitCode = 0;
	HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\OBS-Talk-Installer");
	if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
	{
		LOG_WARN(L"Another OBS-Talk Installer is already running");
		if (!quiet)
			Ask(nullptr, TD_WARNING_ICON, L"The OBS-Talk installer is already running", L"Finish or close it first.", TDCBF_OK_BUTTON);
		exitCode = ERROR_ALREADY_EXISTS;
	}
	else if (uninstall)
		exitCode = RunUninstall(quiet);
	else
		exitCode = RunInstaller();

	if (mutex) CloseHandle(mutex);
	if (SUCCEEDED(co))
		CoUninitialize();
	LOG_INFO(L"Exit code " + std::to_wstring(exitCode));
	Log::Shutdown();
	return exitCode;
}
