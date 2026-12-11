#include "EasyQuestLogic.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace gwr::easy_quest {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kGwinchesPerUnit = 96.0f;
constexpr float kUnitsPerBorder = 400.0f;  // a long walk crosses about one map border this often

float At(const Matrix& cost, size_t i, size_t j)
{
    if (i >= cost.size() || j >= cost[i].size()) return kUnreachable;
    const float c = cost[i][j];
    return std::isfinite(c) ? std::min(c, kUnreachable) : kUnreachable;
}

size_t StopCount(const Matrix& cost)
{
    return cost.empty() ? 0 : cost.size() - 1;
}

int PhaseOf(const std::vector<int>* phase, size_t i)
{
    return phase && i < phase->size() ? (*phase)[i] : 0;
}

bool Valid(const std::vector<size_t>& order, const std::vector<int>* phase)
{
    if (!phase) return true;
    for (size_t k = 1; k < order.size(); ++k) {
        if (PhaseOf(phase, order[k]) < PhaseOf(phase, order[k - 1])) return false;
    }
    return true;
}

// Held-Karp over subsets of the stops; bit k stands for stop k + 1.
std::vector<size_t> Exact(const Matrix& cost, size_t n, std::optional<size_t> first, const std::vector<int>* phase)
{
    const size_t full = (size_t{1} << n) - 1;
    std::vector<size_t> lower(n, 0);  // stops that must come before stop k + 1
    for (size_t k = 0; k < n; ++k)
        for (size_t j = 0; j < n; ++j)
            if (PhaseOf(phase, j + 1) < PhaseOf(phase, k + 1)) lower[k] |= size_t{1} << j;
    std::vector<float> dp((full + 1) * n, kInf);
    std::vector<uint8_t> parent((full + 1) * n, 0xFF);
    for (size_t j = 0; j < n; ++j) {
        if ((first && *first != j + 1) || lower[j] != 0) continue;
        dp[(size_t{1} << j) * n + j] = At(cost, 0, j + 1);
    }
    for (size_t mask = 1; mask <= full; ++mask) {
        for (size_t j = 0; j < n; ++j) {
            const float here = dp[mask * n + j];
            if (!(mask & (size_t{1} << j)) || here == kInf) continue;
            for (size_t k = 0; k < n; ++k) {
                if ((mask & (size_t{1} << k)) || (mask & lower[k]) != lower[k]) continue;
                const size_t next = mask | (size_t{1} << k);
                const float c = here + At(cost, j + 1, k + 1);
                if (c < dp[next * n + k]) {
                    dp[next * n + k] = c;
                    parent[next * n + k] = static_cast<uint8_t>(j);
                }
            }
        }
    }
    size_t last = 0;
    for (size_t j = 1; j < n; ++j) {
        if (dp[full * n + j] < dp[full * n + last]) last = j;
    }
    std::vector<size_t> order;
    size_t mask = full;
    size_t j = last;
    while (true) {
        order.push_back(j + 1);
        const uint8_t p = parent[mask * n + j];
        mask &= ~(size_t{1} << j);
        if (p == 0xFF || mask == 0) break;
        j = p;
    }
    std::ranges::reverse(order);
    return order;
}

std::vector<size_t> Heuristic(const Matrix& cost, size_t n, std::optional<size_t> first, const std::vector<int>* phase)
{
    // Nearest neighbour among the stops of the lowest phase left ...
    std::vector<size_t> order;
    std::vector<bool> used(n + 1, false);
    size_t at = 0;
    if (first) {
        order.push_back(*first);
        used[*first] = true;
        at = *first;
    }
    while (order.size() < n) {
        int low = std::numeric_limits<int>::max();
        for (size_t k = 1; k <= n; ++k)
            if (!used[k]) low = std::min(low, PhaseOf(phase, k));
        size_t best = 0;
        for (size_t k = 1; k <= n; ++k) {
            if (used[k] || PhaseOf(phase, k) != low) continue;
            if (best == 0 || At(cost, at, k) < At(cost, at, best)) best = k;
        }
        order.push_back(best);
        used[best] = true;
        at = best;
    }
    // ... then reversed segments and moved stops while they help.
    const size_t fixed = first ? 1 : 0;
    float current = RouteCost(cost, order);
    auto consider = [&](std::vector<size_t>&& trial) {
        if (!Valid(trial, phase)) return false;
        const float c = RouteCost(cost, trial);
        if (c + 1e-4f >= current) return false;
        order = std::move(trial);
        current = c;
        return true;
    };
    for (int pass = 0; pass < 50; ++pass) {
        bool improved = false;
        for (size_t i = fixed; i < n; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                auto trial = order;
                std::reverse(trial.begin() + static_cast<std::ptrdiff_t>(i), trial.begin() + static_cast<std::ptrdiff_t>(j) + 1);
                improved |= consider(std::move(trial));
            }
        }
        for (size_t i = fixed; i < n; ++i) {
            for (size_t j = fixed; j < n; ++j) {
                if (i == j) continue;
                auto trial = order;
                const size_t stop = trial[i];
                trial.erase(trial.begin() + static_cast<std::ptrdiff_t>(i));
                trial.insert(trial.begin() + static_cast<std::ptrdiff_t>(j), stop);
                improved |= consider(std::move(trial));
            }
        }
        if (!improved) break;
    }
    return order;
}

