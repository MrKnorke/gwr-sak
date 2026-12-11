#include "Pathing.h"

#include <algorithm>
#include <span>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace gwr::pathing {

namespace {

// Same limits as GWToolbox: the funnel walk from one point keeps at most kOpenCapacity portals on its
// stack, takes at most kStepBudget steps and passes through any one portal at most kExpandCap times.
constexpr size_t kOpenCapacity = 2'000;
constexpr int kStepBudget = 20'000;
constexpr uint16_t kExpandCap = 8;
constexpr float kFunnelTolerance = 1.0f;
constexpr float kLinkTolerance = 0.1f;
constexpr uint32_t kNoLayers = 0;

enum EdgeSide : uint8_t { kTop = 0, kRight = 1, kBottom = 2, kLeft = 3 };

Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
float Cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
float Dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
float Distance(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

// Is q inside the bounding box of p and r?
bool OnSegment(Vec2 p, Vec2 q, Vec2 r)
{
    return q.x <= std::max(p.x, r.x) && q.x >= std::min(p.x, r.x) && q.y <= std::max(p.y, r.y) && q.y >= std::min(p.y, r.y);
}

bool Between(float x, float a, float b)
{
    return a <= b ? a <= x && x <= b : b <= x && x <= a;
}

bool Degenerate(const Trapezoid& t) { return t.yb == t.yt; }

// Closest point to p on segment ab, and its distance.
Vec2 ClosestOnSegment(Vec2 a, Vec2 b, Vec2 p, float* dist)
{
    const Vec2 ba = b - a, pa = p - a;
    const float len2 = Dot(ba, ba);
    const float h = len2 > 0 ? std::clamp(Dot(pa, ba) / len2, 0.0f, 1.0f) : 0.0f;
    const Vec2 q{a.x + h * ba.x, a.y + h * ba.y};
    *dist = Distance(p, q);
    return q;
}

// Portals visited along the current funnel walk, undone when the walk backtracks.
class VisitedPortals {
public:
    explicit VisitedPortals(size_t n) : mark_(n, 0) { stack_.reserve(4096); }
    void NextSource()
    {
        stack_.clear();
        if (++stamp_ == 0) {
            std::ranges::fill(mark_, 0u);
            stamp_ = 1;
        }
    }
    [[nodiscard]] bool Visited(uint32_t id) const { return mark_[id] == stamp_; }
    void Visit(uint32_t id)
    {
        if (mark_[id] == stamp_) return;
        mark_[id] = stamp_;
        stack_.push_back(id);
    }
    [[nodiscard]] uint32_t Checkpoint() const { return static_cast<uint32_t>(stack_.size()); }
    void Rollback(uint32_t cp)
    {
        while (stack_.size() > cp) {
            mark_[stack_.back()] = 0;
            stack_.pop_back();
        }
    }

private:
    std::vector<uint32_t> mark_;
    std::vector<uint32_t> stack_;
    uint32_t stamp_ = 0;
};

struct OpenNode {
    Vec2 funnel[2];
    uint32_t checkpoint;
    uint32_t layers;  // index into the walk's layer pool
    uint32_t next;    // portal to pass through
};

}

// One funnel walk through the portals, shared by the visibility graph build and the search.
// Not thread safe; every thread has its own.
class Graph::Walker {
public:
    explicit Walker(const Graph& g) : g_(g), visited_(g.portals_.size())
    {
        open_.reserve(kOpenCapacity);
        pool_.reserve(64);
    }

    // Calls emit(point id, distance, layers) for every viable point visible from `from` (in trapezoid
    // from_trap, or on a portal of seeds). With extra_trap >= 0, also calls emit(kExtra, ...) once for
    // every portal chain into extra_trap from which `extra` is visible.
    static constexpr uint32_t kExtra = std::numeric_limits<uint32_t>::max();

