// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include <trans/Languages.hpp>

#include <algorithm>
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

// Next code point of `text` starting at `pos`, advancing `pos`. Malformed bytes decode as U+FFFD
// one byte at a time, so a bad sequence can never stall or overrun the scan.
char32_t nextCodePoint(std::string_view text, size_t &pos)
{
	const auto byte = [&](size_t index) { return static_cast<unsigned char>(text[index]); };
	const unsigned char lead = byte(pos);
	size_t length = 1;
	char32_t value = lead;
	if (lead >= 0xF0 && lead < 0xF8)
	{
		length = 4;
		value = lead & 0x07;
	}
	else if (lead >= 0xE0)
	{
		length = 3;
		value = lead & 0x0F;
	}
	else if (lead >= 0xC0)
	{
		length = 2;
		value = lead & 0x1F;
	}
	else if (lead >= 0x80)
	{
		++pos;
		return 0xFFFD;
	}
	if (length > 1 && pos + length <= text.size())
	{
		for (size_t i = 1; i < length; ++i)
		{
			if ((byte(pos + i) & 0xC0) != 0x80)
			{
				++pos;
				return 0xFFFD;
			}
			value = (value << 6) | (byte(pos + i) & 0x3F);
		}
		pos += length;
		return value;
	}
	if (length > 1)
	{
		++pos;
		return 0xFFFD;
	}
	++pos;
	return value;
}

const LanguageInfo *byCode(const char *code)
{
	return findLanguage(code);
}

} // namespace

const std::vector<LanguageInfo> &languages()
{
	// code, iso3, name, google, deepl, nllb, ocrspace. Chinese is Simplified. The DeepL code for Thai
	// is passed through as before; whether DeepL accepts it is the API's answer, not ours.
	static const std::vector<LanguageInfo> table = {
		{"th", "tha", "Thai", "th", "TH", "tha_Thai", "tha"},
		{"en", "eng", "English", "en", "EN-US", "eng_Latn", "eng"},
		{"ja", "jpn", "Japanese", "ja", "JA", "jpn_Jpan", "jpn"},
		{"ko", "kor", "Korean", "ko", "KO", "kor_Hang", "kor"},
		{"zh", "zho", "Chinese", "zh-CN", "ZH-HANS", "zho_Hans", "chs"},
		{"hu", "hun", "Hungarian", "hu", "HU", "hun_Latn", "hun"},
		{"de", "deu", "German", "de", "DE", "deu_Latn", "ger"},
		{"fr", "fra", "French", "fr", "FR", "fra_Latn", "fre"},
		{"es", "spa", "Spanish", "es", "ES", "spa_Latn", "spa"},
		{"ru", "rus", "Russian", "ru", "RU", "rus_Cyrl", "rus"},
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

bool isAutoLanguage(std::string_view key)
{
	const std::string wanted = lowered(key);
	return wanted.empty() || wanted == kAutoLanguage;
}

std::string sourceOrAuto(std::string_view key)
{
	const LanguageInfo *found = findLanguage(key);
	return found ? std::string(found->code) : std::string(kAutoLanguage);
}

const LanguageInfo *guessLanguage(std::string_view utf8)
{
	// One counter per script, so a stray character of another script cannot decide the language: an
	// English line with a single "ー" is still English. Kana and Han share a bucket (both read as ja).
	size_t japanese = 0, hangul = 0, thai = 0, cyrillic = 0, latin = 0;
	bool hungarian = false, german = false, spanish = false, french = false;
	size_t pos = 0;
	while (pos < utf8.size())
	{
		const char32_t c = nextCodePoint(utf8, pos);
		if (c == 0x30FB || c == 0x30FC) // ・ ー: punctuation-like marks that OCR also emits on Latin text
			continue;
		if ((c >= 0x3040 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9F) ||
			(c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF))
			++japanese;
		else if ((c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F))
			++hangul;
		else if (c >= 0x0E00 && c <= 0x0E7F)
			++thai;
		else if (c >= 0x0400 && c <= 0x04FF)
			++cyrillic;
		else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7))
		{
			++latin;
			switch (c)
			{
				case 0x0151: case 0x0150: case 0x0171: case 0x0170: // ő Ő ű Ű
					hungarian = true;
					break;
				case 0x00DF: case 0x1E9E: case 0x00E4: case 0x00C4: // ß ẞ ä Ä
				case 0x00F6: case 0x00D6: case 0x00FC: case 0x00DC: // ö Ö ü Ü: German unless ő/ű settle it
					german = true;
					break;
				case 0x00F1: case 0x00D1: // ñ Ñ
					spanish = true;
					break;
				case 0x00E0: case 0x00E2: case 0x00E7: case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB:
				case 0x00EE: case 0x00EF: case 0x00F4: case 0x00FB: case 0x0153: // à â ç è é ê ë î ï ô û œ
					french = true;
					break;
				default:
					break;
			}
		}
		else if (c == 0x00BF || c == 0x00A1) // ¿ ¡
			spanish = true;
	}
	// The largest script wins; on a tie the earlier of ja, ko, th, ru, latin does.
	const size_t most = std::max({japanese, hangul, thai, cyrillic, latin});
	if (most == 0)
		return nullptr;
	if (japanese == most)
		return byCode("ja");
	if (hangul == most)
		return byCode("ko");
	if (thai == most)
		return byCode("th");
	if (cyrillic == most)
		return byCode("ru");
	if (hungarian)
		return byCode("hu");
	if (german)
		return byCode("de");
	if (spanish)
		return byCode("es");
	if (french)
		return byCode("fr");
	return byCode("en");
}

std::string resolveNllbSource(std::string_view configured, std::string_view text)
{
	if (!isAutoLanguage(configured))
		return std::string(configured);
	const LanguageInfo *guess = guessLanguage(text);
	return guess ? guess->nllb : "jpn_Jpan";
}

} // namespace trans
