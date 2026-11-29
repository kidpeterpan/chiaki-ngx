// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include <trans/Languages.hpp>

#include <cctype>
#include <string>

namespace trans {

namespace {

std::string lowered(std::string_view text)
{
	size_t begin = 0;
	size_t end = text.size();
	while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
		++begin;
	while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
		--end;
	std::string out(text.substr(begin, end - begin));
	for (char &c : out)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return out;
}

} // namespace

const std::vector<LanguageInfo> &languages()
{
	// code, iso3, name, google, deepl, nllb. Chinese is Simplified. The DeepL code for Thai is
	// passed through as before; whether DeepL accepts it is the API's answer, not ours.
	static const std::vector<LanguageInfo> table = {
		{"th", "tha", "Thai", "th", "TH", "tha_Thai"},
		{"en", "eng", "English", "en", "EN-US", "eng_Latn"},
		{"ja", "jpn", "Japanese", "ja", "JA", "jpn_Jpan"},
		{"ko", "kor", "Korean", "ko", "KO", "kor_Hang"},
		{"zh", "zho", "Chinese", "zh-CN", "ZH-HANS", "zho_Hans"},
		{"hu", "hun", "Hungarian", "hu", "HU", "hun_Latn"},
		{"de", "deu", "German", "de", "DE", "deu_Latn"},
		{"fr", "fra", "French", "fr", "FR", "fra_Latn"},
		{"es", "spa", "Spanish", "es", "ES", "spa_Latn"},
		{"ru", "rus", "Russian", "ru", "RU", "rus_Cyrl"},
	};
	return table;
}

const LanguageInfo *findLanguage(std::string_view key)
{
	const std::string wanted = lowered(key);
	if (wanted.empty())
		return nullptr;
	for (const LanguageInfo &info : languages())
	{
		if (wanted == info.code || wanted == info.iso3 || wanted == lowered(info.name))
			return &info;
	}
	return nullptr;
}

const LanguageInfo &languageOrDefault(std::string_view key)
{
	const LanguageInfo *found = findLanguage(key);
	return found ? *found : languages().front();
}

} // namespace trans
