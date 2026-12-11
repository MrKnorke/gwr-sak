#pragma once

#include <gwr/Catalog.h>
#include <gwr/Profile.h>

#include <functional>
#include <string>
#include <vector>

namespace gwr::ui {

struct TileViewState {
    std::string search;
    std::string filter = "all";  // all | enabled | chat | party | inventory | builds | overlay | system
    std::string selected;        // module id shown in the details panel
};

struct TileStatus {
    std::string text;  // e.g. "Not loaded: ABI mismatch"
    unsigned color = 0;
};

struct TileViewOptions {
    // Optional per-module status line (in game: load errors, "PvP: paused").
    std::function<TileStatus(const ModuleInfo&)> status;
    bool show_visibility = false;  // in game: eye button to show/hide a widget right from the tile
};

struct TileViewResult {
    bool profile_changed = false;
};

// Search field + filter chips.
bool DrawTileToolbar(const std::vector<ModuleInfo>& catalog, const Profile& profile, TileViewState& state);

// Responsive grid of module tiles (search and filter applied). Must be inside a
// child window or window that scrolls.
TileViewResult DrawTileGrid(const std::vector<ModuleInfo>& catalog, Profile& profile, TileViewState& state,
                            const TileViewOptions& options = {});

// Details for the selected module: description, tags, switches. Returns true when the profile changed.
bool DrawModuleDetails(const ModuleInfo& info, Profile& profile);

std::vector<const ModuleInfo*> FilterModules(const std::vector<ModuleInfo>& catalog, const Profile& profile,
                                             const TileViewState& state);

}