// Legs that cannot be estimated count apart, so they never hide in a percentage.
struct Split {
    float known = 0;
    size_t unknown = 0;
};

Split SplitCost(const Matrix& cost, const std::vector<size_t>& order)
{
    Split s;
    size_t at = 0;
    for (const size_t k : order) {
        const float c = At(cost, at, k);
        if (c >= kUnreachable) ++s.unknown;
        else s.known += c;
        at = k;
    }
    return s;
}

// The cost matrix of some stops (original indices, 1-based) with the start kept at 0.
// The cost matrix of these stops, starting at `start` (an index of cost) instead of at you.
Matrix SubFrom(const Matrix& cost, size_t start, const std::vector<size_t>& stops)
{
    const size_t n = stops.size();
    Matrix m(n + 1, std::vector<float>(n + 1, 0.0f));
    auto orig = [&](size_t i) { return i == 0 ? start : stops[i - 1]; };
    for (size_t i = 0; i <= n; ++i)
        for (size_t j = 0; j <= n; ++j)
            if (i != j) m[i][j] = At(cost, orig(i), orig(j));
    return m;
}

Matrix Sub(const Matrix& cost, const std::vector<size_t>& stops)
{
    return SubFrom(cost, 0, stops);
}

std::vector<size_t> Back(const std::vector<size_t>& sub_order, const std::vector<size_t>& stops)
{
    std::vector<size_t> out;
    out.reserve(sub_order.size());
    for (const size_t k : sub_order) out.push_back(stops[k - 1]);
    return out;
}

float Dist(float ax, float ay, float bx, float by)
{
    return std::hypot(ax - bx, ay - by);
}

float Dist(Vec2 a, Vec2 b)
{
    return Dist(a.x, a.y, b.x, b.y);
}

bool MentionsBonus(const std::string& text)
{
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("bonus") != std::string::npos;
}

}

std::vector<size_t> BestOrder(const Matrix& cost, std::optional<size_t> first, const std::vector<int>* phase)
{
    const size_t n = StopCount(cost);
    if (n == 0) return {};
    if (first && (*first == 0 || *first > n)) first.reset();
    if (first && phase) {
        const int first_phase = PhaseOf(phase, *first);
        for (size_t k = 1; k <= n; ++k) {
            if (PhaseOf(phase, k) < first_phase) {
                first.reset();
                break;
            }
        }
    }
    if (n == 1) return {1};
    return n <= kExactLimit ? Exact(cost, n, first, phase) : Heuristic(cost, n, first, phase);
}

float RouteCost(const Matrix& cost, const std::vector<size_t>& order)
{
    float total = 0;
    size_t at = 0;
    for (const size_t k : order) {
        total += At(cost, at, k);
        at = k;
    }
    return total;
}

std::vector<size_t> StableOrder(const Matrix& cost, std::optional<size_t> current_first, float tolerance, const std::vector<int>* phase)
{
    auto best = BestOrder(cost, std::nullopt, phase);
    const size_t n = StopCount(cost);
    if (!current_first || *current_first == 0 || *current_first > n || best.empty() || best.front() == *current_first) return best;
    auto keep = BestOrder(cost, current_first, phase);
    if (keep.empty() || keep.front() != *current_first) return best;  // not allowed first (phase)
    const auto b = SplitCost(cost, best);
    const auto k = SplitCost(cost, keep);
    if (k.unknown > b.unknown) return best;
    return k.known <= b.known * (1.0f + tolerance) + 1e-3f ? keep : best;
}

