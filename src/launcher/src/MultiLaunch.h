#pragma once

#include "Injector.h"

#include <gwr/Profile.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gwr::launcher {

// Multilaunch like GW Launcher: Gw.exe refuses to start while another copy runs (it brings the running
// window to the front instead). Before the suspended game runs, its single-instance check is patched to
// "no other copy" (xor eax,eax; nop; ret). Gw.dat stays locked by every running client without sharing,
// so each client that runs at the same time needs its own Guild Wars folder (Gw.exe + Gw.dat).
bool ApplyMulticlientPatch(HANDLE process, std::string& error);

// Gw.exe of every configured folder: Profile::launcher.gw_path first, then the extra ones, no duplicates.
std::vector<std::filesystem::path> GwInstallPaths(const Profile& profile);

// True when a running client was started from this Gw.exe (paths compared case-insensitively).
bool IsInstallRunning(const std::filesystem::path& gw_exe, const std::vector<GameProcess>& clients);

// The first configured Gw.exe that exists and is not running; nullopt when every folder is in use.
std::optional<std::filesystem::path> PickFreeInstall(const Profile& profile, const std::vector<GameProcess>& clients);

struct CopyProgress {
    std::atomic<std::uint64_t> done{0};
    std::atomic<std::uint64_t> total{0};
};

// Copies the files of the Guild Wars folder of `gw_exe` (top level only: Gw.exe, Gw.dat, ...) into
// `target_dir` for a second client. Fails while a client of that folder runs, as Gw.dat is locked then.
// On success `copied_exe` is the new Gw.exe.
InjectResult CopyGwInstall(const std::filesystem::path& gw_exe, const std::filesystem::path& target_dir, CopyProgress& progress,
                           std::filesystem::path& copied_exe);

}
