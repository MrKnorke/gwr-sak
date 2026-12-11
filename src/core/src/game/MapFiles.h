#pragma once

#include "TerrainGrid.h"

#include <cstdint>
#include <memory>

// Pathing of any map, read from Gw.dat (see MapFile.h) on a worker thread and kept for the
// session: lets the world map place another map's game coordinates and draw its walkable ground
// without having been there. Render thread only.
namespace gwr::core::map_files {

// Shared by every map id whose AreaInfo names the same file.
struct Map {
    uint32_t file_id = 0;
    float min_x = 0, min_y = 0, max_x = 0, max_y = 0;  // game bounds (gwinches)
    terrain::Grid fine;                                // walkable ground, 2 world-map unit cells
    terrain::Grid coarse;                              // the same, 6 world-map unit cells
    size_t trapezoids = 0;
};

enum class State { Missing, Loading, Ready, Failed };

// The map, once read; the first call queues it. nullptr while loading and if it cannot be read
// (no file id, Gw.dat not found, not a map file).
std::shared_ptr<const Map> Get(uint32_t map_id);
State GetState(uint32_t map_id);

// Maps queued or being read right now.
size_t Pending();

// Stops the worker and frees every map. Call before the DLL unloads.
void Shutdown();

}
