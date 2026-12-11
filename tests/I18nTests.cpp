#include <gwr/I18n.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

using namespace gwr;

namespace {
// Restores the language a test changed.
struct LanguageGuard {
    i18n::Language saved = i18n::Current();
    ~LanguageGuard() { i18n::SetLanguage(saved); }
};
}

TEST_CASE("English returns the key itself")
{
    LanguageGuard guard;
    i18n::SetLanguage(i18n::Language::English);
    const char* key = "Unload";
    CHECK(TR(key) == key);
    const char* id = "Notes##gwr";
    CHECK(TR(id) == id);  // ids stay exactly as they were before translations existed
}

TEST_CASE("German translates, keeps unknown text and pure ids")
{
    LanguageGuard guard;
    i18n::SetLanguage(i18n::Language::German);
    CHECK(std::string_view(TR("Unload")) == "Entladen");
    CHECK(std::string_view(TR("Language")) == "Sprache");
    CHECK(std::string_view(TR("no translation for this text")) == "no translation for this text");
    CHECK(std::string_view(TR("##only_an_id")) == "##only_an_id");
}

TEST_CASE("German labels with ids keep a stable id")
{
    LanguageGuard guard;
    i18n::SetLanguage(i18n::Language::German);
    CHECK(std::string_view(TR("Notes##gwr")) == "Notizen###Notes##gwr");
    CHECK(std::string_view(TR("GWR SAK###gwr_settings")) == "GWR SAK###gwr_settings");
    // Cached: the same pointer every frame.
    CHECK(TR("Notes##gwr") == TR("Notes##gwr"));
}

TEST_CASE("Format uses the translated pattern and falls back on a mismatch")
{
    LanguageGuard guard;
    i18n::SetLanguage(i18n::Language::German);
    CHECK(TRF("{} modules found", 7) == "7 Module gefunden");
    CHECK(TRF("{} ({} item{} identified)", std::string("Fertig"), 2, "s") == "Fertig (2 Gegenstände identifiziert)");
    i18n::SetLanguage(i18n::Language::English);
    CHECK(TRF("{} modules found", 7) == "7 modules found");
}

TEST_CASE("Language codes")
{
    CHECK(i18n::FromCode("de") == i18n::Language::German);
    CHECK(i18n::FromCode("en") == i18n::Language::English);
    CHECK(std::string_view(i18n::Code(i18n::Language::German)) == "de");
    CHECK(i18n::FromCode("") == i18n::Language::English);
}