    template <class Emit>
    void Walk(Vec2 from, std::span<const uint32_t> seed_traps, bool cap_expansions, Vec2 extra, int32_t extra_trap, Emit&& emit)
    {
        visited_.NextSource();
        open_.clear();
        pool_.assign(1, LayerSet{});
        if (cap_expansions) {
            if (expand_count_.size() != g_.portals_.size()) {
                expand_count_.assign(g_.portals_.size(), 0);
                expand_gen_.assign(g_.portals_.size(), 0);
            }
            ++expand_cur_;
        }

        for (const uint32_t t : seed_traps) {
            for (const uint32_t pid : g_.trap_portals_[t]) {
                if (open_.size() >= kOpenCapacity) break;
                const auto& portal = g_.portals_[pid];
                open_.push_back({{g_.points_[portal.point[0]].pos, g_.points_[portal.point[1]].pos}, 0, 0, pid});
            }
        }

        int budget = kStepBudget;
        while (!open_.empty() && --budget) {
            OpenNode cur = open_.back();
            open_.pop_back();
            visited_.Rollback(cur.checkpoint);

            const auto& portal = g_.portals_[cur.next];
            if (visited_.Visited(cur.next)) continue;
            visited_.Visit(cur.next);

            uint32_t layers = cur.layers;
            const uint32_t layer = g_.map_.traps[portal.trap].layer;
            if (layer != 0 && layer < kMaxLayers && !pool_[layers].test(layer)) {
                pool_.push_back(pool_[layers]);
                pool_.back().set(layer);
                layers = static_cast<uint32_t>(pool_.size() - 1);
            }

            const auto& p0 = g_.points_[portal.point[0]];
            const auto& p1 = g_.points_[portal.point[1]];
            Vec2& f0 = cur.funnel[0];
            Vec2& f1 = cur.funnel[1];
            const Vec2 fl = f0 - from, fr = f1 - from;
            const Vec2 nl = p0.pos - from, nr = p1.pos - from;

            // The portal lies entirely outside the funnel.
            if (Cross(fr, nl) < -kFunnelTolerance || Cross(fl, nr) > kFunnelTolerance) continue;

            if (Cross(fl, nl) <= kFunnelTolerance) {
                if (p0.viable) emit(portal.point[0], Distance(from, p0.pos), pool_[layers]);
                f0 = p0.pos;
            }
            if (Cross(fr, nr) >= -kFunnelTolerance) {
                if (p1.viable) emit(portal.point[1], Distance(from, p1.pos), pool_[layers]);
                f1 = p1.pos;
            }

            const uint32_t into = g_.portals_[portal.other].trap;
            if (extra_trap >= 0 && into == static_cast<uint32_t>(extra_trap)) {
                const Vec2 ng = extra - from;
                if (Cross(f0 - from, ng) <= kFunnelTolerance && Cross(f1 - from, ng) >= -kFunnelTolerance) {
                    emit(kExtra, Distance(from, extra), pool_[layers]);
                }
            }

            if (cap_expansions) {
                const uint32_t k = portal.other;
                const uint16_t count = expand_gen_[k] == expand_cur_ ? expand_count_[k] : 0;
                if (count >= kExpandCap) continue;
                expand_gen_[k] = expand_cur_;
                expand_count_[k] = static_cast<uint16_t>(count + 1);
            }

            const uint32_t cp = visited_.Checkpoint();
            visited_.Visit(portal.other);
            for (const uint32_t pid : g_.trap_portals_[into]) {
                if (visited_.Visited(pid)) continue;
                if (open_.size() >= kOpenCapacity) break;
                open_.push_back({{f0, f1}, cp, layers, pid});
            }
        }
    }

private:
    const Graph& g_;
    VisitedPortals visited_;
    std::vector<OpenNode> open_;
    std::vector<LayerSet> pool_;
    std::vector<uint16_t> expand_count_;
    std::vector<uint32_t> expand_gen_;
    uint32_t expand_cur_ = 0;
};

Graph::Graph(MapData data, const std::atomic<bool>* cancel) : map_(std::move(data))
{
    layer_sets_.push_back({});
    const auto n = static_cast<uint32_t>(map_.traps.size());
    // Sanitise the indices once so the rest can trust them.
    for (auto& t : map_.traps) {
        for (auto& a : t.adjacent) {
            if (a < 0 || static_cast<uint32_t>(a) >= n) a = -1;
        }
        if (t.portal_left >= static_cast<int32_t>(map_.portals.size())) t.portal_left = -1;
        if (t.portal_right >= static_cast<int32_t>(map_.portals.size())) t.portal_right = -1;
    }
    for (auto& p : map_.portals) {
        if (p.pair >= static_cast<int32_t>(map_.portals.size())) p.pair = -1;
        std::erase_if(p.traps, [n](int32_t t) { return t < 0 || static_cast<uint32_t>(t) >= n; });
    }

    trap_portals_.resize(n);
    std::vector<uint32_t> stamp(n, 0);
    uint32_t cur = 0;
    std::unordered_set<uint64_t> linked;
    std::vector<Neighbour> neighbours;
    for (uint32_t t = 0; t < n; ++t) {
        if (cancel && cancel->load(std::memory_order_relaxed)) break;
        neighbours.clear();
        FindNeighbours(t, neighbours, stamp, cur);
        for (const auto& nb : neighbours) {
            const uint64_t key = (static_cast<uint64_t>(std::min(t, nb.trap)) << 32) | std::max(t, nb.trap);
            if (!linked.insert(key).second) continue;
            Link(t, nb, stamp, cur);
        }
    }
    BuildVisibility(cancel);
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        points_.clear();
        portals_.clear();
        edges_.clear();
    }
}

