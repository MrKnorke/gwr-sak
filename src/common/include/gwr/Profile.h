#pragma once

#include <gwr/Catalog.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace gwr {

struct ModuleState {
    bool enabled = false;  // loaded in game
    bool visible = false;  // widget shown / window open
    bool in_bar = true;    // icon appears in the Ctrl+F12 bar
};

// A GW Launcher style plugin imported into <settings>\game-plugins: a texture mod (.tpf/.zip,
// loaded through gMod.dll) or a dll, both loaded into Gw.exe when the launcher starts the game.
struct GamePlugin {
    std::string file;  // file name inside the game-plugins folder; on/off lives in Profile::modules[GamePluginId(file)]
};

// Launcher window in screen coordinates, outside the maximized state; width 0 = never saved.
struct WindowPlacement {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool maximized = false;
};

struct LauncherPrefs {
    bool auto_inject = false;        // inject into every Guild Wars client that starts while the launcher runs
    bool close_after_inject = false;
    std::string filter = "all";
    std::string gw_path;             // Gw.exe started by the launcher's Play button
    bool multi_launch = true;        // patch Gw.exe's single-instance check, so several clients can run
    std::vector<std::string> extra_gw_paths;  // more Guild Wars folders for multilaunch (Gw.dat is locked per client)
    std::vector<GamePlugin> game_plugins;  // loaded into Gw.exe by the Play button, in this order
    std::string minimalus_style = "gwr";   // "classic", "gwr" or "gwr-gold": which Minimalus UI packs the combined tile loads
    bool igmm = false;               // In-game Mission Maps texture mod (part of the World Map module), loaded by Play
    WindowPlacement window;
};

// profile.json: shared by the launcher and every injected client. Module specific
// settings live in modules/<id>.json and are owned by the module itself.
struct Profile {
    int schema = 1;
    std::string bar_hotkey = "Strg+F12";
    bool bar_labels = false;
    bool bar_autohide = false;
    bool bar_open_on_start = true;  // show the bar when the game starts
    float ui_scale = 1.0f;
    std::string language;  // "de" / "en" for launcher and overlay; empty = English (first start)
    std::string settings_filter = "all";  // filter chip of the in-game settings window
    std::map<std::string, ModuleState> modules;
    LauncherPrefs launcher;

    // State for a module, created from the catalog default on first use.
    ModuleState& StateFor(const ModuleInfo& info);
    [[nodiscard]] bool IsEnabled(std::string_view id) const;

    // Bar icons: grouped by category (widgets, windows, tools, plugins), then by name.
    [[nodiscard]] std::vector<const ModuleInfo*> BarModules(const std::vector<ModuleInfo>& catalog) const;
};

bool LoadProfile(const std::filesystem::path& file, Profile& profile, std::string* error = nullptr);
bool SaveProfile(const std::filesystem::path& file, const Profile& profile);

// Last write time as a comparable number; 0 when the file is missing.
long long FileStamp(const std::filesystem::path& file);

}
