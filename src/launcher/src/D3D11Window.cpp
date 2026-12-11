#include "D3D11Window.h"

#include <dwmapi.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

namespace gwr::launcher {

namespace {
constexpr DWORD kDarkMode = 20;       // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kCaptionColor = 35;   // DWMWA_CAPTION_COLOR (Windows 11)
constexpr DWORD kCornerPreference = 33;
}

bool D3D11Window::Create(const wchar_t* title, int width, int height, const RECT* saved, bool maximized)
{
    wc_ = {sizeof(wc_), CS_CLASSDC, StaticWndProc, 0, 0, GetModuleHandleW(nullptr), nullptr, LoadCursorW(nullptr, IDC_ARROW),
           nullptr, nullptr, L"GWRSAKLauncher", nullptr};
    wc_.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    wc_.hIconSm = wc_.hIcon;
    RegisterClassExW(&wc_);

    const POINT origin{0, 0};
    const HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    dpi_scale_ = ImGui_ImplWin32_GetDpiScaleForMonitor(monitor);
    int w = static_cast<int>(static_cast<float>(width) * dpi_scale_);
    int h = static_cast<int>(static_cast<float>(height) * dpi_scale_);
    MONITORINFO mi{.cbSize = sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
    int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;

    // Restore the last rect only while its title bar area is still on a monitor, so an unplugged
    // screen never leaves the window off-screen. Created right there, it gets that monitor's DPI.
    if (saved && saved->right - saved->left >= 200 && saved->bottom - saved->top >= 150) {
        const RECT title_bar{saved->left, saved->top, saved->right, saved->top + 40};
        if (const HMONITOR target = MonitorFromRect(&title_bar, MONITOR_DEFAULTTONULL)) {
            dpi_scale_ = ImGui_ImplWin32_GetDpiScaleForMonitor(target);
            x = saved->left;
            y = saved->top;
            w = saved->right - saved->left;
            h = saved->bottom - saved->top;
        }
    }

    hwnd_ = CreateWindowExW(0, wc_.lpszClassName, title, WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, wc_.hInstance, this);
    if (!hwnd_) return false;

    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, kDarkMode, &dark, sizeof(dark));
    const COLORREF caption = RGB(0x12, 0x13, 0x17);
    DwmSetWindowAttribute(hwnd_, kCaptionColor, &caption, sizeof(caption));
    const DWORD round = 2;
    DwmSetWindowAttribute(hwnd_, kCornerPreference, &round, sizeof(round));

    if (!CreateDevice()) {
        Destroy();
        return false;
    }
    ShowWindow(hwnd_, maximized ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    UpdateWindow(hwnd_);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui_ImplWin32_Init(hwnd_);
    ImGui_ImplDX11_Init(device_, context_);
    dpi_scale_ = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd_);
    return true;
}

void D3D11Window::Destroy()
{
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    CleanupRenderTarget();
    if (swap_chain_) swap_chain_->Release();
    if (context_) context_->Release();
    if (device_) device_->Release();
    swap_chain_ = nullptr;
    context_ = nullptr;
    device_ = nullptr;
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    UnregisterClassW(wc_.lpszClassName, wc_.hInstance);
}

bool D3D11Window::PumpMessages()
{
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (msg.message == WM_QUIT) quit_ = true;
    }
    if (quit_) return false;
    if (minimized_) {
        // Nothing to draw: sleep until something happens (or 250 ms for process polling).
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
    }
    if (resize_w_ != 0 && resize_h_ != 0) {
        CleanupRenderTarget();
        swap_chain_->ResizeBuffers(0, resize_w_, resize_h_, DXGI_FORMAT_UNKNOWN, 0);
        resize_w_ = resize_h_ = 0;
        CreateRenderTarget();
    }
    return true;
}

void D3D11Window::BeginFrame()
{
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void D3D11Window::EndFrame(ImU32 clear_color)
{
    ImGui::Render();
    const ImVec4 c = ImGui::ColorConvertU32ToFloat4(clear_color);
    const float clear[4] = {c.x, c.y, c.z, c.w};
    context_->OMSetRenderTargets(1, &rtv_, nullptr);
    context_->ClearRenderTargetView(rtv_, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    swap_chain_->Present(1, 0);
}

bool D3D11Window::ConsumeDpiChanged()
{
    const bool changed = dpi_changed_;
    dpi_changed_ = false;
    return changed;
}

bool D3D11Window::CreateDevice()
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate = {60, 1};
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd_;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                               &swap_chain_, &device_, &level, &context_);
    if (hr == DXGI_ERROR_UNSUPPORTED) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                           &swap_chain_, &device_, &level, &context_);
    }
    if (FAILED(hr)) return false;
    CreateRenderTarget();
    return true;
}

void D3D11Window::CreateRenderTarget()
{
    ID3D11Texture2D* back = nullptr;
    swap_chain_->GetBuffer(0, IID_PPV_ARGS(&back));
    if (back) {
        device_->CreateRenderTargetView(back, nullptr, &rtv_);
        back->Release();
    }
}

void D3D11Window::CleanupRenderTarget()
{
    if (rtv_) rtv_->Release();
    rtv_ = nullptr;
}

LRESULT CALLBACK D3D11Window::StaticWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        static_cast<D3D11Window*>(cs->lpCreateParams)->hwnd_ = hwnd;
    }
    auto* self = reinterpret_cast<D3D11Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return TRUE;
    if (self) return self->WndProc(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT D3D11Window::WndProc(UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_SIZE:
        minimized_ = wparam == SIZE_MINIMIZED;
        if (!minimized_) {
            resize_w_ = LOWORD(lparam);
            resize_h_ = HIWORD(lparam);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize = {static_cast<LONG>(760 * dpi_scale_), static_cast<LONG>(520 * dpi_scale_)};
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_scale_ = static_cast<float>(HIWORD(wparam)) / 96.0f;
        dpi_changed_ = true;
        const auto* rect = reinterpret_cast<RECT*>(lparam);
        SetWindowPos(hwnd_, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wparam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wparam, lparam);
}

}
