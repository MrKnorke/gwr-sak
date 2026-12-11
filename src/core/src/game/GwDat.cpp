#include "GwDat.h"

#include "gwdat/AtexReader.h"
#include "gwdat/xentax.h"

#include <gwr/Log.h>

#include <GWCA/Managers/RenderMgr.h>

#include <Windows.h>
#include <d3d9.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <gwr/I18n.h>

namespace gwr::core::gw_dat {

namespace {

// --- Archive ----------------------------------------------------------------------------------

#pragma pack(push, 1)
struct MainHeader {
    uint8_t id[4];
    int32_t header_size;
    int32_t sector_size;
    int32_t crc1;
    int64_t mft_offset;
    int32_t mft_size;
    int32_t flags;
};
struct MftHeader {
    uint8_t id[4];
    int32_t unk1, unk2, entry_count, unk4, unk5;
};
struct MftExpansion {
    int32_t file_number;
    int32_t file_offset;
};
// One 24-byte on-disk MFT slot.
struct MftEntry {
    int64_t offset;
    int32_t size;  // size on disk
    uint16_t a;    // non-zero: the payload is compressed
    uint8_t b;     // zero: empty/base slot without payload
    uint8_t c;     // stream number within its file
    int32_t id;    // slot of the file's next stream (0 = end)
    int32_t crc;
};
#pragma pack(pop)
static_assert(sizeof(MftEntry) == 24);

constexpr uint8_t kDatMagic[4] = {0x33, 0x41, 0x4e, 0x1a};  // "3ANa"
constexpr size_t kMaxView = 0x800000;                       // map at most 8 MB at a time

struct Archive {
    std::mutex mutex;
    bool loaded = false;
    bool warned = false;
    HANDLE mapping = nullptr;
    std::vector<MftEntry> slots;
    std::unordered_map<uint32_t, int> slot_of_file;
};
Archive g_dat;

// Reads through mapped views: the client's handle is bound to its I/O completion port, ReadFile on it would not work.
bool ReadAt(HANDLE mapping, int64_t offset, void* buffer, size_t count)
{
    static const DWORD granularity = [] {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return si.dwAllocationGranularity;
    }();
    auto* dst = static_cast<uint8_t*>(buffer);
    while (count > 0) {
        const int64_t base = offset - offset % granularity;
        const auto delta = static_cast<size_t>(offset - base);
        const size_t chunk = count < kMaxView ? count : kMaxView;
        void* view = MapViewOfFile(mapping, FILE_MAP_READ, static_cast<DWORD>(static_cast<uint64_t>(base) >> 32), static_cast<DWORD>(base & 0xFFFFFFFF), delta + chunk);
        if (!view) return false;
        std::memcpy(dst, static_cast<uint8_t*>(view) + delta, chunk);
        UnmapViewOfFile(view);
        dst += chunk;
        offset += static_cast<int64_t>(chunk);
        count -= chunk;
    }
    return true;
}

std::wstring HandlePath(HANDLE file)
{
    const DWORD needed = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!needed) return {};
    std::wstring path(needed, L'\0');
    const DWORD n = GetFinalPathNameByHandleW(file, path.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= needed) return {};
    path.resize(n);
    return path;
}

// Read-only mapping of the whole file if it starts with the archive magic.
HANDLE MapDat(HANDLE file)
{
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) return nullptr;
    void* head = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(kDatMagic));
    const bool is_dat = head && std::memcmp(head, kDatMagic, sizeof(kDatMagic)) == 0;
    if (head) UnmapViewOfFile(head);
    if (is_dat) return mapping;
    CloseHandle(mapping);
    return nullptr;
}

// This process's open handles (NtQuerySystemInformation / SystemExtendedHandleInformation).
struct HandleEntry {
    void* object;
    ULONG_PTR pid;
    ULONG_PTR handle;
    ULONG access;
    USHORT back_trace;
    USHORT type_index;
    ULONG attributes;
    ULONG reserved;
};
struct HandleTable {
    ULONG_PTR count;
    ULONG_PTR reserved;
    HandleEntry handles[1];
};
using NtQuerySystemInformation_t = LONG(__stdcall*)(ULONG, void*, ULONG, ULONG*);

