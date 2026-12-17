#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The skill trainers the World Map module has seen (for every character), for the Skill Trainer window.
// Render thread only.
namespace gwr::core::skill_trainers {

struct Trainer {
    uint32_t map_id = 0;
    std::string name;  // as the game showed it
};

// Empty while the World Map module is not loaded.
std::vector<Trainer> Seen();

}
