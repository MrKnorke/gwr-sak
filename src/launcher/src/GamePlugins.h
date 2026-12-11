#pragma once

#include "Injector.h"

#include <gwr/Profile.h>

#include <filesystem>
#include <string>
#include <vector>

namespace gwr::launcher {

// GW Launcher compatible plugins: texture mods (.tpf, .zip) are loaded by gMod.dll, which
// reads modlist.txt next to itself; .dll plugins are loaded into the game directly. Both are
// injected into a suspended Gw.exe before it creates its Direct3D device, like GW Launcher does.
enum class GamePluginKind { Texture, Dll, Unknown };

GamePluginKind KindOf(const std::filesystem::path& file);
const char* KindLabel(GamePluginKind kind);

// Module id of an imported plugin ("gamemod.<file name, lower case>"); its on/off state is
// Profile::modules[id].enabled, so it is toggled from its tile like any other plugin.
std::string GamePluginId(const std::string& file);
bool IsGamePluginEnabled(const Profile& profile, const std::string& file);

// The Minimalus UI packs ("Minimalus UI v2.1", "... - GWR Extension", "... - GW2 Style") appear as ONE
// tile; Profile::launcher.minimalus_style picks which packs it loads:
//   classic   = base pack            gwr = base + GWR extension            gwr-gold = all three
enum class MinimalusPart { None, Base, Extension, Gw2Style };
inline constexpr const char* kMinimalusId = "gamemod.minimalus";
MinimalusPart MinimalusPartOf(const std::string& file);
struct MinimalusStyle {
    const char* id;
    const char* label;
    const char* help;
};
std::vector<MinimalusStyle> MinimalusStyles();  // labels in the current language
MinimalusStyle CurrentMinimalusStyle(const Profile& profile);

// In-game Mission Maps (IGMM): a bundled texture mod that belongs to the World Map module. It is not
// listed as a plugin; Profile::launcher.igmm (World Map settings) decides whether Play loads it.
inline constexpr const char* kIgmmFile = "IGMM (All).tpf";
bool IsIgmmFile(const std::string& file);

// Tiles for the launcher catalog (category Plugin, game_mod = true), one per imported file.
std::vector<ModuleInfo> GamePluginModules(const Profile& profile);

// <settings>\game-plugins (created on demand). Imported files are copied here.
std::filesystem::path GamePluginsDir();
std::filesystem::path GModDll();  // <game-plugins>\gMod.dll

// %USERPROFILE%\Documents\GW Launcher (empty when it does not exist).
std::filesystem::path FindGwLauncherDir();

// Files a GW Launcher installation offers for import: everything in its "plugin" folder.
std::vector<std::filesystem::path> GwLauncherPlugins(const std::filesystem::path& gw_launcher_dir);

struct ImportReport {
    int imported = 0;
    int replaced = 0;
    std::vector<std::string> errors;
    bool gmod_imported = false;
};

// Copies the files into the game-plugins folder and adds them to the profile (enabled).
// gMod.dll is taken as the texture loader instead of a plugin.
ImportReport ImportGamePlugins(const std::vector<std::filesystem::path>& files, Profile& profile);

// <install>\game-plugins: texture mods (and gMod.dll) shipped with GWR SAK. They are permanent:
// SyncBundledGamePlugins copies them into the game-plugins folder and lists them in the profile
// (new ones off, except "<pack> - GWR Extension" which follows its base pack), and they cannot
// be removed, only switched on and off.
std::filesystem::path BundledGamePluginsDir();
bool IsBundledGamePlugin(const std::string& file);

// Returns true when the profile changed. Call at startup, before the plugin tiles are built.
bool SyncBundledGamePlugins(Profile& profile);

// Deletes the copied file and removes it from the profile. Bundled plugins are kept (false).
bool RemoveGamePlugin(Profile& profile, const std::string& file);

// Starts Gw.exe suspended, loads gMod.dll (when texture mods are enabled) and the enabled
// dll plugins, then lets the game run. Without enabled plugins it simply starts the game.
InjectResult LaunchGameWithPlugins(const std::filesystem::path& gw_exe, const Profile& profile);

}
