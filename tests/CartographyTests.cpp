// Exploration on the world map: squares, the game's explored bits and the baked continent data.
#include <CartographyLogic.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <optional>
#include <vector>

using namespace gwr;
using namespace gwr::cartography;

namespace {

// Bits covering the continent's baked squares, all unexplored (or all explored).
Bits Grid(const Rect& extent, bool explored = false)
{
    Bits b;
    b.width = static_cast<uint32_t>((extent.x1 + 31) / 32 * 32);
    b.height = static_cast<uint32_t>(extent.y1);
    b.words.assign(static_cast<size_t>(b.width / 32) * b.height, explored ? 0xFFFFFFFFu : 0u);
    return b;
}

void SetExplored(Bits& b, int x, int y)
{
    b.words[static_cast<size_t>(y) * (b.width >> 5) + (static_cast<uint32_t>(x) >> 5)] |= 1u << (x & 31);
}

std::optional<Cell> FirstCreditable(int continent, const Rect& e)
{
    for (int y = e.y0; y < e.y1; ++y) {
        for (int x = e.x0; x < e.x1; ++x) {
            if (Creditable(continent, x, y)) return Cell{x, y};
        }
    }
    return std::nullopt;
}

terrain::Trap GameRect(float x0, float y0, float x1, float y1)
{
    return terrain::Trap{x0, x1, y1, x0, x1, y0};
}

}

TEST_CASE("cartography: the square a world position credits")
{
    CHECK(CellAt(0.5f, 0.5f) == Cell{0, 0});
    CHECK(CellAt(31.9f, 1.0f) == Cell{0, 0});
    CHECK(CellAt(32.0f, 1.0f) == Cell{1, 0});
    // Rows own (32r, 32r + 32]: y = 32 still belongs to row 0.
    CHECK(CellAt(1.0f, 32.0f) == Cell{0, 0});
    CHECK(CellAt(1.0f, 32.5f) == Cell{0, 1});
    CHECK(CellAt(-1.0f, -1.0f) == Cell{-1, -1});
}

TEST_CASE("cartography: explored bits")
{
    Bits b;
    b.width = 64;
    b.height = 2;
    b.words.assign(4, 0);
    SetExplored(b, 33, 1);
    CHECK(b.Explored(33, 1));
    CHECK_FALSE(b.Explored(32, 1));
    CHECK_FALSE(b.Explored(33, 0));
    CHECK_FALSE(b.Explored(-1, 0));
    CHECK_FALSE(b.Explored(64, 0));
    CHECK_FALSE(b.Explored(0, 2));
    CHECK_FALSE(b.Empty());
    CHECK(Bits{}.Empty());
}

TEST_CASE("cartography: baked continents")
{
    CHECK_FALSE(Baked(99));
    int baked = 0;
    for (int c = 0; c < 8; ++c) {
        Rect e;
        if (!Baked(c, &e)) continue;
        ++baked;
        CHECK(e.x1 > e.x0);
        CHECK(e.y1 > e.y0);
        CHECK(FirstCreditable(c, e).has_value());
    }
    CHECK(baked >= 4);
    // The undercity squares that stopped counting.
    CHECK_FALSE(Creditable(2, 104, 42));
    CHECK_FALSE(Creditable(2, 105, 42));
}

TEST_CASE("cartography: unexplored squares and progress")
{
    for (int c = 0; c < 8; ++c) {
        Rect e;
        if (!Baked(c, &e)) continue;
        CAPTURE(c);
        constexpr Rect all{-100000, -100000, 100000, 100000};
        Bits none = Grid(e);
        const Progress p = Count(none, c, e);
        CHECK(p.total > 0);
        CHECK(p.explored == 0);
        // Every creditable square shows as one coverable fog square.
        int fog = 0;
        for (const auto& r : FogRuns(none, c, all, Fog::Coverable)) {
            CHECK(r.x1 > r.x0);
            for (int x = r.x0; x < r.x1; ++x) CHECK(Creditable(c, x, r.y));
            fog += r.x1 - r.x0;
        }
        CHECK(fog == p.total);
        for (const auto& r : FogRuns(none, c, all, Fog::GlitchOnly)) {
            for (int x = r.x0; x < r.x1; ++x) {
                CHECK(GlitchOnly(c, x, r.y));
                CHECK_FALSE(Creditable(c, x, r.y));
            }
        }
        for (const auto& r : FogRuns(none, c, all, Fog::Uncoverable)) {
            for (int x = r.x0; x < r.x1; ++x) {
                CHECK_FALSE(Creditable(c, x, r.y));
                CHECK_FALSE(GlitchOnly(c, x, r.y));
                CHECK(GroundNear(c, x, r.y, kRevealRadius));
            }
        }

        Bits everything = Grid(e, true);
        CHECK(Count(everything, c, e).explored == p.total);
        CHECK(FogRuns(everything, c, all, Fog::Coverable).empty());
        CHECK(FogRuns(everything, c, all, Fog::Uncoverable).empty());

        // Only part of the continent.
        const Rect half{e.x0, e.y0, e.x0 + (e.x1 - e.x0) / 2, e.y1};
        CHECK(Count(none, c, half).total <= p.total);
    }
}

