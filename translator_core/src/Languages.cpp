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

// Evidence for each Latin-script language that one letter gives. Strong letters weigh 2, letters shared
// with other languages weigh 1; the decision rule is in guessLanguage().
struct LatinScore
{
	int de = 0, fr = 0, es = 0, hu = 0;
};

void scoreLatin(char32_t c, LatinScore &score)
{
	if (c == 0x1E9E) // ẞ
		c = 0xDF;
	else if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || c == 0x150 || c == 0x170 || c == 0x152)
		c += (c >= 0xC0 && c <= 0xDE) ? 0x20 : 1; // fold the upper-case forms we score
	switch (c)
	{
		case 0xDF: score.de += 2; break;                                // ß
		case 0xE4: score.de += 1; break;                                // ä
		case 0xF6: case 0xFC: score.de += 1; score.hu += 1; break;      // ö ü
		case 0x151: case 0x171: score.hu += 2; break;                   // ő ű
		case 0xE1: case 0xED: case 0xF3: case 0xFA:                     // á í ó ú
			score.es += 1; score.hu += 1; break;
		case 0xE9: score.fr += 1; score.es += 1; score.hu += 1; break;  // é
		case 0xF1: case 0xBF: case 0xA1: score.es += 2; break;          // ñ ¿ ¡
		case 0xE7: case 0x153: score.fr += 2; break;                    // ç œ
		case 0xE0: case 0xE2: case 0xE8: case 0xEA: case 0xEB: case 0xEE: case 0xEF: case 0xF4: case 0xF9:
		case 0xFB: case 0xFF:                                           // à â è ê ë î ï ô ù û ÿ
			score.fr += 1; break;
		default: break;
	}
}

// Characters that exist in Simplified Chinese only. Japanese uses different (shinjitai) forms for these
// words, so one of them in kana-free Han text means Chinese. Characters both languages share, such as 会
// 国 学 来, are deliberately left out.
bool isSimplifiedOnly(char32_t c)
{
	static const std::u32string chars = U"们这说个时为对还过开见吗么样现动经发长问间关机门书车东实无听请谢";
	return chars.find(c) != std::u32string::npos;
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
	size_t kana = 0, han = 0, simplified = 0, hangul = 0, thai = 0, cyrillic = 0, latin = 0;
	LatinScore latin_score;
	size_t pos = 0;
	while (pos < utf8.size())
	{
		const char32_t c = nextCodePoint(utf8, pos);
		if (c == 0x30FB || c == 0x30FC) // ・ ー: punctuation-like marks that OCR also emits on Latin text
			continue;
		if ((c >= 0x3040 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9F))
			++kana;
		else if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF))
		{
			++han;
			if (isSimplifiedOnly(c))
				++simplified;
		}
		else if ((c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F))
			++hangul;
		else if (c >= 0x0E00 && c <= 0x0E7F)
			++thai;
		else if (c >= 0x0400 && c <= 0x04FF)
			++cyrillic;
		else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) || c == 0x1E9E)
		{
			++latin;
			scoreLatin(c, latin_score);
		}
		else if (c == 0x00BF || c == 0x00A1) // ¿ ¡ are not letters but only Spanish uses them
			scoreLatin(c, latin_score);
	}
	// The largest script wins; on a tie the earlier of ja, ko, th, ru, latin does.
	const size_t japanese = kana + han;
	const size_t most = std::max({japanese, hangul, thai, cyrillic, latin});
	if (most == 0)
		return nullptr;
	if (japanese == most)
		return findLanguage(kana == 0 && simplified > 0 ? "zh" : "ja");
	if (hangul == most)
		return findLanguage("ko");
	if (thai == most)
		return findLanguage("th");
	if (cyrillic == most)
		return findLanguage("ru");

	// Latin: a language needs real evidence. One accented name ("Pokémon", "Jürgen") must not move a whole
	// English line, so the winner needs a score of at least 2 and at least one point per eight letters.
	// On a tie the earlier of de, fr, es, hu wins.
	struct Candidate { const char *code; int score; };
	const Candidate candidates[] = {{"de", latin_score.de}, {"fr", latin_score.fr},
		{"es", latin_score.es}, {"hu", latin_score.hu}};
	const Candidate *best = &candidates[0];
	for (const Candidate &candidate : candidates)
	{
		if (candidate.score > best->score)
			best = &candidate;
	}
	if (best->score >= 2 && static_cast<size_t>(best->score) * 8 >= latin)
		return findLanguage(best->code);
	return findLanguage("en");
}

std::string resolveNllbSource(std::string_view configured, std::string_view text)
{
	if (!isAutoLanguage(configured))
		return std::string(configured);
	const LanguageInfo *guess = guessLanguage(text);
	return guess ? guess->nllb : "jpn_Jpan";
}

SourceWarning sourceWarning(std::string_view source, std::string_view target, bool local_ocr_limited)
{
	const LanguageInfo *from = findLanguage(source);
	if (!from)
		return SourceWarning::None;
	if (const LanguageInfo *to = findLanguage(target); to == from)
		return SourceWarning::SameAsTarget;
	const std::string code = from->code;
	if (local_ocr_limited && (code == "ko" || code == "th" || code == "ru"))
		return SourceWarning::LocalOcrCannotRead;
	return SourceWarning::None;
}

} // namespace trans
