#include "ModuleManager.h"

#include "GameApi.h"
#include "Overlay.h"
#include "modules/BuiltinModules.h"

#include <gwr/Json.h>
#include <gwr/Log.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>

#include <imgui.h>

#include <algorithm>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

namespace {
constexpr auto kProfileSaveDelay = std::chrono::milliseconds(300);
constexpr auto kCheckInterval = std::chrono::milliseconds(1000);
constexpr auto kSettingsSaveInterval = std::chrono::milliseconds(1500);

HMODULE SelfModule()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&SelfModule), &self);
    return self;
}
}

void ModuleManager::Initialize(const sdk::HostApi* host)
{
    std::scoped_lock lock(mutex_);
    host_ = host;
    const HMODULE self = SelfModule();
    auto scan = LoadCatalog(paths::PluginsDir(self));
    catalog_ = std::move(scan.modules);
    for (const auto& e : scan.errors) log::Warn("plugin skipped: {}", e);

    std::string error;
    if (!LoadProfile(paths::ProfileFile(self), profile_, &error)) log::Info("using default profile ({})", error);
    profile_stamp_ = FileStamp(paths::ProfileFile(self));
    for (const auto& m : catalog_) profile_.StateFor(m);
    ApplyProfile();
}

void ModuleManager::Shutdown()
{
    std::scoped_lock lock(mutex_);
    std::vector<std::string> ids;
    for (const auto& [id, _] : loaded_) ids.push_back(id);
    for (const auto& id : ids) Unload(id);
    if (profile_dirty_) SaveProfile(paths::ProfileFile(SelfModule()), profile_);
}

void ModuleManager::ApplyProfile()
{
    std::scoped_lock lock(mutex_);
    for (const auto& info : catalog_) {
        const bool want = profile_.StateFor(info).enabled;
        const bool have = loaded_.contains(info.id);
        if (want && !have && !errors_.contains(info.id)) Load(info);
        else if (!want && have) Unload(info.id);
        if (!want) errors_.erase(info.id);
    }
}

void ModuleManager::Load(const ModuleInfo& info)
{
    Loaded loaded{&info};
    if (info.builtin) {
        loaded.module = CreateBuiltinModule(info.id);
        if (!loaded.module) {
            errors_[info.id] = TR("unknown built-in module");
            return;
        }
    }
    else {
        const HMODULE dll = LoadLibraryExW(info.dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!dll) {
            errors_[info.id] = TRF("could not load {} (error {})", text::Narrow(info.dll.filename().wstring()), GetLastError());
            log::Error("{}: {}", info.id, errors_[info.id]);
            return;
        }
        const auto abi = reinterpret_cast<GwrPluginAbiFn>(GetProcAddress(dll, "GwrPluginAbi"));
        const auto create = reinterpret_cast<GwrCreateModuleFn>(GetProcAddress(dll, "GwrCreateModule"));
        if (!abi || !create) {
            errors_[info.id] = TR("not a GWR SAK plugin (exports missing)");
        }
        else if (abi() != sdk::kAbiVersion) {
            errors_[info.id] = TRF("built for plugin ABI {}, core has {}", abi(), sdk::kAbiVersion);
        }
        else {
            loaded.module = create(host_);
            if (!loaded.module) errors_[info.id] = TR("plugin refused to start (Dear ImGui version mismatch?)");
        }
        if (!loaded.module) {
            log::Error("{}: {}", info.id, errors_[info.id]);
            FreeLibrary(dll);
            return;
        }
        loaded.dll = dll;
    }

    std::string settings;
    json::ReadTextFile(paths::ModuleSettingsFile(info.id, SelfModule()), settings);
    loaded.module->LoadSettings(settings.data(), settings.size());
    loaded.module->Initialize();
    errors_.erase(info.id);
    loaded_[info.id] = loaded;
    log::Info("module loaded: {}", info.id);
}

void ModuleManager::Unload(const std::string& id)
{
    const auto it = loaded_.find(id);
    if (it == loaded_.end()) return;
    auto& loaded = it->second;
    SaveModuleSettings(loaded);
    loaded.module->Terminate();
    loaded.module->Destroy();
    if (loaded.dll) FreeLibrary(loaded.dll);
    loaded_.erase(it);
    log::Info("module unloaded: {}", id);
}

