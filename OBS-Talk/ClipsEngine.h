#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

// CLIPS 6.4 rules engine for OBS-Talk, with a rules editor window and a CLIPS console.
// The rules file and the window settings are kept in the Windows app data folder:
// %APPDATA%\OBS-Talk\OBS-Talk Rules.clp and %APPDATA%\OBS-Talk\ClipsRules.json.
// Every function must be called on the UI thread.
namespace ClipsEngine
{
	// %APPDATA%\OBS-Talk (created when missing).
	std::wstring DataFolder();
	std::wstring RulesPath();
	std::wstring ConfigPath();
	// Text written to a new rules file: the instructions comment followed by DefaultRuleConstructs().
	std::wstring DefaultRulesText();
	// The default constructs only (speech commands, recording, streaming, scene and window rules), for Merge Defaults.
	std::wstring DefaultRuleConstructs();

	// Loads the rules file, creating it when it does not exist. When DefaultRuleConstructs() differs
	// from the last merged defaults (e.g. after an update), merges them like Merge Defaults, saving
	// and applying the result. Call once at startup.
	void Initialize();
	// Destroys the engine. Call when the application closes.
	void Shutdown();

	// Loads the current rules file into a fresh engine and resets it. Returns false
	// with the CLIPS error text on failure (the previous rules stay active).
	bool Reload(std::wstring& error);
	// Checks rules text without changing the active rules.
	bool Validate(const std::wstring& text, std::wstring& error);
	// Last load error ("" when the rules are loaded).
	std::wstring LoadError();

	// Current rules file text (the default text when the file does not exist yet).
	std::wstring CurrentRulesText();
	// Appends constructs to the rules file, skipping duplicate rules and constructs
	// with CLIPS errors, then reloads. 'added' = defrules added. With skipExisting,
	// any construct whose name is already in the current rules is kept as it is
	// and counted in 'skipped'.
	bool AddRules(const std::wstring& rulesText, int& added, std::wstring& error,
				  bool skipExisting = false, int* skipped = nullptr);

	// Working memory access for the application.
	void Reset();
	bool Assert(const std::wstring& fact);
	long long Run(long long limit = -1);

	// Keeps one application state fact, such as "(obs-recording on)", in working memory: retracts
	// every fact whose relation is 'relation', asserts 'fact' (none when empty) and runs the rules.
	// The fact is asserted again after every reload or reset.
	void SetStateFact(const std::wstring& relation, const std::wstring& fact);
	// Like SetStateFact, for a relation with any number of facts, such as one (obs-scene ...) fact per scene name.
	void SetStateFacts(const std::wstring& relation, const std::vector<std::wstring>& facts);
	// "Turn off  Recording." -> "turn off recording": the form Heard gives the rules (lowercase letters, digits and
	// apostrophes separated by single spaces).
	std::wstring NormalizePhrase(const std::wstring& text);
	// text as a CLIPS string literal, in double quotes with \ and " escaped.
	std::wstring StringLiteral(const std::wstring& text);
	// A phrase from the speech recognizer. Phrases that do not start with the wake word (WakeWord.h, e.g.
	// "OBS start recording") are ignored; otherwise asserts (speech-heard "words") with the wake word removed,
	// the text in lowercase and without punctuation, then runs the rules.
	void Heard(const std::wstring& text);
	// Handler for the CLIPS function (obs-request "RequestType" ["{json requestData}"]).
	// jsonData is "" when the rule gave none. Return false when the request was not sent.
	void SetObsRequestHandler(std::function<bool(const std::string& requestType, const std::string& jsonData)> handler);
	// Handler for the CLIPS function (app-action "name"), which runs an OBS-Talk action such as
	// "show-main-window". Return false when the action is unknown or could not be started.
	void SetAppActionHandler(std::function<bool(const std::string& action)> handler);
	// Handler for the CLIPS function (video-adjust "Source" setting action), which changes a video setting of a source
	// (see VideoSettings::Adjust). Return false when the change could not be started.
	void SetVideoAdjustHandler(std::function<bool(const std::string& source, const std::string& setting, const std::string& action)> handler);
	// Called now and whenever they change with the phrases of every (speech-command (phrase ...)) and
	// (scene-switch-phrase (phrase ...)) fact in working memory, normalized like Heard, so the speech recognizer
	// can listen for them as commands.
	void SetCommandPhrasesHandler(std::function<void(const std::vector<std::wstring>& phrases)> handler);

	// Engine state, facts and recent engine messages, for the rules editor.
	std::wstring LiveView();
	// One line about the engine, e.g. "CLIPS 6.4 running with 20 rule(s) and 75 fact(s).", for the Status window.
	std::wstring EngineSummary();
	// The facts in working memory, one per line ("" when there are none or the engine is not running).
	std::wstring FactsText();
	// Evaluates a read-only CLIPS expression in the live engine without showing it in the console, the live view or
	// the Status window; 'output' is what it printed (to t or as errors). Returns false when the engine is not
	// running or the expression failed (e.g. its deftemplate does not exist). Used by the help window to list
	// the user's speech commands, e.g. (do-for-all-facts ((?f speech-command)) TRUE (printout t ?f:phrase crlf)).
	bool Query(const std::wstring& expression, std::wstring& output);

	// Opens (or brings forward) the CLIPS rules editor window.
	void OpenEditor(HWND owner);
	// Opens the CLIPS console: type commands such as (facts) or (rules) to run
	// them in the live rules engine.
	void OpenConsole(HWND owner);
	// Asks about unsaved rules edits before the application closes; false = cancel.
	bool ConfirmClose();
}
