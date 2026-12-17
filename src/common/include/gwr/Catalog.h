#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gwr {

enum class Category { Widget, Window, Tool, Plugin };

std::string_view CategoryName(Category c);
Category ParseCategory(std::string_view s);

// Everything the launcher and the in-game settings need to show a tile, without
// loading any game code. Built-in modules are listed here, plugins describe
// themselves with a plugin.json next to their dll.
struct ModuleInfo {
    std::string id;
    std::string name;
    std::string description;
    std::string icon;
    Category category = Category::Widget;
    std::vector<std::string> tags;
    std::string author = "GWR SAK";
    std::string version;
    bool builtin = true;
    bool default_enabled = false;
    // Sends actions to the game (skills, targets, keys); switched off in PvP like GWToolbox.
    bool gameplay = false;
    // Only active (and shown in the Ctrl+F12 bar) while the character is in pre-Searing Ascalon.
    bool pre_searing_only = false;
    std::filesystem::path dll;  // plugins only, absolute
    // GW Launcher plugin (texture mod / dll) that the launcher loads when it starts Gw.exe.
    // Not part of the in-game catalog: no bar icon, no visibility, toggled in the launcher only.
    bool game_mod = false;
};

// What a plugin.json contains (category is a string so the file stays human friendly).
struct PluginManifest {
    std::string id;
    std::string name;
    std::string description;
    std::string icon = "puzzle";
    std::string category = "plugin";
    std::vector<std::string> tags;
    std::string author;
    std::string version;
    std::string dll;
    bool default_enabled = false;
    bool gameplay = false;
    int abi = 0;
};

const std::vector<ModuleInfo>& BuiltinModules();

struct CatalogScan {
    std::vector<ModuleInfo> modules;
    std::vector<std::string> errors;
};

CatalogScan LoadCatalog(const std::filesystem::path& plugins_dir);

bool MatchesSearch(const ModuleInfo& m, std::string_view query);

}
