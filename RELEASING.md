# Releasing an OBS-Talk update

OBS-Talk checks the latest release of https://github.com/clharrysmith611/OBS-Talk when it starts
(Release builds) and from **Help > Check for Updates**. If the release is newer, it offers to
download `OBS-Talk.exe`, verifies it against `OBS-Talk.exe.sha256`, replaces itself and restarts.

## Publish a new version

1. In `OBS-Talk/Version.h`, raise the version (all four lines), for example `1.0.1`:
   `OBSTALK_VERSION_MAJOR`, `OBSTALK_VERSION_MINOR`, `OBSTALK_VERSION_PATCH`, `OBSTALK_VERSION_STRING`.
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
   `OBS-Talk.exe` and `OBS-Talk.exe.sha256`. It fails if the tag does not match `Version.h`.

Installed copies pick the update up the next time they start.

## Notes

- Keep the repository public; the app downloads releases without signing in.
- Do not rename the release assets; the updater looks for exactly `OBS-Talk.exe` and
  `OBS-Talk.exe.sha256`.
- Draft and pre-release releases are ignored by the updater.
- If OBS-Talk is installed in a folder that needs administrator rights (such as Program Files),
  Windows asks for permission while the update is installed.
- Debug builds never check automatically; use Help > Check for Updates to test.
