#pragma once

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace GW::UI {
struct Frame;
}

// Screen positions of the party window's health bars (port of GWToolbox++
// SnapsToPartyWindow, MIT). Cached and refreshed every 250 ms.
namespace gwr::core::party_window {

struct Bar {
    uint32_t agent_id = 0;
    ImVec2 min;
    ImVec2 max;
    bool ally = false;  // pets, allies, minions
};

struct Layout {
    ImVec2 area_min;  // health bar area incl. some padding
    ImVec2 area_max;
    ImVec2 frame_min;  // the whole party window incl. its title bar
    ImVec2 frame_max;
    // Leftmost small square button in the title bar (the eye), when found.
    std::optional<ImVec2> header_button_min;
    ImVec2 header_button_max;
    std::vector<Bar> bars;  // party window order

    [[nodiscard]] const Bar* Find(uint32_t agent_id) const;
};

const std::optional<Layout>& Get();

// The health bar container (children: 0 players, 1 henchmen, 3 pets, 4 allies), or null while the
// party window is hidden. `party_out` receives the "Party" frame.
GW::UI::Frame* HealthBarsFrame(GW::UI::Frame** party_out = nullptr);

// Profession accent colors (None, W, R, Mo, N, Me, E, A, Rt, P, D).
ImU32 ProfessionColor(uint32_t profession);

}
