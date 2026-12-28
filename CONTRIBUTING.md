# Contributing to OBS-Talk

Thanks for helping make OBS-Talk better! Bug reports, new phrase suggestions, documentation fixes and pull requests are all welcome.

By taking part you agree to follow the [Code of Conduct](CODE_OF_CONDUCT.md).

## Reporting a bug

1. Check the [User Guide troubleshooting section](USER-GUIDE.md#troubleshooting) and the [existing issues](https://github.com/clharrysmith611/OBS-Talk/issues).
2. Open a [bug report](https://github.com/clharrysmith611/OBS-Talk/issues/new/choose) with:
   - the OBS-Talk version (top of the main window) and OBS Studio version,
   - what you said or did, what you expected and what happened,
   - the log: **Help > Copy Log to Clipboard** (it never contains passwords).

## Suggesting a phrase or feature

Windows sometimes hears a command differently, and people say things in different ways. If a wording you use isn't recognized, open a **Phrase or feature request** with the exact words and what they should do. You can also add the phrase yourself right away; see [Changing what a command does](USER-GUIDE.md#changing-what-a-command-does).

## Sharing a custom command

Wrote a useful CLIPS rule? Open an issue or pull request with the rule text and what it does. Start your construct names with `my-` when sharing so they never clash with default rules.

## Code changes

1. Build with **Visual Studio 2026** (Desktop development with C++, toolset v145), **Release | x64** or **Debug | x64**. See [Building from source](README.md#building-from-source).
2. Read [ADDING-COMMANDS.md](ADDING-COMMANDS.md) before adding or changing speech commands or default CLIPS rules.
3. Document every new or changed feature, command, window, menu item, setting or shortcut in the same change:
   - the built-in help (`kTopics` in `OBS-Talk/HelpWindow.cpp`; map new windows in `TopicForWindow`),
   - the [User Guide](USER-GUIDE.md),
   - the [Changelog](CHANGELOG.md).
4. Keep pull requests focused on one change, and describe how you tested it (which phrases you said, which OBS version).

Releases are published by the maintainer; see [RELEASING.md](RELEASING.md).

## License

By contributing you agree that your contributions are licensed under the [MIT License](LICENSE).