size_t Graph::EdgeCount() const
{
    size_t total = 0;
    for (const auto& e : edges_) total += e.size();
    return total;
}

// The trapezoids sharing an edge with trapezoid `start`: through its top/bottom neighbours and through
// plane portals on its sides. Degenerate (zero height) trapezoids are passed through, not returned.
void Graph::FindNeighbours(uint32_t start, std::vector<Neighbour>& out, std::vector<uint32_t>& stamp, uint32_t& cur) const
{
    const auto& traps = map_.traps;
    const Trapezoid& tz = traps[start];
    if (Degenerate(tz)) return;
    if (++cur == 0) {
        std::ranges::fill(stamp, 0u);
        cur = 1;
    }
    std::vector<uint32_t> explore{start};
    stamp[start] = cur;

    while (!explore.empty()) {
        const uint32_t ti = explore.back();
        explore.pop_back();
        const Trapezoid& nt = traps[ti];

        for (const bool left : {true, false}) {
            const int32_t pi = left ? nt.portal_left : nt.portal_right;
            if (pi < 0) continue;
            const int32_t pair = map_.portals[pi].pair;
            if (pair < 0) continue;
            const PlanePortal& portal = map_.portals[pair];
            if (portal.flags & 0x04) continue;
            for (const int32_t it : portal.traps) {
                if (stamp[it] == cur) continue;
                const Trapezoid& o = traps[it];
                bool touches;
                if (Degenerate(o)) {
                    touches = left ? Between(tz.xtl, o.xbl, o.xbr) || Between(tz.xtr, o.xbl, o.xbr) || Between(o.xbr, tz.xtl, tz.xtr) ||
                                         Between(o.xbl, tz.xtl, tz.xtr)
                                   : Between(tz.xbl, o.xtl, o.xtr) || Between(tz.xbr, o.xtl, o.xtr) || Between(o.xtr, tz.xbl, tz.xbr) ||
                                         Between(o.xtl, tz.xbl, tz.xbr);
                    if (touches) {
                        explore.push_back(static_cast<uint32_t>(it));
                        stamp[it] = cur;
                    }
                    continue;
                }
                if (left) {
                    const Vec2 tl{tz.xtl, tz.yt}, bl{tz.xbl, tz.yb}, otr{o.xtr, o.yt}, obr{o.xbr, o.yb};
                    touches = OnSegment(tl, otr, bl) || OnSegment(tl, obr, bl) || OnSegment(otr, tl, obr) || OnSegment(otr, bl, obr);
                }
                else {
                    const Vec2 tr{tz.xtr, tz.yt}, br{tz.xbr, tz.yb}, otl{o.xtl, o.yt}, obl{o.xbl, o.yb};
                    touches = OnSegment(tr, otl, br) || OnSegment(tr, obl, br) || OnSegment(otl, tr, obl) || OnSegment(otl, br, obl);
                }
                if (touches) {
                    out.push_back({static_cast<uint32_t>(it), left ? kLeft : kRight});
                    stamp[it] = cur;
                }
            }
        }

        for (int k = 0; k < 4; ++k) {
            const int32_t a = nt.adjacent[k];
            if (a < 0 || stamp[a] == cur) continue;
            stamp[a] = cur;
            if (Degenerate(traps[a])) explore.push_back(static_cast<uint32_t>(a));
            else out.push_back({static_cast<uint32_t>(a), k < 2 ? kTop : kBottom});
        }
    }
}

