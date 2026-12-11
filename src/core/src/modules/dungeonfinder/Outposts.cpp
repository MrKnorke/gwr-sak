// Nearest outpost search, the same as the core's Travel module (port of GWToolbox++, MIT).
#include "Outposts.h"

#include "DungeonData.h"

#include <MapAdjacency.h>

#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/MapMgr.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace gwr::dungeonfinder::outposts {

namespace {

bool MapLabelPos(const GW::AreaInfo* map, float* x, float* y)
{
    if (!map) return false;
    *x = static_cast<float>(map->x);
    *y = static_cast<float>(map->y);
    if (*x == 0.0f) {
        *x = static_cast<float>(map->icon_start_x + (map->icon_end_x - map->icon_start_x) / 2);
        *y = static_cast<float>(map->icon_start_y + (map->icon_end_y - map->icon_start_y) / 2);
    }
    if (*x == 0.0f) {
        *x = static_cast<float>(map->icon_start_x_dupe + (map->icon_end_x_dupe - map->icon_start_x_dupe) / 2);
        *y = static_cast<float>(map->icon_start_y_dupe + (map->icon_end_y_dupe - map->icon_start_y_dupe) / 2);
    }
    return *x != 0.0f;
}

MapID NearestToWorldPos(const GW::AreaInfo* origin, float wx, float wy)
{
    if (!origin) return MapID::None;
    float best_dist = std::numeric_limits<float>::max();
    auto best = MapID::None;
    for (uint32_t i = 1; i < static_cast<uint32_t>(MapID::Count); ++i) {
        const auto id = static_cast<MapID>(i);
        if (!IsTravelTarget(id)) continue;
        const auto* info = GW::Map::GetMapInfo(id);
        if (!info || info->continent != origin->continent || info->campaign != origin->campaign) continue;
        float x, y;
        if (!MapLabelPos(info, &x, &y)) continue;
        if (const float d = std::hypot(wx - x, wy - y); d < best_dist) {
            best_dist = d;
            best = id;
        }
    }
    return best;
}

// Fewest map borders away, then the larger party size, then world map distance; maps not
// linked by borders fall back to world map distance.
MapID Nearest(MapID map_to)
{
    if (IsTravelTarget(map_to)) return map_to;
    const auto count = static_cast<size_t>(MapID::Count);
    if (static_cast<size_t>(map_to) >= count) return MapID::None;
    std::vector<MapID> queue{map_to};
    std::vector<uint32_t> depth(count, UINT32_MAX);
    depth[static_cast<size_t>(map_to)] = 0;
    const auto* origin = GW::Map::GetMapInfo(map_to);
    float ox = 0, oy = 0;
    const bool has_origin = MapLabelPos(origin, &ox, &oy);

    auto best = MapID::None;
    uint32_t best_depth = UINT32_MAX;
    uint32_t best_party = 0;
    float best_dist = std::numeric_limits<float>::max();
    for (size_t head = 0; head < queue.size(); ++head) {
        const auto current = queue[head];
        const auto d = depth[static_cast<size_t>(current)];
        if (best != MapID::None && d > best_depth) break;
        if (current != map_to && IsTravelTarget(current)) {
            const auto* info = GW::Map::GetMapInfo(current);
            const uint32_t party = info ? info->max_party_size : 0;
            float dist = std::numeric_limits<float>::max();
            float x, y;
            if (has_origin && info && info->continent == origin->continent && MapLabelPos(info, &x, &y)) dist = std::hypot(ox - x, oy - y);
            if (best == MapID::None || (d == best_depth && (party > best_party || (party == best_party && dist < best_dist)))) {
                best = current;
                best_depth = d;
                best_party = party;
                best_dist = dist;
            }
        }
        for (const auto next : MapAdjacency::GetNeighbors(current)) {
            const auto idx = static_cast<size_t>(next);
            if (idx < count && depth[idx] == UINT32_MAX) {
                depth[idx] = d + 1;
                queue.push_back(next);
            }
        }
    }
    if (best != MapID::None) return best;
    return has_origin ? NearestToWorldPos(origin, ox, oy) : MapID::None;
}

// Elite areas groups form for outside the border graph.
MapID FixedMeetingPoint(MapID map)
{
    switch (map) {
    case MapID::The_Underworld:
    case MapID::The_Fissure_of_Woe: return MapID::Temple_of_the_Ages;
    case MapID::The_Deep: return MapID::Cavalon_outpost;
    case MapID::Urgozs_Warren: return MapID::House_zu_Heltzer_outpost;
    default: break;
    }
    for (const auto& d : kDungeons) {
        if (d.level1 == map) return d.outpost;
    }
    return MapID::None;
}

}

bool IsOutpost(MapID id)
{
    const auto* info = GW::Map::GetMapInfo(id);
    if (!info || !info->name_id) return false;
    switch (info->type) {
    case GW::RegionType::City:
    case GW::RegionType::Challenge:
    case GW::RegionType::CompetitiveMission:
    case GW::RegionType::CooperativeMission:
    case GW::RegionType::EliteMission:
    case GW::RegionType::MissionOutpost:
    case GW::RegionType::Outpost: return true;
    default: return false;
    }
}

bool IsTravelTarget(MapID id)
{
    if (id == MapID::The_Deep || id == MapID::Urgozs_Warren) return false;  // passage scroll only
    if (!IsOutpost(id) || !GW::Map::GetIsMapUnlocked(id)) return false;
    const auto* info = GW::Map::GetMapInfo(id);
    return info && info->GetIsOnWorldMap();
}

MapID MeetingPoint(MapID map)
{
    if (map == MapID::None) return MapID::None;
    if (const auto fixed = FixedMeetingPoint(map); fixed != MapID::None) {
        // Not unlocked on this character: the nearest one it has instead.
        return IsTravelTarget(fixed) ? fixed : Nearest(map);
    }
    return Nearest(map);
}

}