std::vector<size_t> DetourStops(const Matrix& cost, std::vector<size_t> route, const std::vector<size_t>& candidates, float max_extra)
{
    std::vector<size_t> chosen;
    std::vector<size_t> left = candidates;
    while (!left.empty()) {
        float best_extra = kInf;
        size_t best_c = 0, best_pos = 0;
        for (size_t c = 0; c < left.size(); ++c) {
            for (size_t pos = 0; pos <= route.size(); ++pos) {
                const size_t prev = pos == 0 ? 0 : route[pos - 1];
                float extra = At(cost, prev, left[c]);
                if (pos < route.size()) extra += At(cost, left[c], route[pos]) - At(cost, prev, route[pos]);
                if (extra < best_extra) {
                    best_extra = extra;
                    best_c = c;
                    best_pos = pos;
                }
            }
        }
        if (best_extra > max_extra || best_extra >= kUnreachable) break;
        route.insert(route.begin() + static_cast<std::ptrdiff_t>(best_pos), left[best_c]);
        chosen.push_back(left[best_c]);
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(best_c));
    }
    return chosen;
}

std::vector<size_t> NearestFirst(const Matrix& cost)
{
    const size_t n = StopCount(cost);
    std::vector<size_t> order;
    std::vector<bool> used(n + 1, false);
    size_t at = 0;
    while (order.size() < n) {
        size_t best = 0;
        for (size_t k = 1; k <= n; ++k) {
            if (!used[k] && (best == 0 || At(cost, at, k) < At(cost, at, best))) best = k;
        }
        order.push_back(best);
        used[best] = true;
        at = best;
    }
    return order;
}

std::vector<size_t> PlanRoute(const Matrix& cost, const std::vector<Role>& role, std::optional<size_t> heading, const PlanOptions& options)
{
    const size_t n = StopCount(cost);
    if (n == 0) return {};
    auto role_of = [&](size_t i) { return i < role.size() ? role[i] : Role::Quest; };
    // Buffs and nearby turn-ins first (the module picks one giver per kind of buff), cheapest
    // order among them; the rest is planned from the last one.
    std::vector<size_t> buffs, rest;
    std::vector<Role> rest_role{Role::Quest};
    std::optional<size_t> rest_heading;
    for (size_t i = 1; i <= n; ++i) {
        if (role_of(i) == Role::Buff || role_of(i) == Role::TurnIn) {
            buffs.push_back(i);
            continue;
        }
        rest.push_back(i);
        rest_role.push_back(role_of(i));
        if (heading == i) rest_heading = rest.size();
    }
    // A quest giver (or local step) about as near as those comes along with them: the nearby
    // reward is not handed in first while a new quest waits right next to you.
    if (!buffs.empty() && options.near_first > 0) {
        std::vector<size_t> kept;
        std::vector<Role> kept_role{Role::Quest};
        rest_heading.reset();
        for (size_t k = 0; k < rest.size(); ++k) {
            const size_t i = rest[k];
            const Role r = rest_role[k + 1];
            if ((r == Role::Giver || r == Role::Local) && cost[0][i] <= options.near_first) {
                buffs.push_back(i);
                continue;
            }
            kept.push_back(i);
            kept_role.push_back(r);
            if (heading == i) rest_heading = kept.size();
        }
        std::ranges::sort(buffs);
        rest = std::move(kept);
        rest_role = std::move(kept_role);
    }
    if (!buffs.empty()) {
        auto out = Back(BestOrder(Sub(cost, buffs)), buffs);
        if (!rest.empty()) {
            for (const size_t k : Back(PlanRoute(SubFrom(cost, out.back(), rest), rest_role, rest_heading, options), rest)) out.push_back(k);
        }
        return out;
    }
    if (options.nearest_first) return NearestFirst(cost);
    if (options.givers_first) {
        std::vector<int> phase(n + 1, 0);
        for (size_t i = 1; i <= n; ++i) phase[i] = role_of(i) == Role::Quest ? 1 : 0;
        return StableOrder(cost, heading, options.tolerance, &phase);
    }
    std::vector<size_t> quests, givers;
    for (size_t i = 1; i <= n; ++i) (role_of(i) == Role::Giver ? givers : quests).push_back(i);
    const auto base = quests.empty() ? std::vector<size_t>{} : Back(BestOrder(Sub(cost, quests)), quests);
    auto stops = quests;
    for (const size_t g : DetourStops(cost, base, givers, options.max_detour)) stops.push_back(g);
    std::ranges::sort(stops);
    std::optional<size_t> sub_heading;
    if (heading) {
        if (const auto it = std::ranges::find(stops, *heading); it != stops.end()) sub_heading = static_cast<size_t>(it - stops.begin()) + 1;
    }
    return Back(StableOrder(Sub(cost, stops), sub_heading, options.tolerance), stops);
}

