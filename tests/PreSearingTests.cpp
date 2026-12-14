// Pre-Searing quest givers on the World Map: quest states from what the character has done.
#include <PreSearingLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::pre_searing;

TEST_CASE("PreSearing: every quest has a giver group and known prerequisites", "[presearing]")
{
    size_t quests = 0;
    for (const auto& g : Givers()) quests += g.quests.size();
    CHECK(quests == std::size(gwr::pre_searing_data::kQuests));
    for (const auto& q : gwr::pre_searing_data::kQuests) {
        for (const auto& r : Requirements(q)) CHECK(FindQuest(r));
    }
}

TEST_CASE("PreSearing: Langmar gives nine Vanguard quests", "[presearing]")
{
    for (const auto& g : Givers()) {
        if (g.name == "Lieutenant Langmar") CHECK(g.quests.size() == 9);
    }
}

TEST_CASE("PreSearing: states", "[presearing]")
{
    const auto& tydus = *FindQuest("War Preparations");
    const auto& warrior = *FindQuest("Warrior Test");
    const auto& rumors = *FindQuest("Unsettling Rumors");
    const auto& opposition = *FindQuest("Opposition to the King");
    CHECK(StateOf(tydus, {}, {}) == State::Available);
    CHECK(StateOf(warrior, {}, {}) == State::Locked);
    CHECK(StateOf(warrior, {"War Preparations"}, {}) == State::Available);
    CHECK(StateOf(warrior, {"War Preparations"}, {"Warrior Test"}) == State::InLog);
    CHECK(StateOf(rumors, {"Monk Test"}, {}) == State::Available);
    CHECK(StateOf(opposition, {"Monk Test"}, {}) == State::Locked);
    CHECK(StateOf(tydus, {"War Preparations"}, {}) == State::Done);
}

TEST_CASE("PreSearing: a later quest implies the earlier ones", "[presearing]")
{
    const auto done = ImpliedDone({"The Scourge Beneath"}, {});
    CHECK(done.contains("Charr in the Tunnels"));
    CHECK(done.contains("Long Thought Forgotten"));
    CHECK(done.contains("A Bastion In the North"));
    CHECK(done.contains("Across the Wall"));
    // A profession test does not imply which one.
    CHECK_FALSE(ImpliedDone({"Further Adventures"}, {}).contains("Warrior Test"));
}