bool Graph::IsNeighbourOf(int32_t a, uint32_t b, std::vector<uint32_t>& stamp, uint32_t& cur) const
{
    if (a < 0) return false;
    std::vector<Neighbour> n;
    FindNeighbours(static_cast<uint32_t>(a), n, stamp, cur);
    return std::ranges::any_of(n, [b](const Neighbour& x) { return x.trap == b; });
}

void Graph::AddPortalPair(uint32_t t1, uint32_t t2, Vec2 a, bool a_viable, Vec2 b, bool b_viable)
{
    const auto id = static_cast<uint32_t>(portals_.size());
    const auto p = static_cast<uint32_t>(points_.size());
    points_.push_back({a, {id, id + 1}, a_viable});
    points_.push_back({b, {id, id + 1}, b_viable});
    portals_.push_back({t1, id + 1, {p, p + 1}});
    portals_.push_back({t2, id, {p + 1, p}});
    trap_portals_[t1].push_back(id);
    trap_portals_[t2].push_back(id + 1);
}

// The portal between two neighbouring trapezoids and whether its end points are corners a path
// may bend around ("viable"): a corner where both trapezoids end flush on a straight wall is not.
void Graph::Link(uint32_t i1, const Neighbour& n, std::vector<uint32_t>& stamp, uint32_t& cur)
{
    const Trapezoid& p1 = map_.traps[i1];
    const Trapezoid& p2 = map_.traps[n.trap];
    const uint32_t i2 = n.trap;
    const float tol = kLinkTolerance;
    bool v1 = false, v2 = false;

    switch (n.edge) {
    case kTop: {
        if (p1.yt != p2.yb) return;
        const float ax = std::max(p1.xtl, p2.xbl), bx = std::min(p1.xtr, p2.xbr);
        if (bx - ax < tol) return;
        const Vec2 a{ax, p1.yt}, b{bx, p1.yt};
        if (p1.xtl != p2.xbl) {
            v1 = true;
        }
        else {
            const float c = Cross(Vec2{p2.xtl, p2.yt} - a, Vec2{p1.xbl, p1.yb} - a);
            v1 = c > tol;
            if (c < -tol) v1 |= p1.portal_left >= 0 || p2.portal_left >= 0;
        }
        if (p1.xtr != p2.xbr) {
            v2 = true;
        }
        else {
            const float c = Cross(Vec2{p2.xtr, p2.yt} - b, Vec2{p1.xbr, p1.yb} - b);
            v2 = c < -tol;
            if (c > tol) v2 |= p1.portal_right >= 0 || p2.portal_right >= 0;
        }
        AddPortalPair(i1, i2, a, v1, b, v2);
        break;
    }
    case kBottom: {
        if (p1.yb != p2.yt) return;
        const float ax = std::min(p1.xbr, p2.xtr), bx = std::max(p1.xbl, p2.xtl);
        if (ax - bx < tol) return;
        const Vec2 a{ax, p1.yb}, b{bx, p1.yb};
        if (p1.xbr != p2.xtr) {
            v1 = true;
        }
        else {
            const float c = Cross(Vec2{p1.xtr, p1.yt} - a, Vec2{p2.xbr, p2.yb} - a);
            v1 = c < -tol;
            if (c > tol) v1 |= p1.portal_right >= 0 || p2.portal_right >= 0;
        }
        if (p1.xbl != p2.xtl) {
            v2 = true;
        }
        else {
            const float c = Cross(Vec2{p1.xtl, p1.yt} - b, Vec2{p2.xbl, p2.yb} - b);
            v2 = c > tol;
            if (c < -tol) v2 |= p1.portal_left >= 0 || p2.portal_left >= 0;
        }
        AddPortalPair(i1, i2, a, v1, b, v2);
        break;
    }
    case kLeft: {
        if (p1.yt < p2.yb || p1.yb > p2.yt) return;
        const Vec2 a = p1.yb <= p2.yb ? Vec2{p2.xbr, p2.yb} : Vec2{p1.xbl, p1.yb};
        const Vec2 b = p1.yt <= p2.yt ? Vec2{p1.xtl, p1.yt} : Vec2{p2.xtr, p2.yt};
        if (b.y - a.y < tol) return;
        if (p1.yb < p2.yb) v1 = !(IsNeighbourOf(p2.adjacent[2], i1, stamp, cur) || IsNeighbourOf(p2.adjacent[3], i1, stamp, cur));
        else if (p1.yb > p2.yb) v1 = !(IsNeighbourOf(p1.adjacent[2], i2, stamp, cur) || IsNeighbourOf(p1.adjacent[3], i2, stamp, cur));
        else v1 = p1.layer != p2.layer;
        if (p1.yt < p2.yt) v2 = !(IsNeighbourOf(p1.adjacent[0], i2, stamp, cur) || IsNeighbourOf(p1.adjacent[1], i2, stamp, cur));
        else if (p1.yt > p2.yt) v2 = !(IsNeighbourOf(p2.adjacent[0], i1, stamp, cur) || IsNeighbourOf(p2.adjacent[1], i1, stamp, cur));
        else v2 = p1.layer != p2.layer;
        AddPortalPair(i1, i2, a, v1, b, v2);
        break;
    }
    case kRight: {
        if (p1.yt < p2.yb || p1.yb > p2.yt) return;
        const Vec2 a = p1.yt <= p2.yt ? Vec2{p1.xtr, p1.yt} : Vec2{p2.xtl, p2.yt};
        const Vec2 b = p1.yb <= p2.yb ? Vec2{p2.xbl, p2.yb} : Vec2{p1.xbr, p1.yb};
        if (a.y - b.y < tol) return;
        if (p1.yt < p2.yt) v1 = !(IsNeighbourOf(p1.adjacent[0], i2, stamp, cur) || IsNeighbourOf(p1.adjacent[1], i2, stamp, cur));
        else if (p1.yt > p2.yt) v1 = !(IsNeighbourOf(p2.adjacent[0], i1, stamp, cur) || IsNeighbourOf(p2.adjacent[1], i1, stamp, cur));
        else v1 = p1.layer != p2.layer;
        if (p1.yb < p2.yb) v2 = !(IsNeighbourOf(p2.adjacent[2], i1, stamp, cur) || IsNeighbourOf(p2.adjacent[3], i1, stamp, cur));
        else if (p1.yb > p2.yb) v2 = !(IsNeighbourOf(p1.adjacent[2], i2, stamp, cur) || IsNeighbourOf(p1.adjacent[3], i2, stamp, cur));
        else v2 = p1.layer != p2.layer;
        AddPortalPair(i1, i2, a, v1, b, v2);
        break;
    }
    default: break;
    }
}

