#pragma once

#include <cstdint>
#include <vector>

// Ground-targeted area effects in the current explorable area (Meteor Shower, Fire Storm, Chaos Storm,
// Maelstrom, traps, ...), recognised from the game's effect packets and tagged enemy or ally. Port of
// GWToolbox++ AoeEffects (MIT).
namespace gwr::core::aoe_effects {

struct ActiveEffect {
    uint64_t uid = 0;
    uint32_t effect_id = 0;
    float x = 0, y = 0;
    uint32_t zplane = 0;
    uint64_t start_ms = 0;  // GetTickCount64() when it appeared (or was last refreshed)
    uint32_t duration_ms = 0;
    float range = 0;
    bool from_enemy = true;
};

// Reference counted: every user calls Initialize once and Terminate once.
void Initialize();
void Terminate();

// The effects that have not expired yet (expired ones are dropped).
void GetActive(std::vector<ActiveEffect>& out);
void Clear();

}
