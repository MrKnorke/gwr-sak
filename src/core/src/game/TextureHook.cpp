#include "TextureHook.h"

#include <gwr/Log.h>

#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Utilities/Hooker.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>

namespace gwr::texhook {

namespace {

constexpr int kSetTextureIndex = 65;  // IDirect3DDevice9 vtable slot

using SetTexture_pt = HRESULT(WINAPI*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);

struct Subscriber {
    const void* owner;
    Callback callback;
};

std::mutex g_mutex;
std::vector<Subscriber> g_subscribers;
SetTexture_pt g_set_texture = nullptr;      // hooked function
SetTexture_pt g_set_texture_ret = nullptr;  // trampoline

bool CopyRows(uint8_t* dst, const uint8_t* src, size_t rows, size_t row_bytes, size_t pitch)
{
    __try {
        for (size_t y = 0; y < rows; ++y) memcpy(dst + y * row_bytes, src + y * pitch, row_bytes);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

HRESULT WINAPI OnSetTexture(IDirect3DDevice9* device, DWORD stage, IDirect3DBaseTexture9* texture)
{
    GW::Hook::EnterHook();
    if (texture) {
        std::lock_guard lock(g_mutex);
        for (const auto& s : g_subscribers) s.callback(texture);
    }
    const HRESULT hr = g_set_texture_ret(device, stage, texture);
    GW::Hook::LeaveHook();
    return hr;
}

bool InstallHook()
{
    if (g_set_texture) return true;
    IDirect3DDevice9* device = GW::Render::GetDevice();
    if (!device) return false;
    auto** vtable = *reinterpret_cast<void***>(device);
    g_set_texture = reinterpret_cast<SetTexture_pt>(vtable[kSetTextureIndex]);
    if (GW::Hook::CreateHook(&g_set_texture, &OnSetTexture, &g_set_texture_ret) != 0) {
        g_set_texture = nullptr;
        log::Warn("texture hook: could not hook SetTexture");
        return false;
    }
    GW::Hook::EnableHooks(g_set_texture);
    return true;
}

// Called without g_mutex: removing a hook waits for calls inside it, and one of them may be waiting for the lock.
void RemoveHook(SetTexture_pt target)
{
    GW::Hook::DisableHooks(reinterpret_cast<void*>(target));
    GW::Hook::RemoveHook(reinterpret_cast<void*>(target));
}

}

bool Subscribe(const void* owner, Callback callback)
{
    {
        std::lock_guard lock(g_mutex);
        if (!InstallHook()) return false;
        g_subscribers.push_back({owner, std::move(callback)});
    }
    return true;
}

void Unsubscribe(const void* owner)
{
    SetTexture_pt target = nullptr;
    {
        std::lock_guard lock(g_mutex);
        std::erase_if(g_subscribers, [&](const Subscriber& s) { return s.owner == owner; });
        if (g_subscribers.empty()) target = std::exchange(g_set_texture, nullptr);
    }
    if (target) RemoveHook(target);
}

texmod::Format FromD3D(D3DFORMAT f)
{
    switch (f) {
    case D3DFMT_A8R8G8B8: return texmod::Format::A8R8G8B8;
    case D3DFMT_X8R8G8B8: return texmod::Format::X8R8G8B8;
    case D3DFMT_R5G6B5: return texmod::Format::R5G6B5;
    case D3DFMT_X1R5G5B5: return texmod::Format::X1R5G5B5;
    case D3DFMT_A1R5G5B5: return texmod::Format::A1R5G5B5;
    case D3DFMT_A4R4G4B4: return texmod::Format::A4R4G4B4;
    case D3DFMT_A8: return texmod::Format::A8;
    case D3DFMT_L8: return texmod::Format::L8;
    case D3DFMT_A8L8: return texmod::Format::A8L8;
    case D3DFMT_DXT1: return texmod::Format::DXT1;
    case D3DFMT_DXT3: return texmod::Format::DXT3;
    case D3DFMT_DXT5: return texmod::Format::DXT5;
    default: return texmod::Format::Unknown;
    }
}

std::string D3DFormatName(D3DFORMAT f)
{
    const auto v = static_cast<uint32_t>(f);
    if (v > 0xFF) {  // FOURCC
        std::string s;
        for (int i = 0; i < 4; ++i) {
            const char c = static_cast<char>((v >> (8 * i)) & 0xFF);
            s += (c >= 32 && c < 127) ? c : '?';
        }
        return s;
    }
    return "D3DFMT " + std::to_string(v);
}

std::string Unhashable(const D3DSURFACE_DESC& desc)
{
    if (desc.Usage & D3DUSAGE_RENDERTARGET) return "render target: drawn live by the game, texture mods cannot replace it";
    if (desc.Usage & D3DUSAGE_DEPTHSTENCIL) return "depth buffer";
    if (desc.Pool == D3DPOOL_DEFAULT && !(desc.Usage & D3DUSAGE_DYNAMIC)) return "static video-memory texture (not lockable)";
    if (FromD3D(desc.Format) == texmod::Format::Unknown) return "unsupported format " + D3DFormatName(desc.Format);
    return {};
}

std::vector<uint8_t> ReadLevel0(IDirect3DTexture9* tex, D3DSURFACE_DESC& desc, texmod::Format& format)
{
    std::vector<uint8_t> data;
    if (FAILED(tex->GetLevelDesc(0, &desc)) || !Unhashable(desc).empty()) return data;  // DYNAMIC DEFAULT textures are lockable
    format = FromD3D(desc.Format);
    const size_t size = texmod::LevelSize(format, desc.Width, desc.Height);
    if (!size) return data;
    D3DLOCKED_RECT rect{};
    if (FAILED(tex->LockRect(0, &rect, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK)) || !rect.pBits || rect.Pitch <= 0) return data;
    const size_t rows = texmod::IsBlockCompressed(format) ? (desc.Height + 3) / 4 : desc.Height;
    const size_t row_bytes = size / rows;
    if (row_bytes <= static_cast<size_t>(rect.Pitch)) {
        data.resize(size);
        if (!CopyRows(data.data(), static_cast<const uint8_t*>(rect.pBits), rows, row_bytes, static_cast<size_t>(rect.Pitch))) data.clear();
    }
    tex->UnlockRect(0);
    return data;
}

}
