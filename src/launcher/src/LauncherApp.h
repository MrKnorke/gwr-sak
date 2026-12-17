#pragma once

#include "D3D11Window.h"
#include "Injector.h"
#include "MultiLaunch.h"

#include <gwr/Catalog.h>
#include <gwr/Profile.h>
#include <gwr/ui/TileView.h>

#include <chrono>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gwr::launcher {

class LauncherApp {
public:
    LauncherApp();
    ~LauncherApp();
    LauncherApp(const LauncherApp&) = delete;
    LauncherApp& operator=(const LauncherApp&) = delete;

    void Frame(const D3D11Window& window);
    void OnDpiChanged(float scale);

private:
    using Clock = std::chrono::steady_clock;

    struct Toast {
        std::string text;
        ImU32 color;
        Clock::time_point expires;
    };

    struct PendingAction {
        std::future<InjectResult> result;
        bool unload = false;
    };

    void ReloadCatalog();
    void RefreshGamePluginTiles();
    void LoadProfileFromDisk();
    void MarkDirty();
    void SaveIfDue();
    void TrackWindowPlacement(const D3D11Window& window);
    void Poll();
    void StartInject(DWORD pid);
    void StartUnload(DWORD pid);
    void CollectFinishedActions();
    void Notify(std::string text, ImU32 color);
    void BrowseGamePath();
    void LaunchGame(std::optional<std::filesystem::path> exe = std::nullopt);
    void BrowseExtraGwPath();
    void StartCopyInstall();
    void BrowsePluginFiles();
    void ImportPlugins(const std::vector<std::filesystem::path>& files);

    void DrawHeader();
    void DrawSidebar(float width);
    void DrawClients();
    void DrawMultiLaunch();
    void DrawBarCard();
    void DrawSettingsCard();
    void DrawToasts();
    void DrawPluginsPopup();

    std::filesystem::path install_dir_;
    std::filesystem::path profile_path_;
    std::filesystem::path core_dll_;
    std::vector<ModuleInfo> catalog_;
    std::vector<std::string> catalog_errors_;
    Profile profile_;
    ui::TileViewState tiles_;
    std::string hotkey_text_;
    std::string hotkey_error_;
    std::string gw_path_text_;

    long long profile_stamp_ = 0;
    bool dirty_ = false;
    Clock::time_point dirty_since_{};
    Clock::time_point next_poll_{};
    bool waiting_for_game_ = false;

    std::vector<GameProcess> clients_;
    std::map<DWORD, PendingAction> pending_;
    std::map<DWORD, Clock::time_point> first_seen_;
    std::set<DWORD> auto_attempted_;
    std::vector<Toast> toasts_;

    std::future<InjectResult> launch_;     // Play: start Gw.exe and load the game plugins
    struct CopyJob {
        CopyProgress progress;
        std::filesystem::path copied_exe;
    };
    std::shared_ptr<CopyJob> copy_job_;   // multilaunch: copying the Guild Wars folder for another client
    std::future<InjectResult> copy_;
    bool open_plugins_ = false;            // open the plugin popup next frame
    std::filesystem::path gw_launcher_dir_;
    std::vector<std::filesystem::path> gw_launcher_files_;
};

// Headless mode for "GWR-SAK.exe --inject [--pid N] [--quiet]" (GWToolbox style quick start).
int RunInjectCommand(DWORD pid, bool quiet);

}
