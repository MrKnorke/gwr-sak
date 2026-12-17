#include "Core.h"

#include "GameApi.h"
#include "ModuleManager.h"
#include "Overlay.h"
#include "SettingsWindow.h"
#include "Toasts.h"
#include "TopBar.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/GwDat.h"
#include "game/MapFiles.h"
#include "game/QuestRoute.h"
#include "game/WikiImages.h"
#include "game/WorldRenderer.h"

#include <gwr/KeyNames.h>
#include <gwr/Log.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>
#include <gwr/Version.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>

#include <GWCA/GWCA.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Utilities/Hook.h>
#include <GWCA/Utilities/Hooker.h>

#include <imgui.h>

#include <atomic>
#include <chrono>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

namespace {

enum class Phase { Idle, Starting, Running, Stopping, Stopped };

HMODULE g_self = nullptr;
HMODULE g_gwca = nullptr;
std::atomic<Phase> g_phase{Phase::Idle};
std::atomic<bool> g_unload_requested{false};
std::atomic<bool> g_render_done{false};

ModuleManager g_modules;
TopBar g_bar;
SettingsWindow g_settings;
bool g_bar_open = false;
float g_applied_scale = 0.0f;

HWND g_hwnd = nullptr;
WNDPROC g_old_wndproc = nullptr;
bool g_right_mouse_down = false;

GW::HookEntry g_game_thread_entry;
std::chrono::steady_clock::time_point g_last_update{};

struct Hotkey {
    std::string source;
    UINT vk = 0;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
} g_hotkey;

sdk::HostApi g_host{};

// --- Host API (what modules and plugins may call) ----------------------------

void* ImGuiAlloc(size_t size, void*)
{
    return malloc(size);
}

void ImGuiFree(void* ptr, void*)
{
    free(ptr);
}

void HostLog(sdk::LogLevel level, const char* module_id, const char* message)
{
    const auto text = std::format("[{}] {}", module_id ? module_id : "?", message ? message : "");
    switch (level) {
    case sdk::LogLevel::Error: log::Write(log::Level::Error, text); break;
    case sdk::LogLevel::Warn: log::Write(log::Level::Warn, text); break;
    case sdk::LogLevel::Debug: log::Write(log::Level::Debug, text); break;
    case sdk::LogLevel::Info: log::Write(log::Level::Info, text); break;
    }
}

void HostToast(sdk::LogLevel level, const char* message)
{
    toasts::Push(level, message ? message : "");
}

bool HostGameplayAllowed()
{
    return game::GameplayAllowed();
}

void* HostGameWindow()
{
    return g_hwnd;
}

float HostUiScale()
{
    return g_modules.GetProfile().ui_scale;
}

void HostRequestSave(const char* module_id)
{
    if (module_id) g_modules.RequestSave(module_id);
}

bool HostLayoutMode()
{
    return g_bar_open;
}

void FillHostApi()
{
    const auto& fonts = ui::GetFonts();
    g_host = sdk::HostApi{
        .abi_version = sdk::kAbiVersion,
        .struct_size = sizeof(sdk::HostApi),
        .imgui_context = ImGui::GetCurrentContext(),
        .imgui_alloc = ImGuiAlloc,
        .imgui_free = ImGuiFree,
        .imgui_alloc_user_data = nullptr,
        .imgui_version = IMGUI_VERSION,
        .font_regular = fonts.regular,
        .font_bold = fonts.bold,
        .log = HostLog,
        .toast = HostToast,
        .gameplay_allowed = HostGameplayAllowed,
        .game_window = HostGameWindow,
        .ui_scale = HostUiScale,
        .request_save = HostRequestSave,
        .layout_mode = HostLayoutMode,
    };
    sdk::g_host = &g_host;
}

// --- Hotkey --------------------------------------------------------------------

void RefreshHotkey()
{
    const auto& text = g_modules.GetProfile().bar_hotkey;
    if (text == g_hotkey.source) return;
    Hotkey hk{.source = text};
    const auto parsed = keys::Parse(text);
    for (const auto& k : parsed.keys) {
        if (k.vk == VK_LCONTROL || k.vk == VK_RCONTROL) hk.ctrl = true;
        else if (k.vk == VK_LSHIFT || k.vk == VK_RSHIFT) hk.shift = true;
        else if (k.vk == VK_LMENU || k.vk == VK_RMENU) hk.alt = true;
        else if (!k.modifier) hk.vk = k.vk ? k.vk : MapVirtualKeyW(k.scan | (k.extended ? 0xE000u : 0u), MAPVK_VSC_TO_VK_EX);
    }
    if (!parsed.valid() || hk.vk == 0) {
        log::Warn("bar hotkey \"{}\" is invalid, using Strg+F12", text);
        hk.vk = VK_F12;
        hk.ctrl = true;
    }
    g_hotkey = hk;
}

bool HotkeyPressed(WPARAM vk)
{
    if (g_hotkey.vk == 0 || vk != g_hotkey.vk) return false;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    const bool alt = GetKeyState(VK_MENU) < 0;
    return ctrl == g_hotkey.ctrl && shift == g_hotkey.shift && alt == g_hotkey.alt;
}

// --- Window procedure ----------------------------------------------------------

// Diagnostics: who takes the focus when the game minimizes itself (alt-tab, map change).
std::string ProcessName(DWORD pid)
{
    std::string name = std::format("pid {}", pid);
    if (const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH]{};
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &size)) {
            const std::wstring_view full(path, size);
            const auto slash = full.find_last_of(L"\\/");
            name += " " + text::Narrow(slash == std::wstring_view::npos ? full : full.substr(slash + 1));
        }
        CloseHandle(p);
    }
    return name;
}

