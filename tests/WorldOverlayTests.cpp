// Rules behind Danger Rings, Skill Range Rings and Loot Beacons.
#include <WorldOverlayLogic.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace gwr::world_overlay;
using Catch::Approx;

TEST_CASE("Skill rings: shouts get earshot, targeted spells their AoE at the target", "[world_overlay]")
{
    SkillArea shout;
    shout.shout_like = true;
    shout.aoe_range = kEarshot;  // same radius as earshot: one ring
    auto rings = SkillRings(shout);
    REQUIRE(rings.size() == 1);
    CHECK(rings[0].kind == RingKind::Earshot);
    CHECK_FALSE(rings[0].at_target);

    SkillArea fireball;
    fireball.spell_like = true;
    fireball.targets_other = true;
    fireball.aoe_range = 156.f;
    rings = SkillRings(fireball);
    REQUIRE(rings.size() == 1);
    CHECK(rings[0].kind == RingKind::Aoe);
    CHECK(rings[0].radius == Approx(156.f));
    CHECK(rings[0].at_target);
}

TEST_CASE("Skill rings: rituals, spawn offsets and party-wide ranges", "[world_overlay]")
{
    SkillArea ritual;
    ritual.ritual = true;
    ritual.const_effect = 10.f;  // spawn offset, not a ring
    auto rings = SkillRings(ritual);
    REQUIRE(rings.size() == 1);
    CHECK(rings[0].radius == Approx(kSpiritRange));
    CHECK(rings[0].kind == RingKind::Effect);

    SkillArea party_wide;
    party_wide.aoe_range = 5000.f;
    CHECK(SkillRings(party_wide).empty());

    SkillArea stale;  // Double Dragon: radius lives in const_effect
    stale.spell_like = true;
    stale.stale_aoe = true;
    stale.aoe_range = 9999.f;
    stale.const_effect = 240.f;
    rings = SkillRings(stale);
    REQUIRE(rings.size() == 1);
    CHECK(rings[0].radius == Approx(240.f));
    CHECK(rings[0].kind == RingKind::Aoe);
}

TEST_CASE("Danger envelope fades in, out and pulses", "[world_overlay]")
{
    CHECK(DangerEnvelope(0.f, 5000.f, 0.f, 0.f) == Approx(0.f));
    CHECK(DangerEnvelope(100.f, 5000.f, 0.f, 0.f) == Approx(0.5f));
    CHECK(DangerEnvelope(1000.f, 5000.f, 0.f, 0.f) == Approx(1.f));
    CHECK(DangerEnvelope(4800.f, 5000.f, 0.f, 0.f) == Approx(0.5f));
    CHECK(DangerEnvelope(6000.f, 5000.f, 0.f, 0.f) == Approx(0.f));
    const float pulsed = DangerEnvelope(1000.f, 5000.f, 0.25f, 1.f);  // sin peak
    CHECK(pulsed == Approx(1.f));
    CHECK(DangerEnvelope(1000.f, 5000.f, 0.75f, 1.f) == Approx(0.6f));
}

TEST_CASE("Name patterns: plain text and regular expressions", "[world_overlay]")
{
    NamePattern plain("glob of ECTO");
    CHECK(plain.Valid());
    CHECK(plain.Matches("Glob of Ectoplasm"));
    CHECK_FALSE(plain.Matches("Obsidian Shard"));

    NamePattern regex("/^superb charr carving$/");
    CHECK(regex.Valid());
    CHECK(regex.Matches("Superb Charr Carving"));
    CHECK_FALSE(regex.Matches("2 Superb Charr Carvings"));

    NamePattern sensitive("/Scroll/I");
    CHECK(sensitive.Matches("Passage Scroll to the Deep"));
    CHECK_FALSE(sensitive.Matches("passage scroll"));

    CHECK_FALSE(NamePattern("/[unclosed/").Valid());
    CHECK_FALSE(NamePattern("").Valid());
}

TEST_CASE("Trader price ids for materials and upgrades", "[world_overlay]")
{
    CHECK(std::string(TraderPriceId(11, 0x1985, {})) == "0b1985");  // Jadeite Shard by type/model
    CHECK(TraderPriceId(11, 0xFFFF, {}) == nullptr);
    const std::vector<uint32_t> mods = {0x12345678, 0x25300423};  // Rune of Attunement
    CHECK(std::string(TraderPriceId(0, 0, mods)) == "08038225300423");
    CHECK(TraderPriceId(0, 0, {}) == nullptr);
}

TEST_CASE("Trader quotes JSON", "[world_overlay]")
{
    const auto prices = ParseTraderQuotes(R"({"buy":{"0b1985":{"p":50}},"sell":{"0b1985":{"p":120.7,"t":1},"08038225300423":{"p":0}}})");
    REQUIRE(prices.size() == 1);
    CHECK(prices.at("0b1985") == 120);
    CHECK(ParseTraderQuotes("not json").empty());
}

TEST_CASE("Trader quotes JSON: buy and sell", "[world_overlay]")
{
    const auto table = ParseTraderQuoteTable(
        R"({"buy":{"0b0399":{"t":1,"p":450,"m":"0b0399"}},"sell":{"0b0399":{"t":1,"p":350,"m":"0b0399","s":1},"0a009224d00a01":{"p":0}},"updated_at":5})");
    REQUIRE(table.buy.size() == 1);
    REQUIRE(table.sell.size() == 1);
    CHECK(table.buy.at("0b0399") == 450);
    CHECK(table.sell.at("0b0399") == 350);
    CHECK(ParseTraderQuoteTable("not json").buy.empty());
}
