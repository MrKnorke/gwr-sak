#include "EasyQuestLogic.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>

using namespace gwr::easy_quest;

namespace {

// Distance matrix for points on a line; index 0 is the start.
std::vector<std::vector<float>> Line(const std::vector<float>& xs)
{
    std::vector<std::vector<float>> m(xs.size(), std::vector<float>(xs.size()));
    for (size_t i = 0; i < xs.size(); ++i)
        for (size_t j = 0; j < xs.size(); ++j) m[i][j] = std::abs(xs[i] - xs[j]);
    return m;
}

Place At(uint32_t map, uint32_t continent, float x, float y)
{
    Place p;
    p.map = map;
    p.continent = continent;
    p.has_world = true;
    p.wx = x;
    p.wy = y;
    return p;
}

}

TEST_CASE("easyQuest orders nothing and a single stop", "[easyquest]")
{
    CHECK(BestOrder({}).empty());
    CHECK(BestOrder(Line({0})).empty());
    CHECK(BestOrder(Line({0, 5})) == std::vector<size_t>{1});
}

TEST_CASE("easyQuest walks a line from one end", "[easyquest]")
{
    const auto m = Line({0, 3, 1, 2});
    CHECK(BestOrder(m) == std::vector<size_t>{2, 3, 1});
    CHECK(RouteCost(m, BestOrder(m)) == Catch::Approx(3.0f));
}

TEST_CASE("easyQuest goes to the short side first when you stand in the middle", "[easyquest]")
{
    // -1, 2, 3 costs 1 + 3 + 1 = 5; 2, 3, -1 costs 2 + 1 + 4 = 7.
    CHECK(BestOrder(Line({0, 2, -1, 3})) == std::vector<size_t>{2, 1, 3});
}

TEST_CASE("easyQuest beats the nearest neighbour", "[easyquest]")
{
    // Nearest first: 1, -1.5, 4 = 9. Best: -1.5, 1, 4 = 7.
    const auto m = Line({0, 1, -1.5f, 4});
    CHECK(BestOrder(m) == std::vector<size_t>{2, 1, 3});
    CHECK(RouteCost(m, BestOrder(m)) == Catch::Approx(7.0f));
}

TEST_CASE("easyQuest keeps a fixed first stop", "[easyquest]")
{
    const auto m = Line({0, 1, -1.5f, 4});
    CHECK(BestOrder(m, 3) == std::vector<size_t>{3, 1, 2});
    CHECK(BestOrder(m, 9) == BestOrder(m));  // out of range: ignored
}

TEST_CASE("easyQuest puts stops it cannot reach last", "[easyquest]")
{
    auto m = Line({0, 1, 2, 3});
    for (size_t i = 0; i < m.size(); ++i) {
        m[i][1] = i == 1 ? 0 : kUnreachable;
        m[1][i] = i == 1 ? 0 : kUnreachable;
    }
    const auto order = BestOrder(m);
    REQUIRE(order.size() == 3);
    CHECK(order.back() == 1);
}

TEST_CASE("easyQuest handles asymmetric costs", "[easyquest]")
{
    // Getting to 2 is cheap only from 1 (a one-way travel), so 1 comes first.
    std::vector<std::vector<float>> m = {
        {0, 5, 50},
        {5, 0, 1},
        {5, 50, 0},
    };
    CHECK(BestOrder(m) == std::vector<size_t>{1, 2});
}

TEST_CASE("easyQuest's heuristic solves long routes", "[easyquest]")
{
    std::vector<float> xs{0};
    for (int i = 0; i < 20; ++i) xs.push_back(static_cast<float>((i * 7) % 20 + 1));  // 1..20 shuffled
    const auto m = Line(xs);
    const auto order = BestOrder(m);
    REQUIRE(order.size() == 20);
    CHECK(RouteCost(m, order) == Catch::Approx(20.0f));
}

TEST_CASE("easyQuest keeps the current stop unless switching clearly pays off", "[easyquest]")
{
    // Best: 1 then 2 (10 + 1 = 11). Starting with 2 costs 10.3 + 1 = 11.3, within 5 %.
    std::vector<std::vector<float>> close = {
        {0, 10, 10.3f},
        {10, 0, 1},
        {10.3f, 1, 0},
    };
    CHECK(StableOrder(close, std::nullopt) == std::vector<size_t>{1, 2});
    CHECK(StableOrder(close, 2) == std::vector<size_t>{2, 1});
    // Starting with 2 now costs 30 + 1: switch.
    auto far = close;
    far[0][2] = 30;
    CHECK(StableOrder(far, 2) == std::vector<size_t>{1, 2});
}

