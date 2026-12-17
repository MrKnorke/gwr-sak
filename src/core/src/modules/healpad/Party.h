#pragma once

#include "HealpadLayout.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace gwr::healpad::party {

struct Bar {
    uint32_t agent_id = 0;
    layout::BarRect rect;  // screen pixels (main viewport included)
    bool ally = false;     // pets, allies, minions, summons: no "select party member N" key
};

struct Layout {
    layout::BarRect area;   // bounding box of all bars
    std::vector<Bar> bars;  // players with their heroes, henchmen, then pets and allies
};

// The party window's health bars, same frames the damage meter uses (port of GWToolbox++
// SnapsToPartyWindow, MIT). Empty while the window is hidden. Cached, refreshed every 250 ms.
// Render thread.
const std::optional<Layout>& Bars();

// The rows of the "Companions" window (pets, allies, minions, summons moved out of the party
// window), as bars of their own. Empty while that window is not shown. Not cached.
std::optional<Layout> ExtraBars();

enum class Instance { Loading, Outpost, Explorable };
Instance CurrentInstance();

// Must run on the game thread.
void SelectTarget(uint32_t agent_id);
bool UseSkill(int slot_1_to_8, uint32_t agent_id);

}
