#include "WorldRenderer.h"

#include <gwr/Log.h>

#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Camera.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core::world_renderer {

namespace {

enum FrCacheEntryType : uint32_t {
    FRCACHE_GPU_RENDER = 0,
    FRCACHE_FRAME_CALLBACK = 1,
    FRCACHE_CLIENT_VIEWPORT = 2,
    FRCACHE_FRAME_VIEWPORT = 3,
};

struct FrCacheBufferEntry {
    FrCacheEntryType type;
    uint32_t index;
    uint32_t param;
};

struct FrameRenderContext {
    GW::Array<void*> render_frame_list;
    GW::Array<void*> frame_array;
    GW::Array<void*> cached_resource_ids;
    GW::Array<FrCacheBufferEntry> render_buffer;
};
static_assert(sizeof(FrameRenderContext) == 0x40);

using FrCacheRenderFn = void(__cdecl*)(uint32_t, uint32_t);
FrCacheRenderFn g_render_all = nullptr;
FrCacheRenderFn g_render_all_ret = nullptr;
FrameRenderContext* g_context = nullptr;
bool g_scanned = false;
bool g_hooked = false;
bool g_failed = false;
bool g_drawn_this_frame = false;

std::vector<DrawCallback> g_callbacks;
std::vector<Vertex> g_scratch;

void RunCallbacks(IDirect3DDevice9* device)
{
    // Copy: a callback may unregister itself (module unloaded from its own settings).
    const auto callbacks = g_callbacks;
    for (const auto cb : callbacks) cb(device);
}

// Splits GW's frame render buffer into world and HUD and draws the overlays in between.
void __cdecl OnRenderAll(uint32_t param_1, uint32_t param_2)
{
    GW::Hook::EnterHook();
    IDirect3DDevice9* device = GW::Render::GetDevice();
    if (g_callbacks.empty() || !g_context || !device || g_drawn_this_frame) {
        g_render_all_ret(param_1, param_2);
        GW::Hook::LeaveHook();
        return;
    }

    auto& buffer = g_context->render_buffer;
    uint32_t boundary = 0;
    bool stream_restart = false;
    uint32_t stream_expect = 0;
    for (uint32_t i = 0; i < buffer.size(); i++) {
        const auto& e = buffer[i];
        if (e.type != FRCACHE_GPU_RENDER) continue;
        if (boundary == 0) boundary = i + 1;
        else if (e.index != stream_expect) {
            stream_restart = true;
            break;
        }
        stream_expect = e.index + e.param;
    }

    // Only the main world-then-HUD pass is split; everything else passes through.
    if (boundary == 0 || boundary >= buffer.size()) {
        g_render_all_ret(param_1, param_2);
        GW::Hook::LeaveHook();
        return;
    }

    // Unusual layout: leave GW's call untouched and draw on top of the HUD for this frame.
    if (stream_restart) {
        g_render_all_ret(param_1, param_2);
        GW::Render::FlushCommandQueue();
        RunCallbacks(device);
        g_drawn_this_frame = true;
        GW::Hook::LeaveHook();
        return;
    }

    auto* const orig_buffer = buffer.m_buffer;
    const auto orig_size = buffer.m_size;

    buffer.m_size = boundary;  // 1) world
    g_render_all_ret(param_1, param_2);

    buffer.m_size = orig_size;  // 2) flush the world into the back/depth buffer, then our overlays
    GW::Render::FlushCommandQueue();
    RunCallbacks(device);
    g_drawn_this_frame = true;

    buffer.m_buffer = orig_buffer + boundary;  // 3) HUD on top
    buffer.m_size = orig_size - boundary;
    g_render_all_ret(param_1, param_2);

    buffer.m_buffer = orig_buffer;
    buffer.m_size = orig_size;
    GW::Hook::LeaveHook();
}

bool Scan()
{
    if (g_scanned) return g_render_all != nullptr;
    g_scanned = true;
    uintptr_t address = GW::Scanner::FindUseOfString("FrCache: ignored invalid client viewport rect (%0.6f,%0.6f,%0.6f,%0.6f)");
    address = address ? GW::Scanner::ToFunctionStart(address, 0xfff) : 0;
    if (!address) {
        log::Warn("world renderer: FrCache_RenderAll not found");
        return false;
    }
    const uintptr_t mov = GW::Scanner::FindInRange("\xa1????\x83", "x????x", 1, address, address + 0x10);
    if (!mov || !GW::Scanner::IsValidPtr(*reinterpret_cast<uintptr_t*>(mov))) {
        log::Warn("world renderer: FrCache render context not found");
        return false;
    }
    g_context = reinterpret_cast<FrameRenderContext*>(*reinterpret_cast<uintptr_t*>(mov) -
                                                      offsetof(FrameRenderContext, render_buffer.m_size));
    g_render_all = reinterpret_cast<FrCacheRenderFn>(address);
    return true;
}

void EnsureHook()
{
    if (g_hooked || g_failed) return;
    if (!Scan()) {
        g_failed = true;
        return;
    }
    if (GW::Hook::CreateHook(&g_render_all, &OnRenderAll, &g_render_all_ret) != 0) {
        log::Warn("world renderer: could not hook FrCache_RenderAll");
        g_failed = true;
        return;
    }
    GW::Hook::EnableHooks(g_render_all);
    g_hooked = true;
    log::Info("world renderer: drawing between world and HUD");
}

void RemoveHook()
{
    if (!g_hooked) return;
    GW::Hook::DisableHooks(g_render_all);
    GW::Hook::RemoveHook(g_render_all);
    g_hooked = false;
}

bool SetTransforms(IDirect3DDevice9* device)
{
    using namespace DirectX;
    const GW::Camera* cam = GW::CameraMgr::GetCamera();
    const auto width = GW::Render::GetViewportWidth();
    const auto height = GW::Render::GetViewportHeight();
    if (!cam || !width || !height) return false;
    const XMFLOAT3 eye = {cam->position.x, cam->position.y, cam->position.z};
    const XMFLOAT3 at = {cam->look_at_target.x, cam->look_at_target.y, cam->look_at_target.z};
    const XMFLOAT3 up = {0.f, 0.f, -1.f};  // GW's up is -z
    XMFLOAT4X4 view, proj, world;
    XMStoreFloat4x4(&view, XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&at), XMLoadFloat3(&up)));
    XMStoreFloat4x4(&proj, XMMatrixPerspectiveFovLH(GW::Render::GetFieldOfView(), static_cast<float>(width) / static_cast<float>(height), kZNear, kZFar));
    XMStoreFloat4x4(&world, XMMatrixIdentity());
    device->SetTransform(D3DTS_WORLD, reinterpret_cast<const D3DMATRIX*>(&world));
    device->SetTransform(D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(&view));
    device->SetTransform(D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(&proj));
    return true;
}

