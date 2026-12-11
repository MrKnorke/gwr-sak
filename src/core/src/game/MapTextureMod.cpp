#include "MapTextureMod.h"

#include "TextureHook.h"

#include <gwr/Log.h>

#include <GWCA/Managers/RenderMgr.h>

#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gwr::map_texmod {

namespace {

using Microsoft::WRL::ComPtr;

struct TileData {
    uint32_t hash;
    const unsigned char* png;
    size_t size;
};

#include "RealmOfTormentTiles.inc"

constexpr int kTileCount = static_cast<int>(sizeof(kTiles) / sizeof(kTiles[0]));
constexpr UINT kTileSize = 512;  // both tiles are 512x512, which is also the cheap filter for candidates
// Verdict kept on the game's own texture object (freed with it, so a reused pointer starts clean).
constexpr GUID kVerdict = {0x6b1d2c43, 0x9a50, 0x4f0e, {0x8c, 0x27, 0xe1, 0x5d, 0x3a, 0x90, 0x71, 0xb4}};

const char kOwner = 0;
std::atomic<bool> g_on{false};
bool g_subscribed = false;
IDirect3DTexture9* g_replacement[kTileCount > 0 ? kTileCount : 1] = {};  // render thread
bool g_decoded[kTileCount > 0 ? kTileCount : 1] = {};

// PNG to a managed A8R8G8B8 texture through WIC.
IDirect3DTexture9* Load(IDirect3DDevice9* device, const TileData& tile)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // RPC_E_CHANGED_MODE: COM is already up in another mode
    IDirect3DTexture9* result = nullptr;
    {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapSource> converted;
        UINT w = 0, h = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(tile.png), static_cast<DWORD>(tile.size))) &&
            SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &converted)) && SUCCEEDED(converted->GetSize(&w, &h)) && w == kTileSize &&
            h == kTileSize) {
            std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
            IDirect3DTexture9* tex = nullptr;
            if (SUCCEEDED(converted->CopyPixels(nullptr, w * 4, static_cast<UINT>(bgra.size()), bgra.data())) &&
                device->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr) == D3D_OK) {
                D3DLOCKED_RECT rect{};
                if (SUCCEEDED(tex->LockRect(0, &rect, nullptr, 0))) {
                    for (UINT y = 0; y < h; ++y) memcpy(static_cast<uint8_t*>(rect.pBits) + static_cast<size_t>(y) * rect.Pitch, &bgra[static_cast<size_t>(y) * w * 4], static_cast<size_t>(w) * 4);
                    tex->UnlockRect(0);
                    result = tex;
                }
                else {
                    tex->Release();
                }
            }
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}

// Index into kTiles of the tile this texture is, -1 when it is none. Decided once per texture object.
int Classify(IDirect3DTexture9* tex)
{
    int verdict = -1;
    DWORD size = sizeof(verdict);
    if (SUCCEEDED(tex->GetPrivateData(kVerdict, &verdict, &size)) && size == sizeof(verdict)) return verdict;

    verdict = -1;
    D3DSURFACE_DESC desc{};
    texmod::Format format = texmod::Format::Unknown;
    const auto data = texhook::ReadLevel0(tex, desc, format);
    if (!data.empty()) {
        const uint32_t hash = texmod::Hash(data);
        for (int i = 0; i < kTileCount; ++i) {
            if (kTiles[i].hash == hash) verdict = i;
        }
    }
    tex->SetPrivateData(kVerdict, &verdict, sizeof(verdict), 0);
    return verdict;
}

void OnTexture(IDirect3DBaseTexture9*& base)
{
    if (!g_on.load(std::memory_order_relaxed) || base->GetType() != D3DRTYPE_TEXTURE) return;
    auto* tex = static_cast<IDirect3DTexture9*>(base);
    D3DSURFACE_DESC desc{};
    if (FAILED(tex->GetLevelDesc(0, &desc)) || desc.Width != kTileSize || desc.Height != kTileSize) return;
    const int index = Classify(tex);
    if (index < 0) return;
    if (!g_decoded[index]) {
        g_decoded[index] = true;  // a failed decode is not retried every frame
        IDirect3DDevice9* device = GW::Render::GetDevice();
        g_replacement[index] = device ? Load(device, kTiles[index]) : nullptr;
        if (!g_replacement[index]) gwr::log::Warn("realm of torment map: could not load tile 0x{:08X}", kTiles[index].hash);
    }
    if (g_replacement[index]) base = g_replacement[index];
}

}

bool SetEnabled(bool on)
{
    if (on && !g_subscribed) {
        if (!texhook::Subscribe(&kOwner, OnTexture)) return false;
        g_subscribed = true;
    }
    g_on = on;
    return true;
}

void Shutdown()
{
    g_on = false;
    if (g_subscribed) texhook::Unsubscribe(&kOwner);
    g_subscribed = false;
    // The hook is gone: nothing can reach the textures any more.
    for (int i = 0; i < kTileCount; ++i) {
        if (g_replacement[i]) g_replacement[i]->Release();
        g_replacement[i] = nullptr;
        g_decoded[i] = false;
    }
}

}
