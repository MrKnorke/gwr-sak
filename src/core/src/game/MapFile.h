#pragma once

#include "TerrainGrid.h"

#include <cstdint>
#include <span>
#include <vector>

// Reads what the world map needs out of a map file from Gw.dat (stream 1 of the file a map's
// AreaInfo::file_id names): its game-coordinate bounds and every pathing trapezoid of every plane.
// The chunk and tag layout follows GWToolbox++ PathingMapDataLoader (MIT). Pure and unit tested;
// the game side (MapFiles.h) reads the file and caches the result.
namespace gwr::map_file {

inline constexpr uint32_t kChunkPathfinding = 0x20000008;
inline constexpr uint32_t kChunkInfo = 0x2000000C;
inline constexpr uint32_t kPathfindingSignature = 0xEEFE704C;

struct Shape {
    // Game bounds of the map (gwinches), the same values MapContext::start_pos / end_pos hold
    // while the map is loaded: what places the map's game coordinates on the world map.
    float min_x = 0, min_y = 0, max_x = 0, max_y = 0;
    std::vector<terrain::Trap> traps;
};

// False if the bytes are no "ffna" map file or its info or pathfinding chunk is malformed.
bool Parse(std::span<const uint8_t> file, Shape* out);

}
