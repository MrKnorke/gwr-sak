// Ported from GWR-Hub Tests/healbot/HealbotGridLayoutTests.java.
#include <HealpadLayout.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::healpad::layout;

TEST_CASE("colAt splits the width evenly and returns -1 outside")
{
    CHECK(ColAt(0, 400, 4) == 0);
    CHECK(ColAt(99.9f, 400, 4) == 0);
    CHECK(ColAt(100, 400, 4) == 1);
    CHECK(ColAt(399.9f, 400, 4) == 3);
    CHECK(ColAt(-1, 400, 4) == -1);
    CHECK(ColAt(400, 400, 4) == -1);
    CHECK(ColAt(5, 0, 4) == -1);
    CHECK(ColAt(5, 100, 0) == -1);
}

TEST_CASE("colAt works with sizes that don't divide evenly")
{
    CHECK(ColAt(32, 100, 3) == 0);
    CHECK(ColAt(34, 100, 3) == 1);
    CHECK(ColAt(99, 100, 3) == 2);
}

TEST_CASE("lineAt places column lines on the bar")
{
    CHECK(LineAt(0, 200, 4) == 0.0f);
    CHECK(LineAt(2, 200, 4) == 100.0f);
    CHECK(LineAt(4, 200, 4) == 200.0f);
    CHECK(LineAt(1, 200, 0) == 0.0f);
}

TEST_CASE("barAt finds the health bar under the point, gaps between bars hit nothing")
{
    // Party window bars: 200 px wide, 20 px high, 4 px apart; an ally bar further down.
    const std::vector<BarRect> bars = {{10, 100, 200, 20}, {10, 124, 200, 20}, {10, 148, 200, 20}, {10, 190, 200, 20}};
    CHECK(BarAt(bars, 10, 100) == 0);
    CHECK(BarAt(bars, 209.9f, 119.9f) == 0);
    CHECK(BarAt(bars, 50, 122) == -1);
    CHECK(BarAt(bars, 50, 124) == 1);
    CHECK(BarAt(bars, 50, 160) == 2);
    CHECK(BarAt(bars, 50, 180) == -1);
    CHECK(BarAt(bars, 50, 195) == 3);
    CHECK(BarAt(bars, 9, 105) == -1);
    CHECK(BarAt(bars, 210, 105) == -1);
    CHECK(BarAt({}, 50, 105) == -1);
    CHECK(BarAt({{10, 100, 0, 20}}, 10, 105) == -1);
}

TEST_CASE("alignBars gives every row the heroes' span, leaving the hero number buttons free")
{
    // Player bar from x=10, hero bars start right of their number buttons at x=30, an ally bar wider still.
    std::vector<BarRect> bars = {{10, 100, 200, 20}, {30, 124, 180, 20}, {30, 148, 180, 20}, {5, 190, 210, 20}};
    const BarRect area = AlignBars(bars);
    for (const auto& b : bars) {
        CHECK(b.x == 30);
        CHECK(b.w == 180);
    }
    CHECK(bars[0].y == 100);
    CHECK(bars[3].h == 20);
    CHECK(area.x == 30);
    CHECK(area.y == 100);
    CHECK(area.w == 180);
    CHECK(area.h == 110);

    std::vector<BarRect> none;
    CHECK(AlignBars(none).w == 0);

    // Bars that don't overlap horizontally keep their own span.
    std::vector<BarRect> apart = {{0, 0, 10, 10}, {50, 20, 10, 10}};
    const BarRect box = AlignBars(apart);
    CHECK(apart[0].x == 0);
    CHECK(apart[1].x == 50);
    CHECK(box.w == 60);
}

TEST_CASE("toggleAnchor: above, below, corner, on screen")
{
    using A = std::array<int, 2>;
    CHECK(ToggleAnchor(100, 200, 300, 150, 36, 1000, 500) == A{100, 164});
    CHECK(ToggleAnchor(100, 10, 300, 150, 36, 1000, 500) == A{100, 160});
    CHECK(ToggleAnchor(0, 0, 300, 480, 36, 1000, 500) == A{0, 0});
    CHECK(ToggleAnchor(990, 200, 10, 50, 36, 1000, 500) == A{964, 164});
    CHECK(ToggleAnchor(-20, 200, 300, 50, 36, 1000, 500) == A{0, 164});
}

TEST_CASE("toggleAnchor: dragged along the top edge")
{
    using A = std::array<int, 2>;
    CHECK(ToggleAnchor(100, 200, 300, 150, 36, 1000, 500, 0.0f) == A{100, 164});
    CHECK(ToggleAnchor(100, 200, 300, 150, 36, 1000, 500, 1.0f) == A{364, 164});
    CHECK(ToggleAnchor(100, 200, 300, 150, 36, 1000, 500, 0.5f) == A{232, 164});
    CHECK(ToggleAnchor(100, 200, 300, 150, 36, 1000, 500, 2.0f) == A{364, 164});
    CHECK(ToggleAnchor(100, 200, 300, 150, 36, 1000, 500, -1.0f) == A{100, 164});
    CHECK(ToggleAnchor(900, 200, 300, 150, 36, 1000, 500, 1.0f) == A{964, 164});  // stays on screen
    CHECK(ToggleAnchor(100, 200, 20, 150, 36, 1000, 500, 1.0f) == A{100, 164});   // grid narrower than the eye

    CHECK(ToggleAlong(100, 100, 300, 36) == 0.0f);
    CHECK(ToggleAlong(364, 100, 300, 36) == 1.0f);
    CHECK(ToggleAlong(232, 100, 300, 36) == 0.5f);
    CHECK(ToggleAlong(50, 100, 300, 36) == 0.0f);
    CHECK(ToggleAlong(900, 100, 300, 36) == 1.0f);
    CHECK(ToggleAlong(200, 100, 20, 36) == 0.0f);
}

TEST_CASE("defaults are inside their ranges")
{
    CHECK((kDefaultCols >= kMinCols && kDefaultCols <= kMaxCols));
    CHECK(kSelectKeys == 12);
    CHECK(kMinDelayMs == 20);
    CHECK(kMaxDelayMs == 300);
    CHECK(kDefaultDelayMs == 100);
    CHECK(DefaultKey(0) == "1");
    CHECK(DefaultKey(7) == "8");
    CHECK(DefaultSelectKey(0).empty());
    CHECK(DefaultSlot(0) == 1);
    CHECK(DefaultSlot(7) == 8);
}

TEST_CASE("column colors and tints")
{
    CHECK(ColumnColorCount() == 6);
    CHECK(std::string(kColorNames[0]) == "None");
    CHECK(std::string(kColorNames[5]) == "White");
    CHECK(ColumnTintArgb(kColorNone) == 0u);
    for (int i = 1; i < ColumnColorCount(); ++i) {
        const auto tint = ColumnTintArgb(i);
        const auto alpha = tint >> 24;
        CHECK((alpha > 0 && alpha <= 0x40));
        CHECK((ColumnSwatchArgb(i) & 0xFFFFFF) == (tint & 0xFFFFFF));
        CHECK((ColumnSwatchArgb(i) >> 24) == 0xFFu);
    }
    CHECK(NormalizeColor(-1) == 0);
    CHECK(NormalizeColor(99) == 0);
    CHECK(NormalizeColor(3) == 3);
    CHECK(ColumnTintArgb(42) == 0u);
}
