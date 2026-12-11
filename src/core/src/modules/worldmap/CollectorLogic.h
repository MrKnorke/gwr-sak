#pragma once

#include "CollectorsData.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Collectors (NPCs who trade trophies for weapons, armor, kits, food, ...) on the world map and the
// Minimap: the wiki's list (CollectorsData.h) looked up by the NPC's English name. Pure and unit tested.
namespace gwr::collectors {

using world_map_data::Collector;

// The name the game shows for a wiki page name: "Smuggler (monk)" -> "Smuggler".
std::string_view GameName(std::string_view wiki_name);

// The collector with this English name, on this map if it is listed there, else anywhere; nullptr
// for other NPCs.
const Collector* Find(std::string_view english_name, uint32_t map_id);

// Whether the filters let it through (a collector of both kinds shows when either is on).
bool Shown(const Collector& c, bool general, bool armor);

// "Collector" / "Armor collector" / "Collector and armor collector".
const char* KindName(const Collector& c);

// Bag colour, packed like ImGui's IM_COL32 (0xAABBGGRR): brown for general, steel blue for armor.
uint32_t KindColor(const Collector& c);

// The wiki page of the trophy a collector takes, from its "collects" text: the count dropped and the
// name made singular. "5 Skale Fins" -> "Skale Fin", "5 Patches of Simian Fur" -> "Patch of Simian
// Fur", "3 Stolen Supplies" -> "Stolen Supplies"; empty for an empty text.
std::string CollectedItem(std::string_view collects);

// Multi-line text: what it collects, what it gives for them.
std::string Describe(const Collector& c);

}
