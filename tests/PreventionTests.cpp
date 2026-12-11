// Damage prevented by protection effects, reconstructed from the observed hit.
#include <PreventionLogic.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace gwr::prevention;
using Catch::Approx;

TEST_CASE("no layers: nothing prevented")
{
    const auto r = Unmitigate(80, 500, true, {}, std::nullopt);
    CHECK(r.raw == Approx(80));
    CHECK(r.prevented.empty());
    CHECK_FALSE(r.capped);
}

TEST_CASE("flat reduction is credited in full")
{
    const std::vector<Layer> l{{Kind::Flat, 18}};
    const auto r = Unmitigate(42, 500, true, l, std::nullopt);
    CHECK(r.prevented[0] == Approx(18));
    CHECK(r.raw == Approx(60));
    CHECK(Mitigate(60, 500, true, l) == Approx(42));
}

TEST_CASE("percent reduction")
{
    const std::vector<Layer> l{{Kind::Percent, 0.5f}};
    const auto r = Unmitigate(40, 500, true, l, std::nullopt);
    CHECK(r.prevented[0] == Approx(40));
    CHECK(r.raw == Approx(80));
}

TEST_CASE("armor: +40 halves damage, not for armor-ignoring damage")
{
    const std::vector<Layer> l{{Kind::Armor, 40}};
    const auto r = Unmitigate(50, 500, true, l, std::nullopt);
    CHECK(r.raw == Approx(100));
    CHECK(r.prevented[0] == Approx(50));
    const auto ignoring = Unmitigate(50, 500, false, l, std::nullopt);
    CHECK(ignoring.raw == Approx(50));
    CHECK(ignoring.prevented[0] == 0);
}

TEST_CASE("armor from several skills stacks only to +25, shared by their armor")
{
    const std::vector<Layer> l{{Kind::Armor, 24}, {Kind::Armor, 16}};
    const float seen = 50 * std::exp2(-25 / 40.0f);
    const auto r = Unmitigate(seen, 500, true, l, std::nullopt);
    CHECK(r.raw == Approx(50));
    CHECK(r.prevented[0] == Approx((50 - seen) * 0.6f));
    CHECK(r.prevented[1] == Approx((50 - seen) * 0.4f));
    CHECK(Mitigate(50, 500, true, l) == Approx(seen));
}

TEST_CASE("a single armor bonus above the stack cap applies in full")
{
    const std::vector<Layer> l{{Kind::Armor, 60}, {Kind::Armor, 20}};
    CHECK(Mitigate(100, 500, true, l) == Approx(100 * std::exp2(-60 / 40.0f)));
}

TEST_CASE("block layers do not change a hit that came through")
{
    const std::vector<Layer> l{{Kind::Block, 0}, {Kind::Flat, 10}};
    const auto r = Unmitigate(40, 500, true, l, std::nullopt);
    CHECK(r.prevented[0] == 0);
    CHECK(r.prevented[1] == Approx(10));
    CHECK(Mitigate(50, 500, true, l) == Approx(40));
}

TEST_CASE("cap below the limit prevents nothing")
{
    const std::vector<Layer> l{{Kind::Cap, 0.10f}};
    const auto r = Unmitigate(30, 500, true, l, 200.0f);
    CHECK_FALSE(r.capped);
    CHECK(r.prevented[0] == 0);
}

TEST_CASE("capped hit uses the attacker's estimate")
{
    const std::vector<Layer> l{{Kind::Cap, 0.10f}};
    const auto r = Unmitigate(50, 500, true, l, 180.0f);
    CHECK(r.capped);
    CHECK(r.estimated);
    CHECK(r.prevented[0] == Approx(130));
    CHECK(r.raw == Approx(180));
    const auto unknown = Unmitigate(50, 500, true, l, std::nullopt);
    CHECK(unknown.capped);
    CHECK_FALSE(unknown.estimated);
    CHECK(unknown.prevented[0] == 0);
}

TEST_CASE("the tightest cap gets the credit")
{
    const std::vector<Layer> l{{Kind::Cap, 0.10f}, {Kind::Cap, 0.05f}};
    const auto r = Unmitigate(25, 500, true, l, 100.0f);
    CHECK(r.prevented[0] == 0);
    CHECK(r.prevented[1] == Approx(75));
}

TEST_CASE("combined layers round-trip")
{
    const std::vector<Layer> l{{Kind::Armor, 20}, {Kind::Percent, 0.3f}, {Kind::Flat, 10}};
    const float raw = 150;
    const float seen = Mitigate(raw, 600, true, l);
    const auto r = Unmitigate(seen, 600, true, l, std::nullopt);
    CHECK(r.raw == Approx(raw));
    float total = 0;
    for (const float p : r.prevented) total += p;
    CHECK(total == Approx(raw - seen));
}

TEST_CASE("cap on top of armor uses the estimate after armor")
{
    const std::vector<Layer> l{{Kind::Armor, 40}, {Kind::Cap, 0.10f}};
    // 200 raw -> 100 after armor -> 50 after the cap.
    const auto r = Unmitigate(50, 500, true, l, 200.0f);
    CHECK(r.prevented[1] == Approx(50));
    CHECK(r.prevented[0] == Approx(100));
    CHECK(r.raw == Approx(200));
}

TEST_CASE("life bond spares the party only the caster's reduction")
{
    const std::vector<Layer> l{{Kind::Redirect, 25}};
    const auto r = Unmitigate(40, 500, true, l, std::nullopt);
    CHECK(r.prevented[0] == Approx(25));
    CHECK(r.raw == Approx(80));
    const auto small = Unmitigate(10, 500, true, l, std::nullopt);
    CHECK(small.prevented[0] == Approx(10));
}
