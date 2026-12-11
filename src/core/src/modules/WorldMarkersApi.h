#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Your own markers on the world map (Shift+click), owned by the World Map module, for easyQuest
// to guide you to them. Render thread only (both modules use them from Draw).
namespace gwr::core::world_markers {

struct Marker {
    uint32_t id = 0;
    uint32_t map_id = 0;    // the area it is in
    float wx = 0, wy = 0;   // world map coordinates
    uint32_t skill_id = 0;  // elite skill of the boss there, 0 for none
    std::string boss;       // English name of the boss there, empty for a spot of your own
    std::string items;      // green items of the boss there, comma separated
};

bool Available();
// The markers still to go to: not reached yet, and not an elite you have learnt by now.
std::vector<Marker> Open();
// easyQuest got there.
void SetReached(uint32_t id);
// The marker easyQuest leads you to now (0: none), highlighted on the world map and in its table.
void SetNext(uint32_t id);

}
