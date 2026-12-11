#pragma once

#include <span>
#include <vector>

// Walkable terrain of a map rasterised into square cells, for the mission map overlay. The
// approach follows GWToolbox++ MissionMapWidget (MIT): every cell a pathing trapezoid touches is
// walkable; the rest is shaded and the boundary between the two is outlined. Unlike GWToolbox the
// result is reduced to merged rectangles and segments so it can be drawn with ImGui. Pure, unit tested.
namespace gwr::terrain {

// One pathing trapezoid in game coordinates (gwinches): horizontal top and bottom edges.
struct Trap {
    float xtl, xtr, yt, xbl, xbr, yb;
};

// Axis-aligned rectangle or (for segments, with x0 == x1 or y0 == y1) line, in game coordinates.
struct Box {
    float x0, y0, x1, y1;
};

struct Grid {
    float cell = 0;
    float min_x = 0, min_y = 0, max_x = 0, max_y = 0;  // grid bounds (game coordinates)
    std::vector<Box> blocked;                          // non-walkable cells inside the bounds, merged
    std::vector<Box> walkable;                         // walkable cells, merged (only when with_walkable is set)
    std::vector<Box> edges;                            // walkable/non-walkable boundary, merged
    [[nodiscard]] bool Empty() const { return cell <= 0; }
};

// GWToolbox uses half the "adjacent" range (166 gwinches) as cell size.
constexpr float kDefaultCell = 83.0f;

// Rasterises the trapezoids; the grid gets a one-cell non-walkable margin around them.
// Returns an empty grid for no trapezoids or a degenerate cell size.
Grid Build(std::span<const Trap> traps, float cell = kDefaultCell, bool with_walkable = false);

// Whether the trapezoid covers any part of the box [x0, x1] x [y0, y1] (game coordinates).
bool Touches(const Trap& t, float x0, float y0, float x1, float y1);

}
