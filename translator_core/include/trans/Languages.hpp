// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
// The one table of translation target languages. Every backend and the UI read the
// language codes they need from here, so adding a language is adding a row.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace trans {

struct LanguageInfo
{
	const char *code;   // short code stored in settings and sent as TranslationRequest::target_language ("hu")
	const char *iso3;   // three-letter alias accepted on input ("hun")
	const char *name;   // English name: shown in the UI and written into LLM prompts ("Hungarian")
	const char *google; // Google Translate / Cloud Translation code
	const char *deepl;  // DeepL target_lang
	const char *nllb;   // NLLB-200 FLORES code
	const char *ocrspace; // OCR.space `language` code (three letters, not always the ISO one: "chs", "ger")
};

// Source-language setting value meaning "do not pin the language". It is deliberately not a row of
// languages(): it is not an output language and has no code for any backend.
inline constexpr const char *kAutoLanguage = "auto";

// Selectable output languages, in UI order. The first row is the default.
const std::vector<LanguageInfo> &languages();

// Looks a language up by code, iso3 alias or English name (case-insensitive,
// surrounding whitespace ignored). nullptr when the key is not in the table.
const LanguageInfo *findLanguage(std::string_view key);

// findLanguage(), or the default (first) row when the key is empty or unknown. Used for values read
// back from settings, where an old or hand-edited entry must not leave the app without a target.
const LanguageInfo &languageOrDefault(std::string_view key);

// True for "auto" (any case, surrounding whitespace ignored) and for an empty key.
bool isAutoLanguage(std::string_view key);

// Normalises a stored source-language setting: the table code for a known language, otherwise "auto".
// Unlike languageOrDefault() an unknown value must not pin the source to the first row (Thai).
std::string sourceOrAuto(std::string_view key);

// Guesses the language of `utf8` from its characters alone: the script with the most characters wins
// (kana and Han → ja, Hangul → ko, Thai, Cyrillic → ru; ・ and ー are ignored). Han without kana reads as ja
// because this is a Japanese-game tool; Chinese text needs an explicit source. Latin text is told apart by
// a few telltale letters (ő/ű hu, ß/ä/ö/ü de, ñ/¿ es, French accents fr), otherwise en. It is a heuristic
// for backends with no detector of their own. nullptr when the text has no letters.
const LanguageInfo *guessLanguage(std::string_view utf8);

// The NLLB source token for `text`: `configured` when it names a language, otherwise (auto) the guess
// from guessLanguage(), falling back to jpn_Jpan when the text has no letters to go on.
std::string resolveNllbSource(std::string_view configured, std::string_view text);

} // namespace trans
