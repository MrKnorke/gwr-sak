#pragma once

#include <filesystem>

namespace gwr::paths {

// Folder containing the given module (exe or dll). nullptr = the binary this library is linked into.
std::filesystem::path ModuleDir(void* module = nullptr);

// Install folder = folder of gwr_core.dll / GWR-SAK.exe (they ship side by side).
std::filesystem::path InstallDir(void* module = nullptr);

// Per-user settings: %LOCALAPPDATA%\GWR-SAK, or <install>\settings when a
// "portable" file sits next to the executable.
std::filesystem::path SettingsDir(void* module = nullptr);

std::filesystem::path PluginsDir(void* module = nullptr);

std::filesystem::path ProfileFile(void* module = nullptr);
std::filesystem::path ModuleSettingsFile(std::string_view module_id, void* module = nullptr);
std::filesystem::path LogFile(std::string_view name, void* module = nullptr);

}
