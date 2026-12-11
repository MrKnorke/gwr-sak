// Path finding over pathing trapezoids (port of GWToolbox++ Pathing).
#include <Pathing.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <vector>

using namespace gwr::pathing;
using Catch::Approx;

namespace {

enum Adj { TL = 0, TR = 1, BL = 2, BR = 3 };

int32_t AddRect(MapData& m, float x0, float y0, float x1, float y1, uint32_t layer = 0)
{
    Trapezoid t;
    t.xtl = t.xbl = x0;
    t.xtr = t.xbr = x1;
    t.yb = y0;
    t.yt = y1;
    t.layer = layer;
    m.traps.push_back(t);
    return static_cast<int32_t>(m.traps.size() - 1);
}

// lower's top side touches upper's bottom side.
void Stack(MapData& m, int32_t lower, Adj lower_slot, int32_t upper, Adj upper_slot)
{
    m.traps[lower].adjacent[lower_slot] = upper;
    m.traps[upper].adjacent[upper_slot] = lower;
}

float Dist(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

bool Walkable(const MapData& m, Vec2 p)
{
    constexpr float tol = 1.5f;
    for (const auto& t : m.traps) {
        if (p.y < t.yb - tol || p.y > t.yt + tol) continue;
        const float k = t.yt > t.yb ? std::clamp((p.y - t.yb) / (t.yt - t.yb), 0.0f, 1.0f) : 0.0f;
        const float l = t.xbl + k * (t.xtl - t.xbl), r = t.xbr + k * (t.xtr - t.xbr);
        if (p.x >= l - tol && p.x <= r + tol) return true;
    }
    return false;
}

// Every segment of the path stays on walkable ground, and the cost is the path's length.
void CheckPath(const MapData& m, const Path& p)
{
    REQUIRE(p.status == Status::Ok);
    REQUIRE(p.points.size() >= 2);
    float len = 0;
    for (size_t i = 1; i < p.points.size(); ++i) {
        const Vec2 a = p.points[i - 1], b = p.points[i];
        const float d = Dist(a, b);
        len += d;
        const int steps = std::max(1, static_cast<int>(d / 5.0f));
        for (int s = 0; s <= steps; ++s) {
            const float k = static_cast<float>(s) / static_cast<float>(steps);
            INFO("segment " << i << " at " << k);
            CHECK(Walkable(m, {a.x + k * (b.x - a.x), a.y + k * (b.y - a.y)}));
        }
    }
    CHECK(p.cost == Approx(len).epsilon(0.001));
}

// A bottom bar with a column rising from each end: ⊔ seen from above.
MapData UShape()
{
    MapData m;
    const auto b = AddRect(m, 0, 0, 1000, 100);
    const auto l = AddRect(m, 0, 100, 100, 1000);
    const auto r = AddRect(m, 900, 100, 1000, 1000);
    Stack(m, b, TL, l, BL);
    Stack(m, b, TR, r, BL);
    return m;
}

// A ring around a hole: bottom bar, left and right columns, top bar. The left column is on layer 1.
MapData Ring()
{
    MapData m;
    const auto b = AddRect(m, 0, 0, 1000, 100);
    const auto l = AddRect(m, 0, 100, 100, 1000, 1);
    const auto r = AddRect(m, 900, 100, 1000, 1000);
    const auto t = AddRect(m, 0, 1000, 1000, 1100);
    Stack(m, b, TL, l, BL);
    Stack(m, b, TR, r, BL);
    Stack(m, l, TL, t, BL);
    Stack(m, r, TL, t, BR);
    return m;
}

}

TEST_CASE("pathing: nothing to search")
{
    const Graph g(MapData{});
    CHECK(g.Empty());
    CHECK(g.Search({0, 0}, 0, {10, 10}).status == Status::NoGraph);
}

TEST_CASE("pathing: one trapezoid is a straight line")
{
    MapData m;
    AddRect(m, 0, 0, 1000, 1000);
    const Graph g(m);
    const Path p = g.Search({100, 100}, 0, {900, 500});
    CheckPath(m, p);
    CHECK(p.points.size() == 2);
    CHECK(p.cost == Approx(Dist({100, 100}, {900, 500})));
}

TEST_CASE("pathing: the path bends around the inner corners")
{
    const MapData m = UShape();
    const Graph g(m);
    CHECK(g.PointCount() == 4);
    const Path p = g.Search({50, 900}, 0, {950, 900});
    CheckPath(m, p);
    REQUIRE(p.points.size() == 4);
    CHECK(p.points[1].x == Approx(100));
    CHECK(p.points[1].y == Approx(100));
    CHECK(p.points[2].x == Approx(900));
    CHECK(p.points[2].y == Approx(100));
    CHECK(p.cost == Approx(2 * Dist({50, 900}, {100, 100}) + 800));
}

TEST_CASE("pathing: a straight line across trapezoids when nothing is in the way")
{
    const MapData m = UShape();
    const Graph g(m);
    const Path p = g.Search({50, 500}, 0, {80, 50});
    CheckPath(m, p);
    CHECK(p.points.size() == 2);
}

TEST_CASE("pathing: the search is symmetric")
{
    const MapData m = UShape();
    const Graph g(m);
    const Path there = g.Search({50, 900}, 0, {950, 900});
    const Path back = g.Search({950, 900}, 0, {50, 900});
    CheckPath(m, back);
    CHECK(back.cost == Approx(there.cost));
}

TEST_CASE("pathing: points off the walkable area move onto its edge")
{
    const MapData m = UShape();
    const Graph g(m);
    const Path p = g.Search({-200, 900}, 0, {950, 1200});
    CheckPath(m, p);
    CHECK(p.points.front().x == Approx(0));
    CHECK(p.points.front().y == Approx(900));
    CHECK(p.points.back().x == Approx(950));
    CHECK(p.points.back().y == Approx(1000));
}

TEST_CASE("pathing: blocked planes are avoided")
{
    const MapData m = Ring();
    const Graph g(m);
    const Vec2 s{200, 50}, goal{200, 1050};
    const Path open = g.Search(s, 0, goal);
    CheckPath(m, open);
    CHECK(open.points[1].x == Approx(100));  // through the left column
    CHECK(open.cost == Approx(2 * Dist(s, {100, 100}) + 900));

    LayerSet blocked;
    blocked.set(1);
    const Path around = g.Search(s, 0, goal, blocked);
    CheckPath(m, around);
    CHECK(around.points[1].x == Approx(900));  // through the right column
    CHECK(around.cost == Approx(2 * Dist(s, {900, 100}) + 900));
}

TEST_CASE("pathing: plane portals connect trapezoids side by side")
{
    MapData m;
    const auto a = AddRect(m, 0, 0, 100, 100, 0);
    const auto b = AddRect(m, 100, 0, 200, 100, 1);
    m.portals.resize(2);
    m.portals[0].pair = 1;
    m.portals[0].traps = {a};
    m.portals[1].pair = 0;
    m.portals[1].traps = {b};
    m.traps[a].portal_right = 0;
    m.traps[b].portal_left = 1;

    {
        const Graph g(m);
        const Path p = g.Search({50, 50}, 0, {150, 50});
        CheckPath(m, p);
        CHECK(p.points.size() == 2);
        CHECK(p.cost == Approx(100));
    }
    // Portals flagged "not used for path finding" don't connect.
    m.portals[0].flags = m.portals[1].flags = 0x4;
    const Graph g(m);
    CHECK(g.Search({50, 50}, 0, {150, 50}).status == Status::NoPath);
}

TEST_CASE("pathing: overlapping planes, the start layer decides")
{
    // A bridge (layer 1) over a road (layer 0); each is its own island.
    MapData m;
    AddRect(m, 0, 0, 1000, 100, 0);
    AddRect(m, 400, -500, 500, 600, 1);
    const Graph g(m);
    CHECK(g.Search({450, 50}, 0, {50, 50}).status == Status::Ok);
    CHECK(g.Search({450, 50}, 1, {450, 550}).status == Status::Ok);
    // From the bridge, the end of the road is out of reach.
    CHECK(g.Search({450, 50}, 1, {50, 50}).status == Status::NoPath);
}

TEST_CASE("pathing: a winding corridor")
{
    // Horizontal corridors joined alternately at the right and the left end.
    MapData m;
    constexpr int kRows = 12;
    int32_t prev = -1;
    for (int k = 0; k < kRows; ++k) {
        const float y = k * 200.0f;
        const auto h = AddRect(m, 0, y, 1000, y + 100);
        if (prev >= 0) Stack(m, prev, TL, h, (k % 2) ? BR : BL);
        if (k + 1 < kRows) {
            const bool right = k % 2 == 0;
            const auto c = right ? AddRect(m, 900, y + 100, 1000, y + 200) : AddRect(m, 0, y + 100, 100, y + 200);
            Stack(m, h, right ? TR : TL, c, BL);
            prev = c;
        }
    }
    const Graph g(m);
    const Vec2 s{50, 50}, goal{50, (kRows - 1) * 200.0f + 50};
    const Path p = g.Search(s, 0, goal);
    CheckPath(m, p);
    // Every corridor but the first and last is crossed corner to corner (~806 each) plus 100 up.
    CHECK(p.cost < kRows * 1000.0f);
    CHECK(p.cost > (kRows - 2) * 800.0f);
    const Path back = g.Search(goal, 0, s);
    CHECK(back.cost == Approx(p.cost));
}

TEST_CASE("pathing: cancelling the build leaves an empty graph")
{
    const std::atomic<bool> cancel{true};
    const Graph g(UShape(), &cancel);
    CHECK(g.Empty());
}

// Not run by default: gwr_tests "[.perf]"
TEST_CASE("pathing: build and search time on a large map", "[.perf]")
{
    MapData m;
    constexpr int kRows = 4000;
    int32_t prev = -1;
    for (int k = 0; k < kRows; ++k) {
        const float y = k * 200.0f;
        // Each corridor is split into 3 trapezoids with slanted inner sides to add corners.
        const auto h = AddRect(m, 0, y, 10000, y + 100);
        if (prev >= 0) Stack(m, prev, TL, h, (k % 2) ? BR : BL);
        if (k + 1 < kRows) {
            const bool right = k % 2 == 0;
            const auto c = right ? AddRect(m, 9900, y + 100, 10000, y + 200) : AddRect(m, 0, y + 100, 100, y + 200);
            Stack(m, h, right ? TR : TL, c, BL);
            prev = c;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    const Graph g(m);
    const auto t1 = std::chrono::steady_clock::now();
    const Path p = g.Search({50, 50}, 0, {50, (kRows - 1) * 200.0f + 50});
    const auto t2 = std::chrono::steady_clock::now();
    REQUIRE(p.status == Status::Ok);
    using ms = std::chrono::milliseconds;
    WARN("traps " << m.traps.size() << ", points " << g.PointCount() << ", edges " << g.EdgeCount() << ", build "
                  << std::chrono::duration_cast<ms>(t1 - t0).count() << " ms, search " << std::chrono::duration_cast<ms>(t2 - t1).count()
                  << " ms, path points " << p.points.size());
}
