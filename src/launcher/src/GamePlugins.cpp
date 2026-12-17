#include "GamePlugins.h"

#include "MultiLaunch.h"

#include <gwr/Json.h>
#include <gwr/Log.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>

#include <ShlObj.h>

#include <algorithm>
#include <format>
#include <gwr/I18n.h>

namespace gwr::launcher {

namespace {

bool IsGMod(const std::filesystem::path& file)
{
    return _wcsicmp(file.filename().c_str(), L"gMod.dll") == 0;
}

std::string LastErrorText()
{
    const DWORD code = GetLastError();
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string text = buffer ? text::Narrow(buffer) : std::string{};
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '.')) text.pop_back();
    return std::format("{} ({})", text, code);
}

}

std::string GamePluginId(const std::string& file)
{
    return "gamemod." + text::ToLowerAscii(file);
}

namespace {

constexpr std::string_view kMinimalusBase = "Minimalus UI";
constexpr std::string_view kExtensionSuffix = " - GWR Extension";
constexpr std::string_view kGw2Suffix = " - GW2 Style";

std::string StemOf(const std::string& file)
{
    return text::Narrow(std::filesystem::path(text::Widen(file)).stem().wstring());
}

bool EqualsNoCase(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && _strnicmp(a.data(), b.data(), a.size()) == 0;
}

}

bool IsIgmmFile(const std::string& file)
{
    return EqualsNoCase(file, kIgmmFile);
}

MinimalusPart MinimalusPartOf(const std::string& file)
{
    if (KindOf(std::filesystem::path(text::Widen(file))) != GamePluginKind::Texture) return MinimalusPart::None;
    const auto stem = StemOf(file);
    if (stem.size() < kMinimalusBase.size() || !EqualsNoCase(std::string_view(stem).substr(0, kMinimalusBase.size()), kMinimalusBase))
        return MinimalusPart::None;
    if (stem.size() > kExtensionSuffix.size() && EqualsNoCase(std::string_view(stem).substr(stem.size() - kExtensionSuffix.size()), kExtensionSuffix))
        return MinimalusPart::Extension;
    if (stem.size() > kGw2Suffix.size() && EqualsNoCase(std::string_view(stem).substr(stem.size() - kGw2Suffix.size()), kGw2Suffix))
        return MinimalusPart::Gw2Style;
    return MinimalusPart::Base;
}

std::vector<MinimalusStyle> MinimalusStyles()
{
    return {
        {"classic", TR("Minimalus Classic"), TR("The original Minimalus UI.")},
        {"gwr", TR("Minimalus GWR"), TR("Minimalus UI plus the GWR extension (restyled leftover textures).")},
        {"gwr-gold", TR("Minimalus GWR Gold"), TR("All three packs: Minimalus UI, GWR extension and the GW2 style.")},
    };
}

MinimalusStyle CurrentMinimalusStyle(const Profile& profile)
{
    const auto styles = MinimalusStyles();
    const auto it = std::ranges::find_if(styles, [&](const MinimalusStyle& s) { return profile.launcher.minimalus_style == s.id; });
    return it != styles.end() ? *it : styles[1];
}

bool IsGamePluginEnabled(const Profile& profile, const std::string& file)
{
    const auto part = MinimalusPartOf(file);
    if (part == MinimalusPart::None) return profile.IsEnabled(GamePluginId(file));
    if (!profile.IsEnabled(kMinimalusId)) return false;
    const std::string style = CurrentMinimalusStyle(profile).id;
    switch (part) {
    case MinimalusPart::Base: return true;
    case MinimalusPart::Extension: return style != "classic";
    default: return style == "gwr-gold";
    }
}