void Graph::BuildVisibility(const std::atomic<bool>* cancel)
{
    const auto n = static_cast<uint32_t>(points_.size());
    edges_.assign(n, {});
    if (n == 0) return;

    struct Local {
        std::vector<LayerSet> sets{LayerSet{}};
        std::unordered_map<LayerSet, uint32_t> index{{LayerSet{}, kNoLayers}};
        std::vector<uint32_t> rows;
    };
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const unsigned workers = std::clamp(hw, 1u, std::min(8u, n));
    std::vector<Local> locals(workers);
    std::atomic<uint32_t> next{0};
    constexpr uint32_t kChunk = 64;

    auto work = [&](Local& local) {
        Walker walker(*this);
        std::vector<uint32_t> seen(n, 0);
        uint32_t gen = 0;
        for (;;) {
            const uint32_t begin = next.fetch_add(kChunk);
            if (begin >= n) break;
            for (uint32_t i = begin; i < std::min(n, begin + kChunk); ++i) {
                if (cancel && cancel->load(std::memory_order_relaxed)) return;
                const Point& p = points_[i];
                if (!p.viable) continue;
                ++gen;
                seen[i] = gen;  // no edge to itself
                local.rows.push_back(i);
                auto& row = edges_[i];
                uint32_t seeds[2] = {portals_[p.portals[0]].trap, portals_[p.portals[1]].trap};
                const size_t seed_count = seeds[0] == seeds[1] ? 1 : 2;
                walker.Walk(p.pos, std::span<const uint32_t>(seeds, seed_count), true, {}, -1,
                            [&](uint32_t to, float dist, const LayerSet& layers) {
                                if (seen[to] == gen) return;
                                seen[to] = gen;
                                auto [it, added] = local.index.try_emplace(layers, static_cast<uint32_t>(local.sets.size()));
                                if (added) local.sets.push_back(layers);
                                row.push_back({to, dist, it->second});
                            });
            }
        }
    };
    if (workers == 1) {
        work(locals[0]);
    }
    else {
        std::vector<std::thread> threads;
        threads.reserve(workers);
        for (unsigned w = 0; w < workers; ++w) threads.emplace_back(work, std::ref(locals[w]));
        for (auto& t : threads) t.join();
    }
    if (cancel && cancel->load(std::memory_order_relaxed)) return;

    // Layer sets of every worker into one table.
    std::unordered_map<LayerSet, uint32_t> global{{LayerSet{}, kNoLayers}};
    for (auto& local : locals) {
        std::vector<uint32_t> remap(local.sets.size());
        for (size_t k = 0; k < local.sets.size(); ++k) {
            auto [it, added] = global.try_emplace(local.sets[k], static_cast<uint32_t>(layer_sets_.size()));
            if (added) layer_sets_.push_back(local.sets[k]);
            remap[k] = it->second;
        }
        for (const uint32_t row : local.rows) {
            for (auto& e : edges_[row]) e.layers = remap[e.layers];
        }
    }

    // Seeing is mutual, but the walk limits can find an edge from one side only: add the missing halves.
    std::vector<std::vector<Edge>> reverse(n);
    std::vector<uint32_t> seen(n, std::numeric_limits<uint32_t>::max());
    for (uint32_t i = 0; i < n; ++i) {
        for (const auto& e : edges_[i]) reverse[e.to].push_back({i, e.dist, e.layers});
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (reverse[i].empty()) continue;
        for (const auto& e : edges_[i]) seen[e.to] = i;
        for (const auto& e : reverse[i]) {
            if (seen[e.to] == i) continue;
            seen[e.to] = i;
            edges_[i].push_back(e);
        }
    }
}

