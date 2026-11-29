// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "TestHarness.hpp"

#include <trans/Languages.hpp>

#include <set>
#include <string>

using namespace trans;

TEST(languages_table_has_unique_codes_and_every_backend_code)
{
	std::set<std::string> codes;
	std::set<std::string> iso3;
	for (const LanguageInfo &info : languages())
	{
		ASSERT_TRUE(codes.insert(info.code).second);
		ASSERT_TRUE(iso3.insert(info.iso3).second);
		ASSERT_TRUE(std::string(info.name).size() > 0);
		ASSERT_TRUE(std::string(info.google).size() > 0);
		ASSERT_TRUE(std::string(info.deepl).size() > 0);
		ASSERT_TRUE(std::string(info.nllb).find('_') != std::string::npos);
		ASSERT_EQ(std::string(info.ocrspace).size(), size_t(3));
	}
	ASSERT_EQ(std::string(languages().front().code), "th");
}

TEST(languages_find_accepts_code_iso3_and_name_in_any_case)
{
	const LanguageInfo *hu = findLanguage("hu");
	ASSERT_TRUE(hu != nullptr);
	ASSERT_EQ(std::string(hu->name), "Hungarian");
	ASSERT_EQ(std::string(hu->nllb), "hun_Latn");
	ASSERT_EQ(std::string(hu->deepl), "HU");
	ASSERT_TRUE(findLanguage("HUN") == hu);
	ASSERT_TRUE(findLanguage("  hungarian ") == hu);
	ASSERT_EQ(std::string(findLanguage("zh")->google), "zh-CN");
	ASSERT_EQ(std::string(findLanguage("en")->deepl), "EN-US");
}

TEST(languages_find_rejects_unknown_and_empty)
{
	ASSERT_TRUE(findLanguage("") == nullptr);
	ASSERT_TRUE(findLanguage("   ") == nullptr);
	ASSERT_TRUE(findLanguage("xx") == nullptr);
	ASSERT_TRUE(findLanguage("auto") == nullptr);
}

TEST(languages_or_default_falls_back_to_the_first_row)
{
	ASSERT_EQ(std::string(languageOrDefault("hu").code), "hu");
	ASSERT_EQ(std::string(languageOrDefault("Hungarian").code), "hu");
	ASSERT_EQ(std::string(languageOrDefault("").code), "th");
	ASSERT_EQ(std::string(languageOrDefault("xx").code), "th");
	ASSERT_TRUE(&languageOrDefault("xx") == &languages().front());
}

TEST(languages_auto_is_not_a_table_row_but_is_recognised)
{
	ASSERT_TRUE(isAutoLanguage("auto"));
	ASSERT_TRUE(isAutoLanguage("  AUTO "));
	ASSERT_TRUE(isAutoLanguage(""));
	ASSERT_TRUE(!isAutoLanguage("ja"));
	ASSERT_TRUE(!isAutoLanguage("Japanese"));
	ASSERT_EQ(std::string(kAutoLanguage), "auto");
}

TEST(languages_source_or_auto_never_falls_back_to_thai)
{
	ASSERT_EQ(sourceOrAuto("ja"), "ja");
	ASSERT_EQ(sourceOrAuto("Korean"), "ko");
	ASSERT_EQ(sourceOrAuto("auto"), "auto");
	ASSERT_EQ(sourceOrAuto(""), "auto");
	ASSERT_EQ(sourceOrAuto("xx"), "auto");
}

TEST(languages_guess_reads_the_script)
{
	ASSERT_EQ(std::string(guessLanguage("こんにちは")->code), "ja");
	ASSERT_EQ(std::string(guessLanguage("漢字とかな交じり")->code), "ja");
	ASSERT_EQ(std::string(guessLanguage("攻撃")->code), "ja");
	ASSERT_EQ(std::string(guessLanguage("안녕하세요")->code), "ko");
	ASSERT_EQ(std::string(guessLanguage("สวัสดีครับ")->code), "th");
	ASSERT_EQ(std::string(guessLanguage("Привет, мир")->code), "ru");
	ASSERT_EQ(std::string(guessLanguage("Where are you going?")->code), "en");
	ASSERT_EQ(std::string(guessLanguage("Das Mädchen ist groß")->code), "de");
	ASSERT_EQ(std::string(guessLanguage("Szívből köszönöm, kedves főnök")->code), "hu");
	ASSERT_EQ(std::string(guessLanguage("¿Dónde está el niño?")->code), "es");
	ASSERT_EQ(std::string(guessLanguage("C'est déjà très bien")->code), "fr");
	// A stray mark of another script does not decide the language; the larger script does.
	ASSERT_EQ(std::string(guessLanguage("Press START ー to continue")->code), "en");
	ASSERT_EQ(std::string(guessLanguage("Level UP！レベルアップしました")->code), "ja");
	ASSERT_EQ(std::string(guessLanguage("Hello 世")->code), "en");
}

