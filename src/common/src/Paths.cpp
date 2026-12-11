#include <gwr/Paths.h>

#include <Windows.h>
#include <ShlObj.h>

#include <system_error>

namespace gwr::paths {

std::filesystem::path ModuleDir(void* module)
{
    if (!module) {
        // The binary this code is linked into: GWR-SAK.exe in the launcher, gwr_core.dll in the game.
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ModuleDir), &self);
        module = self;
    }
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(static_cast<HMODULE>(module), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) return std::filesystem::current_path();
        if (len < buffer.size()) {
            buffer.resize(len);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path InstallDir(void* module)
{
    return ModuleDir(module);
}

std::filesystem::path SettingsDir(void* module)
{
    std::error_code ec;
    const auto install = InstallDir(module);
    std::filesystem::path dir;
    if (std::filesystem::exists(install / L"portable", ec)) {
        dir = install / L"settings";
    }
    else {
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &local))) {
            dir = std::filesystem::path(local) / L"GWR-SAK";
            // Rebrand from "GWR-Tools": carry the old settings over once.
            const auto old_dir = std::filesystem::path(local) / L"GWR-Tools";
            if (!std::filesystem::exists(dir, ec) && std::filesystem::exists(old_dir, ec)) {
                std::filesystem::rename(old_dir, dir, ec);
            }
            CoTaskMemFree(local);
        }
        else {
            dir = install / L"settings";
        }
    }
    std::filesystem::create_directories(dir / L"modules", ec);
    return dir;
}

std::filesystem::path PluginsDir(void* module)
{
    return InstallDir(module) / L"plugins";
}

std::filesystem::path ProfileFile(void* module)
{
    return SettingsDir(module) / L"profile.json";
}

std::filesystem::path ModuleSettingsFile(std::string_view module_id, void* module)
{
    return SettingsDir(module) / L"modules" / (std::filesystem::path(module_id) += L".json");
}

std::filesystem::path LogFile(std::string_view name, void* module)
{
    std::error_code ec;
    const auto dir = SettingsDir(module) / L"logs";
    std::filesystem::create_directories(dir, ec);
    return dir / (std::filesystem::path(name) += L".log");
}

}
