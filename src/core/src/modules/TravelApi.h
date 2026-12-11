#pragma once

#include <cstdint>

// What other built-in modules (Daily Quests) may ask the Travel module, if it is loaded.
namespace gwr::core::travel_api {

enum class Zaishen { Mission, Bounty, Combat, Vanquish };

bool Available();
// Like GWToolbox's "/zm travel": to the quest giver if today's quest is not in your log yet,
// else to the outpost nearest to where the quest takes place.
void TravelZaishen(Zaishen kind);

// The unlocked outpost you would travel to for a map (the map itself when it is one) and its
// world map position. Works without the Travel module.
bool OutpostFor(uint32_t map_id, uint32_t* outpost, float* world_x, float* world_y);
// Travels to the nearest unlocked outpost of a map: through the Travel module when it is
// loaded (retry when full, passage scrolls), else directly in the current district.
void TravelToMap(uint32_t map_id);

}
