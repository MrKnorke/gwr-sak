// Port of the overlay part of GWToolbox++ MissionMapWidget (MIT) for the game's mission map (U):
//  - agents and your compass range, click an agent to target it,
//  - walkable terrain: non-walkable parts shaded, the walkable area outlined,
//  - route lines: your own routes per map (right-click the map to lay them out) and a line
//    from you to the active quest marker.
#include "BuiltinModules.h"
#include "MissionRoutes.h"
#include "game/GameText.h"
#include "game/MapGeometry.h"
#include "game/QuestRoute.h"
#include "game/TerrainGrid.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/GameplayContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui_stdlib.h>

#include <Windows.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <future>
#include <string>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace missionmap_impl {

namespace mg = map_geometry;

using MissionRoutePoint = mission_routes::Point;
using MissionRoute = mission_routes::Route;

struct MissionMapSettings {
    bool show_agents = true;
    bool show_allies = true;
    bool show_range = true;
    bool click_to_target = true;
    float dot_size = 3.0f;
    bool show_terrain = true;
    uint32_t terrain_shade = IM_COL32(0, 0, 0, 90);
    uint32_t terrain_border = IM_COL32(220, 220, 220, 110);
    bool show_routes = true;
    bool route_labels = true;
    float route_thickness = 2.0f;
    bool quest_line = true;
    bool quest_pathfinding = true;
    uint32_t quest_line_color = IM_COL32(255, 210, 60, 200);
    std::vector<MissionRoute> routes;
};

constexpr size_t kNone = static_cast<size_t>(-1);
constexpr const char* kMenuId = "##mission_map_route";
constexpr ImU32 kRouteColors[] = {IM_COL32(80, 200, 255, 230), IM_COL32(255, 150, 50, 230), IM_COL32(230, 90, 230, 230),
                                  IM_COL32(130, 230, 80, 230), IM_COL32(255, 230, 80, 230)};

// Game coordinates -> screen. The mission map is always north-aligned, so this is a scale and
// an offset per axis (y is flipped: north is up on screen but +y in game coordinates).
struct Projection {
    float ax = 0, ox = 0, by = 0, oy = 0;
    [[nodiscard]] ImVec2 ToScreen(float gx, float gy) const { return ImVec2(ox + gx * ax, oy + gy * by); }
    [[nodiscard]] ImVec2 ToGame(ImVec2 s) const { return ImVec2((s.x - ox) / ax, (s.y - oy) / by); }
};