TEST_CASE("easyQuest never keeps a stop that adds an unknown leg", "[easyquest]")
{
    std::vector<std::vector<float>> m = {
        {0, 10, 1},
        {10, 0, kUnreachable},
        {1, kUnreachable, 0},
    };
    m[2][1] = kUnreachable;
    m[1][2] = 1;
    // 1 then 2: 10 + 1. 2 then 1: 1 + unknown.
    CHECK(StableOrder(m, 2) == std::vector<size_t>{1, 2});
}

TEST_CASE("easyQuest estimates legs on the same map", "[easyquest]")
{
    const CostParams p;  // 3 units/s, 96 gwinches per unit
    const auto a = At(7, 1, 0, 0);
    const auto b = At(7, 1, 30, 40);
    const auto path = LegCost(a, b, 2880.0f, p);
    CHECK(path.kind == LegKind::SameMap);
    CHECK(path.seconds == Catch::Approx(10.0f));
    const auto straight = LegCost(a, b, -1.0f, p);
    CHECK(straight.kind == LegKind::SameMap);
    CHECK(straight.seconds == Catch::Approx(50.0f * p.detour / 3.0f));
}

TEST_CASE("easyQuest walks to nearby maps and travels to far ones", "[easyquest]")
{
    CostParams p;
    p.travel_seconds = 30;
    p.zone_seconds = 10;
    const auto me = At(1, 1, 0, 0);
    auto near = At(2, 1, 60, 0);
    near.has_outpost = true;
    near.ox = 300;
    near.oy = 0;
    const auto walk = LegCost(me, near, -1, p);
    CHECK(walk.kind == LegKind::Walk);
    CHECK(walk.seconds == Catch::Approx(60 * p.detour / 3 + 10));

    auto far = At(3, 1, 3000, 0);
    far.has_outpost = true;
    far.ox = 3000;
    far.oy = 30;
    const auto travel = LegCost(me, far, -1, p);
    CHECK(travel.kind == LegKind::Travel);
    CHECK(travel.seconds == Catch::Approx(30 + 30 * p.detour / 3 + 10));

    far.outpost_is_map = true;
    CHECK(LegCost(me, far, -1, p).seconds == Catch::Approx(30 + 30 * p.detour / 3));
}

TEST_CASE("easyQuest travels between continents and gives up without an outpost", "[easyquest]")
{
    const CostParams p;
    const auto me = At(1, 1, 0, 0);
    auto other = At(2, 2, 10, 0);
    CHECK(LegCost(me, other, -1, p).kind == LegKind::Unknown);
    CHECK(LegCost(me, other, -1, p).seconds >= kUnreachable);
    other.has_outpost = true;
    other.ox = 10;
    CHECK(LegCost(me, other, -1, p).kind == LegKind::Travel);
    Place nowhere;
    nowhere.map = 5;
    CHECK(LegCost(me, nowhere, -1, p).kind == LegKind::Unknown);
}

TEST_CASE("easyQuest visits lower phases first", "[easyquest]")
{
    // Givers (phase 0) at 5 and 6 come before the quest (phase 1) at 1, although it is nearest.
    const auto m = Line({0, 1, 5, 6});
    const std::vector<int> phase{0, 1, 0, 0};
    // Both giver orders cost 11 on a line; either way the quest comes last.
    CHECK(BestOrder(m, std::nullopt, &phase).back() == 1);
    CHECK(BestOrder(m, 1, &phase).back() == 1);  // a quest cannot be first
    CHECK(BestOrder(m, 3, &phase) == std::vector<size_t>{3, 2, 1});
}

TEST_CASE("easyQuest keeps phases with many stops", "[easyquest]")
{
    std::vector<float> xs{0};
    std::vector<int> phase{0};
    for (int i = 1; i <= 16; ++i) {
        xs.push_back(static_cast<float>(i));
        phase.push_back(i % 2);  // odd positions are quests (phase 1)
    }
    const auto order = BestOrder(Line(xs), std::nullopt, &phase);
    REQUIRE(order.size() == 16);
    bool seen_quest = false;
    for (const size_t k : order) {
        if (phase[k] == 1) seen_quest = true;
        else CHECK_FALSE(seen_quest);
    }
}