std::vector<uint8_t> QueryHandles()
{
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto query = ntdll ? reinterpret_cast<NtQuerySystemInformation_t>(GetProcAddress(ntdll, "NtQuerySystemInformation")) : nullptr;
    if (!query) return {};
    std::vector<uint8_t> buffer(0x10000);
    for (int tries = 0; tries < 16; ++tries) {
        ULONG needed = 0;
        const LONG status = query(64, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
        if (static_cast<ULONG>(status) == 0xC0000004UL) {  // STATUS_INFO_LENGTH_MISMATCH
            buffer.resize(needed ? needed + 0x10000 : buffer.size() * 2);
            continue;
        }
        return status == 0 ? buffer : std::vector<uint8_t>{};
    }
    return {};
}

HANDLE FindDatMapping(int64_t* size)
{
    const auto snapshot = QueryHandles();
    if (snapshot.empty()) {
        if (!g_dat.warned) log::Warn("Gw.dat: could not list this process's handles (blocked by anti-virus?); game images stay unavailable");
        g_dat.warned = true;
        return nullptr;
    }
    const auto* table = reinterpret_cast<const HandleTable*>(snapshot.data());
    const ULONG_PTR pid = GetCurrentProcessId();
    for (ULONG_PTR i = 0; i < table->count; ++i) {
        const HandleEntry& e = table->handles[i];
        if (e.pid != pid) continue;
        const auto h = reinterpret_cast<HANDLE>(e.handle);
        if (GetFileType(h) != FILE_TYPE_DISK) continue;
        const auto path = HandlePath(h);
        if (!path.ends_with(L".dat") && !path.ends_with(L".snapshot")) continue;
        LARGE_INTEGER sz;
        if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 100LL * 1024 * 1024) continue;  // Gw.dat is far bigger; skips e.g. Steam overlay files
        if (const HANDLE mapping = MapDat(h)) {
            *size = sz.QuadPart;
            return mapping;
        }
    }
    return nullptr;
}

bool ParseIndex(HANDLE mapping, int64_t file_size)
{
    MainHeader head{};
    if (!ReadAt(mapping, 0, &head, sizeof(head)) || std::memcmp(head.id, kDatMagic, sizeof(kDatMagic)) != 0) return false;
    MftHeader mft{};
    if (!ReadAt(mapping, head.mft_offset, &mft, sizeof(mft)) || mft.entry_count <= 16 || file_size <= head.mft_offset) return false;
    const int64_t table_bytes = static_cast<int64_t>(mft.entry_count) * 24;
    const int64_t avail = file_size - head.mft_offset;
    const auto read_bytes = static_cast<size_t>(table_bytes < avail ? table_bytes : avail);
    if (read_bytes < 17 * 24) return false;
    g_dat.slots.resize(read_bytes / 24);
    if (!ReadAt(mapping, head.mft_offset, g_dat.slots.data(), g_dat.slots.size() * 24)) return false;

    // Slot 2 holds the file id -> base slot list (slot 0 is the header, 1..15 are reserved).
    const MftEntry& list = g_dat.slots[2];
    std::vector<MftExpansion> ids(static_cast<size_t>(list.size) / sizeof(MftExpansion));
    if (!ids.empty() && !ReadAt(mapping, list.offset, ids.data(), ids.size() * sizeof(MftExpansion))) return false;
    g_dat.slot_of_file.reserve(ids.size());
    for (const auto& e : ids) {
        if (e.file_offset >= 16 && static_cast<size_t>(e.file_offset) < g_dat.slots.size()) g_dat.slot_of_file[static_cast<uint32_t>(e.file_number)] = e.file_offset;
    }
    return !g_dat.slot_of_file.empty();
}

// Caller holds g_dat.mutex.
bool EnsureLoaded()
{
    if (g_dat.loaded) return true;
    int64_t size = 0;
    const HANDLE mapping = FindDatMapping(&size);
    if (!mapping) return false;
    if (!ParseIndex(mapping, size)) {
        CloseHandle(mapping);
        g_dat.slots.clear();
        g_dat.slot_of_file.clear();
        return false;
    }
    g_dat.mapping = mapping;
    g_dat.loaded = true;
    log::Info("Gw.dat mapped: {} files", g_dat.slot_of_file.size());
    return true;
}

enum class ReadResult { Ok, NotLoaded, Missing };

