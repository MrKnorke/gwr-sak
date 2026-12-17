#include "QuestRoute.h"

#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/MapContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Pathing.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/QuestMgr.h>

#include <imgui.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <unordered_map>

namespace gwr::core::quest_route {

// Planes the game currently blocks (closed gates and the like).
pathing::LayerSet BlockedLayers()
{
    pathing::LayerSet out;
    const auto* ctx = GW::GetMapContext();
    if (!ctx || !ctx->path) return out;
    size_t i = 0;
    for (const uint32_t b : ctx->path->blockedPlanes) {
        if (i >= out.size()) break;
        out.set(i++, b != 0);
    }
    return out;
}

namespace {

using Clock = std::chrono::steady_clock;

// GWToolbox recomputes after 5 gwinches of movement, at most ~30 times a second, and waits 10 s
// before retrying a marker it could not reach. A goal that moves more than 10 gwinches is new.
constexpr float kRecalcDistance = 5.0f;
constexpr auto kSearchInterval = std::chrono::milliseconds(50);
constexpr auto kFailedBackoff = std::chrono::seconds(10);
constexpr float kGoalMoved = 10.0f;

float Dist(pathing::Vec2 a, pathing::Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

// The current map's pathing planes as plain data for the worker thread.
pathing::MapData CopyPathingMap()
{
    pathing::MapData data;
    const auto* maps = GW::Map::GetPathingMap();
    if (!maps) return data;
    std::unordered_map<const GW::PathingTrapezoid*, int32_t> trap_index;
    std::unordered_map<const GW::Portal*, int32_t> portal_index;
    uint32_t layer = 0;
    for (const auto& plane : *maps) {
        for (uint32_t i = 0; i < plane.trapezoid_count; ++i) trap_index.emplace(&plane.trapezoids[i], static_cast<int32_t>(trap_index.size()));
        for (uint32_t i = 0; i < plane.portal_count; ++i) portal_index.emplace(&plane.portals[i], static_cast<int32_t>(portal_index.size()));
    }
    auto trap_of = [&](const GW::PathingTrapezoid* t) {
        const auto it = t ? trap_index.find(t) : trap_index.end();
        return it == trap_index.end() ? -1 : it->second;
    };
    data.traps.reserve(trap_index.size());
    data.portals.reserve(portal_index.size());
    for (const auto& plane : *maps) {
        auto portal_of = [&](uint16_t local) {
            if (local >= plane.portal_count || !plane.portals) return -1;
            const auto it = portal_index.find(&plane.portals[local]);
            return it == portal_index.end() ? -1 : it->second;
        };
        for (uint32_t i = 0; i < plane.trapezoid_count; ++i) {
            const auto& t = plane.trapezoids[i];
            pathing::Trapezoid out{t.XTL, t.XTR, t.YT, t.XBL, t.XBR, t.YB, layer};
            for (int k = 0; k < 4; ++k) out.adjacent[k] = trap_of(t.adjacent[k]);
            out.portal_left = portal_of(t.portal_left);
            out.portal_right = portal_of(t.portal_right);
            data.traps.push_back(out);
        }
        for (uint32_t i = 0; i < plane.portal_count; ++i) {
            const auto& p = plane.portals[i];
            pathing::PlanePortal out;
            if (p.pair) {
                const auto it = portal_index.find(p.pair);
                if (it != portal_index.end()) out.pair = it->second;
            }
            out.flags = p.flags;
            for (uint32_t k = 0; k < p.count && p.trapezoids; ++k) {
                const int32_t t = trap_of(p.trapezoids[k]);
                if (t >= 0) out.traps.push_back(t);
            }
            data.portals.push_back(std::move(out));
        }
        ++layer;
    }
    return data;
}

using GraphPtr = std::shared_ptr<const pathing::Graph>;

struct Service {
    Route route;
    int frame = -1;
    bool want_graph = false;  // easyQuest measures paths between quest markers

    GraphPtr graph;
    uint32_t graph_map = 0;
    std::future<GraphPtr> build;
    uint32_t build_map = 0;
    std::shared_ptr<std::atomic<bool>> cancel;

    std::future<pathing::Path> search;
    pathing::Vec2 search_from, search_goal;
    Clock::time_point search_started{};

    bool calculated = false;
    pathing::Vec2 calculated_from, calculated_goal;
    Clock::time_point failed_at{};
    bool failed = false;

    void Collect()
    {
        if (build.valid() && build.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                GraphPtr g = build.get();
                if (!cancel || !cancel->load()) {
                    graph = std::move(g);
                    graph_map = build_map;
                    calculated = false;
                    sdk::Log(sdk::LogLevel::Debug, "quest_route", "pathing graph for map {}: {} points, {} edges", graph_map,
                             graph->PointCount(), graph->EdgeCount());
                }
            }
            catch (const std::exception& e) {
                sdk::Log(sdk::LogLevel::Warn, "quest_route", "pathing graph failed: {}", e.what());
                graph = std::make_shared<const pathing::Graph>(pathing::MapData{});
                graph_map = build_map;
            }
        }
        if (search.valid() && search.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            pathing::Path path;
            try {
                path = search.get();
            }
            catch (const std::exception& e) {
                sdk::Log(sdk::LogLevel::Warn, "quest_route", "path search failed: {}", e.what());
            }
            if (route.has_goal && Dist(search_goal, route.goal) <= kGoalMoved) {
                calculated = true;
                calculated_from = search_from;
                calculated_goal = search_goal;
                failed = path.status != pathing::Status::Ok || path.points.size() < 2;
                if (failed) {
                    failed_at = Clock::now();
                    route.points.clear();
                    route.state = State::Failed;
                }
                else {
                    route.points = std::move(path.points);
                    route.state = State::Ready;
                }
            }
        }
    }

    void StartBuild(uint32_t map)
    {
        if (build.valid()) {
            if (build_map != map && cancel) cancel->store(true);
            return;  // a new build starts once this one is collected
        }
        auto data = CopyPathingMap();
        if (data.traps.empty()) return;
        cancel = std::make_shared<std::atomic<bool>>(false);
        build_map = map;
        build = std::async(std::launch::async, [data = std::move(data), cancel = cancel]() mutable -> GraphPtr {
            return std::make_shared<const pathing::Graph>(std::move(data), cancel.get());
        });
    }

    void Update()
    {
        Collect();
        const bool explorable = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable && GW::Map::GetIsMapLoaded();
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        if (!explorable) {
            if (graph) graph.reset();
            graph_map = 0;
            route = {};
            calculated = false;
            return;
        }
        if (want_graph && (!graph || graph_map != map)) StartBuild(map);
        route.has_goal = QuestMarker(&route.goal);
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!route.has_goal || !me || !std::isfinite(me->pos.x) || !std::isfinite(me->pos.y)) {
            route.points.clear();
            route.state = State::None;
            calculated = false;
            return;
        }
        if (!graph || graph_map != map) {
            route.points.clear();
            route.state = State::Building;
            calculated = false;
            StartBuild(map);
            return;
        }

        const pathing::Vec2 from{me->pos.x, me->pos.y};
        const bool goal_moved = !calculated || Dist(route.goal, calculated_goal) > kGoalMoved;
        if (goal_moved && route.state == State::Ready) route.points.clear(), route.state = State::Building;
        if (search.valid()) return;
        const auto now = Clock::now();
        if (now - search_started < kSearchInterval) return;
        if (failed && !goal_moved && now - failed_at < kFailedBackoff) return;
        if (!goal_moved && Dist(from, calculated_from) <= kRecalcDistance) return;

        search_from = from;
        search_goal = route.goal;
        search_started = now;
        search = std::async(std::launch::async, [g = graph, from, goal = route.goal, layer = me->pos.zplane, blocked = BlockedLayers()] {
            return g->Search(from, layer, goal, blocked);
        });
    }

