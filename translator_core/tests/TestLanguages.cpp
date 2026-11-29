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