Leg LegCost(const Place& from, const Place& to, float path_gwinches, const CostParams& p)
{
    const float speed = std::max(p.run_speed, 0.01f);
    if (from.map == to.map && from.map != 0) {
        if (path_gwinches >= 0) return {LegKind::SameMap, path_gwinches / kGwinchesPerUnit / speed};
        if (from.has_world && to.has_world) return {LegKind::SameMap, Dist(from.wx, from.wy, to.wx, to.wy) * p.detour / speed};
        return {};
    }
    if (!to.has_world) return {};
    Leg best;
    if (from.has_world && from.continent == to.continent) {
        const float d = Dist(from.wx, from.wy, to.wx, to.wy);
        const float borders = 1.0f + std::floor(d / kUnitsPerBorder);
        best = {LegKind::Walk, d * p.detour / speed + borders * p.zone_seconds};
    }
    if (to.has_outpost) {
        const float walk = Dist(to.ox, to.oy, to.wx, to.wy) * p.detour / speed;
        const float s = p.travel_seconds + walk + (to.outpost_is_map ? 0.0f : p.zone_seconds);
        if (s < best.seconds) best = {LegKind::Travel, s};
    }
    return best;
}

std::vector<bool> BonusFlags(const std::vector<Objective>& objectives)
{
    std::vector<bool> out;
    out.reserve(objectives.size());
    bool in_bonus = false;
    for (const auto& o : objectives) {
        if (!o.bullet) {
            in_bonus = MentionsBonus(o.english);
            out.push_back(false);
        }
        else {
            out.push_back(in_bonus || MentionsBonus(o.english));
        }
    }
    return out;
}

bool AppendTrail(std::vector<Vec2>& trail, Vec2 p, float spacing)
{
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    if (!trail.empty() && Dist(trail.back(), p) < spacing) return false;
    trail.push_back(p);
    return true;
}

size_t TrailProgress(const std::vector<Vec2>& trail, Vec2 p, size_t from, size_t window, float lost)
{
    if (trail.empty()) return 0;
    from = std::min(from, trail.size() - 1);
    const size_t end = std::min(trail.size(), from + std::max<size_t>(window, 1));
    size_t best = from;
    for (size_t i = from; i < end; ++i)
        if (Dist(trail[i], p) < Dist(trail[best], p)) best = i;
    if (Dist(trail[best], p) <= lost) return best;
    for (size_t i = 0; i < trail.size(); ++i)
        if (Dist(trail[i], p) < Dist(trail[best], p)) best = i;
    return best;
}

float TrailLength(const std::vector<Vec2>& trail, size_t a, size_t b)
{
    if (trail.empty()) return 0;
    b = std::min(b, trail.size() - 1);
    float total = 0;
    for (size_t i = a; i < b; ++i) total += Dist(trail[i], trail[i + 1]);
    return total;
}

Vec2 TrailAhead(const std::vector<Vec2>& trail, size_t from, float lookahead, size_t until)
{
    if (trail.empty()) return {};
    until = std::min(until, trail.size() - 1);
    if (from >= until) return trail[std::min(from, trail.size() - 1)];
    float left = lookahead;
    for (size_t i = from; i < until; ++i) {
        const float seg = Dist(trail[i], trail[i + 1]);
        if (seg >= left && seg > 0) {
            const float t = left / seg;
            return {trail[i].x + (trail[i + 1].x - trail[i].x) * t, trail[i].y + (trail[i + 1].y - trail[i].y) * t};
        }
        left -= seg;
    }
    return trail[until];
}

std::optional<size_t> NearestGoal(const std::vector<float>& distances, std::optional<size_t> current, float margin, float min_gain)
{
    std::optional<size_t> best;
    for (size_t i = 0; i < distances.size(); ++i) {
        if (!std::isfinite(distances[i])) continue;
        if (!best || distances[i] < distances[*best]) best = i;
    }
    if (!best || !current || *current >= distances.size() || !std::isfinite(distances[*current])) return best;
    const float stay = distances[*current];
    const float gain = stay - distances[*best];
    return gain > stay * margin && gain > min_gain ? best : current;
}

}