std::vector<ModuleInfo> GamePluginModules(const Profile& profile)
{
    std::vector<ModuleInfo> result;
    std::error_code ec;
    const GamePlugin* minimalus = nullptr;  // the base pack stands for the combined tile
    for (const auto& p : profile.launcher.game_plugins) {
        const auto part = MinimalusPartOf(p.file);
        if (part != MinimalusPart::None) {
            if (!minimalus || part == MinimalusPart::Base) minimalus = &p;
            continue;
        }
        const auto path = GamePluginsDir() / text::Widen(p.file);
        const auto kind = KindOf(path);
        ModuleInfo m;
        m.id = GamePluginId(p.file);
        m.name = text::Narrow(path.stem().wstring());
        m.icon = kind == GamePluginKind::Texture ? "image" : "puzzle";
        m.category = Category::Plugin;
        m.builtin = false;
        m.game_mod = true;
        m.default_enabled = true;
        m.author = IsBundledGamePlugin(p.file) ? TR("Bundled with GWR SAK") : TR("GW Launcher plugin");
        m.dll = path;
        m.version = std::string("Plugin · ") + KindLabel(kind);  // shown as is on the tile
        const auto bytes = std::filesystem::file_size(path, ec);
        const auto size = ec ? std::string{} : std::format(" ({:.1f} MB)", static_cast<double>(bytes) / (1024.0 * 1024.0));
        m.description = kind == GamePluginKind::Texture
                            ? TRF("Texture mod {}{}, loaded through gMod.dll when Guild Wars is started with Play.", p.file, size)
                            : TRF("{}{}, loaded into Guild Wars when it is started with Play.", p.file, size);
        m.tags = {kind == GamePluginKind::Texture ? "texture" : "dll", "gwlauncher"};
        result.push_back(std::move(m));
    }
    if (minimalus) {
        ModuleInfo m;
        m.id = kMinimalusId;
        m.name = "Minimalus UI";
        m.icon = "image";
        m.category = Category::Plugin;
        m.builtin = false;
        m.game_mod = true;
        m.default_enabled = true;
        m.author = IsBundledGamePlugin(minimalus->file) ? TR("Bundled with GWR SAK") : TR("GW Launcher plugin");
        m.dll = GamePluginsDir() / text::Widen(minimalus->file);
        m.version = "UI";  // shown as is on the tile (no "Plugin · Texture mod")
        m.description = TR("Minimalus UI texture mod, loaded through gMod.dll when Guild Wars is started with Play. Pick the style below: Classic, GWR or GWR Gold.");
        m.tags = {"UI"};
        result.push_back(std::move(m));
    }
    return result;
}

GamePluginKind KindOf(const std::filesystem::path& file)
{
    const auto ext = text::ToLowerAscii(text::Narrow(file.extension().wstring()));
    if (ext == ".tpf" || ext == ".zip") return GamePluginKind::Texture;
    if (ext == ".dll") return GamePluginKind::Dll;
    return GamePluginKind::Unknown;
}

const char* KindLabel(GamePluginKind kind)
{
    switch (kind) {
    case GamePluginKind::Texture: return TR("Texture mod");
    case GamePluginKind::Dll: return "DLL";
    default: return TR("Unsupported");
    }
}

std::filesystem::path GamePluginsDir()
{
    const auto dir = paths::SettingsDir() / L"game-plugins";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::filesystem::path GModDll()
{
    return GamePluginsDir() / L"gMod.dll";
}

std::filesystem::path FindGwLauncherDir()
{
    PWSTR docs = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
        dir = std::filesystem::path(docs) / L"GW Launcher";
        CoTaskMemFree(docs);
    }
    std::error_code ec;
    return !dir.empty() && std::filesystem::is_directory(dir, ec) ? dir : std::filesystem::path{};
}

std::vector<std::filesystem::path> GwLauncherPlugins(const std::filesystem::path& gw_launcher_dir)
{
    std::vector<std::filesystem::path> files;
    if (gw_launcher_dir.empty()) return files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(gw_launcher_dir / L"plugin", ec)) {
        if (entry.is_regular_file(ec) && KindOf(entry.path()) != GamePluginKind::Unknown) files.push_back(entry.path());
    }
    std::ranges::sort(files);
    return files;
}

ImportReport ImportGamePlugins(const std::vector<std::filesystem::path>& files, Profile& profile)
{
    ImportReport report;
    const auto dir = GamePluginsDir();
    auto& list = profile.launcher.game_plugins;
    for (const auto& src : files) {
        const auto name = text::Narrow(src.filename().wstring());
        if (KindOf(src) == GamePluginKind::Unknown) {
            report.errors.push_back(name + TR(": only .tpf, .zip and .dll files are supported"));
            continue;
        }
        const auto dest = IsGMod(src) ? GModDll() : dir / src.filename();
        std::error_code ec;
        if (!std::filesystem::equivalent(src, dest, ec)) {
            std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                report.errors.push_back(std::format("{}: {}", name, ec.message()));
                continue;
            }
        }
        if (IsGMod(src)) {
            report.gmod_imported = true;
            continue;
        }
        const auto it = std::ranges::find_if(list, [&](const GamePlugin& p) { return _stricmp(p.file.c_str(), name.c_str()) == 0; });
        if (it != list.end()) {
            ++report.replaced;
        }
        else {
            list.push_back({name});
            profile.modules[GamePluginId(name)].enabled = true;
            ++report.imported;
        }
    }
    return report;
}