std::string DescribeWindow(HWND w)
{
    if (!w) return "none";
    wchar_t cls[128]{}, title[128]{};
    GetClassNameW(w, cls, 128);
    GetWindowTextW(w, title, 128);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return std::format("class '{}' title '{}' {}", text::Narrow(cls), text::Narrow(title), ProcessName(pid));
}

void LogWindowMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ACTIVATEAPP: {
        DWORD pid = 0;
        if (const HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(lparam))) {
            pid = GetProcessIdOfThread(t);
            CloseHandle(t);
        }
        log::Info("[window] WM_ACTIVATEAPP {} other app: {} foreground: {}", wparam ? "activated" : "deactivated", pid ? ProcessName(pid) : "-",
                  DescribeWindow(GetForegroundWindow()));
        break;
    }
    case WM_KILLFOCUS:
        log::Info("[window] WM_KILLFOCUS focus to: {}", DescribeWindow(reinterpret_cast<HWND>(wparam)));
        break;
    case WM_SIZE:
        if (wparam == SIZE_MINIMIZED || wparam == SIZE_RESTORED || wparam == SIZE_MAXIMIZED) {
            log::Info("[window] WM_SIZE {} {}x{} iconic={} foreground: {}",
                      wparam == SIZE_MINIMIZED ? "minimized" : wparam == SIZE_MAXIMIZED ? "maximized" : "restored", LOWORD(lparam), HIWORD(lparam),
                      IsIconic(hwnd) != FALSE, DescribeWindow(GetForegroundWindow()));
        }
        break;
    case WM_SYSCOMMAND:
        if ((wparam & 0xFFF0) == SC_MINIMIZE || (wparam & 0xFFF0) == SC_RESTORE) {
            log::Info("[window] WM_SYSCOMMAND {}", (wparam & 0xFFF0) == SC_MINIMIZE ? "SC_MINIMIZE" : "SC_RESTORE");
        }
        break;
    default:
        break;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    LogWindowMessage(hwnd, message, wparam, lparam);
    if (g_phase != Phase::Running || !overlay::Ready()) return CallWindowProcW(g_old_wndproc, hwnd, message, wparam, lparam);

    switch (message) {
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        if (!ImGui::GetIO().WantCaptureMouse) g_right_mouse_down = true;
        break;
    case WM_RBUTTONUP:
        // The release of a camera drag belongs to the game alone; ImGui never saw the press.
        if (g_right_mouse_down) {
            g_right_mouse_down = false;
            if (g_modules.WndProc(message, wparam, lparam)) return 0;
            return CallWindowProcW(g_old_wndproc, hwnd, message, wparam, lparam);
        }
        break;
    case WM_MOUSEMOVE:
        if (!(wparam & MK_RBUTTON)) g_right_mouse_down = false;  // release missed (e.g. alt-tab mid-drag)
        break;
    case WM_KILLFOCUS:
        g_right_mouse_down = false;
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        const bool repeat = (lparam & (1 << 30)) != 0;
        if (HotkeyPressed(wparam)) {
            if (!repeat) ToggleBar();
            return 0;
        }
        break;
    }
    default:
        break;
    }

    if (overlay::HandleMessage(hwnd, message, wparam, lparam, g_right_mouse_down)) return 0;
    if (g_modules.WndProc(message, wparam, lparam)) return 0;
    return CallWindowProcW(g_old_wndproc, hwnd, message, wparam, lparam);
}

void AttachWndProc()
{
    if (g_old_wndproc || !g_hwnd) return;
    g_old_wndproc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProc)));
}

void DetachWndProc()
{
    if (!g_old_wndproc) return;
    SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_old_wndproc));
    g_old_wndproc = nullptr;
}

// --- Render / game thread callbacks ----------------------------------------------

