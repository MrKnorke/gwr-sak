#include "MapFiles.h"

#include "GwDat.h"
#include "MapFile.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/MapMgr.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace gwr::core::map_files {

namespace {

constexpr float kGwinchesPerUnit = 96.0f;

struct Entry {
    State state = State::Missing;
    std::shared_ptr<const Map> map;
};

struct Job {
    uint32_t map_id;
    uint32_t file_id;
};

std::mutex g_mutex;
std::condition_variable g_wake;
std::unordered_map<uint32_t, Entry> g_entries;  // guarded by g_mutex
std::deque<Job> g_queue;                        // guarded by g_mutex
std::thread g_worker;
bool g_stop = false;  // guarded by g_mutex
size_t g_busy = 0;    // guarded by g_mutex

std::shared_ptr<const Map> Load(const Job& job)
{
    std::vector<uint8_t> bytes;
    map_file::Shape shape;
    if (!gw_dat::ReadFile(job.file_id, bytes, 1) || !map_file::Parse(bytes, &shape) || shape.traps.empty()) return nullptr;
    auto map = std::make_shared<Map>();
    map->file_id = job.file_id;
    map->min_x = shape.min_x;
    map->min_y = shape.min_y;
    map->max_x = shape.max_x;
    map->max_y = shape.max_y;
    map->trapezoids = shape.traps.size();
    map->fine = terrain::Build(shape.traps, 2 * kGwinchesPerUnit, true);
    map->coarse = terrain::Build(shape.traps, 6 * kGwinchesPerUnit, true);
    return map;
}

void Work()
{
    for (;;) {
        Job job{};
        {
            std::unique_lock lock(g_mutex);
            g_wake.wait(lock, [] { return g_stop || !g_queue.empty(); });
            if (g_stop) return;
            job = g_queue.front();
            g_queue.pop_front();
            ++g_busy;
        }
        auto map = Load(job);
        std::scoped_lock lock(g_mutex);
        --g_busy;
        auto& e = g_entries[job.map_id];
        e.state = map ? State::Ready : State::Failed;
        e.map = std::move(map);
    }
}

// Several map ids share one file (an outpost and its explorable area, mission variants): their
// pathing is the same, so the file is read once.
uint32_t FileId(uint32_t map_id)
{
    const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map_id));
    return info ? info->file_id : 0;
}

}

std::shared_ptr<const Map> Get(uint32_t map_id)
{
    if (!map_id) return nullptr;
    std::scoped_lock lock(g_mutex);
    auto& e = g_entries[map_id];
    if (e.state == State::Ready) return e.map;
    if (e.state != State::Missing || g_stop) return nullptr;
    const uint32_t file_id = FileId(map_id);
    if (!file_id) {
        e.state = State::Failed;
        return nullptr;
    }
    // Another map id with the same file already read: share it.
    for (const auto& [id, other] : g_entries) {
        if (other.state == State::Ready && other.map && other.map->file_id == file_id) {
            e.state = State::Ready;
            e.map = other.map;
            return e.map;
        }
    }
    e.state = State::Loading;
    g_queue.push_back({map_id, file_id});
    if (!g_worker.joinable()) g_worker = std::thread(Work);
    g_wake.notify_one();
    return nullptr;
}

State GetState(uint32_t map_id)
{
    std::scoped_lock lock(g_mutex);
    const auto it = g_entries.find(map_id);
    return it == g_entries.end() ? State::Missing : it->second.state;
}

size_t Pending()
{
    std::scoped_lock lock(g_mutex);
    return g_queue.size() + g_busy;
}

void Shutdown()
{
    {
        std::scoped_lock lock(g_mutex);
        g_stop = true;
        g_queue.clear();
    }
    g_wake.notify_all();
    if (g_worker.joinable()) g_worker.join();
    std::scoped_lock lock(g_mutex);
    g_entries.clear();
    g_stop = false;
}

}
