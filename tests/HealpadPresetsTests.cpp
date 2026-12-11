// Ported from GWR-Hub Tests/healbot/HealbotPresetsTests.java.
#include <HealpadPresets.h>

#include <gwr/Json.h>

#include <catch2/catch_test_macros.hpp>

#include <format>

using namespace gwr::healpad;

namespace {
Preset Named(std::string name)
{
    Preset p;
    p.name = std::move(name);
    p.Sanitize();
    return p;
}

std::vector<std::string> NamesOf(const std::vector<Preset>& list)
{
    std::vector<std::string> out;
    for (const auto& p : list) out.push_back(p.name);
    return out;
}
}

TEST_CASE("names are trimmed, spaces collapsed and length limited")
{
    CHECK(NormalizeName("  Monk   healer \t") == "Monk healer");
    CHECK(NormalizeName("").empty());
    CHECK(NormalizeName("abcdefghij abcdefghij abcdefghij abcdefghij").size() == kMaxNameLength);
    CHECK(NormalizeName("abcdefghij abcdefghij abcdefghi xyz") == "abcdefghij abcdefghij abcdefghi");
}

TEST_CASE("empty names are rejected")
{
    CHECK_FALSE(ValidateName("").empty());
    CHECK_FALSE(ValidateName(NormalizeName("   ")).empty());
    CHECK(ValidateName("Prot").empty());
}

TEST_CASE("put adds presets sorted by name, ignoring case")
{
    std::vector<Preset> list;
    CHECK(Put(list, Named("zeta")) == PutResult::Added);
    CHECK(Put(list, Named("Alpha")) == PutResult::Added);
    CHECK(Put(list, Named("beta")) == PutResult::Added);
    CHECK(NamesOf(list) == std::vector<std::string>{"Alpha", "beta", "zeta"});
}

TEST_CASE("put replaces a preset with the same name regardless of case")
{
    std::vector<Preset> list;
    Put(list, Named("Monk"));
    auto p = Named("MONK");
    p.cols = 8;
    CHECK(Put(list, p) == PutResult::Replaced);
    REQUIRE(list.size() == 1);
    CHECK(list[0].name == "MONK");
    CHECK(list[0].cols == 8);
}

TEST_CASE("put refuses new presets when full but still replaces")
{
    std::vector<Preset> list;
    for (size_t i = 0; i < kMaxPresets; ++i) CHECK(Put(list, Named(std::format("p{}", i))) == PutResult::Added);
    CHECK(Put(list, Named("one more")) == PutResult::Full);
    CHECK(list.size() == kMaxPresets);
    CHECK(Put(list, Named("P3")) == PutResult::Replaced);
}

TEST_CASE("remove and indexOf find names ignoring case and extra spaces")
{
    std::vector<Preset> list;
    Put(list, Named("Monk healer"));
    CHECK(IndexOf(list, "  monk   HEALER ") == 0);
    CHECK(IndexOf(list, "monk") == -1);
    CHECK_FALSE(Remove(list, "other"));
    CHECK(Remove(list, "MONK HEALER"));
    CHECK(list.empty());
}

TEST_CASE("sanitize clamps numbers and fits keys, slots and colors to columns and party members")
{
    Preset p;
    p.name = " x ";
    p.mode = "something";
    p.cols = 2;
    p.delay_ms = 5;
    p.keys = {" F2 ", "", "3", "4"};
    p.row_keys = {"F1"};
    p.colors = {1, 42, 3};
    p.slots = {9};
    p.Sanitize();
    CHECK(p.name == "x");
    CHECK(p.mode == "direct");
    CHECK(p.delay_ms == layout::kMinDelayMs);
    CHECK(p.keys == std::vector<std::string>{"F2", ""});
    CHECK(p.row_keys.size() == static_cast<size_t>(layout::kSelectKeys));
    CHECK(p.row_keys[0] == "F1");
    CHECK(p.row_keys[1].empty());
    CHECK(p.colors == std::vector<int>{1, layout::kColorNone});
    CHECK(p.slots == std::vector<int>{8, 2});
}

TEST_CASE("sanitize fills missing column keys with defaults")
{
    Preset p;
    p.cols = 3;
    p.keys = {"q"};
    p.Sanitize();
    CHECK(p.keys == std::vector<std::string>{"q", "2", "3"});
    CHECK(p.colors.size() == 3);
}

TEST_CASE("old settings with rows, rect and edit mode still load")
{
    Preset p;
    REQUIRE(gwr::json::FromString(R"({"name":"old","rows":6,"cols":3,"rect":[1,2,300,200],"edit_mode":true})", p));
    p.Sanitize();
    CHECK(p.name == "old");
    CHECK(p.cols == 3);
    CHECK(p.row_keys.size() == static_cast<size_t>(layout::kSelectKeys));
}

TEST_CASE("presets survive a JSON round trip")
{
    std::vector<Preset> list;
    auto p = Named("Prot bond");
    p.mode = "keys";
    p.row_keys[0] = "F1";
    p.cols = 5;
    Put(list, p);
    const auto json = gwr::json::ToString(list);
    std::vector<Preset> back;
    REQUIRE(gwr::json::FromString(json, back));
    REQUIRE(back.size() == 1);
    CHECK(back[0].mode == "keys");
    CHECK(back[0].row_keys[0] == "F1");
    CHECK(back[0].cols == 5);
}