TEST(languages_guess_has_no_answer_without_letters_and_survives_bad_utf8)
{
	ASSERT_TRUE(guessLanguage("") == nullptr);
	ASSERT_TRUE(guessLanguage("1234 ... !?") == nullptr);
	ASSERT_TRUE(guessLanguage(std::string("\xE3\x81")) == nullptr);       // truncated sequence
	ASSERT_TRUE(guessLanguage(std::string("\xFF\xFE\x80")) == nullptr);   // stray bytes
	ASSERT_EQ(std::string(guessLanguage(std::string("ab\xE3\x81"))->code), "en");
}

TEST(languages_nllb_source_is_pinned_or_guessed)
{
	ASSERT_EQ(resolveNllbSource("jpn_Jpan", "Hello"), "jpn_Jpan");
	ASSERT_EQ(resolveNllbSource("kor_Hang", "Hello"), "kor_Hang");
	ASSERT_EQ(resolveNllbSource("auto", "Hello"), "eng_Latn");
	ASSERT_EQ(resolveNllbSource("auto", "안녕"), "kor_Hang");
	ASSERT_EQ(resolveNllbSource("auto", "Привет"), "rus_Cyrl");
	ASSERT_EQ(resolveNllbSource("auto", "12345"), "jpn_Jpan");
}

TEST(languages_guess_keeps_english_when_only_a_name_is_accented)
{
	ASSERT_EQ(std::string(guessLanguage("Welcome to Pokémon Center")->code), "en");
	ASSERT_EQ(std::string(guessLanguage("Jürgen is waiting for you")->code), "en");
	ASSERT_EQ(std::string(guessLanguage("Welcome to Café Müller tonight")->code), "en");
	ASSERT_EQ(std::string(guessLanguage("Señor")->code), "es"); // a short line with strong evidence still wins
	ASSERT_EQ(std::string(guessLanguage("The naïve hero's café")->code), "en");
}

TEST(languages_guess_latin_needs_real_evidence_and_breaks_ties_by_order)
{
	ASSERT_EQ(std::string(guessLanguage("Buenos días, señor")->code), "es");
	ASSERT_EQ(std::string(guessLanguage("Où êtes-vous allés, à ce moment-là ?")->code), "fr");
	ASSERT_EQ(std::string(guessLanguage("Müller schön")->code), "de"); // ö/ü score for de and hu equally; de comes first
	ASSERT_EQ(std::string(guessLanguage("Szívből köszönöm, kedves főnök")->code), "hu");
	ASSERT_EQ(std::string(guessLanguage("Größe")->code), "de");
	ASSERT_EQ(std::string(guessLanguage("A long English sentence that mentions the word STRAẞE once")->code),
		"en"); // one strong letter in a long line is under the evidence ratio
	ASSERT_EQ(std::string(guessLanguage("STRAẞE")->code), "de");
}

TEST(languages_guess_han_only_is_chinese_only_with_simplified_only_characters)
{
	ASSERT_EQ(std::string(guessLanguage("你们好,欢迎来到这里")->code), "zh");
	ASSERT_EQ(std::string(guessLanguage("请问,图书馆在哪里?")->code), "zh");
	ASSERT_EQ(std::string(guessLanguage("你好")->code), "ja");            // nothing separates it from Japanese
	ASSERT_EQ(std::string(guessLanguage("学会国来")->code), "ja");        // shared characters do not count
	ASSERT_EQ(std::string(guessLanguage("这はペンです")->code), "ja");    // any kana means Japanese
	ASSERT_EQ(resolveNllbSource("auto", "你们好"), "zho_Hans");
	ASSERT_EQ(resolveNllbSource("auto", "こんにちは"), "jpn_Jpan");
	ASSERT_EQ(resolveNllbSource("zho_Hans", "こんにちは"), "zho_Hans"); // a pinned source is never overridden
}

TEST(languages_source_warning_reports_only_what_is_known)
{
	ASSERT_TRUE(sourceWarning("auto", "th", true) == SourceWarning::None);
	ASSERT_TRUE(sourceWarning("", "th", true) == SourceWarning::None);
	ASSERT_TRUE(sourceWarning("xx", "th", true) == SourceWarning::None);
	ASSERT_TRUE(sourceWarning("ja", "th", true) == SourceWarning::None);
	ASSERT_TRUE(sourceWarning("en", "th", true) == SourceWarning::None);
	ASSERT_TRUE(sourceWarning("en", "en", false) == SourceWarning::SameAsTarget);
	ASSERT_TRUE(sourceWarning("Japanese", "ja", true) == SourceWarning::SameAsTarget); // names and iso3 work too
	ASSERT_TRUE(sourceWarning("ko", "th", true) == SourceWarning::LocalOcrCannotRead);
	ASSERT_TRUE(sourceWarning("th", "en", true) == SourceWarning::LocalOcrCannotRead);
	ASSERT_TRUE(sourceWarning("ru", "en", true) == SourceWarning::LocalOcrCannotRead);
	ASSERT_TRUE(sourceWarning("ko", "th", false) == SourceWarning::None); // a cloud or Screen AI OCR may read it
	ASSERT_TRUE(sourceWarning("ko", "ko", true) == SourceWarning::SameAsTarget); // same-language wins over the OCR note
}