TEST_CASE("easyQuest takes quest givers along when the detour is small", "[easyquest]")
{
    // Route 0 -> 10. Giver at 5 is on the way (no detour); the one at -20 adds 30 at the end.
    const auto m = Line({0, 10, 5, -20});
    CHECK(DetourStops(m, {1}, {2, 3}, 25.0f) == std::vector<size_t>{2});
    CHECK(DetourStops(m, {1}, {2, 3}, 50.0f) == std::vector<size_t>{2, 3});
    CHECK(DetourStops(m, {}, {3}, 30.0f) == std::vector<size_t>{3});  // no quests: 20 from you
}

TEST_CASE("easyQuest plans quest givers in towns and on the way", "[easyquest]")
{
    const auto m = Line({0, 10, 5, -20, 2});
    const std::vector<Role> role{Role::Quest, Role::Quest, Role::Giver, Role::Giver, Role::Giver};
    PlanOptions town;
    town.givers_first = true;
    // Every giver first, then the quest.
    const auto t = PlanRoute(m, role, std::nullopt, town);
    REQUIRE(t.size() == 4);
    CHECK(t.back() == 1);
    PlanOptions field;
    field.max_detour = 25.0f;  // the giver at -20 would add 30
    CHECK(PlanRoute(m, role, std::nullopt, field) == std::vector<size_t>{4, 2, 1});
    CHECK(PlanRoute(Line({0, 3}), {Role::Quest, Role::Giver}, std::nullopt, field) == std::vector<size_t>{1});
}

TEST_CASE("easyQuest does not put quest givers before a quest step in town", "[easyquest]")
{
    // A quest step on this map at 1, a quest giver at 8, a quest on another map at 50.
    const auto m = Line({0, 1, 8, 50});
    PlanOptions town;
    town.givers_first = true;
    CHECK(PlanRoute(m, {Role::Quest, Role::Local, Role::Giver, Role::Quest}, std::nullopt, town) == std::vector<size_t>{1, 2, 3});
}

TEST_CASE("easyQuest goes to a buff first, then plans from there", "[easyquest]")
{
    // Quests at 10 and -10, a Sunspear Scout at -4: the scout first, then the quests from its place (-10 before 10).
    const auto m = Line({0, 10, -10, -4});
    const std::vector<Role> role{Role::Quest, Role::Quest, Role::Quest, Role::Buff};
    PlanOptions field;
    CHECK(PlanRoute(m, role, std::nullopt, field) == std::vector<size_t>{3, 2, 1});
    // Two buffs (a scout at -4, a Whispers Informant at 30): both first, nearer first, then the quests from 30.
    CHECK(PlanRoute(Line({0, 10, -10, -4, 30}), {Role::Quest, Role::Quest, Role::Quest, Role::Buff, Role::Buff}, std::nullopt, field) ==
          std::vector<size_t>{3, 4, 1, 2});
    PlanOptions town;
    town.givers_first = true;
    CHECK(PlanRoute(m, role, std::nullopt, town).front() == 3);
    CHECK(PlanRoute(Line({0, 5}), {Role::Quest, Role::Buff}, std::nullopt, field) == std::vector<size_t>{1});
}

TEST_CASE("easyQuest hands in a finished quest next to you first", "[easyquest]")
{
    // A finished quest at -1, quests at 10 and -100. The cheapest path picks up -1 on the way back
    // (10 + 11 + 99 = 120 against 1 + 11 + 110 = 122), but the reward right here comes first.
    const auto m = Line({0, 10, -1, -100});
    PlanOptions field;
    CHECK(PlanRoute(m, {Role::Quest, Role::Quest, Role::Quest, Role::Quest}, std::nullopt, field) == std::vector<size_t>{1, 2, 3});
    CHECK(PlanRoute(m, {Role::Quest, Role::Quest, Role::TurnIn, Role::Quest}, std::nullopt, field) == std::vector<size_t>{2, 1, 3});
    // Also when you were already heading to the quest at 10.
    CHECK(PlanRoute(m, {Role::Quest, Role::Quest, Role::TurnIn, Role::Quest}, size_t{1}, field).front() == 2);
    // A quest giver right next to you comes before a turn-in a little further away.
    PlanOptions near;
    near.near_first = 20.0f;
    const auto g = Line({0, 10, 1, -100});
    CHECK(PlanRoute(g, {Role::Quest, Role::TurnIn, Role::Giver, Role::Quest}, std::nullopt, near) == std::vector<size_t>{2, 1, 3});
    // Without near_first the turn-in stays first.
    CHECK(PlanRoute(g, {Role::Quest, Role::TurnIn, Role::Giver, Role::Quest}, std::nullopt, field).front() == 1);
}