float Dist2(ImVec2 a, ImVec2 b)
{
    const float dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

using mg::DashedPolyline;

void ShadowText(ImDrawList* d, ImVec2 pos, ImU32 col, const char* text)
{
    d->AddText(ImVec2(pos.x + 1, pos.y + 1), IM_COL32(0, 0, 0, 220), text);
    d->AddText(pos, col, text);
}

class MissionMap final : public sdk::ModuleBase<MissionMapSettings> {
public:
    MissionMap() : ModuleBase("mission_map") {}

    void __cdecl Initialize() override { mission_routes::g_published = &settings_.routes; }

    void __cdecl Terminate() override
    {
        if (mission_routes::g_published == &settings_.routes) mission_routes::g_published = nullptr;
        if (terrain_job_.valid()) terrain_job_.wait();
    }

    void __cdecl Draw(bool* visible) override
    {
        map_visible_ = *visible && DrawOverlay();
        DrawMenu();
    }

    // Right-clicks never reach ImGui while the game might start a camera drag, so the route menu
    // is opened from here: a right-click on the mission map that doesn't move counts.
    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t lparam) override
    {
        const ImVec2 pos(static_cast<float>(GET_X_LPARAM(lparam)), static_cast<float>(GET_Y_LPARAM(lparam)));
        switch (message) {
        case WM_RBUTTONDOWN:
            rpress_ = pos;
            rpress_valid_ = map_visible_ && settings_.show_routes && Inside(pos);
            break;
        case WM_RBUTTONUP:
            if (rpress_valid_ && Inside(pos) && Dist2(pos, rpress_) < 25.0f) {
                menu_screen_ = rpress_;
                menu_ctrl_ = (wparam & MK_CONTROL) != 0;
                menu_request_ = true;
            }
            rpress_valid_ = false;
            break;
        default: break;
        }
        return false;
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = ImGui::Checkbox(TR("Show agents"), &s.show_agents);
        c |= ImGui::Checkbox(TR("Include allies and NPCs"), &s.show_allies);
        c |= ImGui::Checkbox(TR("Compass range around you"), &s.show_range);
        c |= ImGui::Checkbox(TR("Click an agent to target it"), &s.click_to_target);
        c |= ImGui::SliderFloat(TR("Dot size"), &s.dot_size, 1.5f, 8.0f, "%.1f");

        ImGui::SeparatorText(TR("Walkable terrain"));
        c |= ui::CheckboxHelp(TR("Show walkable terrain"), &s.show_terrain,
                              TR("Shades the parts of the map you cannot walk on and outlines the walkable area, "
                              "computed from the map's pathing data."));
        ImGui::BeginDisabled(!s.show_terrain);
        c |= ui::ColorEdit(TR("Non-walkable shading"), &s.terrain_shade);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Walkable outline"), &s.terrain_border);
        ImGui::EndDisabled();

        ImGui::SeparatorText(TR("Route lines"));
        c |= ImGui::Checkbox(TR("Show routes"), &s.show_routes);
        ImGui::BeginDisabled(!s.show_routes);
        c |= ImGui::Checkbox(TR("Route names at the start point"), &s.route_labels);
        c |= ImGui::SliderFloat(TR("Line thickness"), &s.route_thickness, 1.0f, 6.0f, "%.1f");
        ImGui::EndDisabled();
        c |= ImGui::Checkbox(TR("Line to the active quest marker"), &s.quest_line);
        ImGui::SameLine();
        c |= ui::ColorEdit("##questline", &s.quest_line_color);
        ImGui::BeginDisabled(!s.quest_line);
        c |= ui::CheckboxHelp(TR("Follow walkable terrain (path finding)"), &s.quest_pathfinding,
                              TR("The quest line takes the shortest walkable path around walls and cliffs instead of a "
                              "straight line, like GWToolbox. It follows you as you move; closed gates are avoided. "
                              "The first path on a large map takes a moment to compute."));
        ImGui::EndDisabled();
        ImGui::TextDisabled(TR("Right-click the mission map to start a route, add or delete waypoints.\n"
                            "Ctrl+right-click adds a waypoint to the active route right away."));
        c |= DrawRouteList();

        ImGui::Separator();
        ImGui::TextDisabled(TR("Open the mission map with U in an explorable area."));
        if (c) RequestSave();
    }

private:
    // Returns true while the mission map is open and the overlay was drawn.
    bool DrawOverlay()
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return false;
        const auto* ctx = GW::Map::GetMissionMapContext();
        const auto* gameplay = GW::GetGameplayContext();
        if (!ctx || !gameplay) return false;
        GW::UI::Frame* frame = GW::UI::GetFrameById(ctx->frame_id);
        if (!frame || !frame->IsVisible()) return false;
        GW::UI::Frame* root = GW::UI::GetRootFrame();
        const auto* vp = ImGui::GetMainViewport();
        const auto tl = frame->position.GetContentTopLeft(root);
        const auto br = frame->position.GetContentBottomRight(root);
        if (!std::isfinite(tl.x) || br.x <= tl.x) return false;
        min_ = ImVec2(tl.x + vp->Pos.x, tl.y + vp->Pos.y);
        max_ = ImVec2(br.x + vp->Pos.x, br.y + vp->Pos.y);
        const auto* me = GW::Agents::GetControlledCharacter();
        Projection p;
        if (!BuildProjection(*ctx, *gameplay, *frame, *root, me, &p)) return false;
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());

        if (menu_request_) {
            menu_request_ = false;
            OnRightClick(p, map);
        }

        auto* d = ImGui::GetBackgroundDrawList();
        d->PushClipRect(min_, max_, true);
        if (settings_.show_terrain) {
            UpdateTerrain(map);
            if (terrain_map_ == map && !terrain_.Empty()) DrawTerrain(d, p);
        }
        if (settings_.show_routes) DrawRoutes(d, p, map);
        if (settings_.quest_line && me) DrawQuestLine(d, p, *me);
        if (settings_.show_range && me) {
            d->AddCircle(p.ToScreen(me->pos.x, me->pos.y), GW::Constants::Range::Compass * p.ax, IM_COL32(255, 255, 255, 70), 96, 1.5f);
        }
        const uint32_t hovered = settings_.show_agents ? DrawAgents(d, p) : 0;
        d->PopClipRect();

        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (!Inside(mouse)) return true;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) press_ = mouse;
        if (hovered) {
            const auto& name = game_text::AgentName(hovered);
            if (!name.empty() && name != " ") ImGui::SetTooltip("%s", name.c_str());
        }
        if (settings_.click_to_target && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && Dist2(mouse, press_) < 25.0f) {
            GW::GameThread::Enqueue([hovered] { GW::Agents::ChangeTarget(hovered); });
        }
        return true;
    }

    // The world-map bounds of some maps don't line up with their game coordinates, so anchoring
    // every position through GamePosToWorldMap drifts off the game's own markers. Like GWToolbox,
    // anchor on the game's player marker (h003c->player_mission_map_pos) and place everything else
    // by its game-space offset from us (96 gwinches per world map unit).
    [[nodiscard]] bool BuildProjection(const GW::MissionMapContext& ctx, const GW::GameplayContext& gameplay, GW::UI::Frame& frame,
                                              GW::UI::Frame& root, const GW::AgentLiving* me, Projection* out)
    {
        constexpr float kGwinchesPerUnit = 96.0f;
        const auto scale = frame.position.GetViewportScale(&root);
        const float zoom = gameplay.mission_map_zoom;
        const GW::Vec2f pan = ctx.h003c ? ctx.h003c->mission_map_pan_offset : GW::Vec2f{0, 0};
        const bool anchored = ctx.h003c && me && GW::Agents::GetObservingId() == me->agent_id && std::isfinite(me->pos.x) && std::isfinite(me->pos.y);
        ImVec2 origin;  // world map position of game position (0, 0)
        if (anchored) {
            const GW::Vec2f a = ctx.h003c->player_mission_map_pos;
            origin = ImVec2(a.x - me->pos.x / kGwinchesPerUnit, a.y + me->pos.y / kGwinchesPerUnit);
        }
        else if (!mg::GamePosToWorldMap(0, 0, &origin)) {
            return false;
        }
        const float kx = scale.x * zoom, ky = scale.y * zoom;
        const ImVec2 center((min_.x + max_.x) / 2, (min_.y + max_.y) / 2);
        out->ax = kx / kGwinchesPerUnit;
        out->by = -ky / kGwinchesPerUnit;
        out->ox = (origin.x - pan.x) * kx + center.x;
        out->oy = (origin.y - pan.y) * ky + center.y;
        return std::isfinite(out->ax) && std::isfinite(out->by) && std::isfinite(out->ox) && std::isfinite(out->oy) && out->ax != 0 && out->by != 0;
    }

    [[nodiscard]] bool Inside(ImVec2 p) const { return p.x >= min_.x && p.y >= min_.y && p.x <= max_.x && p.y <= max_.y; }

    // --- Agents -------------------------------------------------------------------------------

    uint32_t DrawAgents(ImDrawList* d, const Projection& p) const
    {
        uint32_t hovered = 0;
        float best = 10.0f * 10.0f;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        for (const auto& a : mg::Agents()) {
            if (a.kind == mg::AgentKind::Item || a.kind == mg::AgentKind::Gadget || a.kind == mg::AgentKind::Dead) continue;
            if (!settings_.show_allies && (a.kind == mg::AgentKind::Ally || a.kind == mg::AgentKind::Npc || a.kind == mg::AgentKind::Spirit ||
                                           a.kind == mg::AgentKind::Minion)) continue;
            if (!std::isfinite(a.x) || !std::isfinite(a.y)) continue;
            const ImVec2 s = p.ToScreen(a.x, a.y);
            const float r = a.boss ? settings_.dot_size * 1.6f : settings_.dot_size;
            d->AddCircleFilled(s, r, mg::KindColor(a.kind));
            if (a.kind == mg::AgentKind::Target) d->AddCircle(s, r * 2, mg::KindColor(a.kind), 0, 1.5f);
            if (a.kind != mg::AgentKind::Self && Dist2(s, mouse) < best) {
                best = Dist2(s, mouse);
                hovered = a.agent_id;
            }
        }
        return hovered;
    }

    // --- Walkable terrain ---------------------------------------------------------------------

    // Rasterising a large map takes a moment, so it runs once per map on a worker thread.
    void UpdateTerrain(uint32_t map)
    {
        if (terrain_job_.valid()) {
            if (terrain_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            try {
                terrain_ = terrain_job_.get();
            }
            catch (const std::exception& e) {
                sdk::Log(sdk::LogLevel::Warn, id_, "walkable terrain failed: {}", e.what());
                terrain_ = {};
            }
            terrain_map_ = terrain_job_map_;
        }
        if (terrain_map_ == map) return;
        const auto& pathing = mg::PathingMap();
        if (pathing.empty()) return;
        std::vector<terrain::Trap> traps;
        traps.reserve(pathing.size());
        for (const auto& t : pathing) traps.push_back({t.xtl, t.xtr, t.yt, t.xbl, t.xbr, t.yb});
        terrain_job_map_ = map;
        terrain_job_ = std::async(std::launch::async, [traps = std::move(traps)] { return terrain::Build(traps); });
    }

    void DrawTerrain(ImDrawList* d, const Projection& p) const
    {
        const auto& g = terrain_;
        auto screen_rect = [&](float x0, float y0, float x1, float y1, ImVec2* lo, ImVec2* hi) {
            const ImVec2 a = p.ToScreen(x0, y0), b = p.ToScreen(x1, y1);
            *lo = ImVec2(std::clamp(std::min(a.x, b.x), min_.x, max_.x), std::clamp(std::min(a.y, b.y), min_.y, max_.y));
            *hi = ImVec2(std::clamp(std::max(a.x, b.x), min_.x, max_.x), std::clamp(std::max(a.y, b.y), min_.y, max_.y));
            return hi->x > lo->x && hi->y > lo->y;
        };
        auto fill = [&](ImVec2 lo, ImVec2 hi) {
            if (hi.x > lo.x && hi.y > lo.y) d->AddRectFilled(lo, hi, settings_.terrain_shade);
        };

        if ((settings_.terrain_shade & IM_COL32_A_MASK) != 0) {
            // Everything outside the grid is unwalkable too: the four bands around it.
            const ImVec2 a = p.ToScreen(g.min_x, g.min_y), b = p.ToScreen(g.max_x, g.max_y);
            const float l = std::clamp(std::min(a.x, b.x), min_.x, max_.x), r = std::clamp(std::max(a.x, b.x), min_.x, max_.x);
            const float t = std::clamp(std::min(a.y, b.y), min_.y, max_.y), btm = std::clamp(std::max(a.y, b.y), min_.y, max_.y);
            fill(min_, ImVec2(max_.x, t));
            fill(ImVec2(min_.x, btm), max_);
            fill(ImVec2(min_.x, t), ImVec2(l, btm));
            fill(ImVec2(r, t), ImVec2(max_.x, btm));
            ImVec2 lo, hi;
            for (const auto& box : g.blocked) {
                if (screen_rect(box.x0, box.y0, box.x1, box.y1, &lo, &hi)) d->AddRectFilled(lo, hi, settings_.terrain_shade);
            }
        }
        if ((settings_.terrain_border & IM_COL32_A_MASK) != 0) {
            for (const auto& e : g.edges) {
                const ImVec2 a = p.ToScreen(e.x0, e.y0), b = p.ToScreen(e.x1, e.y1);
                if (std::max(a.x, b.x) < min_.x || std::min(a.x, b.x) > max_.x || std::max(a.y, b.y) < min_.y || std::min(a.y, b.y) > max_.y) continue;
                d->AddLine(a, b, settings_.terrain_border, 1.0f);
            }
        }
    }

    // --- Route lines --------------------------------------------------------------------------

    void DrawRoutes(ImDrawList* d, const Projection& p, uint32_t map) const
    {
        const float th = settings_.route_thickness;
        std::vector<ImVec2> pts;
        for (size_t i = 0; i < settings_.routes.size(); ++i) {
            const auto& r = settings_.routes[i];
            if (!r.visible || r.map_id != map || r.points.empty()) continue;
            pts.clear();
            for (const auto& pt : r.points) pts.push_back(p.ToScreen(pt.x, pt.y));
            if (pts.size() >= 2) d->AddPolyline(pts.data(), static_cast<int>(pts.size()), r.color, th);
            const bool active = i == active_route_;
            for (size_t k = 0; k < pts.size(); ++k) {
                const float radius = k == 0 ? th + 3.0f : th + 1.5f;
                d->AddCircleFilled(pts[k], radius, r.color);
                if (active) d->AddCircle(pts[k], radius + 1.5f, IM_COL32(255, 255, 255, 200), 0, 1.0f);
            }
            if (settings_.route_labels && !r.name.empty()) ShadowText(d, ImVec2(pts[0].x + th + 6, pts[0].y - 7), r.color | IM_COL32_A_MASK, r.name.c_str());
        }
    }

    // Along the walkable path once it is known; a straight line while it is computed or if the
    // marker cannot be reached.
    void DrawQuestLine(ImDrawList* d, const Projection& p, const GW::AgentLiving& me) const
    {
        std::vector<ImVec2> pts{p.ToScreen(me.pos.x, me.pos.y)};
        if (settings_.quest_pathfinding) {
            const auto& route = quest_route::Get();
            if (!route.has_goal) return;
            if (route.state == quest_route::State::Ready) {
                for (size_t i = 1; i < route.points.size(); ++i) pts.push_back(p.ToScreen(route.points[i].x, route.points[i].y));
            }
            else {
                pts.push_back(p.ToScreen(route.goal.x, route.goal.y));
            }
        }
        else {
            pathing::Vec2 goal;
            if (!quest_route::QuestMarker(&goal)) return;
            pts.push_back(p.ToScreen(goal.x, goal.y));
        }
        DashedPolyline(d, pts, settings_.quest_line_color, 2.0f);
    }

    [[nodiscard]] bool ActiveOn(uint32_t map) const
    {
        return active_route_ < settings_.routes.size() && settings_.routes[active_route_].map_id == map;
    }

    void OnRightClick(const Projection& p, uint32_t map)
    {
        const ImVec2 g = p.ToGame(menu_screen_);
        menu_pos_ = {g.x, g.y};
        menu_map_ = map;
        menu_point_route_ = kNone;
        menu_point_ = kNone;
        float best = 9.0f * 9.0f;
        for (size_t i = 0; i < settings_.routes.size(); ++i) {
            const auto& r = settings_.routes[i];
            if (!r.visible || r.map_id != map) continue;
            for (size_t k = 0; k < r.points.size(); ++k) {
                const float dd = Dist2(p.ToScreen(r.points[k].x, r.points[k].y), menu_screen_);
                if (dd < best) {
                    best = dd;
                    menu_point_route_ = i;
                    menu_point_ = k;
                }
            }
        }
        if (menu_point_route_ != kNone) active_route_ = menu_point_route_;
        if (!ActiveOn(map)) active_route_ = kNone;
        if (menu_ctrl_ && menu_point_ == kNone) {
            if (active_route_ == kNone) StartRoute();
            else AddWaypoint();
            return;
        }
        ImGui::OpenPopup(kMenuId);
    }

    void DrawMenu()
    {
        if (!ImGui::BeginPopup(kMenuId)) return;
        if (!map_visible_ || menu_map_ != static_cast<uint32_t>(GW::Map::GetMapID())) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ImGui::TextDisabled(TR("Route"));
        // Each item re-checks the state: an earlier click in this frame may have removed a route.
        if (ActiveOn(menu_map_)) {
            const auto& r = settings_.routes[active_route_];
            if (ImGui::MenuItem(TRF("Add waypoint to {}", r.name).c_str())) AddWaypoint();
        }
        if (ImGui::MenuItem(TR("Start a new route here"))) StartRoute();
        if (menu_point_route_ < settings_.routes.size() && menu_point_ < settings_.routes[menu_point_route_].points.size()) {
            if (ImGui::MenuItem(TRF("Delete waypoint {}", menu_point_ + 1).c_str())) {
                auto& pts = settings_.routes[menu_point_route_].points;
                pts.erase(pts.begin() + static_cast<std::ptrdiff_t>(menu_point_));
                if (pts.empty()) DeleteRoute(menu_point_route_);
                menu_point_route_ = kNone;
                menu_point_ = kNone;
                RequestSave();
            }
        }
        if (ActiveOn(menu_map_)) {
            auto& r = settings_.routes[active_route_];
            if (ImGui::MenuItem(TR("Remove last waypoint"), nullptr, false, !r.points.empty())) {
                r.points.pop_back();
                if (r.points.empty()) DeleteRoute(active_route_);
                RequestSave();
            }
        }
        if (ActiveOn(menu_map_)) {
            ImGui::Separator();
            if (ImGui::MenuItem(TRF("Delete {}", settings_.routes[active_route_].name).c_str())) {
                DeleteRoute(active_route_);
                RequestSave();
            }
        }
        ImGui::EndPopup();
    }

    void StartRoute()
    {
        size_t on_map = 0;
        for (const auto& r : settings_.routes) on_map += r.map_id == menu_map_;
        MissionRoute r;
        r.name = std::format("Route {}", on_map + 1);
        r.map_id = menu_map_;
        r.color = kRouteColors[on_map % std::size(kRouteColors)];
        r.points.push_back(menu_pos_);
        settings_.routes.push_back(std::move(r));
        active_route_ = settings_.routes.size() - 1;
        RequestSave();
    }

    void AddWaypoint()
    {
        if (!ActiveOn(menu_map_)) return;
        settings_.routes[active_route_].points.push_back(menu_pos_);
        RequestSave();
    }

    void DeleteRoute(size_t i)
    {
        if (i >= settings_.routes.size()) return;
        settings_.routes.erase(settings_.routes.begin() + static_cast<std::ptrdiff_t>(i));
        if (active_route_ == i) active_route_ = kNone;
        else if (active_route_ != kNone && active_route_ > i) --active_route_;
        menu_point_route_ = kNone;
        menu_point_ = kNone;
    }

    // Every saved route: visibility, name, colour, map, delete. Routes of the current map first.
    bool DrawRouteList()
    {
        auto& routes = settings_.routes;
        if (routes.empty()) return false;
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        std::vector<size_t> order(routes.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return (routes[a].map_id == map) > (routes[b].map_id == map); });
        bool changed = false;
        size_t remove = kNone;
        for (const size_t i : order) {
            auto& r = routes[i];
            ImGui::PushID(static_cast<int>(i));
            changed |= ImGui::Checkbox("##visible", &r.visible);
            ImGui::SameLine();
            changed |= ui::ColorEdit("##color", &r.color);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(140 * sdk::Scale());
            changed |= ImGui::InputText("##name", &r.name);
            ImGui::SameLine();
            const auto& map_name = game_text::MapName(r.map_id);
            ImGui::TextDisabled(TR("%s, %zu waypoint%s%s"), map_name.empty() ? TR("unknown map") : map_name.c_str(), r.points.size(),
                                r.points.size() == 1 ? "" : "s", r.map_id == map ? TR(" (this map)") : "");
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Delete"))) remove = i;
            ImGui::PopID();
        }
        if (remove != kNone) {
            DeleteRoute(remove);
            changed = true;
        }
        return changed;
    }

    ImVec2 min_{}, max_{};
    ImVec2 press_{};
    bool map_visible_ = false;

    terrain::Grid terrain_;
    uint32_t terrain_map_ = 0;
    std::future<terrain::Grid> terrain_job_;
    uint32_t terrain_job_map_ = 0;

    size_t active_route_ = kNone;
    ImVec2 rpress_{};
    bool rpress_valid_ = false;
    bool menu_request_ = false;
    bool menu_ctrl_ = false;
    ImVec2 menu_screen_{};
    MissionRoutePoint menu_pos_{};
    uint32_t menu_map_ = 0;
    size_t menu_point_route_ = kNone;
    size_t menu_point_ = kNone;
};

}

sdk::IModule* CreateMissionMap()
{
    return new MissionMap();
}

}