void SetStates(IDirect3DDevice9* device, bool occlude)
{
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    device->SetTexture(0, nullptr);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    // Fully specify the pipeline: GW's leftover state (alpha test, culling, fog, colour mask) would
    // otherwise discard the draw. The state block restores everything afterwards.
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE);
    if (occlude) {
        // Test against the scene so walls hide the overlay, but never write depth.
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    }
    else {
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    }
}

}  // namespace

void RegisterDraw(DrawCallback callback)
{
    if (callback && std::ranges::find(g_callbacks, callback) == g_callbacks.end()) g_callbacks.push_back(callback);
}

void UnregisterDraw(DrawCallback callback)
{
    std::erase(g_callbacks, callback);
}

bool IsActive()
{
    return g_hooked;
}

bool HasFailed()
{
    return g_failed;
}

void EndFrame(IDirect3DDevice9* device)
{
    if (!g_callbacks.empty()) {
        EnsureHook();
        // No world/HUD split happened this frame (hook unavailable): draw on top instead.
        if (!g_hooked && !g_drawn_this_frame && device) RunCallbacks(device);
    }
    g_drawn_this_frame = false;
}

bool WorldToScreen(float x, float y, float z, float& screen_x, float& screen_y)
{
    using namespace DirectX;
    const GW::Camera* cam = GW::CameraMgr::GetCamera();
    const auto width = GW::Render::GetViewportWidth();
    const auto height = GW::Render::GetViewportHeight();
    if (!cam || !width || !height) return false;
    const XMFLOAT3 eye = {cam->position.x, cam->position.y, cam->position.z};
    const XMFLOAT3 at = {cam->look_at_target.x, cam->look_at_target.y, cam->look_at_target.z};
    const XMFLOAT3 up = {0.f, 0.f, -1.f};
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const XMMATRIX view_proj = XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&at), XMLoadFloat3(&up)) *
                               XMMatrixPerspectiveFovLH(GW::Render::GetFieldOfView(), w / h, kZNear, kZFar);
    const XMVECTOR clip = XMVector4Transform(XMVectorSet(x, y, z, 1.f), view_proj);
    const float cw = XMVectorGetW(clip);
    if (cw <= 0.0001f) return false;
    screen_x = (XMVectorGetX(clip) / cw * 0.5f + 0.5f) * w;
    screen_y = (0.5f - XMVectorGetY(clip) / cw * 0.5f) * h;
    return true;
}

