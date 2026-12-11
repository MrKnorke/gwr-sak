#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Pure geometry and value ranges of the healpad grid, ported from the GWR Hub app
// (HealbotGridLayout.java). The rows are the party window's health bars, so there is
// no row count or grid rectangle to configure. Unit tested, no game or ImGui dependencies.
namespace gwr::healpad::layout {

inline constexpr int kMinCols = 1;
inline constexpr int kMaxCols = 8;
inline constexpr int kDefaultCols = 4;

// Keys mode: the game's "select party member N" bindings exist for party members 1..12.
inline constexpr int kSelectKeys = 12;

// Pause between selecting the party member and using the skill, so the game takes the new target.
inline constexpr int kMinDelayMs = 20;
inline constexpr int kMaxDelayMs = 300;
inline constexpr int kDefaultDelayMs = 100;
inline constexpr int kDelayStepMs = 10;

// Column colors: 0 = none, then red, yellow, blue, green, white (the saved value is the index).
inline constexpr int kColorNone = 0;
inline constexpr std::array<const char*, 6> kColorNames = {"None", "Red", "Yellow", "Blue", "Green", "White"};

// Screen rectangle of one health bar (= one grid row).
struct BarRect {
    float x = 0, y = 0, w = 0, h = 0;
};

int ColumnColorCount();
int NormalizeColor(int index);
uint32_t ColumnSwatchArgb(int index);  // opaque color for the picker, 0 for "none"
uint32_t ColumnTintArgb(int index);    // very transparent fill so HP bars stay visible

std::string DefaultKey(int col);        // skill keys "1", "2", ...
std::string DefaultSelectKey(int row);  // empty: the game has no fixed "select party member" keys
int DefaultSlot(int col);               // skill bar slot 1..8

int Clamp(int v, int min, int max);

int ColAt(float x, int width, int cols);  // -1 outside
float LineAt(int index, int size, int count);

// Index of the bar that contains the point, -1 for none (gaps between bars count as none).
int BarAt(const std::vector<BarRect>& bars, float x, float y);

// Gives every bar the same horizontal span, from the rightmost left edge to the leftmost right
// edge, so all rows line up under each other and are no wider than the heroes' bars (the hero
// number buttons left of those open the hero panel and must stay clickable). Empty or degenerate
// spans leave the bars unchanged. Returns the bounding box of the result ({} for no bars).
BarRect AlignBars(std::vector<BarRect>& bars);

// Top-left of the eye toggle (square, edge `size`) for grid {gx, gy, gw, gh}: above, else
// below, else inside the top edge. `along` (0 = left edge, 1 = right edge) is where the user
// dragged it along that edge; kept relative so the eye follows a wider or narrower party window.
std::array<int, 2> ToggleAnchor(int gx, int gy, int gw, int gh, int size, int screen_w, int screen_h, float along = 0.0f);

// Inverse of ToggleAnchor's x: the `along` value for an eye whose left edge is at `x`, clamped to 0..1.
float ToggleAlong(float x, int gx, int gw, int size);

}