TEST_CASE("cartography: what standing in a square uncovers")
{
    Rect e;
    REQUIRE(Baked(0, &e));
    const auto cell = FirstCreditable(0, e);
    REQUIRE(cell);
    Bits b = Grid(e);
    CHECK(Reveals(b, 0, cell->x, cell->y, 0) == 1);
    const int ring = Reveals(b, 0, cell->x, cell->y, kRevealRadius);
    CHECK(ring >= 1);
    CHECK(ring <= 9);
    CHECK(Reveals(b, 0, cell->x, cell->y, kRevealRadiusBirdsEye) >= ring);
    SetExplored(b, cell->x, cell->y);
    CHECK(Reveals(b, 0, cell->x, cell->y, 0) == 0);
    CHECK(Reveals(b, 0, cell->x, cell->y, kRevealRadius) == ring - 1);
    CHECK(Reveals(b, 99, cell->x, cell->y, kRevealRadius) == 0);
}

TEST_CASE("cartography: squares a map's ground touches")
{
    // World x = game x / 96 + origin x, world y = -game y / 96 + origin y.
    const std::vector<terrain::Trap> one{GameRect(96, -960, 960, -96)};  // world (1..10, 1..10)
    CHECK(StandableCells(one, 0, 0) == std::vector<Cell>{{0, 0}});
    // Moved by the origin.
    CHECK(StandableCells(one, 64, 32) == std::vector<Cell>{{2, 1}});
    // Across a square boundary: world x 30..40.
    const std::vector<terrain::Trap> wide{GameRect(30 * 96, -960, 40 * 96, -96)};
    CHECK(StandableCells(wide, 0, 0) == std::vector<Cell>{{0, 0}, {1, 0}});
    // Broken trapezoids are skipped.
    const std::vector<terrain::Trap> broken{GameRect(0, 0, std::numeric_limits<float>::infinity(), 10)};
    CHECK(StandableCells(broken, 0, 0).empty());
}

TEST_CASE("cartography: the square worth walking to")
{
    const std::vector<Cell> cells{{0, 0}, {10, 0}, {3, 0}};
    // 1 / (0 + 2) = 0.5, 9 / (10 + 2) = 0.75, 0 never.
    CHECK(BestStandCell(cells, std::vector<int>{1, 9, 0}, {0, 0}) == 1);
    const std::vector<Cell> skip{{10, 0}};
    CHECK(BestStandCell(cells, std::vector<int>{1, 9, 0}, {0, 0}, skip) == 0);
    CHECK(BestStandCell(cells, std::vector<int>{0, 0, 0}, {0, 0}) == -1);
    CHECK(BestStandCell({}, {}, {0, 0}) == -1);
}

TEST_CASE("cartography: placing a wiki area map on the world map")
{
    using Catch::Approx;
    // Picture 500 world units wide whose top left corner sits at (1000, 2000).
    auto at = [](float px, float py) { return ImageAnchor{px, py, 1000 + 500 * px, 2000 + 500 * py}; };
    const std::vector<ImageAnchor> exact{at(0.1f, 0.2f), at(0.9f, 0.7f)};
    const auto fit = FitImage(exact);
    REQUIRE(fit);
    CHECK(fit->scale == Approx(500));
    CHECK(fit->X(0.5f) == Approx(1250));
    CHECK(fit->Y(0.5f) == Approx(2250));

    // One anchor the wiki and the elite list disagree about is dropped.
    std::vector<ImageAnchor> off{at(0.1f, 0.2f), at(0.9f, 0.7f), at(0.5f, 0.1f), at(0.3f, 0.8f)};
    off[2].wx += 200;
    const auto robust = FitImage(off);
    REQUIRE(robust);
    CHECK(robust->scale == Approx(500).margin(1));
    CHECK(robust->X(0.5f) == Approx(1250).margin(1));

    // Small disagreements are averaged, not dropped.
    std::vector<ImageAnchor> noisy{at(0.1f, 0.2f), at(0.9f, 0.7f), at(0.5f, 0.1f)};
    noisy[0].wx += 10;
    noisy[1].wy -= 10;
    noisy[2].wx -= 8;
    const auto avg = FitImage(noisy);
    REQUIRE(avg);
    CHECK(avg->scale == Approx(500).epsilon(0.05));

    // Too few or too close anchors, or a mirrored picture: no fit.
    CHECK_FALSE(FitImage(std::vector<ImageAnchor>{at(0.5f, 0.5f)}));
    CHECK_FALSE(FitImage(std::vector<ImageAnchor>{at(0.5f, 0.5f), at(0.51f, 0.5f)}));
    CHECK_FALSE(FitImage(std::vector<ImageAnchor>{{0.1f, 0.1f, 1000, 1000}, {0.9f, 0.9f, 500, 500}}));
}