bool ScreenToWorld(float screen_x, float screen_y, float plane_z, float& x, float& y)
{
    using namespace DirectX;
    const GW::Camera* cam = GW::CameraMgr::GetCamera();
    const auto width = GW::Render::GetViewportWidth();
    const auto height = GW::Render::GetViewportHeight();
    if (!cam || !width || !height) return false;
    const XMFLOAT3 eye = {cam->position.x, cam->position.y, cam->position.z};
    const XMFLOAT3 at = {cam->look_at_target.x, cam->look_at_target.y, cam->look_at_target.z};
    const XMFLOAT3 up = {0.f, 0.f, -1.f};
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const XMMATRIX view = XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&at), XMLoadFloat3(&up));
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(GW::Render::GetFieldOfView(), w / h, kZNear, kZFar);
    const XMVECTOR p0 = XMVector3Unproject(XMVectorSet(screen_x, screen_y, 0.f, 1.f), 0.f, 0.f, w, h, 0.f, 1.f, proj, view, XMMatrixIdentity());
    const XMVECTOR p1 = XMVector3Unproject(XMVectorSet(screen_x, screen_y, 1.f, 1.f), 0.f, 0.f, w, h, 0.f, 1.f, proj, view, XMMatrixIdentity());
    const float z0 = XMVectorGetZ(p0), dz = XMVectorGetZ(p1) - z0;
    if (std::fabs(dz) < 1e-6f) return false;
    const float t = (plane_z - z0) / dz;
    if (t <= 0.f) return false;  // the plane is behind the camera (cursor above the horizon)
    x = XMVectorGetX(p0) + (XMVectorGetX(p1) - XMVectorGetX(p0)) * t;
    y = XMVectorGetY(p0) + (XMVectorGetY(p1) - XMVectorGetY(p0)) * t;
    return true;
}

uint32_t ToD3D(uint32_t c, float alpha)
{
    const auto a = static_cast<uint32_t>(std::clamp(static_cast<float>(c >> 24) * alpha, 0.f, 255.f));
    const uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

void DrawTriangles(IDirect3DDevice9* device, std::span<const Vertex> vertices, bool occlude, float max_distance,
                   float fog_factor, float alpha)
{
    if (!device || vertices.size() < 3) return;
    const GW::Camera* cam = GW::CameraMgr::GetCamera();
    if (!cam) return;

    // Distance fade and global alpha on the CPU (GWToolbox does this in its pixel shader).
    g_scratch.assign(vertices.begin(), vertices.end());
    const float fade_start = max_distance - max_distance * std::clamp(fog_factor, 0.f, 1.f);
    const float fade_len = std::max(1.f, max_distance - fade_start);
    const bool fade = max_distance < 1e8f;
    for (auto& v : g_scratch) {
        float f = alpha;
        if (fade) {
            const float dx = v.x - cam->look_at_target.x, dy = v.y - cam->look_at_target.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d >= max_distance) f = 0.f;
            else if (d > fade_start) f *= 1.f - (d - fade_start) / fade_len;
        }
        if (f < 1.f) {
            const auto a = static_cast<uint32_t>(static_cast<float>(v.color >> 24) * std::max(0.f, f));
            v.color = (v.color & 0x00FFFFFFu) | (a << 24);
        }
    }

    IDirect3DStateBlock9* state = nullptr;
    if (device->CreateStateBlock(D3DSBT_ALL, &state) != D3D_OK || !state) return;
    if (SetTransforms(device)) {
        SetStates(device, occlude);
        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(g_scratch.size() / 3), g_scratch.data(), sizeof(Vertex));
    }
    state->Apply();
    state->Release();
}

void Terminate()
{
    RemoveHook();
    g_callbacks.clear();
    g_scratch.clear();
    g_scratch.shrink_to_fit();
}

}
