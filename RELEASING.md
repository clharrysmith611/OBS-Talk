# Releasing an OBS-Talk update

OBS-Talk checks the latest release of https://github.com/clharrysmith611/OBS-Talk when it starts
(Release builds) and from **Help > Check for Updates**. If the release is newer, it installs it
without asking: a dialog in the middle of the screen shows the old and new versions for 2 seconds,
then it downloads `OBS-Talk.exe`, verifies it against `OBS-Talk.exe.sha256`, replaces itself and restarts.

## Publish a new version

1. In `OBS-Talk/Version.h`, raise the version (all four lines), for example `1.0.1`:
   `OBSTALK_VERSION_MAJOR`, `OBSTALK_VERSION_MINOR`, `OBSTALK_VERSION_PATCH`, `OBSTALK_VERSION_STRING`.
   Add a section for the new version at the top of `CHANGELOG.md`.
2. Commit and push:
   ```
   git commit -am "Version 1.0.1"
   git push
   ```
3. Tag the commit with `v` + the version and push the tag:
   ```
   git tag v1.0.1
   git push origin v1.0.1
   ```
4. The **Release** workflow (GitHub > Actions) builds Release x64 and publishes the release with
   `OBS-Talk.exe`, `OBS-Talk.exe.sha256` and `OBS-Talk-Installer.exe`. It fails if the tag does
   not match `Version.h`.

Installed copies pick the update up the next time they start.

## Installer

`OBS-Talk-Installer.exe` (project `OBS-Talk Installer`) is a small per-user installer that does not
need administrator rights. It always installs the newest release, so it only needs rebuilding when
the installer itself changes (its version is in `OBS-Talk Installer/InstallerVersion.h`). It:

- downloads `OBS-Talk.exe` from the latest release and verifies it against `OBS-Talk.exe.sha256`;
- installs to `%APPDATA%\OBS-Talk` by default (the user can pick another folder first);
- optionally creates desktop and Start menu shortcuts and starts OBS-Talk at sign-in;
- registers OBS-Talk in **Settings > Apps** (HKCU) with an uninstaller,
  `OBS-Talk Uninstall.exe`, in the install folder. The uninstaller keeps settings, rules and logs
  unless the user chooses to delete them. `OBS-Talk Uninstall.exe /quiet` uninstalls silently;
- offers to start OBS-Talk when it finishes. Running it again repairs, updates or moves an
  existing install, or removes it with the **Uninstall** button.

It logs to `%TEMP%\OBS-Talk Installer.log`.

A copy of the installer is committed at `Installer/OBS-Talk-Installer.exe`. Building the
`OBS-Talk Installer` project in Release x64 refreshes that copy; commit it whenever the installer
changes.

## Notes

- Keep the repository public; the app downloads releases without signing in.
- Do not rename the release assets; the updater looks for exactly `OBS-Talk.exe` and
  `OBS-Talk.exe.sha256`.
- Draft and pre-release releases are ignored by the updater.
- If OBS-Talk is installed in a folder that needs administrator rights (such as Program Files),
  Windows asks for permission while the update is installed.
- Debug builds never check automatically; use Help > Check for Updates to test.
