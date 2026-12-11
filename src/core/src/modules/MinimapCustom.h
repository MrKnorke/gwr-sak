#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

// The player's own markers and lines on the Minimap. The Minimap owns and saves them and
// publishes them here while it runs, so the World Map can draw them too.
namespace gwr::core::minimap_custom {

struct Marker {
    std::string name;
    float x = 0, y = 0;
    float size = 150.0f;  // radius in gwinches
    uint32_t color = IM_COL32(255, 200, 0, 220);
    bool filled = false;
    uint32_t map_id = 0;  // 0 = every map
    bool visible = true;
};

struct Line {
    std::string name;
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;  // game coordinates (gwinches)
    uint32_t color = IM_COL32(255, 255, 255, 200);
    float thickness = 2.0f;
    uint32_t map_id = 0;  // 0 = every map
    bool visible = true;
};

// Set by the Minimap between Initialize and Terminate, null otherwise. Render thread only.
inline const std::vector<Marker>* g_markers = nullptr;
inline const std::vector<Line>* g_lines = nullptr;

}