    void Stop()
    {
        if (cancel) cancel->store(true);
        if (build.valid()) build.wait();
        if (search.valid()) search.wait();
        build = {};
        search = {};
        graph.reset();
        graph_map = 0;
        route = {};
        calculated = false;
    }
};

Service& S()
{
    static Service s;
    return s;
}

}

namespace {
Guide g_guide;
int g_guide_frame = -10;
}

void SetGuide(const Guide& guide)
{
    g_guide = guide;
    g_guide_frame = ImGui::GetFrameCount();
}

const Guide* CurrentGuide()
{
    return ImGui::GetFrameCount() - g_guide_frame <= 1 ? &g_guide : nullptr;
}

bool QuestMarker(pathing::Vec2* out)
{
    const Guide* g = CurrentGuide();
    if (g && g->has_game) {
        *out = g->game;
        return true;
    }
    const GW::Quest* q = GW::QuestMgr::GetActiveQuest();
    // The next stop lies on another map: the game's marker is then the exit on this map, so lead there first.
    const bool to_exit = g && g->has_world;
    if (!q || (!to_exit && q->map_to != GW::Map::GetMapID())) return false;
    if (g && !to_exit) return false;
    const float x = q->marker.x, y = q->marker.y;
    if (!std::isfinite(x) || !std::isfinite(y) || (x == 0 && y == 0) || std::abs(x) > 1e6f || std::abs(y) > 1e6f) return false;
    *out = {x, y};
    return true;
}

const Route& Get()
{
    auto& s = S();
    const int frame = ImGui::GetFrameCount();
    if (frame != s.frame) {
        s.frame = frame;
        s.Update();
    }
    return s.route;
}

std::shared_ptr<const pathing::Graph> CurrentGraph()
{
    auto& s = S();
    s.want_graph = true;
    Get();
    if (!s.graph || s.graph->Empty() || s.graph_map != static_cast<uint32_t>(GW::Map::GetMapID())) return nullptr;
    return s.graph;
}

void Shutdown()
{
    S().Stop();
}

}
