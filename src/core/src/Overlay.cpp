#include "Overlay.h"

#include <gwr/Paths.h>
#include <gwr/ui/Theme.h>

#include <d3d9.h>
#include <windowsx.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

namespace gwr::core::overlay {

namespace {
bool g_ready = false;
std::string g_ini_path;

bool IsMouseMessage(UINT m)
{
    return m >= WM_MOUSEFIRST && m <= WM_MOUSELAST;
}

bool IsButtonUp(UINT m)
{
    return m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP || m == WM_XBUTTONUP;
}

// Which button a press or release message is about (0 left, 1 right, 2 middle, 3 x); -1 for anything else.
int ButtonIndex(UINT m)
{
    switch (m) {
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: return 0;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: return 1;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP: return 2;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP: return 3;
    default: return -1;
    }
}

// Windows already begun this frame when BeginHidden() ran: they stay as they are.
std::vector<ImGuiWindow*> g_begun_before;

// Per button: ImGui took the last press, so the game never saw it and must not see its release either.
bool g_swallowed_down[4] = {};

bool IsKeyboardMessage(UINT m)
{
    return (m >= WM_KEYFIRST && m <= WM_KEYLAST) || m == WM_CHAR || m == WM_SYSCHAR || m == WM_UNICHAR || m == WM_IME_CHAR;
}
}

bool Initialize(IDirect3DDevice9* device, HWND window, float scale)
{
    if (g_ready) return true;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    g_ini_path = (paths::SettingsDir() / L"imgui.ini").string();
    io.IniFilename = g_ini_path.c_str();
    io.MouseDrawCursor = false;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.ConfigNavCaptureKeyboard = false;
    io.ConfigWindowsMoveFromTitleBarOnly = true;

    if (!ImGui_ImplWin32_Init(window) || !ImGui_ImplDX9_Init(device)) {
        ImGui::DestroyContext();
        return false;
    }
    ui::LoadFonts(io);
    ui::ApplyStyle(scale, 0.92f);
    g_ready = true;
    return true;
}

void Shutdown()
{
    if (!g_ready) return;
    g_ready = false;
    ImGui_ImplDX9_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

bool Ready()
{
    return g_ready;
}

void BeginFrame()
{
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void EndFrame()
{
    ImGui::EndFrame();
    ImGui::Render();
    ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
}

void OnDeviceReset()
{
    if (g_ready) ImGui_ImplDX9_InvalidateDeviceObjects();
}

void ApplyScale(float scale)
{
    if (g_ready) ui::ApplyStyle(scale, 0.92f);
}

void BeginHidden()
{
    const ImGuiContext& g = *GImGui;
    g_begun_before.clear();
    for (ImGuiWindow* w : g.Windows) {
        if (w->LastFrameActive == g.FrameCount) g_begun_before.push_back(w);
    }
    // An empty clip rect: whatever lands on these lists is cut away by the renderer.
    ImGui::GetBackgroundDrawList()->PushClipRect(ImVec2(0, 0), ImVec2(0, 0));
    ImGui::GetForegroundDrawList()->PushClipRect(ImVec2(0, 0), ImVec2(0, 0));
}

void EndHidden()
{
    ImGui::GetForegroundDrawList()->PopClipRect();
    ImGui::GetBackgroundDrawList()->PopClipRect();
    const ImGuiContext& g = *GImGui;
    bool hid_focused = false;
    const ImGuiWindow* focused_root = g.NavWindow ? g.NavWindow->RootWindow : nullptr;
    for (ImGuiWindow* w : g.Windows) {
        // Hidden is set again by the window's next Begin; until then it keeps the window out of the draw
        // data, out of hover tests (next frame's mouse) and out of modal blocking.
        if (w->LastFrameActive == g.FrameCount && std::ranges::find(g_begun_before, w) == g_begun_before.end()) {
            w->Hidden = true;
            if (w == focused_root) hid_focused = true;
        }
    }
    // Only a window hidden here loses focus. A window of another module can be Hidden on its own: a popup that
    // just opened is hidden for its first frame while it measures itself, and FocusWindow(nullptr) would close it.
    if (hid_focused) ImGui::FocusWindow(nullptr);
}

// Feeds a mouse message to ImGui without going through its Win32 backend. The backend calls
// SetCapture/ReleaseCapture on every button press/release and TrackMouseEvent on every move. GW relies on
// owning the mouse capture for its own drags (moving items in the inventory/storage/merchant, dragging
// skills, left- and right-drag camera): ImGui's ReleaseCapture on the button-up message sends
// WM_CAPTURECHANGED to the game before it sees the release, and GW cancels the drag (the item snaps back).
// Without TrackMouseEvent the backend polls the cursor position every frame instead (MouseTrackedArea == 0).
void FeedMouse(ImGuiIO& io, UINT message, WPARAM wparam, LPARAM lparam)
{
    auto pos = [&] { io.AddMousePosEvent(static_cast<float>(GET_X_LPARAM(lparam)), static_cast<float>(GET_Y_LPARAM(lparam))); };
    auto xbutton = [&] { return GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? 3 : 4; };
    switch (message) {
    case WM_MOUSEMOVE: pos(); break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: pos(); io.AddMouseButtonEvent(0, true); break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: pos(); io.AddMouseButtonEvent(1, true); break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: pos(); io.AddMouseButtonEvent(2, true); break;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: pos(); io.AddMouseButtonEvent(xbutton(), true); break;
    case WM_LBUTTONUP: pos(); io.AddMouseButtonEvent(0, false); break;
    case WM_RBUTTONUP: pos(); io.AddMouseButtonEvent(1, false); break;
    case WM_MBUTTONUP: pos(); io.AddMouseButtonEvent(2, false); break;
    case WM_XBUTTONUP: pos(); io.AddMouseButtonEvent(xbutton(), false); break;
    case WM_MOUSEWHEEL: io.AddMouseWheelEvent(0.0f, static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA); break;
    case WM_MOUSEHWHEEL: io.AddMouseWheelEvent(-static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA, 0.0f); break;
    default: break;
    }
}

bool HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, bool game_owns_mouse)
{
    if (!g_ready) return false;
    auto& io = ImGui::GetIO();
    if (IsMouseMessage(message)) {
        // While the game drags the camera (right button held in the world) ImGui must not see the mouse at all.
        if (game_owns_mouse) return false;
        FeedMouse(io, message, wparam, lparam);
        if (message == WM_MOUSEMOVE) return false;
        // A release reaches the game unless ImGui took the press: a drag that started in the world ends there,
        // but the release of a click on an overlay window (its close button, say) must not land on the game,
        // where it would close the world map underneath.
        if (const int b = ButtonIndex(message); b >= 0) {
            if (IsButtonUp(message)) return std::exchange(g_swallowed_down[b], false);
            g_swallowed_down[b] = io.WantCaptureMouse;
        }
        return io.WantCaptureMouse;
    }
    // Non-client mouse and leave notifications belong to the game; the backend would start TrackMouseEvent.
    if (message == WM_NCMOUSEMOVE || message == WM_NCMOUSELEAVE || message == WM_MOUSELEAVE) return false;
    ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam);
    if (IsKeyboardMessage(message)) return io.WantTextInput;
    return false;
}

}