TEST_CASE("easyQuest goes to the nearest marker first", "[easyquest]")
{
    CHECK(NearestFirst({}).empty());
    // Markers at 10, -3 and 2: 2 is nearest, from there -3 (5 away) before 10 (8 away).
    CHECK(NearestFirst(Line({0, 10, -3, 2})) == std::vector<size_t>{3, 2, 1});
    // Equally near: the lower index first.
    CHECK(NearestFirst(Line({0, 4, -4})) == std::vector<size_t>{1, 2});
    // The cheapest open path starts at -2 (2 + 3 + 19), but the nearest marker (1) comes first.
    CHECK(BestOrder(Line({0, 20, -2, 1})) == std::vector<size_t>{2, 3, 1});
    CHECK(NearestFirst(Line({0, 20, -2, 1})) == std::vector<size_t>{3, 2, 1});
    // Reputation buffs still come first, then the markers nearest first from the buff.
    PlanOptions markers;
    markers.nearest_first = true;
    CHECK(PlanRoute(Line({0, 1, 9, 6}), {Role::Quest, Role::Quest, Role::Quest, Role::Buff}, std::nullopt, markers) ==
          std::vector<size_t>{3, 2, 1});
}

TEST_CASE("easyQuest finds bonus objectives", "[easyquest]")
{
    const std::vector<Objective> objectives{
        {0, false, false, "Primary Objectives:"},
        {1, true, true, "Rescue the prince."},
        {2, false, false, "Bonus:"},
        {3, true, false, "Destroy the catapults."},
        {4, true, false, "Kill the boss."},
    };
    CHECK(BonusFlags(objectives) == std::vector<bool>{false, false, false, true, true});
    CHECK(BonusFlags({{1, true, false, "Bonus: free the slaves"}}) == std::vector<bool>{true});
}

TEST_CASE("easyQuest records and follows a trail", "[easyquest]")
{
    std::vector<Vec2> trail;
    CHECK(AppendTrail(trail, {0, 0}, 100));
    CHECK_FALSE(AppendTrail(trail, {50, 0}, 100));
    CHECK(AppendTrail(trail, {100, 0}, 100));
    for (int i = 2; i <= 10; ++i) AppendTrail(trail, {i * 100.0f, 0}, 100);
    REQUIRE(trail.size() == 11);
    CHECK(TrailLength(trail, 2, 5) == Catch::Approx(300));
    CHECK(TrailLength(trail, 5, 2) == 0);
    CHECK(TrailProgress(trail, {310, 40}, 0) == 3);
    CHECK(TrailProgress(trail, {310, 40}, 5) == 5);              // never goes back within the window
    CHECK(TrailProgress(trail, {910, 0}, 0, 3, 200) == 9);       // lost: searched everywhere
    const auto ahead = TrailAhead(trail, 3, 250, 10);
    CHECK(ahead.x == Catch::Approx(550));
    CHECK(TrailAhead(trail, 3, 5000, 6).x == Catch::Approx(600));  // stops at the objective
}

TEST_CASE("easyQuest heads for the nearest mission goal", "[easyquest]")
{
    CHECK_FALSE(NearestGoal({}, std::nullopt).has_value());
    CHECK(NearestGoal({3000, 800, 1500}, std::nullopt) == 1u);
    CHECK(NearestGoal({3000, 800, 1500}, 2u) == 1u);            // much nearer: switch
    CHECK(NearestGoal({3000, 1400, 1500}, 2u) == 2u);           // about as far: stay
    CHECK(NearestGoal({3000, 1400}, 5u) == 1u);                 // the old goal is gone
    CHECK(NearestGoal({std::numeric_limits<float>::infinity(), 900}, 0u) == 1u);
}
