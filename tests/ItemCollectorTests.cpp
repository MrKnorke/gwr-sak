// Item collector: parsing item descriptions into best stats and best weapon damage.
#include <ItemCollectorLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::item_collector;

TEST_CASE("ItemCollector: description lines are split on markup", "[itemcollector]")
{
    const auto lines = SplitLines("<c=@ItemCommon>Sword Damage: 15-22</c><br><c=@ItemEnhance>Damage +15% (while Enchanted)</c>\nRequires 9 Swordsmanship");
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == "Sword Damage: 15-22");
    CHECK(lines[1] == "Damage +15% (while Enchanted)");
}

TEST_CASE("ItemCollector: damage ranges", "[itemcollector]")
{
    int mn = 0, mx = 0;
    CHECK(ParseDamage("Sword Damage: 15-22", mn, mx));
    CHECK(mn == 15);
    CHECK(mx == 22);
    CHECK(ParseDamage("Bow Damage: 9 \xE2\x80\x93 14", mn, mx));
    CHECK(mx == 14);
    CHECK_FALSE(ParseDamage("Damage +15% (while Enchanted)", mn, mx));
}

TEST_CASE("ItemCollector: keeps the best value per stat line and the best damage", "[itemcollector]")
{
    Entry e;
    CHECK(Merge(e, {"Sword Damage: 15-22", "Damage +12% (while Enchanted)", "Requires 9 Swordsmanship", "Value: 100 gold"}));
    CHECK(e.stats.size() == 1);
    CHECK(Merge(e, {"Sword Damage: 14-22", "Damage +15% (while Enchanted)"}));
    CHECK(e.best_max == 22);
    CHECK(e.best_min == 15);  // 14-22 does not beat 15-22
    CHECK(e.stats.size() == 1);
    CHECK(e.stats[0].best == 15);
    CHECK(e.stats[0].label == "Damage +#% (while Enchanted)");
    CHECK_FALSE(Merge(e, {"Damage +10% (while Enchanted)"}));
    CHECK(Merge(e, {"Sword Damage: 16-22"}));
    CHECK(e.best_min == 16);
}

TEST_CASE("ItemCollector: upgrades over all items", "[itemcollector]")
{
    Entry a, b;
    a.name = "Sword";
    b.name = "Staff";
    Merge(a, {"Armor +5"});
    Merge(b, {"Armor +7"});
    const auto up = Upgrades({a, b});
    REQUIRE(up.size() == 1);
    CHECK(up[0].stat.best == 7);
    CHECK(up[0].item == "Staff");
}
