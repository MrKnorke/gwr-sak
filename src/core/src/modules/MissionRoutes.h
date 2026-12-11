#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

// Route lines the player lays out on the Mission Map. The Mission Map owns and saves them and
// publishes them here while it runs, so the World Map can draw them too.
namespace gwr::core::mission_routes {

struct Point {
    float x = 0;
    float y = 0;
};

struct Route {
    std::string name;
    uint32_t map_id = 0;
    uint32_t color = IM_COL32(80, 200, 255, 230);
    bool visible = true;
    std::vector<Point> points;  // game coordinates (gwinches) of map_id
};

// Set by the Mission Map between Initialize and Terminate, null otherwise. Render thread only.
inline const std::vector<Route>* g_published = nullptr;

}
