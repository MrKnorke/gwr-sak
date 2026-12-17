#include "WikiImages.h"

#include "Http.h"

#include <gwr/Log.h>
#include <gwr/TextUtil.h>

#include <GWCA/Managers/RenderMgr.h>

#include <Windows.h>
#include <d3d9.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gwr::core::wiki_images {

namespace {

using Microsoft::WRL::ComPtr;

struct Entry {
    enum class State { Queued, Ready, Failed } state = State::Queued;
    IDirect3DTexture9* texture = nullptr;
    UINT width = 0, height = 0;
};

struct Decoded {
    std::string name;
    bool ok = false;
    UINT width = 0, height = 0;
    std::vector<uint8_t> bgra;
};

std::unordered_map<std::string, Entry> g_textures;  // render thread
std::mutex g_mutex;
std::condition_variable g_cv;
std::deque<std::string> g_requests;
std::vector<Decoded> g_done;
std::thread g_worker;
bool g_stop = false;

// PNG / JPEG / GIF bytes to 32 bit BGRA through WIC.
bool DecodeImage(IWICImagingFactory* wic, const std::string& bytes, Decoded& d)
{
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> converted;
    if (FAILED(wic->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())), static_cast<DWORD>(bytes.size())))) return false;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) return false;
    if (FAILED(decoder->GetFrame(0, &frame))) return false;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &converted))) return false;
    if (FAILED(converted->GetSize(&d.width, &d.height)) || !d.width || !d.height || d.width > 4096 || d.height > 4096) return false;
    d.bgra.resize(static_cast<size_t>(d.width) * d.height * 4);
    return SUCCEEDED(converted->CopyPixels(nullptr, d.width * 4, static_cast<UINT>(d.bgra.size()), d.bgra.data()));
}

void WorkerLoop()
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) log::Warn("wiki images: WIC is not available");
    for (;;) {
        std::string name;
        {
            std::unique_lock lock(g_mutex);
            g_cv.wait(lock, [] { return g_stop || !g_requests.empty(); });
            if (g_stop) break;
            name = std::move(g_requests.front());
            g_requests.pop_front();
        }
        Decoded d;
        d.name = name;
        // Special:FilePath redirects to the file itself.
        // A name that is a full URL (the Launcher's event pictures) is fetched as it is.
        const std::string url = name.starts_with("https://") ? name : "https://wiki.guildwars.com/wiki/Special:FilePath/" + http::UrlEncode(name, '_');
        const auto response = http::Get(text::Widen(url));
        d.ok = wic && response.ok && DecodeImage(wic.Get(), response.body, d);
        std::scoped_lock lock(g_mutex);
        g_done.push_back(std::move(d));
    }
    wic.Reset();
    if (SUCCEEDED(com)) CoUninitialize();
}

IDirect3DTexture9* Upload(const Decoded& d)
{
    IDirect3DDevice9* device = GW::Render::GetDevice();
    if (!device) return nullptr;
    IDirect3DTexture9* tex = nullptr;
    if (device->CreateTexture(d.width, d.height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr) != D3D_OK) return nullptr;
    D3DLOCKED_RECT rect;
    if (tex->LockRect(0, &rect, nullptr, 0) != D3D_OK) {
        tex->Release();
        return nullptr;
    }
    for (UINT y = 0; y < d.height; ++y) {
        std::memcpy(static_cast<uint8_t*>(rect.pBits) + static_cast<size_t>(y) * rect.Pitch, &d.bgra[static_cast<size_t>(y) * d.width * 4], static_cast<size_t>(d.width) * 4);
    }
    tex->UnlockRect(0);
    return tex;
}

void CollectDone()
{
    std::vector<Decoded> done;
    {
        std::scoped_lock lock(g_mutex);
        if (g_done.empty()) return;
        done.swap(g_done);
    }
    for (const auto& d : done) {
        Entry& e = g_textures[d.name];
        e.texture = d.ok ? Upload(d) : nullptr;
        e.width = d.width;
        e.height = d.height;
        e.state = e.texture ? Entry::State::Ready : Entry::State::Failed;
    }
}

}

ImTextureID Texture(const std::string& file_name)
{
    if (file_name.empty()) return ImTextureID{};
    CollectDone();
    if (const auto it = g_textures.find(file_name); it != g_textures.end()) {
        return it->second.state == Entry::State::Ready ? static_cast<ImTextureID>(reinterpret_cast<intptr_t>(it->second.texture)) : ImTextureID{};
    }
    g_textures.emplace(file_name, Entry{});
    {
        std::scoped_lock lock(g_mutex);
        if (g_stop) return ImTextureID{};
        g_requests.push_back(file_name);
        if (!g_worker.joinable()) g_worker = std::thread(WorkerLoop);
    }
    g_cv.notify_one();
    return ImTextureID{};
}

ImVec2 Size(const std::string& file_name)
{
    const auto it = g_textures.find(file_name);
    if (it == g_textures.end() || it->second.state != Entry::State::Ready) return {};
    return ImVec2(static_cast<float>(it->second.width), static_cast<float>(it->second.height));
}

bool Failed(const std::string& file_name)
{
    const auto it = g_textures.find(file_name);
    return it != g_textures.end() && it->second.state == Entry::State::Failed;
}

void Shutdown()
{
    {
        std::scoped_lock lock(g_mutex);
        g_stop = true;
        g_requests.clear();
    }
    g_cv.notify_all();
    if (g_worker.joinable()) g_worker.join();
    g_done.clear();
    for (auto& [name, e] : g_textures) {
        if (e.texture) e.texture->Release();
    }
    g_textures.clear();
}

}
