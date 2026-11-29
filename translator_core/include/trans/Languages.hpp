// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
// The one table of translation target languages. Every backend and the UI read the
// language codes they need from here, so adding a language is adding a row.
#pragma once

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
};

// Selectable output languages, in UI order. The first row is the default.
const std::vector<LanguageInfo> &languages();

// Looks a language up by code, iso3 alias or English name (case-insensitive,
// surrounding whitespace ignored). nullptr when the key is not in the table.
const LanguageInfo *findLanguage(std::string_view key);

// findLanguage(), or the default (first) row when the key is empty or unknown. Used for values read
// back from settings, where an old or hand-edited entry must not leave the app without a target.
const LanguageInfo &languageOrDefault(std::string_view key);

} // namespace trans
