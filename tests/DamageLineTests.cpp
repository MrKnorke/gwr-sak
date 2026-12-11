// Damage chat lines: direct / degen and direct / regen breakdown, healers, wrapping at the chat limit.
#include <DamageLineLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::damage_line;

TEST_CASE("damage line: split shows direct and degen, nothing to split shows the total")
{
    CHECK(Split(12345, 2345, "degen") == "12345 (direct 10000 / degen 2345)");
    CHECK(Split(12345, 0, "degen") == "12345");
    CHECK(Split(100, 150, "degen") == "100 (direct 0 / degen 100)"); // part never above the total
}

TEST_CASE("damage line: member with degen and regen")
{
    Values v;
    v.damage = 12345;
    v.degen = 2345;
    v.healing = 4567;
    v.regen = 1567;
    const auto lines = Member(1, 34.5, "Me/Mo", "Some Name", v, 0, {});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "# 1 ~ 34.5% ~ Me/Mo Some Name 12345 (direct 10000 / degen 2345) ~ heal 4567 (direct 3000 / regen 1567)");
}

TEST_CASE("damage line: split off gives the plain totals")
{
    Values v;
    v.damage = 12345;
    v.degen = 2345;
    v.healing = 4567;
    v.regen = 1567;
    Options o;
    o.split = false;
    CHECK(Member(2, 10.0, "W/Mo", "Name", v, 0, o)[0] == "# 2 ~ 10.0% ~ W/Mo Name 12345 ~ heal 4567");
}

TEST_CASE("damage line: no degen and no regen, no brackets")
{
    Values v;
    v.damage = 500;
    v.healing = 200;
    CHECK(Member(3, 5.0, "R/N", "Name", v, 0, {})[0] == "# 3 ~  5.0% ~ R/N Name 500 ~ heal 200");
}

TEST_CASE("damage line: healer without damage")
{
    Values v;
    v.healing = 9000;
    v.regen = 1000;
    CHECK(Member(8, 0.0, "Mo/Me", "Healer", v, 0, {})[0] == "# 8 ~  0.0% ~ Mo/Me Healer 0 ~ heal 9000 (direct 8000 / regen 1000)");
}

TEST_CASE("damage line: prevented damage")
{
    Values v;
    v.healing = 1000;
    v.prevented = 300;
    Options o;
    o.prevented = true;
    SECTION("own part when it does not count as healing")
    {
        CHECK(Member(1, 0.0, "Mo/Me", "N", v, 0, o)[0] == "# 1 ~  0.0% ~ Mo/Me N 0 ~ heal 1000 ~ prevented 300");
    }
    SECTION("inside the healing breakdown when it counts as healing, not a second time")
    {
        o.prevented_in_healing = true;
        CHECK(Member(1, 0.0, "Mo/Me", "N", v, 0, o)[0] == "# 1 ~  0.0% ~ Mo/Me N 0 ~ heal 1300 (direct 1000 / prevented 300)");
    }
    SECTION("never counted as regen")
    {
        o.prevented_in_healing = true;
        v.regen = 400;
        CHECK(Member(1, 0.0, "Mo/Me", "N", v, 0, o)[0] == "# 1 ~  0.0% ~ Mo/Me N 0 ~ heal 1300 (direct 600 / regen 400 / prevented 300)");
    }
}

TEST_CASE("damage line: companions, dps and removals keep their place")
{
    Values v;
    v.damage = 1000;
    v.degen = 100;
    v.extra = 50;
    v.condi_removed = 2;
    v.hex_removed = 1;
    Options o;
    o.dps = true;
    o.condi = true;
    o.hex = true;
    CHECK(Member(1, 50.0, "N/Rt", "N", v, 10.0f, o)[0] == "# 1 ~ 50.0% ~ N/Rt N 1000 (direct 900 / degen 100) (+50 companions) ~ 100/s ~ condi 2 ~ hex 1");
}

TEST_CASE("damage line: a line too long for chat continues on the next line with the rank")
{
    Values v;
    v.damage = 123456;
    v.degen = 23456;
    v.healing = 45678;
    v.regen = 5678;
    v.prevented = 1234;
    v.condi_removed = 12;
    v.hex_removed = 3;
    Options o;
    o.dps = o.prevented = o.condi = o.hex = true;
    const auto lines = Member(1, 34.5, "Me/Mo", "A Very Long Character", v, 100.0f, o);
    REQUIRE(lines.size() == 2);
    for (const auto& l : lines) CHECK(l.size() <= kMaxChat);
    CHECK(lines[0].starts_with("# 1 ~ 34.5% ~ Me/Mo A Very Long Character 123456 (direct 100000 / degen 23456) ~ 1235/s"));
    CHECK(lines[1].starts_with("# 1 ~ "));
    CHECK(lines[1].ends_with("~ hex 3"));
}

TEST_CASE("damage line: party total")
{
    Values v;
    v.damage = 50000;
    v.degen = 8000;
    v.healing = 9000;
    v.regen = 3000;
    CHECK(Total(v, 100.0f, {}) == std::vector<std::string>{"Total ~ 50000 (direct 42000 / degen 8000) ~ 500/s ~ heal 9000 (direct 6000 / regen 3000)"});
    v.healing = v.regen = 0;
    CHECK(Total(v, 0, {}) == std::vector<std::string>{"Total ~ 50000 (direct 42000 / degen 8000)"});
}
