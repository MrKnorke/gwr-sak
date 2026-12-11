#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// easyQuest's route planning, game independent and unit tested.
//
// Every quest in the log has exactly one known waypoint: the marker of its current step. The
// next step only becomes known when the game updates the quest, so the plan is an open path
// (no return to the start) through the current markers, re-planned whenever a quest updates
// or you change maps. Quest givers (NPCs with a quest to offer) join the plan: in a town all of
// them come first, elsewhere only those that cost little detour. Costs are estimated seconds.
namespace gwr::easy_quest {

using Matrix = std::vector<std::vector<float>>;

// Cost of a leg that cannot be estimated; such stops end up last, in log order.
inline constexpr float kUnreachable = 1.0e7f;

// cost[i][j]: seconds from i to j. Index 0 is the start (you), 1..n are the stops; the
// matrix may be asymmetric. Returns the stop indices 1..n in the cheapest visiting order:
// exact (Held-Karp) up to kExactLimit stops, nearest neighbour improved by moves beyond.
// With `first`, that stop is visited first and the rest is ordered after it.
// With `phase` (one entry per index, [0] unused), no stop comes before one of a lower phase.
inline constexpr size_t kExactLimit = 12;
std::vector<size_t> BestOrder(const Matrix& cost, std::optional<size_t> first = std::nullopt,
                              const std::vector<int>* phase = nullptr);

// Total cost of visiting the stops in this order, starting at index 0.
float RouteCost(const Matrix& cost, const std::vector<size_t>& order);

// Keeps the stop you are already heading to unless switching saves more than `tolerance`
// (a fraction of the route), so tiny marker shifts do not flip the plan back and forth.
std::vector<size_t> StableOrder(const Matrix& cost, std::optional<size_t> current_first, float tolerance = 0.05f,
                                const std::vector<int>* phase = nullptr);

// Optional stops worth a detour: each is added where it costs least, cheapest first, as long
// as it adds at most max_extra seconds. Returns the chosen candidates in the order added.
std::vector<size_t> DetourStops(const Matrix& cost, std::vector<size_t> route, const std::vector<size_t>& candidates,
                                float max_extra);

// Local: a quest's current step on the map you are on (an NPC to talk to in town, say). It is
// planned together with the quest givers, so they never push it behind them.
// Buff: someone nearby who gives a buff you do not have yet (a bounty, a blessing). Buffs come
// first, before everything else, in their cheapest order; the rest is planned from the last one.
// TurnIn: a finished quest whose reward NPC is close by. It comes first like a buff, so a reward
// next to you is never left for later behind a quest you were already heading to.
enum class Role : uint8_t { Quest, Giver, Local, Buff, TurnIn };

struct PlanOptions {
    bool givers_first = false;  // in a town: every quest giver and local quest step, then the other quests
    float max_detour = 30.0f;   // elsewhere: seconds a quest giver may add to the route
    float tolerance = 0.05f;
    bool nearest_first = false;  // your own markers: always the nearest next (after the buffs), no look ahead
    // With buffs or turn-ins first: quest givers and local steps at most this many seconds away
    // join them (cheapest order among them all). 0: never.
    float near_first = 0.0f;
};

// The stops in nearest-neighbour order: from you to the cheapest stop, from there to the cheapest
// one left, and so on (ties: lower index first).
std::vector<size_t> NearestFirst(const Matrix& cost);

// The whole plan: role[i] for i = 1..n ([0] unused); heading is the stop you were going to.
// Quest givers left out (not worth the detour) are not in the result.
std::vector<size_t> PlanRoute(const Matrix& cost, const std::vector<Role>& role, std::optional<size_t> heading,
                              const PlanOptions& options);

// Where a stop (or you) is, on the world map (1 unit = 96 gwinches).
struct Place {
    uint32_t map = 0;
    uint32_t continent = 0;
    bool has_world = false;
    float wx = 0, wy = 0;
    // The unlocked outpost you would travel to for this place's map.
    bool has_outpost = false;
    bool outpost_is_map = false;  // the place is in that outpost itself
    float ox = 0, oy = 0;
};

struct CostParams {
    float run_speed = 3.0f;        // world map units per second (288 gwinches/s)
    float detour = 1.3f;           // real walks are longer than the straight line
    float zone_seconds = 10.0f;    // loading screen of a map border
    float travel_seconds = 30.0f;  // map travel, loading screen included
};

enum class LegKind { SameMap, Walk, Travel, Unknown };

struct Leg {
    LegKind kind = LegKind::Unknown;
    float seconds = kUnreachable;
};

// path_gwinches: the walkable path length when it is known (both places on the current map),
// otherwise negative and the straight line is used.
Leg LegCost(const Place& from, const Place& to, float path_gwinches, const CostParams& p);

// --- Missions -------------------------------------------------------------------------------------
// The game lists a mission's objectives (headers and bullets, done or not) but has no positions
// for them. easyQuest records the way you walk and where each objective was done, and guides the
// next run along that trail from objective to objective, bonus included.

struct Vec2 {
    float x = 0, y = 0;
};

struct Objective {
    uint32_t id = 0;
    bool bullet = false;     // an objective; otherwise a section header
    bool completed = false;
    std::string english;     // decoded text, English
};

// Bullets under a header that mentions "Bonus" (or that say it themselves) are bonus objectives.
std::vector<bool> BonusFlags(const std::vector<Objective>& objectives);

// Adds p when it is at least `spacing` away from the last point. Returns whether it did.
bool AppendTrail(std::vector<Vec2>& trail, Vec2 p, float spacing);

// The trail point you are at: the nearest within `window` points from `from` on, or the
// nearest overall when you are far from that stretch (another way, a teleport).
size_t TrailProgress(const std::vector<Vec2>& trail, Vec2 p, size_t from, size_t window = 40, float lost = 1500.0f);

// Length of the trail from point a to point b (0 when b <= a).
float TrailLength(const std::vector<Vec2>& trail, size_t a, size_t b);

// The point `lookahead` gwinches further along the trail from point `from`, not past `until`.
Vec2 TrailAhead(const std::vector<Vec2>& trail, size_t from, float lookahead, size_t until);

// The mission goal to head for, given how far each one is (gwinches): the nearest, except that the
// one you are heading to (`current`) stays until another is nearer by `margin` of its distance and
// by at least `min_gain`, so two goals about as far do not flip the arrow back and forth.
std::optional<size_t> NearestGoal(const std::vector<float>& distances, std::optional<size_t> current, float margin = 0.15f,
                                  float min_gain = 300.0f);

}