std::filesystem::path BundledGamePluginsDir()
{
    return paths::InstallDir() / L"game-plugins";
}

bool IsBundledGamePlugin(const std::string& file)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(BundledGamePluginsDir() / text::Widen(file), ec);
}

namespace {

// Copies src over dest when dest is missing or differs in size or time stamp.
bool CopyIfChanged(const std::filesystem::path& src, const std::filesystem::path& dest)
{
    std::error_code ec;
    if (std::filesystem::is_regular_file(dest, ec) && std::filesystem::file_size(src, ec) == std::filesystem::file_size(dest, ec) &&
        std::filesystem::last_write_time(src, ec) == std::filesystem::last_write_time(dest, ec))
        return true;
    std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) log::Warn("bundled game plugin {}: {}", text::Narrow(src.filename().wstring()), ec.message());
    return !ec;
}

}

namespace {

// Texture mods that moved into the game DLL (the World Map module). The old file is dropped from the
// profile and the game-plugins folder so it is not loaded twice or listed as missing.
constexpr const char* kRetiredPlugins[] = {"Realm_of_Torment_New_Map.tpf"};

bool RetireBundledGamePlugins(Profile& profile)
{
    bool changed = false;
    auto& list = profile.launcher.game_plugins;
    for (const char* name : kRetiredPlugins) {
        const auto it = std::ranges::find_if(list, [&](const GamePlugin& p) { return _stricmp(p.file.c_str(), name) == 0; });
        std::error_code ec;
        std::filesystem::remove(GamePluginsDir() / text::Widen(name), ec);
        if (it == list.end()) continue;
        profile.modules.erase(GamePluginId(it->file));
        list.erase(it);
        changed = true;
    }
    return changed;
}

}

bool SyncBundledGamePlugins(Profile& profile)
{
    const auto bundled_dir = BundledGamePluginsDir();
    std::error_code ec;
    if (!std::filesystem::is_directory(bundled_dir, ec)) return false;
    const auto dir = GamePluginsDir();
    auto& list = profile.launcher.game_plugins;
    bool changed = RetireBundledGamePlugins(profile);

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(bundled_dir, ec)) {
        if (entry.is_regular_file(ec)) files.push_back(entry.path());
    }
    std::ranges::sort(files);
    for (const auto& src : files) {
        if (IsGMod(src)) {
            CopyIfChanged(src, GModDll());
            continue;
        }
        if (KindOf(src) == GamePluginKind::Unknown || !CopyIfChanged(src, dir / src.filename())) continue;
        const auto name = text::Narrow(src.filename().wstring());
        if (IsIgmmFile(name)) continue;  // belongs to the World Map module, see below
        const auto it = std::ranges::find_if(list, [&](const GamePlugin& p) { return _stricmp(p.file.c_str(), name.c_str()) == 0; });
        if (it != list.end()) continue;
        list.push_back({name});
        profile.modules[GamePluginId(name)].enabled = false;
        changed = true;
    }

    // IGMM used to be a plugin tile: carry its switch over to the World Map setting and drop the tile.
    if (const auto it = std::ranges::find_if(list, [](const GamePlugin& p) { return IsIgmmFile(p.file); }); it != list.end()) {
        const auto id = GamePluginId(it->file);
        if (profile.IsEnabled(id)) profile.launcher.igmm = true;
        profile.modules.erase(id);
        list.erase(it);
        changed = true;
    }

    // The Minimalus packs became one tile: carry the old per-file switches over once.
    if (!profile.modules.contains(kMinimalusId)) {
        auto old_on = [&](MinimalusPart part) {
            return std::ranges::any_of(list, [&](const GamePlugin& p) { return MinimalusPartOf(p.file) == part && profile.IsEnabled(GamePluginId(p.file)); });
        };
        const bool any = old_on(MinimalusPart::Base) || old_on(MinimalusPart::Extension) || old_on(MinimalusPart::Gw2Style);
        profile.modules[kMinimalusId].enabled = any;
        profile.launcher.minimalus_style = old_on(MinimalusPart::Gw2Style) ? "gwr-gold" : old_on(MinimalusPart::Extension) ? "gwr" : any ? "classic" : "gwr";
        changed = true;
    }

    // A pack in front overrides the textures of those behind it (gMod keeps the first pack that
    // supplies a hash): GW2 style, then the extension, then the base pack, in the slots they occupy.
    std::vector<size_t> slots;
    for (size_t i = 0; i < list.size(); ++i) {
        if (MinimalusPartOf(list[i].file) != MinimalusPart::None) slots.push_back(i);
    }
    auto rank = [](const GamePlugin& p) { return MinimalusPartOf(p.file) == MinimalusPart::Gw2Style ? 0 : MinimalusPartOf(p.file) == MinimalusPart::Extension ? 1 : 2; };
    std::vector<GamePlugin> ordered;
    for (const auto i : slots) ordered.push_back(list[i]);
    std::ranges::stable_sort(ordered, {}, rank);
    for (size_t k = 0; k < slots.size(); ++k) {
        if (list[slots[k]].file != ordered[k].file) {
            list[slots[k]] = ordered[k];
            changed = true;
        }
    }
    return changed;
}

