#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The enemy spawn marks of pre-Searing Ascalon that the World Map module has recorded (one per kind of
// foe and radar radius), for the Enemies window. Render thread only.
namespace gwr::core::enemy_spawns {

struct Spot {
    std::string kind;  // English, e.g. "Charr"
    uint32_t map_id = 0;
    uint32_t level = 0;
};

// Empty while the World Map module is not loaded.
std::vector<Spot> Seen();

}
