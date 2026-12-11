#include "D3D11Window.h"
#include "LauncherApp.h"

#include <gwr/Log.h>
#include <gwr/Paths.h>
#include <gwr/Profile.h>
#include <gwr/ui/Theme.h>

#include <shellapi.h>

#include <cwchar>
#include <string_view>

namespace {
struct CommandLine {
    bool inject = false;
    bool quiet = false;
    DWORD pid = 0;
};

CommandLine ParseCommandLine()
{
    CommandLine cmd;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--inject" || arg == L"/inject") cmd.inject = true;
        else if (arg == L"--quiet" || arg == L"/quiet") cmd.quiet = cmd.inject = true;
        else if ((arg == L"--pid" || arg == L"/pid") && i + 1 < argc) cmd.pid = static_cast<DWORD>(std::wcstoul(argv[++i], nullptr, 10));
    }
    LocalFree(argv);
    return cmd;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    const auto cmd = ParseCommandLine();
    if (cmd.inject) return gwr::launcher::RunInjectCommand(cmd.pid, cmd.quiet);

    // One launcher at a time; a second start brings the first one to the front.
    const HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GWRSAKLauncher");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (const HWND existing = FindWindowW(L"GWRSAKLauncher", nullptr)) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return 0;
    }

    gwr::log::Open(gwr::paths::LogFile("launcher"));
    gwr::Profile saved_profile;
    gwr::LoadProfile(gwr::paths::ProfileFile(), saved_profile);
    const auto& placement = saved_profile.launcher.window;
    const RECT saved_rect{placement.x, placement.y, placement.x + placement.width, placement.y + placement.height};
    gwr::launcher::D3D11Window window;
    if (!window.Create(L"GWR SAK", 1180, 760, placement.width > 0 ? &saved_rect : nullptr, placement.maximized)) {
        MessageBoxW(nullptr, L"Could not create a Direct3D 11 window.", L"GWR SAK", MB_ICONERROR);
        return 1;
    }

    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    gwr::ui::LoadFonts(io);
    gwr::ui::ApplyStyle(window.DpiScale());

    {
        gwr::launcher::LauncherApp app;
        while (window.PumpMessages()) {
            if (window.ConsumeDpiChanged()) app.OnDpiChanged(window.DpiScale());
            if (window.Minimized()) continue;
            window.BeginFrame();
            app.Frame(window);
            window.EndFrame(gwr::ui::color::Background);
        }
    }

    window.Destroy();
    gwr::log::Close();
    if (mutex) CloseHandle(mutex);
    return 0;
}
