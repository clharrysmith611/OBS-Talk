# Security Policy

## Supported versions

Only the [latest release](https://github.com/clharrysmith611/OBS-Talk/releases/latest) of OBS-Talk is supported. Installed copies update themselves automatically when they start; you can also use **Help > Check for Updates...**.

## Reporting a vulnerability

Please **do not** report security problems in a public issue. Instead, use GitHub's private reporting: open the repository's **Security** tab and choose **Report a vulnerability** ([direct link](https://github.com/clharrysmith611/OBS-Talk/security/advisories/new)).

Include the OBS-Talk version, what the problem is, how to reproduce it and what an attacker could do with it. You will get an answer as soon as possible, and a fix will be published as a new release.

## How OBS-Talk handles security

- **Local only:** OBS-Talk connects to OBS on `127.0.0.1` (this computer) through obs-websocket, port 4455, with a password it generates and writes to OBS's own settings file.
- **Updates:** OBS-Talk and its installer download `OBS-Talk.exe` only from this repository's GitHub releases over HTTPS and verify it against the published `OBS-Talk.exe.sha256` before installing.
- **No cloud speech:** speech recognition is done by Windows on your PC.
- **Logs:** `%APPDATA%\OBS-Talk\OBS-Talk.log` never contains passwords. Still check a log before posting it publicly.
- **Rules:** CLIPS rules can send any request to OBS. Only add rules (including rules written by an AI assistant or shared by others) that you have read and understand.
