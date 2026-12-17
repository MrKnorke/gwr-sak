// Traders on the world map: which NPCs are traders and which quotes they deal in.
#include <TraderLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <string_view>

using namespace gwr;
using namespace gwr::traders;

TEST_CASE("Traders: kind from the NPC's name", "[traders]")
{
    CHECK(Classify("Rare Material Trader") == Kind::RareMaterialTrader);
    CHECK(Classify("Hassin [Rare Material Trader]") == Kind::RareMaterialTrader);
    CHECK(Classify("Material Trader") == Kind::MaterialTrader);
    CHECK(Classify("rune trader") == Kind::RuneTrader);
    CHECK(Classify("Dye Trader") == Kind::DyeTrader);
    CHECK(Classify("Scroll Trader") == Kind::ScrollTrader);
    CHECK(Classify("Xunlai Agent") == Kind::XunlaiAgent);
    CHECK(Classify("Weaponsmith") == Kind::Weaponsmith);
    CHECK(Classify("Armorer") == Kind::Armorer);
    CHECK(Classify("Skill Trainer") == Kind::SkillTrainer);
    CHECK(Classify("Zytka [Skills]") == Kind::SkillTrainer);
    CHECK(Classify("Merchant") == Kind::Merchant);
    CHECK(Classify("Ascalon Guard") == Kind::None);
    CHECK(Classify("") == Kind::None);
}

TEST_CASE("Traders: quotes per kind", "[traders]")
{
    const auto common = QuotedItems(Kind::MaterialTrader);
    REQUIRE(common.size() == 11);
    for (const auto* e : common) CHECK(QuotedPerTen(*e));
    CHECK(std::string_view(common.front()->name) == "Bone");

    const auto rare = QuotedItems(Kind::RareMaterialTrader);
    CHECK(rare.size() == 25);
    for (const auto* e : rare) CHECK_FALSE(QuotedPerTen(*e));

    const auto dyes = QuotedItems(Kind::DyeTrader);
    CHECK(dyes.size() == 11);
    CHECK(std::string_view(dyes.front()->name).starts_with("Vial of Dye"));

    CHECK(QuotedItems(Kind::RuneTrader).size() > 150);
    CHECK(QuotedItems(Kind::Merchant).empty());
    CHECK(std::string_view(KindName(Kind::RareMaterialTrader)) == "Rare Material Trader");
}