bool RemoveGamePlugin(Profile& profile, const std::string& file)
{
    if (IsBundledGamePlugin(file)) return false;
    auto& list = profile.launcher.game_plugins;
    const auto it = std::ranges::find(list, file, &GamePlugin::file);
    if (it == list.end()) return false;
    std::error_code ec;
    std::filesystem::remove(GamePluginsDir() / text::Widen(file), ec);
    list.erase(it);
    profile.modules.erase(GamePluginId(file));
    return true;
}

InjectResult LaunchGameWithPlugins(const std::filesystem::path& gw_exe, const Profile& profile)
{
    const auto dir = GamePluginsDir();
    std::vector<std::filesystem::path> textures;
    std::vector<std::filesystem::path> dlls;
    std::vector<std::string> missing;
    std::error_code ec;
    for (const auto& p : profile.launcher.game_plugins) {
        if (!IsGamePluginEnabled(profile, p.file)) continue;
        const auto file = dir / text::Widen(p.file);
        if (!std::filesystem::is_regular_file(file, ec)) {
            missing.push_back(p.file);
            continue;
        }
        (KindOf(file) == GamePluginKind::Dll ? dlls : textures).push_back(file);
    }
    if (profile.launcher.igmm) {
        const auto igmm = dir / text::Widen(kIgmmFile);
        if (std::filesystem::is_regular_file(igmm, ec)) textures.push_back(igmm);
        else missing.emplace_back(kIgmmFile);
    }
    const bool have_gmod = std::filesystem::is_regular_file(GModDll(), ec);

    // gMod reads modlist.txt from its own folder: one texture mod path per line, in load order.
    if (!textures.empty() && have_gmod) {
        std::string modlist;
        for (const auto& t : textures) modlist += text::Narrow(t.wstring()) + "\r\n";
        if (!json::WriteTextFileAtomic(dir / L"modlist.txt", modlist)) return {false, TR("Could not write modlist.txt")};
    }

    // Gw.exe expects its Gw.dat next to the working directory.
    std::wstring command = L"\"" + gw_exe.wstring() + L"\"";
    STARTUPINFOW si{.cb = sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(gw_exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                        gw_exe.parent_path().c_str(), &si, &pi)) {
        if (GetLastError() == ERROR_ELEVATION_REQUIRED)
            return {false, TR("Guild Wars requires administrator rights; start GWR SAK as administrator too.")};
        return {false, TR("Could not start Guild Wars: ") + LastErrorText()};
    }

    std::vector<std::string> failed;
    if (profile.launcher.multi_launch) {
        std::string error;
        if (!ApplyMulticlientPatch(pi.hProcess, error)) {
            log::Warn("multilaunch patch failed: {}", error);
            failed.push_back(TR("multilaunch patch failed: ") + error);
        }
    }
    int loaded = 0;
    auto load = [&](const std::filesystem::path& dll) {
        const auto r = InjectInto(pi.hProcess, dll);
        if (r.ok) ++loaded;
        else failed.push_back(r.message);
        log::Info("game plugin {}: {}", text::Narrow(dll.filename().wstring()), r.ok ? std::string("loaded") : r.message);
    };
    if (!textures.empty() && have_gmod) load(GModDll());
    for (const auto& d : dlls) load(d);

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    std::string message = TR("Guild Wars started");
    if (!textures.empty() && have_gmod) message += TRF(", {} texture mod(s)", textures.size());
    if (!dlls.empty()) message += TRF(", {} dll plugin(s)", dlls.size());
    if (!textures.empty() && !have_gmod) failed.emplace_back(TR("texture mods skipped: gMod.dll is missing (import it in Plugins)"));
    if (!missing.empty()) failed.push_back(TRF("{} plugin file(s) missing", missing.size()));
    for (const auto& f : failed) message += "; " + f;
    return {failed.empty(), message};
}

}