bool Graph::Contains(const Trapezoid& t, Vec2 p) const
{
    if (t.yt < p.y || t.yb > p.y) return false;
    if (t.xbl > p.x && t.xtl > p.x) return false;
    if (t.xbr < p.x && t.xtr < p.x) return false;
    const Vec2 a{t.xtl, t.yt}, b{t.xbl, t.yb}, c{t.xbr, t.yb}, d{t.xtr, t.yt};
    constexpr float tolerance = -1.0f;
    if (Cross(b - a, p - a) < tolerance) return false;
    if (Cross(d - c, p - c) < tolerance) return false;
    return true;
}

// The trapezoid holding p (preferring `layer` where planes overlap), or the closest one with p
// moved onto its nearest edge.
Graph::Located Graph::Locate(Vec2 p, int64_t layer) const
{
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return {};
    Located any;
    for (size_t i = 0; i < map_.traps.size(); ++i) {
        const auto& t = map_.traps[i];
        if (Degenerate(t) || !Contains(t, p)) continue;
        if (layer < 0 || t.layer == layer) return {static_cast<int32_t>(i), p};
        if (any.trap < 0) any = {static_cast<int32_t>(i), p};
    }
    if (any.trap >= 0) return any;

    float best = std::numeric_limits<float>::infinity();
    for (size_t i = 0; i < map_.traps.size(); ++i) {
        const auto& t = map_.traps[i];
        if (Degenerate(t)) continue;
        const Vec2 corners[4] = {{t.xtl, t.yt}, {t.xtr, t.yt}, {t.xbr, t.yb}, {t.xbl, t.yb}};
        for (int k = 0; k < 4; ++k) {
            float d;
            const Vec2 q = ClosestOnSegment(corners[k], corners[(k + 1) % 4], p, &d);
            if (d < best) {
                best = d;
                any = {static_cast<int32_t>(i), q};
            }
        }
    }
    return any;
}

