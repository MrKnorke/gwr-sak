#pragma once

#include <Windows.h>

struct IDirect3DDevice9;

namespace gwr::core::overlay {

// Dear ImGui on top of Guild Wars' Direct3D 9 device.
bool Initialize(IDirect3DDevice9* device, HWND window, float scale);
void Shutdown();
[[nodiscard]] bool Ready();

void BeginFrame();
void EndFrame();
void OnDeviceReset();
void ApplyScale(float scale);

// Guild Wars draws its world map before ImGui, so no overlay window can lie under it. While it is open,
// everything a module draws between BeginHidden() and EndHidden() still runs (its logic, popups, state)
// but is neither shown nor hovered: its windows are hidden and its background/foreground draw-list
// shapes are clipped away. A hidden window that had keyboard focus loses it.
void BeginHidden();
void EndHidden();

// Forwards a window message to ImGui. Returns true when Guild Wars should not see it
// (the mouse is over an overlay window or a text field has keyboard focus).
// While the right mouse button rotates the camera, Guild Wars owns the mouse.
bool HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, bool game_owns_mouse);

}