void ModuleManager::SaveModuleSettings(Loaded& loaded)
{
    std::string text;
    loaded.module->SaveSettings(
        [](void* context, const char* data, size_t size) { static_cast<std::string*>(context)->assign(data, size); }, &text);
    if (!text.empty()) json::WriteTextFileAtomic(paths::ModuleSettingsFile(loaded.info->id, SelfModule()), text);
    loaded.settings_dirty = false;
}

void ModuleManager::Update(float delta_seconds)
{
    std::scoped_lock lock(mutex_);
    for (auto& [id, loaded] : loaded_) {
        if (!IsPaused(*loaded.info)) loaded.module->Update(delta_seconds);
    }
}

void ModuleManager::Draw()
{
    std::scoped_lock lock(mutex_);
    // The open world map lies on top of every other module (action bars, chat, HeroBoard, widgets ...).
    const bool world_map = game::IsWorldMapShowing();
    const bool pregame = game::IsPreGame();
    for (auto& [id, loaded] : loaded_) {
        if (IsPaused(*loaded.info)) continue;
        auto& state = profile_.modules[id];
        const bool before = state.visible;
        // Before a character is logged in (login screen, character select) only the modules made for
        // those screens are shown; every in-game feature stays hidden.
        const bool pregame_module = id == "launcher" || id == "char_select";
        const bool hide = (world_map && id != "world_map") || (pregame && !pregame_module);
        ImGui::PushID(id.c_str());
        if (hide) overlay::BeginHidden();
        loaded.module->Draw(&state.visible);
        if (hide) overlay::EndHidden();
        ImGui::PopID();
        if (state.visible != before) MarkProfileDirty();
    }
}

bool ModuleManager::WndProc(UINT message, WPARAM wparam, LPARAM lparam)
{
    std::scoped_lock lock(mutex_);
    for (auto& [id, loaded] : loaded_) {
        if (IsPaused(*loaded.info)) continue;
        if (loaded.module->WndProc(message, wparam, static_cast<intptr_t>(lparam))) return true;
    }
    return false;
}

void ModuleManager::Tick()
{
    std::scoped_lock lock(mutex_);
    const auto now = Clock::now();
    const HMODULE self = SelfModule();

    if (profile_dirty_ && now - profile_dirty_since_ >= kProfileSaveDelay) {
        if (SaveProfile(paths::ProfileFile(self), profile_)) profile_stamp_ = FileStamp(paths::ProfileFile(self));
        profile_dirty_ = false;
    }
    if (now >= next_settings_save_) {
        next_settings_save_ = now + kSettingsSaveInterval;
        for (auto& [id, loaded] : loaded_) {
            if (loaded.settings_dirty) SaveModuleSettings(loaded);
        }
    }
    if (now >= next_check_) {
        next_check_ = now + kCheckInterval;
        ReloadProfileIfChanged();
    }
}

void ModuleManager::ReloadProfileIfChanged()
{
    if (profile_dirty_) return;
    const auto file = paths::ProfileFile(SelfModule());
    const auto stamp = FileStamp(file);
    if (stamp == 0 || stamp == profile_stamp_) return;
    Profile loaded;
    std::string error;
    if (!LoadProfile(file, loaded, &error)) {
        log::Warn("profile reload failed: {}", error);
        profile_stamp_ = stamp;
        return;
    }
    profile_ = std::move(loaded);
    profile_stamp_ = stamp;
    for (const auto& m : catalog_) profile_.StateFor(m);
    log::Info("profile reloaded (changed by the launcher)");
    ApplyProfile();
}

void ModuleManager::MarkProfileDirty()
{
    profile_dirty_ = true;
    profile_dirty_since_ = Clock::now();
}

void ModuleManager::RequestSave(std::string_view id)
{
    std::scoped_lock lock(mutex_);
    if (const auto it = loaded_.find(std::string(id)); it != loaded_.end()) it->second.settings_dirty = true;
}

sdk::IModule* ModuleManager::Find(std::string_view id)
{
    const auto it = loaded_.find(std::string(id));
    return it == loaded_.end() ? nullptr : it->second.module;
}

std::string ModuleManager::ErrorFor(std::string_view id) const
{
    const auto it = errors_.find(std::string(id));
    return it == errors_.end() ? std::string{} : it->second;
}

bool ModuleManager::IsPaused(const ModuleInfo& info) const
{
    if (info.pre_searing_only && !game::InPreSearing()) return true;
    return info.gameplay && !game::GameplayAllowed();
}

}
