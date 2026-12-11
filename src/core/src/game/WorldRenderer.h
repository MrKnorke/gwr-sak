#pragma once

#include <d3d9.h>

#include <cstdint>
#include <span>

// Draws into the 3D game world between GW's world pass and its HUD, so overlays sit on the ground,
// are hidden behind walls and props, and stay under the game's own UI. Port of GWToolbox++
// GameWorldCompositor (MIT): FrCache_RenderAll is hooked and its render buffer split at the
// world/HUD boundary. Unlike GWToolbox this uses D3D9's fixed-function pipeline (no shaders);
// distance fading is done on the CPU. If the hook cannot be installed, overlays are drawn at the end
// of the frame instead (still depth-tested, but on top of the HUD).
namespace gwr::core::world_renderer {

using DrawCallback = void (*)(IDirect3DDevice9* device);

// Vertex for DrawTriangles: world position (GW up is -z) and a D3DCOLOR (0xAARRGGBB).
struct Vertex {
    float x, y, z;
    uint32_t color;
};

inline constexpr float kZNear = 46.875f;
inline constexpr float kZFar = 48000.f;

void RegisterDraw(DrawCallback callback);
void UnregisterDraw(DrawCallback callback);

[[nodiscard]] bool IsActive();   // hook installed, overlays are drawn under the HUD
[[nodiscard]] bool HasFailed();  // hook could not be installed; drawing falls back to end of frame

// Call once per frame from the render callback (after the frame was drawn). Installs the hook
// lazily, runs the fallback draw if the hook is unavailable, and resets the once-per-frame guard.
void EndFrame(IDirect3DDevice9* device);

// Draws a triangle list in world space. occlude = depth-test against the scene (never writes depth).
// Vertices whose distance to the camera focus exceeds max_distance are faded out over the last
// fog_factor share of that distance. alpha scales every vertex alpha.
void DrawTriangles(IDirect3DDevice9* device, std::span<const Vertex> vertices, bool occlude = true,
                   float max_distance = 1e9f, float fog_factor = 0.f, float alpha = 1.f);

// Projects a world position (GW up is -z) with the current game camera to game viewport pixels.
// False when there is no camera or the point is behind it.
[[nodiscard]] bool WorldToScreen(float x, float y, float z, float& screen_x, float& screen_y);

// Inverse of WorldToScreen: the world x/y where the ray under a game viewport pixel meets the
// horizontal plane at plane_z. False when there is no camera or the ray never reaches the plane.
[[nodiscard]] bool ScreenToWorld(float screen_x, float screen_y, float plane_z, float& x, float& y);

// ImU32 (0xAABBGGRR, ImGui) to D3DCOLOR (0xAARRGGBB), alpha scaled by `alpha`.
uint32_t ToD3D(uint32_t imgui_color, float alpha = 1.f);

void Terminate();

}