bool InitializeOnRenderThread(IDirect3DDevice9* device)
{
    g_hwnd = game::WindowHandle();
    if (!g_hwnd || !overlay::Initialize(device, g_hwnd, 1.0f)) {
        log::Error("could not initialize the overlay");
        return false;
    }
    FillHostApi();
    g_modules.Initialize(&g_host);
    g_applied_scale = 0.0f;
    RefreshHotkey();
    AttachWndProc();
    g_bar_open = g_modules.GetProfile().bar_open_on_start;
    g_phase = Phase::Running;
    toasts::Push(sdk::LogLevel::Info, TRF("GWR SAK {} loaded · {} opens the bar", kVersion, g_modules.GetProfile().bar_hotkey));
    log::Info("overlay running");
    return true;
}

void ShutdownOnRenderThread()
{
    g_phase = Phase::Stopping;
    DetachWndProc();
    g_modules.Shutdown();
    quest_route::Shutdown();
    map_files::Shutdown();
    world_renderer::Terminate();
    wiki_images::Shutdown();
    gw_dat::Shutdown();
    overlay::Shutdown();
    g_render_done = true;
}

bool DisplayStable()
{
    using Clock = std::chrono::steady_clock;
    static SIZE last{};
    static Clock::time_point changed{};
    const auto now = Clock::now();
    RECT rc{};
    if (!g_hwnd || IsIconic(g_hwnd) || !GetClientRect(g_hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) {
        changed = now;
        return false;
    }
    const SIZE size{rc.right, rc.bottom};
    if (size.cx != last.cx || size.cy != last.cy) {
        if (last.cx != 0) log::Info("[window] client size {}x{} -> {}x{}", last.cx, last.cy, size.cx, size.cy);
        last = size;
        changed = now;
    }
    return now - changed >= std::chrono::milliseconds(1500);
}

void __cdecl OnRender(IDirect3DDevice9* device)
{
    if (g_render_done) return;
    if (g_unload_requested) {
        ShutdownOnRenderThread();
        return;
    }
    if (!overlay::Ready() && !InitializeOnRenderThread(device)) {
        g_unload_requested = true;
        return;
    }

    g_modules.Tick();
    RefreshHotkey();
    const float scale = g_modules.GetProfile().ui_scale;
    if (scale != g_applied_scale) {
        overlay::ApplyScale(scale);
        g_applied_scale = scale;
    }

    // In-world overlays (danger rings, loot beacons, ...) were drawn under the HUD during the
    // frame; without the hook they are drawn here, still below the ImGui overlay.
    world_renderer::EndFrame(device);

    // While the game window is minimized or changing size (fullscreen mode switch after alt-tab, at
    // start-up, on map change) no ImGui frame runs: ImGui would clamp every window into the small
    // temporary client area and save those positions, and all windows end up in the top left corner.
    if (!DisplayStable()) return;

    overlay::BeginFrame();
    if (game::ShouldDrawOverlay()) {
        g_modules.Draw();
        g_settings.Draw(g_modules);
        // The bar is always drawn (also at the login screen and over the world map) so the hotkey
        // can show and hide it everywhere, and "show bar at game start" is visible right away.
        g_bar.Draw(g_modules, g_bar_open);
        toasts::Draw(g_bar.Height() + 8.0f);
    }
    overlay::EndFrame();
}

void __cdecl OnDeviceReset(IDirect3DDevice9*)
{
    RECT rc{};
    if (g_hwnd) GetClientRect(g_hwnd, &rc);
    log::Info("[window] device reset, client {}x{} iconic={}", rc.right, rc.bottom, g_hwnd && IsIconic(g_hwnd));
    overlay::OnDeviceReset();
}

void OnGameThread(GW::HookStatus*)
{
    if (g_phase != Phase::Running) return;
    const auto now = std::chrono::steady_clock::now();
    const float dt = g_last_update.time_since_epoch().count() == 0 ? 0.0f : std::chrono::duration<float>(now - g_last_update).count();
    g_last_update = now;
    g_modules.Update(dt);
    game_util::Tick();
    build_loader::Tick();
}

// --- Worker thread ----------------------------------------------------------------

bool LoadGwca()
{
    const auto path = paths::InstallDir(g_self) / kGwcaDllName;
    if (const HMODULE existing = GetModuleHandleW(kGwcaDllName)) {
        wchar_t loaded[MAX_PATH]{};
        GetModuleFileNameW(existing, loaded, MAX_PATH);
        if (_wcsicmp(loaded, path.c_str()) != 0) {
            log::Error("another gwca.dll is already loaded ({}); is GWToolbox running in this client?", text::Narrow(loaded));
            return false;
        }
    }
    g_gwca = LoadLibraryW(path.c_str());
    if (!g_gwca) log::Error("could not load {} (error {})", text::Narrow(path.wstring()), GetLastError());
    return g_gwca != nullptr;
}

void Fail(const wchar_t* message)
{
    MessageBoxW(nullptr, message, L"GWR SAK", MB_ICONWARNING | MB_OK | MB_TOPMOST);
}

// Writes the faulting address and a stack trace (module + offset) to the log, so a crash in the game can be located.
LONG CALLBACK CrashLogger(EXCEPTION_POINTERS* info)
{
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    static std::atomic<bool> logged{false};
    if (logged.exchange(true)) return EXCEPTION_CONTINUE_SEARCH;

    auto describe = [](const void* address) {
        HMODULE module = nullptr;
        wchar_t name[MAX_PATH]{};
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCWSTR>(address), &module) && GetModuleFileNameW(module, name, MAX_PATH)) {
            const std::wstring path = name;
            return std::format("{}+0x{:X}", text::Narrow(path.substr(path.find_last_of(L'\\') + 1)),
                               static_cast<size_t>(static_cast<const char*>(address) - reinterpret_cast<const char*>(module)));
        }
        return std::format("0x{:X}", reinterpret_cast<size_t>(address));
    };
    log::Error("CRASH: exception 0x{:08X} at {} (thread {})", code, describe(info->ExceptionRecord->ExceptionAddress), GetCurrentThreadId());
    if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
        log::Error("CRASH: {} address 0x{:X}", info->ExceptionRecord->ExceptionInformation[0] ? "write to" : "read of",
                   static_cast<size_t>(info->ExceptionRecord->ExceptionInformation[1]));
    }
    void* frames[32]{};
    const USHORT count = CaptureStackBackTrace(0, 32, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) log::Error("CRASH: #{} {}", i, describe(frames[i]));
    return EXCEPTION_CONTINUE_SEARCH;
}

