#pragma once

#include <cstdint>

// Ground height lookups so in-world overlays can lie on the terrain. Port of GWToolbox++ TerrainDrape
// (MIT) without its prop-surface index: plane 0 is read straight from GW's terrain heightfield, the
// other pathing planes (bridges, decks) through GW's own QueryAltitude. GW's up is -z, so the
// highest surface is the smallest z. 0.f means "no data" (GW's own convention).
namespace gwr::core::terrain_drape {

// Terrain surface z at (x, y) from the heightfield; 0.f off-terrain or while the map loads.
float NativeTerrainZ(float x, float y);

// Highest walkable surface at (x, y) over all pathing planes; 0.f when none has data.
float SurfaceZ(float x, float y, uint32_t n_planes);

// Plane count of the current pathing map; 0 while the map is still loading.
uint32_t PathingPlaneCount();

}
