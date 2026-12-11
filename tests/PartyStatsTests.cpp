// Party Statistics (port of GWToolbox++ PartyStatisticsWindow): counting, party changes, /skillstats parsing.
#include <PartyStatsLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::party_stats;

TEST_CASE("party statistics: names lose henchman type and player number")
{
    CHECK(SanitizeName(L"Devona [Warrior Henchman]") == L"Devona");
    CHECK(SanitizeName(L"Some Name (2)") == L"Some Name");
    CHECK(SanitizeName(L"Plain") == L"Plain");
}

TEST_CASE("party statistics: skills are counted per member with bar skills first")
{
    Stats stats;
    stats.SetMembers({{L"Me", 10, {5, 6, 0, 0, 0, 0, 0, 0}}, {L"Hench", 11, {}}});
    REQUIRE(stats.Members().size() == 2);
    CHECK(stats.Members()[0].skills.size() == 2);  // empty slots left out

    CHECK(stats.Record(10, 6));
    CHECK(stats.Record(10, 6));
    CHECK(stats.Record(10, 5));
    CHECK(stats.Record(10, 99));  // not on the bar: appended
    CHECK(stats.Record(11, 7));
    CHECK_FALSE(stats.Record(12, 7));  // not in the party
    CHECK_FALSE(stats.Record(10, 0));  // no skill

    const auto& me = stats.Members()[0];
    CHECK(me.total == 4);
    REQUIRE(me.skills.size() == 3);
    CHECK(me.skills[1].skill_id == 6);
    CHECK(me.skills[1].count == 2);
    CHECK(me.Percent(me.skills[1]) == 50.0f);
    CHECK(me.skills[2].skill_id == 99);
    CHECK(stats.ByAgent(11)->total == 1);
}

TEST_CASE("party statistics: counts survive a map change, leavers are dropped")
{
    Stats stats;
    stats.SetMembers({{L"Me", 10, {5}}, {L"Hero", 11, {8}}, {L"Hench", 12, {}}});
    stats.Record(11, 8);
    stats.Record(12, 3);
    // Next map: new agent ids, the henchman is gone, a new member joined.
    stats.SetMembers({{L"Me", 20, {5}}, {L"Hero", 21, {8, 9}}, {L"New", 22, {}}});
    REQUIRE(stats.Members().size() == 3);
    const auto* hero = stats.ByAgent(21);
    REQUIRE(hero);
    CHECK(hero->total == 1);
    CHECK(hero->skills.size() == 2);
    CHECK(hero->party_idx == 1);
    CHECK(stats.ByAgent(11) == nullptr);
    CHECK(stats.ByIndex(2)->key == L"New");
    CHECK(stats.ByIndex(3) == nullptr);
}

TEST_CASE("party statistics: chat line as GWToolbox writes it")
{
    CHECK(SkillLine("Me", "Healing Breeze", 1) == "Me used Healing Breeze 1 time.");
    CHECK(SkillLine("Me", "Healing Breeze", 3) == "Me used Healing Breeze 3 times.");
}

TEST_CASE("party statistics: /skillstats arguments")
{
    CHECK(ParseCommand({}, 4).kind == Command::Kind::Self);
    CHECK(ParseCommand({L"RESET"}, 4).kind == Command::Kind::Reset);

    auto c = ParseCommand({L"2"}, 4);
    CHECK(c.kind == Command::Kind::Member);
    CHECK(c.member == 1);

    c = ParseCommand({L"4", L"8"}, 4);
    CHECK(c.kind == Command::Kind::MemberSkill);
    CHECK(c.member == 3);
    CHECK(c.skill == 7);

    CHECK(ParseCommand({L"5"}, 4).kind == Command::Kind::Error);
    CHECK(ParseCommand({L"0"}, 4).kind == Command::Kind::Error);
    CHECK(ParseCommand({L"x"}, 4).kind == Command::Kind::Error);
    CHECK(ParseCommand({L"1", L"0"}, 4).kind == Command::Kind::Error);
    CHECK(ParseCommand({L"1"}, 0).kind == Command::Kind::Error);
}
