// Walkable terrain grid of the Mission Map overlay.
#include <TerrainGrid.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <vector>

using namespace gwr::terrain;
using Catch::Approx;

namespace {

constexpr float C = kDefaultCell;

// A rectangle as a trapezoid with vertical sides.
Trap Rect(float x0, float y0, float x1, float y1)
{
    return Trap{x0, x1, y1, x0, x1, y0};
}

bool Blocked(const Grid& g, float x, float y)
{
    for (const auto& b : g.blocked) {
        if (x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1) return true;
    }
    return false;
}

float BlockedArea(const Grid& g)
{
    float a = 0;
    for (const auto& b : g.blocked) a += (b.x1 - b.x0) * (b.y1 - b.y0);
    return a;
}

float WalkableArea(const Grid& g)
{
    return (g.max_x - g.min_x) * (g.max_y - g.min_y) - BlockedArea(g);
}

float EdgeLength(const Grid& g)
{
    float l = 0;
    for (const auto& e : g.edges) l += (e.x1 - e.x0) + (e.y1 - e.y0);
    return l;
}

}

TEST_CASE("terrain grid: nothing to rasterise")
{
    CHECK(Build({}).Empty());
    const std::vector<Trap> one{Rect(0, 0, 10 * C, 10 * C)};
    CHECK(Build(one, 0).Empty());
    CHECK(Build(one, -5).Empty());
}

TEST_CASE("terrain grid: a square on cell boundaries")
{
    const std::vector<Trap> traps{Rect(0, 0, 10 * C, 10 * C)};
    const Grid g = Build(traps);
    REQUIRE_FALSE(g.Empty());
    // One cell of margin on every side.
    CHECK(g.min_x == Approx(-C));
    CHECK(g.min_y == Approx(-C));
    CHECK(g.max_x == Approx(11 * C));
    CHECK(g.max_y == Approx(11 * C));
    CHECK(WalkableArea(g) == Approx(100 * C * C));
    // Bottom row, top row, and the left/right strips merged over ten rows.
    CHECK(g.blocked.size() == 4);
    // The outline is the square itself, four merged segments.
    CHECK(g.edges.size() == 4);
    CHECK(EdgeLength(g) == Approx(40 * C));
    CHECK_FALSE(Blocked(g, 5 * C, 5 * C));
    CHECK(Blocked(g, -C / 2, 5 * C));
}

TEST_CASE("terrain grid: partly covered cells count as walkable")
{
    // A triangle: wide at the bottom, a point at the top.
    const std::vector<Trap> traps{Trap{5 * C, 5 * C, 10 * C, 0, 10 * C, 0}};
    const Grid g = Build(traps);
    REQUIRE_FALSE(g.Empty());
    CHECK_FALSE(Blocked(g, 0.5f * C, 0.5f * C));  // bottom-left corner
    CHECK(Blocked(g, 0.5f * C, 9.5f * C));        // left of the tip
    CHECK_FALSE(Blocked(g, 5 * C, 9.5f * C));     // the tip
    CHECK(WalkableArea(g) > 50 * C * C);          // more than the exact triangle
    CHECK(WalkableArea(g) < 100 * C * C);
}

TEST_CASE("terrain grid: separate areas get separate outlines")
{
    const std::vector<Trap> traps{Rect(0, 0, 4 * C, 4 * C), Rect(10 * C, 0, 14 * C, 4 * C)};
    const Grid g = Build(traps);
    CHECK(g.edges.size() == 8);
    CHECK(EdgeLength(g) == Approx(32 * C));
    CHECK(Blocked(g, 7 * C, 2 * C));
    CHECK(WalkableArea(g) == Approx(32 * C * C));
}

TEST_CASE("terrain grid: overlapping trapezoids are merged")
{
    const std::vector<Trap> traps{Rect(0, 0, 6 * C, 4 * C), Rect(4 * C, 0, 10 * C, 4 * C)};
    const Grid g = Build(traps);
    CHECK(WalkableArea(g) == Approx(40 * C * C));
    CHECK(g.edges.size() == 4);
}

TEST_CASE("terrain grid: top and bottom given the wrong way round")
{
    const std::vector<Trap> upside_down{Trap{0, 10 * C, 0, 0, 10 * C, 10 * C}};
    const Grid g = Build(upside_down);
    CHECK(WalkableArea(g) == Approx(100 * C * C));
}

TEST_CASE("terrain grid: invalid trapezoids are ignored")
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<Trap> traps{Trap{nan, 1, 1, 1, 1, 1}, Rect(0, 0, 2 * C, 2 * C)};
    const Grid g = Build(traps);
    CHECK(WalkableArea(g) == Approx(4 * C * C));
}

TEST_CASE("terrain grid: huge bounds grow the cell instead of the memory")
{
    const std::vector<Trap> traps{Rect(-1'000'000, -1'000'000, 1'000'000, 1'000'000)};
    const Grid g = Build(traps);
    REQUIRE_FALSE(g.Empty());
    CHECK(g.cell > C);
    const double cells = static_cast<double>(g.max_x - g.min_x) / g.cell * ((g.max_y - g.min_y) / g.cell);
    CHECK(cells <= 4'000'000.0);
}

TEST_CASE("terrain grid: walkable cells only on request")
{
    const std::vector<Trap> traps{Rect(0, 0, 2 * C, 2 * C)};
    CHECK(Build(traps, C).walkable.empty());
    const Grid g = Build(traps, C, true);
    REQUIRE_FALSE(g.walkable.empty());
    float area = 0;
    for (const auto& b : g.walkable) area += (b.x1 - b.x0) * (b.y1 - b.y0);
    CHECK(area == Approx(4 * C * C));
    // Walkable and blocked cells fill the grid between them.
    CHECK(area + BlockedArea(g) == Approx((g.max_x - g.min_x) * (g.max_y - g.min_y)));
}

TEST_CASE("terrain grid: whether a trapezoid touches a box")
{
    const Trap square = Rect(0, 0, 10, 10);
    CHECK(Touches(square, 5, 5, 6, 6));
    CHECK(Touches(square, -5, -5, 1, 1));
    CHECK_FALSE(Touches(square, 11, 0, 12, 1));
    CHECK_FALSE(Touches(square, 0, 10, 5, 12));  // only shares the top edge
    // Corners given the wrong way round.
    CHECK(Touches(square, 6, 6, 5, 5));
    // A triangle leaning right: x from 0 to y.
    const Trap triangle{0, 10, 10, 0, 0, 0};
    CHECK(Touches(triangle, 1, 8, 2, 9));
    CHECK_FALSE(Touches(triangle, 8, 1, 9, 2));
    CHECK(Touches(triangle, 6, 8, 9, 9.5f));
}
