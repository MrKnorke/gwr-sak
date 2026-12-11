#pragma once

#include <GWCA/Constants/Maps.h>

namespace gwr::dungeonfinder::outposts {

using MapID = GW::Constants::MapID;

bool IsOutpost(MapID id);
// An unlocked outpost on the world map that map travel can reach directly.
bool IsTravelTarget(MapID id);

// Where a group for something taking place on `map` meets: the map itself for outposts,
// fixed outposts for dungeons and elite areas, else the unlocked outpost the fewest
// map borders away (GWToolbox's GetNearestOutpost). MapID::None if there is none.
MapID MeetingPoint(MapID map);

}
