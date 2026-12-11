#pragma once

#include "TerrainGrid.h"

#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Exploration ("cartography") on the world map, after GWToolbox++ CartographerWidget (MIT):
//  - the game keeps one bit per 32x32 world-map unit square of the current continent
//    (WorldContext::cartographed_areas); standing in a square credits it and the ring around it
//    (three rings with a Bird's Eye Compass),
//  - which squares can be credited at all comes from data GWToolbox baked from the game's own map
//    files (CartographyData.h): squares outside it are never fog anyone could clear.
// Pure and unit tested; the world map module reads the bits from the game.
namespace gwr::cartography {

inline constexpr float kUnitsPerCell = 32.0f;
inline constexpr int kRevealRadius = 1;
inline constexpr int kRevealRadiusBirdsEye = 3;

struct Cell {
    int x = 0, y = 0;
    auto operator<=>(const Cell&) const = default;
};

// The square a world-map position credits. Columns own [32c, 32c+32), rows (32r, 32r+32] because
// the game flips y on the way to the world map; the epsilon leans off the closed ends.
Cell CellAt(float world_x, float world_y);

// The game's explored bits: rows of width / 32 words, one bit per square.
struct Bits {
    std::vector<uint32_t> words;
    uint32_t width = 0, height = 0;

    [[nodiscard]] bool InGrid(int x, int y) const
    {
        return x >= 0 && y >= 0 && static_cast<uint32_t>(x) < width && static_cast<uint32_t>(y) < height;
    }
    // Off the grid reads as unexplored, because that is what the game fogs.
    [[nodiscard]] bool Explored(int x, int y) const
    {
        if (!InGrid(x, y)) return false;
        const size_t word = static_cast<size_t>(y) * (width >> 5) + (static_cast<uint32_t>(x) >> 5);
        return word < words.size() && (words[word] >> (static_cast<uint32_t>(x) & 31) & 1);
    }
    [[nodiscard]] bool Empty() const { return width == 0 || height == 0 || words.empty(); }
};

// Whether baked data exists for the continent (AreaInfo::continent), and the squares it covers
// as [x0, x1) x [y0, y1).
struct Rect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
bool Baked(int continent, Rect* extent = nullptr);

// Squares normal play can credit (walking from a map's entrances, travel portals block).
bool Creditable(int continent, int x, int y);
// Squares only a gate glitch (Shadow Step through a travel portal) can credit.
bool GlitchOnly(int continent, int x, int y);
// Whether any map file has ground (reachable or not) within `radius` squares.
bool GroundNear(int continent, int x, int y, int radius);

// [x0, x1) of row y.
struct Run {
    int y = 0, x0 = 0, x1 = 0;
};

enum class Fog : uint8_t {
    Coverable,    // unexplored, some reachable ground credits it
    GlitchOnly,   // unexplored, only a gate glitch reaches ground that credits it
    Uncoverable,  // unexplored, ground is near but nothing credits it (e.g. past a map's boundary)
};

// Unexplored squares of one kind inside the rect, merged into horizontal runs. Squares with no
// ground within reach are never listed: the space between maps was never fog anyone could clear.
std::vector<Run> FogRuns(const Bits& bits, int continent, Rect area, Fog kind);

struct Progress {
    int explored = 0;  // creditable squares already explored
    int total = 0;     // creditable squares
    [[nodiscard]] float Fraction() const { return total > 0 ? static_cast<float>(explored) / static_cast<float>(total) : 1.0f; }
};
// Creditable squares of the rect on the game's grid, and how many of them are explored.
Progress Count(const Bits& bits, int continent, Rect area);

// Still unexplored, creditable squares standing in (x, y) would uncover.
int Reveals(const Bits& bits, int continent, int x, int y, int radius);

// The squares a set of pathing trapezoids touches: the places you could stand in. origin is the
// world-map position of game point (0, 0) of the map the trapezoids belong to.
std::vector<Cell> StandableCells(std::span<const terrain::Trap> traps, float origin_x, float origin_y);

// Picks the square worth walking to: most squares uncovered per square walked. -1 if none uncovers
// anything. `from` is your square; candidates in `skip` are passed over.
int BestStandCell(std::span<const Cell> cells, std::span<const int> reveals, Cell from, std::span<const Cell> skip = {});

// Placing a picture of an area (the wiki's "<area>/Map" images) on the world map: world = offset +
// scale * p, with p in units of the picture's width. Least squares over points whose spot is known on
// both (bosses of the elite list, outposts). Where an anchor misses by far more than the rest, the wiki
// and the elite list disagree about it: it is dropped and the rest fitted again.
struct ImageAnchor {
    float px = 0, py = 0;  // on the picture
    float wx = 0, wy = 0;  // on the world map
};
struct ImageFit {
    float scale = 0, ox = 0, oy = 0;
    [[nodiscard]] float X(float px) const { return ox + scale * px; }
    [[nodiscard]] float Y(float py) const { return oy + scale * py; }
};
// Nothing for fewer than two anchors, anchors too close together on the picture, or a mirrored fit.
std::optional<ImageFit> FitImage(std::span<const ImageAnchor> anchors);

}