ReadResult Read(uint32_t file_id, std::vector<uint8_t>& out, uint32_t stream_id)
{
    out.clear();
    std::vector<uint8_t> input;
    bool compressed = false;
    {
        std::scoped_lock lock(g_dat.mutex);
        if (!EnsureLoaded()) return ReadResult::NotLoaded;
        const auto found = g_dat.slot_of_file.find(file_id);
        if (found == g_dat.slot_of_file.end()) return ReadResult::Missing;
        // A file's streams form a chain: `c` is the stream number, `id` the next slot.
        int idx = found->second;
        const MftEntry* e = nullptr;
        for (int guard = 0; guard < 256 && idx >= 16 && static_cast<size_t>(idx) < g_dat.slots.size(); ++guard) {
            const MftEntry& candidate = g_dat.slots[static_cast<size_t>(idx)];
            if (candidate.c == stream_id) {
                e = &candidate;
                break;
            }
            idx = candidate.id;
        }
        if (!e || !e->b || e->size <= 0) return ReadResult::Missing;
        input.resize(static_cast<size_t>(e->size));
        compressed = e->a != 0;
        if (!ReadAt(g_dat.mapping, e->offset, input.data(), input.size())) return ReadResult::Missing;
    }
    if (!compressed) {
        out = std::move(input);
        return ReadResult::Ok;
    }
    unsigned char* output = nullptr;
    int out_size = 0;
    UnpackGWDat(input.data(), static_cast<int>(input.size()), output, out_size);
    if (output) {
        if (out_size > 0) out.assign(output, output + out_size);
        delete[] output;
    }
    return out.empty() ? ReadResult::Missing : ReadResult::Ok;
}

// --- Textures ---------------------------------------------------------------------------------

using Clock = std::chrono::steady_clock;

// Texture keys: the file id, plus kItemIcon for an item's inventory icon.
constexpr uint64_t kItemIcon = 1ull << 32;

struct Decoded {
    uint64_t key = 0;
    ReadResult result = ReadResult::Missing;
    int width = 0, height = 0;
    std::vector<uint32_t> argb;  // D3DFMT_A8R8G8B8
};

struct Entry {
    enum class State { Idle, Queued, Ready, Failed } state = State::Idle;
    IDirect3DTexture9* texture = nullptr;
    Clock::time_point retry_at{};
};

std::unordered_map<uint64_t, Entry> g_textures;  // render thread

std::mutex g_queue_mutex;
std::condition_variable g_queue_cv;
std::deque<uint64_t> g_requests;
std::vector<Decoded> g_done;
bool g_stop = false;
std::thread g_worker;

// One stream of a file as pixels: an ATEX/ATTX image, or the one inlined in an ffna model file
// (chunk 0xFA3, how some item icons are stored).
ReadResult DecodeStream(uint32_t file_id, uint32_t stream_id, Decoded& d)
{
    std::vector<uint8_t> bytes;
    const ReadResult read = Read(file_id, bytes, stream_id);
    if (read != ReadResult::Ok) return read;
    uint8_t* image = bytes.data();
    size_t size = bytes.size();
    if (size >= 5 && std::memcmp(image, "ffna", 4) == 0) {
        uint8_t* inline_image = nullptr;
        size_t inline_size = 0;
        for (size_t offset = 5; offset + 8 <= size;) {
            uint32_t chunk_id = 0, chunk_size = 0;
            std::memcpy(&chunk_id, image + offset, 4);
            std::memcpy(&chunk_size, image + offset + 4, 4);
            if (offset + 8 + static_cast<uint64_t>(chunk_size) > size) break;
            if (chunk_id == 0xFA3) {
                inline_image = image + offset + 8;
                inline_size = chunk_size;
                break;
            }
            offset += 8 + static_cast<size_t>(chunk_size);
        }
        image = inline_image;
        size = inline_size;
    }
    if (!image || size < 4 || (std::memcmp(image, "ATEX", 4) != 0 && std::memcmp(image, "ATTX", 4) != 0)) return ReadResult::Missing;
    const DatTexture tex = ProcessImageFile(image, static_cast<int>(size));
    if (tex.width <= 0 || tex.height <= 0 || tex.rgba_data.size() < static_cast<size_t>(tex.width) * tex.height) return ReadResult::Missing;
    d.width = tex.width;
    d.height = tex.height;
    d.argb.resize(static_cast<size_t>(tex.width) * tex.height);
    for (size_t i = 0; i < d.argb.size(); ++i) d.argb[i] = tex.rgba_data[i].dw;  // already B8G8R8A8 in memory
    return ReadResult::Ok;
}

