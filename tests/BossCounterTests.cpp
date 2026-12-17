// Boss counter: kills per boss and map, totals, reset and search.
#include <BossCounterLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::boss_counter;

TEST_CASE("BossCounter: kills are counted per boss and map", "[bosscounter]")
{
    std::vector<Kill> kills;
    Record(kills, "Rragar Maneater", "Rragar Maneater", 54, 1, false, 100);
    Record(kills, "Rragar Maneater", "", 54, 0, true, 200);
    Record(kills, "Rragar Maneater", "Rragar Maneater", 55, 1, false, 300);
    Record(kills, "Fenrir", "Fenrir", 54, 6, false, 150);
    REQUIRE(kills.size() == 3);
    const Kill* k = Find(kills, "Rragar Maneater", 54);
    REQUIRE(k);
    CHECK(k->kills == 2);
    CHECK(k->hard_mode == 1);
    CHECK(k->first == 100);
    CHECK(k->last == 200);
    CHECK(k->local == "Rragar Maneater");  // an empty local name keeps the known one
    CHECK(k->profession == 1);
    CHECK(TotalOf(kills, "Rragar Maneater") == 3);
    CHECK(Count(kills, "Rragar Maneater", 55) == 1);
    CHECK(Count(kills, "Rragar Maneater", 0) == 3);
    CHECK(LastMap(kills, "Rragar Maneater") == 55);
}

TEST_CASE("BossCounter: reset keeps the entries", "[bosscounter]")
{
    std::vector<Kill> kills;
    Record(kills, "A", "A", 1, 0, true, 1);
    Record(kills, "A", "A", 2, 0, false, 2);
    CHECK(Reset(kills, "A", 1));
    CHECK(Count(kills, "A", 1) == 0);
    CHECK(Count(kills, "A", 2) == 1);
    CHECK(kills.size() == 2);
    CHECK(Reset(kills, "A", 0));
    CHECK(TotalOf(kills, "A") == 0);
    CHECK_FALSE(Reset(kills, "A", 0));
}

TEST_CASE("BossCounter: search and totals", "[bosscounter]")
{
    std::vector<Kill> kills;
    Record(kills, "Rragar Maneater", "Rragar Menschenfresser", 54, 1, false, 100);
    Record(kills, "Rragar Maneater", "Rragar Menschenfresser", 55, 1, false, 300);
    CHECK(Matches(kills[0], "maneater"));
    CHECK(Matches(kills[0], "menschen"));
    CHECK_FALSE(Matches(kills[0], "fenrir"));
    const auto totals = Totals({&kills[0], &kills[1]});
    REQUIRE(totals.size() == 1);
    CHECK(totals[0].kills == 2);
    CHECK(totals[0].maps.size() == 2);
    CHECK(totals[0].last_map == 55);
}