Path Graph::Search(Vec2 start, uint32_t start_layer, Vec2 goal, const LayerSet& blocked) const
{
    Path path;
    if (map_.traps.empty()) return path;
    const Located s = Locate(start, start_layer);
    if (s.trap < 0) {
        path.status = Status::NoStart;
        return path;
    }
    const Located g = Locate(goal, -1);
    if (g.trap < 0) {
        path.status = Status::NoGoal;
        return path;
    }
    path.status = Status::NoPath;

    struct QueryEdge {
        uint32_t to;
        float dist;
    };
    const auto n = static_cast<uint32_t>(points_.size());
    const uint32_t kStart = n, kGoal = n + 1;
    const bool any_blocked = blocked.any();
    auto open_layers = [&](const LayerSet& layers) { return !any_blocked || (layers & blocked).none(); };

    std::vector<QueryEdge> start_edges;
    std::vector<float> goal_dist(n, -1.0f);  // edge point -> goal, -1 = none
    bool direct = s.trap == g.trap;
    if (!portals_.empty()) {
        Walker walker(*this);
        const uint32_t st = static_cast<uint32_t>(s.trap), gt = static_cast<uint32_t>(g.trap);
        walker.Walk(s.pos, std::span<const uint32_t>(&st, 1), false, g.pos, g.trap, [&](uint32_t to, float dist, const LayerSet& layers) {
            if (!open_layers(layers)) return;
            if (to == Walker::kExtra) direct = true;
            else start_edges.push_back({to, dist});
        });
        walker.Walk(g.pos, std::span<const uint32_t>(&gt, 1), false, {}, -1, [&](uint32_t to, float dist, const LayerSet& layers) {
            if (to < n && open_layers(layers) && (goal_dist[to] < 0 || dist < goal_dist[to])) goal_dist[to] = dist;
        });
    }
    if (direct) {
        path.status = Status::Ok;
        path.points = {s.pos, g.pos};
        path.cost = Distance(s.pos, g.pos);
        return path;
    }
    if (start_edges.empty()) return path;

    std::vector<float> cost(n + 2, std::numeric_limits<float>::infinity());
    std::vector<uint32_t> came_from(n + 2, kStart);
    std::vector<uint8_t> closed(n + 2, 0);
    using Entry = std::pair<float, uint32_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    auto relax = [&](uint32_t from, uint32_t to, float c) {
        if (c >= cost[to]) return;
        cost[to] = c;
        came_from[to] = from;
        open.push({c + (to == kGoal ? 0.0f : Distance(points_[to].pos, g.pos)), to});
    };
    cost[kStart] = 0;
    for (const auto& e : start_edges) relax(kStart, e.to, e.dist);
    closed[kStart] = 1;

    bool found = false;
    while (!open.empty()) {
        const uint32_t cur = open.top().second;
        open.pop();
        if (cur == kGoal) {
            found = true;
            break;
        }
        if (closed[cur]) continue;
        closed[cur] = 1;
        const float c = cost[cur];
        for (const auto& e : edges_[cur]) {
            if (closed[e.to] || (any_blocked && (layer_sets_[e.layers] & blocked).any())) continue;
            relax(cur, e.to, c + e.dist);
        }
        if (goal_dist[cur] >= 0) relax(cur, kGoal, c + goal_dist[cur]);
    }
    if (!found) return path;

    std::vector<Vec2> reversed{g.pos};
    for (uint32_t cur = came_from[kGoal]; cur != kStart; cur = came_from[cur]) {
        if (reversed.size() > n + 1) return path;  // cannot happen with a consistent came_from
        reversed.push_back(points_[cur].pos);
    }
    reversed.push_back(s.pos);
    path.points.assign(reversed.rbegin(), reversed.rend());
    path.cost = cost[kGoal];
    path.status = Status::Ok;
    return path;
}

}
