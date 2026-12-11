#include "TerrainDrape.h"

#include <GWCA/Context/MapContext.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Pathing.h>
#include <GWCA/Managers/MapMgr.h>

#include <algorithm>
#include <cfloat>
#include <cstddef>

namespace gwr::core::terrain_drape {

namespace {

// GW's terrain heightfield (MapContext+0x84); layout from GWToolbox++ TerrainDrape.
struct GwTerrain {
    uint32_t type;
    uint32_t dim_x;           // tiles in x (multiple of 32)
    uint32_t dim_y;
    uint32_t chunks_x;
    uint32_t chunks_y;
    uint32_t flags;           // bit0: clamp z > 0 to 0
    float min_x;
    float min_y;
    float max_x;
    float max_y;              // grid anchored at (min_x, max_y)
    uint32_t pad0[2];
    uint32_t grid_dim_x;
    uint32_t grid_dim_y;
    uint32_t chunks_per_row;  // (dim_x >> 5) + 1
    uint32_t chunk_rows;
    float** chunk_ptrs;       // chunks_per_row * chunk_rows entries -> 32x32 floats
    uint32_t chunk_count;
    uint32_t chunk_capacity;
};
static_assert(offsetof(GwTerrain, flags) == 0x14);
static_assert(offsetof(GwTerrain, max_y) == 0x24);
static_assert(offsetof(GwTerrain, chunks_per_row) == 0x38);
static_assert(offsetof(GwTerrain, chunk_ptrs) == 0x40);
static_assert(offsetof(GwTerrain, chunk_capacity) == 0x48);

constexpr float kTile = 96.0f;
constexpr float kNoData = FLT_MAX;

const GwTerrain* Terrain()
{
    const GW::MapContext* mc = GW::GetMapContext();
    if (!mc || !mc->terrain) return nullptr;
    const auto* t = static_cast<const GwTerrain*>(mc->terrain);
    if (t->dim_x == 0 || t->dim_x > 0x8000 || t->dim_y == 0 || t->dim_y > 0x8000) return nullptr;
    if (t->chunks_per_row == 0 || !t->chunk_ptrs) return nullptr;
    return t;
}

float SampleGrid(const GwTerrain* t, uint32_t gx, uint32_t gy)
{
    const uint32_t ci = (gy >> 5) * t->chunks_per_row + (gx >> 5);
    if (ci >= t->chunk_capacity) return kNoData;
    const float* chunk = t->chunk_ptrs[ci];
    return chunk ? chunk[(gy & 31) * 32 + (gx & 31)] : kNoData;
}

float Cross2D(float px, float py, float ax, float ay, float bx, float by)
{
    return (py - ay) * (bx - ax) - (px - ax) * (by - ay);
}

bool TrapezoidContains(const GW::PathingTrapezoid* pt, float x, float y)
{
    if (!(pt->YB < y && y < pt->YT)) return false;
    if (Cross2D(x, y, pt->XTL, pt->YT, pt->XBL, pt->YB) < 0.f) return false;
    if (Cross2D(x, y, pt->XTR, pt->YT, pt->XBR, pt->YB) > 0.f) return false;
    return true;
}

// Walks one plane's point-location tree to the trapezoid that contains (x, y).
bool PlaneContains(const GW::PathingMap& pm, float x, float y)
{
    const GW::Node* n = pm.root_node;
    for (int guard = 100000; n && guard > 0; --guard) {
        switch (n->type) {
        case 0: {
            const auto* xn = static_cast<const GW::XNode*>(n);
            const float d = (y - xn->pos.y) * xn->dir.x - (x - xn->pos.x) * xn->dir.y;
            n = d >= 0.f ? xn->right : xn->left;
            break;
        }
        case 1: {
            const auto* yn = static_cast<const GW::YNode*>(n);
            n = (y > yn->pos.y) ? yn->above : (y < yn->pos.y) ? yn->below : (x >= yn->pos.x) ? yn->above : yn->below;
            break;
        }
        case 2: {
            const auto* sn = static_cast<const GW::SinkNode*>(n);
            return sn->trapezoid && TrapezoidContains(sn->trapezoid, x, y);
        }
        default: return false;
        }
    }
    return false;
}

}  // namespace

float NativeTerrainZ(float x, float y)
{
    const GwTerrain* t = Terrain();
    if (!t) return 0.f;
    const float gxf = (x - t->min_x) / kTile;
    const float gyf = (t->max_y - y) / kTile;
    if (gxf < 0.f || gyf < 0.f) return 0.f;
    const auto gxi = static_cast<uint32_t>(gxf);
    const auto gyi = static_cast<uint32_t>(gyf);
    if (gxi >= t->dim_x || gyi >= t->dim_y) return 0.f;
    const float fx = gxf - static_cast<float>(gxi);
    const float fy = gyf - static_cast<float>(gyi);
    const float za = SampleGrid(t, gxi, gyi);
    const float zb = SampleGrid(t, gxi + 1, gyi);
    const float zc = SampleGrid(t, gxi, gyi + 1);
    const float zd = SampleGrid(t, gxi + 1, gyi + 1);
    if (za == kNoData || zb == kNoData || zc == kNoData || zd == kNoData) return 0.f;
    // Cells are split on the B-C diagonal like the game's own triangulation.
    float z = fx + fy <= 1.f ? za + fx * (zb - za) + fy * (zc - za)
                             : zb + (fx + fy - 1.f) * (zd - zb) + (1.f - fx) * (zc - zb);
    if ((t->flags & 1u) && z > 0.f) z = 0.f;
    return z;
}

float SurfaceZ(float x, float y, uint32_t n_planes)
{
    float best = NativeTerrainZ(x, y);
    const GW::PathingMapArray* pm = GW::Map::GetPathingMap();
    if (!pm) return best;
    const auto planes = std::min<uint32_t>(n_planes, static_cast<uint32_t>(pm->size()));
    for (uint32_t zp = 1; zp < planes; ++zp) {
        if (!PlaneContains((*pm)[zp], x, y)) continue;
        GW::GamePos p{x, y, zp};
        const float a = GW::Map::QueryAltitude(&p);
        if (a != 0.f && (best == 0.f || a < best)) best = a;
    }
    return best;
}

uint32_t PathingPlaneCount()
{
    const GW::PathingMapArray* pm = GW::Map::GetPathingMap();
    return pm ? static_cast<uint32_t>(pm->size()) : 0;
}

}