DWORD WINAPI WorkerThread(LPVOID)
{
    log::Open(paths::LogFile(std::format("core-{}", GetCurrentProcessId()), g_self));
    log::Info("GWR SAK {} starting in process {}", kVersion, GetCurrentProcessId());
    g_phase = Phase::Starting;
    const PVOID crash_handler = AddVectoredExceptionHandler(1, CrashLogger);

    if (GetModuleHandleW(L"GWToolboxdll.dll")) {
        Fail(L"GWToolbox is already running in this Guild Wars client.\nGWR SAK and GWToolbox hook the same game functions; please use only one of them.");
    }
    else if (!LoadGwca()) {
        Fail(L"gwca.dll could not be loaded. Make sure it sits next to gwr_core.dll and is not blocked by your anti-virus.");
    }
    else if (!GW::Initialize()) {
        log::Error("GW::Initialize failed (game version not supported by this GWCA build?)");
        Fail(L"GWCA could not attach to this Guild Wars version. Update GWR SAK (third_party/gwca).");
    }
    else if (GW::Render::GetBackend() == GW::Render::Backend::GLES3) {
        log::Error("GLES3 renderer is not supported yet");
        Fail(L"Guild Wars runs with the OpenGL ES renderer. GWR SAK currently needs the DirectX 9 renderer.");
        GW::Terminate();
    }
    else {
        GW::Render::SetRenderCallback(OnRender);
        GW::Render::SetResetCallback(OnDeviceReset);
        GW::GameThread::RegisterGameThreadCallback(&g_game_thread_entry, OnGameThread);
        GW::EnableHooks();
        log::Info("GWCA ready, waiting for the first frame");

        while (!g_render_done) Sleep(50);
        // The game may still call back with decoded strings; our callback lives in this dll.
        for (int i = 0; i < 40 && game_text::Pending() > 0; ++i) Sleep(50);

        GW::GameThread::RemoveGameThreadCallback(&g_game_thread_entry);
        GW::Render::SetRenderCallback(nullptr);
        GW::Render::SetResetCallback(nullptr);
        GW::DisableHooks();
        while (GW::Hook::GetInHookCount() > 0) Sleep(16);
        Sleep(50);
        GW::Terminate();
    }

    if (crash_handler) RemoveVectoredExceptionHandler(crash_handler);
    g_phase = Phase::Stopped;
    log::Info("GWR SAK stopped");
    log::Close();
    if (g_gwca) FreeLibrary(g_gwca);
    FreeLibraryAndExitThread(g_self, 0);
}

}

void Start(HMODULE self)
{
    g_self = self;
    if (const HANDLE thread = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr)) CloseHandle(thread);
}

void RequestUnload()
{
    // Before the overlay is up the render callback may never run; there is nothing to tear down then.
    if (g_phase != Phase::Running) g_render_done = true;
    g_unload_requested = true;
}

ModuleManager& Modules()
{
    return g_modules;
}

void OpenSettings(std::string_view module_id)
{
    g_settings.Open(module_id);
}

void ToggleBar()
{
    SetBarOpen(!g_bar_open);
}

bool BarOpen()
{
    return g_bar_open;
}

void SetBarOpen(bool open)
{
    g_bar_open = open;
}

}