Decoded Decode(uint64_t key)
{
    Decoded d;
    d.key = key;
    const auto file_id = static_cast<uint32_t>(key);
    // Item icons live in stream 1; a few items keep theirs in stream 0 like any other image.
    if (key & kItemIcon) {
        d.result = DecodeStream(file_id, 1, d);
        if (d.result == ReadResult::Missing) d.result = DecodeStream(file_id, 0, d);
    }
    else {
        d.result = DecodeStream(file_id, 0, d);
    }
    return d;
}

void WorkerLoop()
{
    for (;;) {
        uint64_t key = 0;
        {
            std::unique_lock lock(g_queue_mutex);
            g_queue_cv.wait(lock, [] { return g_stop || !g_requests.empty(); });
            if (g_stop) return;
            key = g_requests.front();
            g_requests.pop_front();
        }
        Decoded d = Decode(key);
        std::scoped_lock lock(g_queue_mutex);
        g_done.push_back(std::move(d));
    }
}

IDirect3DTexture9* Upload(const Decoded& d)
{
    IDirect3DDevice9* device = GW::Render::GetDevice();
    if (!device) return nullptr;
    IDirect3DTexture9* tex = nullptr;
    // Managed pool: survives device resets without being recreated.
    if (device->CreateTexture(d.width, d.height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr) != D3D_OK) return nullptr;
    D3DLOCKED_RECT rect;
    if (tex->LockRect(0, &rect, nullptr, 0) != D3D_OK) {
        tex->Release();
        return nullptr;
    }
    for (int y = 0; y < d.height; ++y) {
        std::memcpy(static_cast<uint8_t*>(rect.pBits) + static_cast<size_t>(y) * rect.Pitch, &d.argb[static_cast<size_t>(y) * d.width], static_cast<size_t>(d.width) * 4);
    }
    tex->UnlockRect(0);
    return tex;
}

void CollectDone()
{
    std::vector<Decoded> done;
    {
        std::scoped_lock lock(g_queue_mutex);
        done.swap(g_done);
    }
    for (const auto& d : done) {
        Entry& e = g_textures[d.key];
        if (d.result == ReadResult::Ok) {
            e.texture = Upload(d);
            e.state = e.texture ? Entry::State::Ready : Entry::State::Failed;
        }
        else if (d.result == ReadResult::NotLoaded) {
            // Gw.dat not open yet (or handles unlistable): try again in a while instead of giving up.
            e.state = Entry::State::Idle;
            e.retry_at = Clock::now() + std::chrono::seconds(5);
        }
        else {
            e.state = Entry::State::Failed;
        }
    }
}

}

bool ReadFile(uint32_t file_id, std::vector<uint8_t>& out, uint32_t stream_id)
{
    return file_id && Read(file_id, out, stream_id) == ReadResult::Ok;
}

uint32_t FileHashToFileId(const wchar_t* h)
{
    if (!h) return 0;
    if (h[0] > 0xff && h[1] > 0xff && (h[2] == 0 || (h[2] > 0xff && h[3] == 0))) return (h[0] - 0xff00ffu) + static_cast<uint32_t>(h[1]) * 0xff00u;
    return 0;
}

static ImTextureID Request(uint64_t key)
{
    CollectDone();
    Entry& e = g_textures[key];
    if (e.state == Entry::State::Ready) return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(e.texture));
    if (e.state == Entry::State::Idle && Clock::now() >= e.retry_at) {
        e.state = Entry::State::Queued;
        std::scoped_lock lock(g_queue_mutex);
        if (g_stop) return ImTextureID{};
        if (!g_worker.joinable()) g_worker = std::thread(WorkerLoop);
        g_requests.push_back(key);
        g_queue_cv.notify_one();
    }
    return ImTextureID{};
}

ImTextureID Texture(uint32_t file_id)
{
    return file_id ? Request(file_id) : ImTextureID{};
}

ImTextureID ItemIcon(uint32_t model_file_id)
{
    return model_file_id ? Request(kItemIcon | model_file_id) : ImTextureID{};
}

void Shutdown()
{
    {
        std::scoped_lock lock(g_queue_mutex);
        g_stop = true;
        g_requests.clear();
    }
    g_queue_cv.notify_all();
    if (g_worker.joinable()) g_worker.join();
    g_done.clear();
    for (auto& [id, e] : g_textures) {
        if (e.texture) e.texture->Release();
    }
    g_textures.clear();
    std::scoped_lock lock(g_dat.mutex);
    if (g_dat.mapping) CloseHandle(g_dat.mapping);
    g_dat.mapping = nullptr;
    g_dat.loaded = false;
    g_dat.slots.clear();
    g_dat.slot_of_file.clear();
}

}
