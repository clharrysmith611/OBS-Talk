// WakeWord.h : The wake word every speech command must start with, e.g. "OBS start recording" or
// "O B S start recording". Used by the speech recognizer's command grammar and by ClipsEngine::Heard.

#pragma once

#include <string>
#include <vector>

namespace WakeWord
{
	// The wake word as shown to the user.
	constexpr wchar_t Name[] = L"OBS";

	// The wake word as normalized speech (lowercase words, digits and apostrophes, single spaces), including
	// how the Windows recognizer may write or mishear "OBS" / "O B S" (for example "ok").
	inline const std::vector<std::wstring>& Variants()
	{
		static const std::vector<std::wstring> variants = {
			L"obs", L"o b s", L"ob s", L"o bs", L"ob's", L"o b's",
			L"oh b s", L"oh bs", L"oh be s", L"o be s", L"o bee ess", L"oh bee ess",
			L"abs", L"ops",
			L"ok", L"okay", L"o k", L"oh k", L"oh kay",
		};
		return variants;
	}

	// Removes the leading wake word(s) from normalized speech: "o b s start recording" -> "start recording",
	// "ok obs start recording" -> "start recording". Returns false (text unchanged) unless the text starts
	// with a wake word followed by more words.
	inline bool Strip(std::wstring& text)
	{
		bool stripped = false;
		for (;;)
		{
			size_t longest = 0;
			for (const auto& v : Variants())
				if (v.size() > longest && text.size() > v.size() + 1 && text.compare(0, v.size(), v) == 0 &&
					text[v.size()] == L' ')
					longest = v.size();
			if (longest == 0)
				return stripped;
			text.erase(0, longest + 1);
			stripped = true;
		}
	}
}
