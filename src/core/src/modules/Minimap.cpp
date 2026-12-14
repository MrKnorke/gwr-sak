// Minimap in the spirit of GWToolbox++ Minimap (MIT): walkable area, agents by type,
// range circles, the walkable path to the active quest marker, pings and drawings of the party
// (and your own, sent to the party), the quest marker and hero flags, area effects, your own
// markers and lines per map, rotation with the camera, mouse wheel zoom and click to target.
// It can stand in for the game's compass, which it then hides. Traders show as the same coloured
// badges as on the world map ("M", "Ru", ...), collectors as the world map's bags.
// Drawn with ImGui instead of GWToolbox's own Direct3D renderers.
#include "BuiltinModules.h"
#include "CollectorCard.h"
#include "CollectorLogic.h"
#include "MinimapCustom.h"
#include "TraderLogic.h"
#include "game/AoeEffects.h"
#include "game/CompassDrawings.h"
#include "game/GameText.h"
#include "game/MapGeometry.h"
#include "game/QuestRoute.h"
#include "game/WorldRenderer.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/PartyContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui_stdlib.h>

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace minimap_impl {

namespace mg = map_geometry;

using MinimapMarker = minimap_custom::Marker;
using MinimapLine = minimap_custom::Line;

struct MinimapSettings {
    float range = 2500.0f;  // gwinches from center to edge
    bool rotate_with_camera = true;
    bool show_pathing = true;
    bool show_ranges = true;
    bool quest_path = true;
    bool show_items = true;
    bool show_gadgets = false;
    bool show_traders = true;
    bool show_collectors = true;
    bool general_collectors = true;
    bool armor_collectors = true;
    bool click_to_target = true;
    float dot_size = 3.5f;
    uint32_t background = IM_COL32(10, 12, 16, 190);
    uint32_t pathing = IM_COL32(80, 86, 100, 150);
    uint32_t quest_path_color = IM_COL32(255, 210, 60, 200);

    bool show_map = true;               // false: only the game's compass (radar), no minimap of our own
    bool hide_compass = true;
    bool show_outpost_buttons = true;   // N/H and enter mission below the minimap or the compass
    int compass_buttons_side = 0;       // without the minimap: 0 below the compass disc, 1 above it
    float compass_buttons_offset = 0.0f;  // extra vertical shift in pixels, away from the disc
    bool show_hero_flag_buttons = true;   // without the minimap: flags for heroes 4-7 and "clear all" under the compass
    float hero_flag_buttons_x = 0.0f;     // fine-tuning of the second flag row, in pixels
    float hero_flag_buttons_y = 0.0f;

    bool show_pings = true;
    bool show_drawings = true;
    bool draw_for_party = true;
    uint32_t ping_color = IM_COL32(255, 60, 40, 220);
    uint32_t drawing_color = IM_COL32(255, 255, 255, 230);

    bool show_quest_marker = true;
    bool show_hero_flags = true;
    uint32_t quest_marker_color = IM_COL32(60, 235, 60, 255);
    uint32_t hero_flag_color = IM_COL32(255, 210, 60, 255);
    uint32_t all_flag_color = IM_COL32(255, 120, 40, 255);

    bool show_enemy_effects = true;
    bool show_ally_effects = false;
    uint32_t enemy_effect_color = IM_COL32(255, 60, 40, 200);
    uint32_t ally_effect_color = IM_COL32(80, 160, 255, 170);

    bool show_custom = true;
    std::vector<MinimapMarker> markers;
    std::vector<MinimapLine> lines;
};

ImU32 WithAlpha(ImU32 col, float factor)
{
    const auto a = static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(factor, 0.0f, 1.0f);
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
}

// The game's colours are 0xAARRGGBB; ImGui's are ABGR.
ImU32 FromArgb(uint32_t argb, ImU32 alpha_from)
{
    return IM_COL32((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, (alpha_from >> IM_COL32_A_SHIFT) & 0xFF);
}

void DrawStar(ImDrawList* d, ImVec2 c, float r, ImU32 col)
{
    ImVec2 pts[10];
    for (int i = 0; i < 10; ++i) {
        const float ang = -std::numbers::pi_v<float> / 2 + i * std::numbers::pi_v<float> / 5;
        const float rr = i % 2 == 0 ? r : r * 0.45f;
        pts[i] = ImVec2(c.x + std::cos(ang) * rr, c.y + std::sin(ang) * rr);
    }
    for (int i = 0; i < 10; ++i) d->AddTriangleFilled(c, pts[i], pts[(i + 1) % 10], col);
    d->AddPolyline(pts, 10, IM_COL32(0, 0, 0, 200), 1.0f, ImDrawFlags_Closed);
}

void DrawFlag(ImDrawList* d, ImVec2 s, float h, ImU32 col, const char* label)
{
    const ImVec2 top(s.x, s.y - h);
    d->AddLine(s, top, IM_COL32(20, 20, 20, 230), 2.0f);
    d->AddTriangleFilled(top, ImVec2(top.x + h * 0.7f, top.y + h * 0.22f), ImVec2(top.x, top.y + h * 0.45f), col);
    if (label && *label) d->AddText(ImVec2(top.x + h * 0.75f, top.y - 2), col, label);
}

class Minimap final : public sdk::ModuleBase<MinimapSettings> {
public:
    Minimap() : ModuleBase("minimap") {}

    void __cdecl Initialize() override
    {
        aoe_effects::Initialize();
        compass_drawings::Initialize();
        minimap_custom::g_markers = &settings_.markers;
        minimap_custom::g_lines = &settings_.lines;
    }

    void __cdecl Terminate() override
    {
        // The render thread is the game's main thread, like the game thread callbacks.
        want_compass_hidden_ = false;
        ApplyCompassVisibility();
        compass_drawings::Terminate();
        aoe_effects::Terminate();
        if (minimap_custom::g_markers == &settings_.markers) minimap_custom::g_markers = nullptr;
        if (minimap_custom::g_lines == &settings_.lines) minimap_custom::g_lines = nullptr;
    }

    void __cdecl Update(float) override
    {
        ApplyCompassVisibility();
    }

    void __cdecl Draw(bool* visible) override
    {
        want_compass_hidden_ = *visible && settings_.show_map && settings_.hide_compass;
        if (!*visible || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me) return;

        DrawFlagPlacement(me);

        if (!settings_.show_map) {
            // The game's compass stays; the buttons go below it instead.
            ImVec2 pos, size;
            if (CompassRect(&pos, &size)) {
                if (settings_.show_outpost_buttons) {
                    DrawOutpostButtons(pos, size, settings_.compass_buttons_side == 1, settings_.compass_buttons_offset);
                }
                if (settings_.show_hero_flag_buttons) DrawHeroFlagButtons(pos, size);
            }
            return;
        }

        const bool layout = sdk::LayoutMode();
        const auto* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - 330, vp->Pos.y + 60), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(300, 300), ImGuiCond_FirstUseEver);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, layout ? 1.0f : 0.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                       ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | (layout ? 0 : ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);
        ImVec2 win_pos, win_size;
        if (ImGui::Begin(TR("Minimap##gwr"), nullptr, flags)) DrawMap(me, layout);
        win_pos = ImGui::GetWindowPos();
        win_size = ImGui::GetWindowSize();
        ImGui::End();
        ImGui::PopStyleVar(2);
        if (settings_.show_outpost_buttons) DrawOutpostButtons(win_pos, win_size);
    }

    // Placement of a single hero flag after a click on one of the extra flag buttons: the next click on
    // the ground flags the hero there, right click / Esc cancels (like the game's own flag buttons).
    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t lparam) override
    {
        if (message == WM_LBUTTONUP && std::exchange(eat_left_up_, false)) return true;
        if (message == WM_RBUTTONUP && std::exchange(eat_right_up_, false)) return true;
        if (placing_hero_ == 0) return false;
        if (message == WM_KEYDOWN && wparam == VK_ESCAPE) {
            placing_hero_ = 0;
            return true;
        }
        if (message == WM_LBUTTONDOWN && !ImGui::GetIO().WantCaptureMouse) {
            place_click_ = true;
            place_click_pos_ = ImVec2(static_cast<float>(GET_X_LPARAM(lparam)), static_cast<float>(GET_Y_LPARAM(lparam)));
            eat_left_up_ = true;
            return true;
        }
        if (message == WM_RBUTTONDOWN && !ImGui::GetIO().WantCaptureMouse) {
            placing_hero_ = 0;
            eat_right_up_ = true;
            return true;
        }
        return false;
    }

    static bool PickGround(ImVec2 mouse, const GW::AgentLiving* me, float& x, float& y)
    {
        float z = me->z;
        for (int i = 0; i < 3; ++i) {
            if (!world_renderer::ScreenToWorld(mouse.x, mouse.y, z, x, y)) return false;
            const GW::GamePos probe(x, y, me->pos.zplane);
            const float alt = GW::Map::QueryAltitude(&probe, 5.f);
            if (std::isfinite(alt) && alt != 0.f) z = alt;
        }
        return true;
    }

    void DrawFlagPlacement(const GW::AgentLiving* me)
    {
        if (placing_hero_ == 0) return;
        if (!sdk::GameplayAllowed()) {
            placing_hero_ = 0;
            place_click_ = false;
            return;
        }
        const int hero = placing_hero_;
        const bool clicked = std::exchange(place_click_, false);
        const ImVec2 mouse = clicked ? place_click_pos_ : ImGui::GetIO().MousePos;
        float x = 0, y = 0;
        const bool on_ground = PickGround(mouse, me, x, y);
        if (clicked) {
            placing_hero_ = 0;
            if (on_ground) {
                const GW::GamePos pos(x, y, me->pos.zplane);
                GW::GameThread::Enqueue([hero, pos] { GW::PartyMgr::FlagHero(static_cast<uint32_t>(hero), pos); });
            }
            return;
        }
        if (on_ground) {
            float sx, sy;
            if (world_renderer::WorldToScreen(x, y, me->z, sx, sy)) {
                DrawFlag(ImGui::GetForegroundDrawList(), ImVec2(sx, sy), 26.0f * sdk::Scale(), IM_COL32(60, 220, 60, 255), std::format("{}", hero).c_str());
            }
        }
    }

    // Multiplies the RGB of `col` by `f` (alpha unchanged).
    static ImU32 Shade(ImU32 col, float f)
    {
        auto ch = [&](int shift) {
            const float v = static_cast<float>((col >> shift) & 0xFF) * f;
            return static_cast<ImU32>(std::clamp(v, 0.0f, 255.0f)) << shift;
        };
        return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | (col & IM_COL32_A_MASK);
    }

    // A flag button in the look of the game's own flag buttons (all, 1, 2, 3): a light pole with a dark
    // outline, a waving flag in `col` and `label` (a hero number or an X) bottom right of the pole.
    static bool FlagButton(const char* id, ImVec2 p, float size, ImU32 col, ImU32 text_col, const char* label, bool enabled)
    {
        ImGui::SetCursorScreenPos(p);
        ImGui::InvisibleButton(id, ImVec2(size, size));
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        const bool clicked = enabled && ImGui::IsItemClicked(ImGuiMouseButton_Left);
        ImDrawList* d = ImGui::GetWindowDrawList();
        const float a = enabled ? (hovered ? 1.0f : 0.92f) : 0.45f;
        const ImU32 outline = WithAlpha(IM_COL32(15, 15, 15, 255), a);
        const float pole_x = p.x + size * 0.24f;
        const float pole_top = p.y + size * 0.04f, pole_bot = p.y + size * 0.96f;

        // Waving flag: strips between a wavy top edge and a wavy bottom edge, shaded along the wave.
        constexpr int kSeg = 14;
        const float pi2 = 2.0f * std::numbers::pi_v<float>;
        ImVec2 top[kSeg + 1], bot[kSeg + 1];
        float shade[kSeg + 1];
        for (int i = 0; i <= kSeg; ++i) {
            const float t = static_cast<float>(i) / kSeg;
            const float wave = std::sin(t * pi2 * 0.9f) * size * 0.06f * t;
            const float x = pole_x + 1.0f + t * size * 0.66f;
            const float h = size * (0.42f - 0.08f * t);
            top[i] = ImVec2(x, p.y + size * 0.07f + wave + t * size * 0.03f);
            bot[i] = ImVec2(x, top[i].y + h);
            shade[i] = 0.82f + 0.18f * std::cos(t * pi2 * 0.9f);
        }
        for (int i = 0; i < kSeg; ++i) {
            d->AddQuadFilled(top[i], top[i + 1], bot[i + 1], bot[i], WithAlpha(Shade(col, (shade[i] + shade[i + 1]) / 2), a));
        }
        ImVec2 ring[2 * (kSeg + 1)];
        for (int i = 0; i <= kSeg; ++i) {
            ring[i] = top[i];
            ring[2 * kSeg + 1 - i] = bot[i];
        }
        d->AddPolyline(ring, 2 * (kSeg + 1), outline, 1.4f, ImDrawFlags_Closed);

        // Pole: dark outline with a light core, drawn over the flag's edge.
        d->AddLine(ImVec2(pole_x, pole_top), ImVec2(pole_x, pole_bot), outline, 3.5f);
        d->AddLine(ImVec2(pole_x, pole_top + 1), ImVec2(pole_x, pole_bot - 1), WithAlpha(IM_COL32(225, 225, 215, 255), a), 1.5f);

        if (label && *label) {
            const ImVec2 tp(pole_x + size * 0.16f, p.y + size * 0.52f);
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    if (dx || dy) d->AddText(ImVec2(tp.x + dx, tp.y + dy), outline, label);
            d->AddText(tp, WithAlpha(text_col, a), label);
        }
        return clicked;
    }

    // Under the game's compass: a second row of flag buttons for heroes 4-7 (the game only has 1-3 there),
    // directly below the game's own row, and to the right of it a red flag with an X that clears all flags.
    // The position is an estimate from the game's layout; the settings fine-tune it. Unverified in game.
    void DrawHeroFlagButtons(ImVec2 map_pos, ImVec2 map_size)
    {
        const auto inst = GW::Map::GetInstanceType();
        if (inst != GW::Constants::InstanceType::Outpost && inst != GW::Constants::InstanceType::Explorable) return;
        const float s = sdk::Scale();
        const float size = 30.0f * s;
        const float step = 34.0f * s;
        const float row1_h = 44.0f * s;  // the game's own row (all, 1, 2, 3) under the disc
        const float cx = map_pos.x + map_size.x / 2;
        const float x0 = cx - step * 2 + settings_.hero_flag_buttons_x;
        const float y0 = map_pos.y + map_size.y + row1_h + 4.0f * s + settings_.hero_flag_buttons_y;

        const uint32_t heroes = GW::PartyMgr::GetPartyHeroCount();
        const auto* world = GW::GetWorldContext();
        const bool allowed = sdk::GameplayAllowed();

        ImGui::SetNextWindowPos(ImVec2(x0 - 2, y0 - 2));
        ImGui::SetNextWindowSize(ImVec2(step * 5 + 6, size + row1_h * 0.5f + 6));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##gwr_minimap_flags", nullptr, flags)) {
            bool any_flag = false;
            for (int i = 0; i < 4; ++i) {
                const int hero = 4 + i;
                const bool present = static_cast<uint32_t>(hero) <= heroes;
                bool flagged = false;
                if (world && world->hero_flags.valid() && static_cast<size_t>(hero) <= world->hero_flags.size()) {
                    const auto& f = world->hero_flags[hero - 1].flag;
                    flagged = std::isfinite(f.x) && std::isfinite(f.y) && (f.x != 0 || f.y != 0);
                }
                any_flag |= flagged;
                const std::string id = std::format("##hf{}", hero);
                const std::string label = std::to_string(hero);
                // Like the game: white when not flagged, green (flag and number) when flagged.
                const ImU32 col = flagged ? IM_COL32(60, 200, 40, 255) : IM_COL32(240, 240, 232, 255);
                if (FlagButton(id.c_str(), ImVec2(x0 + step * i, y0), size, col, col, label.c_str(), present && allowed)) {
                    placing_hero_ = hero;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("%s", present ? TRF("Flag hero {}: click, then click the ground", hero).c_str()
                                                    : TRF("Hero {} is not in the party", hero).c_str());
                }
            }
            if (world && world->all_flag.x != 0) any_flag = true;
            // The clear button sits to the right, vertically between the two flag rows.
            const ImVec2 xp(x0 + step * 4 + 2 * s, y0 - row1_h * 0.5f);
            if (FlagButton("##hfclear", xp, size, IM_COL32(215, 40, 40, 255), IM_COL32(255, 255, 255, 255), "X", allowed)) {
                placing_hero_ = 0;
                GW::GameThread::Enqueue([] { GW::PartyMgr::UnflagAll(); });
            }
            (void)any_flag;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", TR("Clear all flags"));
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    int placing_hero_ = 0;
    bool place_click_ = false;
    bool eat_left_up_ = false;
    bool eat_right_up_ = false;
    ImVec2 place_click_pos_{};

    // The disc of the game's compass on screen, if it is shown. The frame is taller than the disc:
    // the disc fills the top square of the frame, less a small margin (as GWToolbox snaps to it).
    static bool CompassRect(ImVec2* pos, ImVec2* size)
    {
        const GW::UI::Frame* frame = GW::UI::GetFrameByLabel(L"Compass");
        if (!(frame && frame->IsVisible() && frame->IsCreated())) return false;
        const auto* vp = ImGui::GetMainViewport();
        const auto tl = frame->position.GetTopLeftOnScreen();
        const auto br = frame->position.GetBottomRightOnScreen();
        if (br.x <= tl.x || br.y <= tl.y) return false;
        const float w = br.x - tl.x;
        const float side = std::min(w, br.y - tl.y);
        const float pad = side * 0.05f;
        *pos = ImVec2(std::round(tl.x + (w - side) / 2 + pad) + vp->Pos.x, std::round(tl.y + pad) + vp->Pos.y);
        *size = ImVec2(std::round(side - 2 * pad), std::round(side - 2 * pad));
        return true;
    }

    // In an outpost, centred right below (or above) the minimap: N/H to switch the party between
    // normal and hard mode (once hard mode is unlocked) and, where the outpost has a mission or
    // challenge, a button that enters it or cancels the countdown, like the game's party window.
    void DrawOutpostButtons(ImVec2 map_pos, ImVec2 map_size, bool above = false, float offset = 0.0f)
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return;
        const auto* info = GW::Map::GetCurrentMapInfo();
        const bool has_enter = info && info->GetHasEnterButton();
        const bool has_modes = GW::PartyMgr::GetIsHardModeUnlocked();
        if (!has_enter && !has_modes) return;
        const auto* game = GW::GetGameContext();
        const bool counting_down = game && game->party && (game->party->flag & 0x8) != 0;
        const bool leader = GW::PartyMgr::GetIsLeader();
        const bool hard = GW::PartyMgr::GetIsPartyInHardMode();

        const float cx = map_pos.x + map_size.x / 2;
        if (above) {
            // Kept on screen when the disc reaches the top edge.
            const float y = std::max(map_pos.y - 4 - offset, ImGui::GetMainViewport()->Pos.y + ImGui::GetFrameHeight());
            ImGui::SetNextWindowPos(ImVec2(cx, y), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        } else {
            ImGui::SetNextWindowPos(ImVec2(cx, map_pos.y + map_size.y + 4 + offset), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##gwr_minimap_outpost", nullptr, flags)) {
            const float h = ImGui::GetFrameHeight();
            ImGui::BeginDisabled(!leader);
            if (has_modes) {
                // The active mode is highlighted like the game's lit N/H switch.
                auto mode_button = [&](const char* id, bool is_hard, ImU32 active_col, const char* tip) {
                    const bool active = hard == is_hard;
                    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImGui::ColorConvertU32ToFloat4(active_col) : ImVec4(0.15f, 0.15f, 0.17f, 0.85f));
                    ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(1, 1, 1, 1) : ImVec4(0.6f, 0.6f, 0.6f, 1));
                    if (ImGui::Button(id, ImVec2(h, h)) && !active) {
                        GW::GameThread::Enqueue([is_hard] { GW::PartyMgr::SetHardMode(is_hard); });
                    }
                    ImGui::PopStyleColor(2);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        ImGui::SetTooltip("%s", leader ? tip : TR("Only the party leader can change this."));
                    }
                };
                mode_button("N##gwr_nm", false, IM_COL32(90, 90, 100, 255), TR("Normal mode"));
                ImGui::SameLine(0, 2);
                mode_button("H##gwr_hm", true, IM_COL32(190, 30, 30, 255), TR("Hard mode"));
            }
            if (has_enter) {
                if (has_modes) ImGui::SameLine();
                const char* label = counting_down ? TR("Cancel entering") : TR("Enter mission");
                const float w = std::max(ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2, 120.0f);
                if (ImGui::Button(label, ImVec2(w, h))) {
                    GW::GameThread::Enqueue([counting_down] {
                        if (counting_down) GW::Map::CancelEnterChallenge();
                        else GW::Map::EnterChallenge();
                    });
                }
                if (!leader && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("%s", TR("Only the party leader can enter the mission."));
                }
            }
            ImGui::EndDisabled();
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        c |= ui::CheckboxHelp(TR("Show the minimap"), &s.show_map,
                              TR("Off: the game's own compass (radar) is used instead of the minimap. The outpost buttons are then "
                              "shown right below or above the compass."));
        ImGui::BeginDisabled(!s.show_map);
        c |= ui::CheckboxHelp(TR("Hide the game's compass"), &s.hide_compass,
                              TR("While the minimap is shown the game's own compass (radar) is hidden; the minimap shows its pings, "
                              "drawings, quest marker and hero flags instead."));
        ImGui::EndDisabled();
        c |= ui::CheckboxHelp(TR("Outpost buttons"), &s.show_outpost_buttons,
                              TR("In an outpost, buttons for normal/hard mode and for entering the mission, below the minimap "
                              "or the game's compass."));
        ImGui::BeginDisabled(s.show_map || !s.show_outpost_buttons);
        ImGui::Indent();
        {
            const char* sides[] = {TR("Below the compass"), TR("Above the compass")};
            ImGui::SetNextItemWidth(180);
            c |= ImGui::Combo(TR("Position at the compass"), &s.compass_buttons_side, sides, IM_ARRAYSIZE(sides));
            ImGui::SetNextItemWidth(180);
            c |= ImGui::SliderFloat(TR("Distance to the compass"), &s.compass_buttons_offset, -150.0f, 150.0f, TR("%.0f px"));
            ImGui::SameLine();
            ui::HelpTooltip(TR("Only without the minimap. Fine-tunes the gap between the buttons and the compass disc; "
                              "negative values move them onto the disc."));
        }
        ImGui::Unindent();
        ImGui::EndDisabled();
        c |= ui::CheckboxHelp(TR("Flag buttons for heroes 4-7"), &s.show_hero_flag_buttons,
                              TR("Only without the minimap: a second row of flag buttons for heroes 4 to 7 under the game's own flag "
                              "buttons, and a red X flag to the right that clears all flags."));
        ImGui::BeginDisabled(s.show_map || !s.show_hero_flag_buttons);
        ImGui::Indent();
        ImGui::SetNextItemWidth(180);
        c |= ImGui::SliderFloat(TR("Flag buttons: horizontal"), &s.hero_flag_buttons_x, -150.0f, 150.0f, TR("%.0f px"));
        ImGui::SetNextItemWidth(180);
        c |= ImGui::SliderFloat(TR("Flag buttons: vertical"), &s.hero_flag_buttons_y, -150.0f, 150.0f, TR("%.0f px"));
        ImGui::Unindent();
        ImGui::EndDisabled();
        c |= ImGui::SliderFloat(TR("Visible range"), &s.range, 500.0f, 10000.0f, TR("%.0f gwinches"));
        c |= ImGui::Checkbox(TR("Rotate with the camera"), &s.rotate_with_camera);
        c |= ImGui::Checkbox(TR("Walkable area"), &s.show_pathing);
        c |= ImGui::Checkbox(TR("Range circles (earshot, spellcast, compass)"), &s.show_ranges);
        c |= ui::CheckboxHelp(TR("Path to the active quest marker"), &s.quest_path,
                              TR("The shortest walkable path from you to the marker of the active quest, like GWToolbox. "
                              "Only in explorable areas; the first path on a large map takes a moment to compute."));
        ImGui::SameLine();
        c |= ui::ColorEdit("##questpath", &s.quest_path_color);
        c |= ImGui::Checkbox(TR("Items on the ground"), &s.show_items);
        c |= ImGui::Checkbox(TR("Gadgets (chests, signposts)"), &s.show_gadgets);
        c |= ui::CheckboxHelp(TR("Traders as badges"), &s.show_traders,
                              TR("Merchants, material, rare material, rune, dye and scroll traders, Xunlai agents, weaponsmiths, armorers "
                              "and skill trainers show as the coloured badges of the world map (M, Mt, R, Ru, D, S, X, W, A, Sk)."));
        c |= ui::CheckboxHelp(TR("Collectors as bags"), &s.show_collectors,
                              TR("NPCs who trade trophies for items show as a bag, like on the world map: brown for general collectors, "
                              "blue for armor collectors. Hover one for what it collects and gives."));
        ImGui::BeginDisabled(!s.show_collectors);
        ImGui::Indent();
        c |= ImGui::Checkbox(TR("General collectors"), &s.general_collectors);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Armor collectors"), &s.armor_collectors);
        ImGui::Unindent();
        ImGui::EndDisabled();
        c |= ImGui::Checkbox(TR("Click an agent to target it"), &s.click_to_target);
        c |= ImGui::SliderFloat(TR("Dot size"), &s.dot_size, 1.5f, 8.0f, "%.1f");
        c |= ui::ColorEdit(TR("Background"), &s.background);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Walkable area"), &s.pathing);

        if (ImGui::CollapsingHeader(TR("Pings and drawings"))) {
            c |= ImGui::Checkbox(TR("Pings"), &s.show_pings);
            ImGui::SameLine();
            c |= ui::ColorEdit("##pingcol", &s.ping_color);
            c |= ImGui::Checkbox(TR("Drawings"), &s.show_drawings);
            ImGui::SameLine();
            c |= ui::ColorEdit("##drawcol", &s.drawing_color);
            c |= ui::CheckboxHelp(TR("Click to ping, drag to draw for the party"), &s.draw_for_party,
                                  TR("Like on the game's compass: a click on an empty spot pings it, dragging draws a line; both are sent "
                                  "to your party. A click on an agent still targets it."));
        }
        if (ImGui::CollapsingHeader(TR("Quest marker and hero flags"))) {
            c |= ImGui::Checkbox(TR("Active quest marker"), &s.show_quest_marker);
            ImGui::SameLine();
            c |= ui::ColorEdit("##questcol", &s.quest_marker_color);
            c |= ImGui::Checkbox(TR("Hero flags"), &s.show_hero_flags);
            ImGui::SameLine();
            c |= ui::ColorEdit("##flagcol", &s.hero_flag_color);
            ImGui::SameLine();
            c |= ui::ColorEdit(TR("All heroes##allflag"), &s.all_flag_color);
        }
        if (ImGui::CollapsingHeader(TR("Area effect circles"))) {
            ImGui::TextDisabled(TR("Meteor Shower, Fire Storm, Maelstrom, Chaos Storm, Lava Font, traps, ..."));
            c |= ImGui::Checkbox(TR("From enemies"), &s.show_enemy_effects);
            ImGui::SameLine();
            c |= ui::ColorEdit("##enemyfx", &s.enemy_effect_color);
            c |= ImGui::Checkbox(TR("From your side"), &s.show_ally_effects);
            ImGui::SameLine();
            c |= ui::ColorEdit("##allyfx", &s.ally_effect_color);
        }
        if (ImGui::CollapsingHeader(TR("Your markers and lines"))) {
            c |= ImGui::Checkbox(TR("Show them"), &s.show_custom);
            ImGui::TextDisabled(TR("Shift+click on the minimap adds a marker, Shift+drag a line, on the current map."));
            c |= DrawCustomEditor();
        }
        ImGui::TextDisabled(TR("Mouse wheel over the map zooms. Move/resize it while the Ctrl+F12 bar is open."));
        if (c) RequestSave();
    }

private:
    struct View {
        ImVec2 c;
        float k, cs, sn;
        float me_x, me_y;
        ImVec2 ToScreen(float gx, float gy) const
        {
            const float dx = gx - me_x, dy = gy - me_y;
            return ImVec2(c.x + (dx * cs - dy * sn) * k, c.y - (dx * sn + dy * cs) * k);
        }
        compass::Point ToGame(ImVec2 s) const
        {
            const float rx = (s.x - c.x) / k, ry = -(s.y - c.y) / k;
            return {me_x + rx * cs + ry * sn, me_y - rx * sn + ry * cs};
        }
    };

    static uint32_t CurrentMap()
    {
        return static_cast<uint32_t>(GW::Map::GetMapID());
    }

    static bool OnThisMap(uint32_t map_id)
    {
        return map_id == 0 || map_id == CurrentMap();
    }

    // Game thread (and Terminate on the main thread).
    void ApplyCompassVisibility()
    {
        const bool hide = want_compass_hidden_;
        if (!hide && !compass_hidden_) return;
        GW::UI::Frame* frame = GW::UI::GetFrameByLabel(L"Compass");
        if (!frame || !frame->IsCreated()) return;
        if (hide) {
            if (frame->IsVisible() && GW::UI::SetFrameVisible(frame, false)) compass_hidden_ = true;
            return;
        }
        compass_hidden_ = false;
        // Back to what the game's interface settings say (as GWToolbox's ResetWindowPosition does).
        GW::UI::UIPacket::kUIPositionChanged packet = {GW::UI::WindowID_Compass, GW::UI::GetWindowPosition(GW::UI::WindowID_Compass)};
        if (packet.position && frame->IsVisible() != packet.position->visible()) {
            GW::UI::SendUIMessage(GW::UI::UIMessage::kUIPositionChanged, &packet);
        }
    }

    bool DrawCustomEditor()
    {
        auto& s = settings_;
        bool c = false;
        const auto* me = GW::Agents::GetControlledCharacter();
        const uint32_t map = CurrentMap();

        ImGui::SeparatorText(TR("Markers"));
        for (size_t i = 0; i < s.markers.size(); ++i) {
            auto& m = s.markers[i];
            ImGui::PushID(static_cast<int>(i));
            c |= ImGui::Checkbox("##vis", &m.visible);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130);
            c |= ImGui::InputTextWithHint("##name", "name", &m.name);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150);
            c |= ImGui::InputFloat2("##pos", &m.x, "%.0f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70);
            c |= ImGui::DragFloat("##size", &m.size, 5.0f, 10.0f, 5000.0f, "r %.0f");
            ImGui::SameLine();
            c |= ui::ColorEdit("##col", &m.color);
            ImGui::SameLine();
            c |= ImGui::Checkbox(TR("Filled"), &m.filled);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70);
            c |= ImGui::InputScalar("##map", ImGuiDataType_U32, &m.map_id);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Map id, 0 = every map"));
            ImGui::SameLine();
            if (me && ImGui::SmallButton(TR("Here"))) {
                m.x = me->pos.x, m.y = me->pos.y, m.map_id = map;
                c = true;
            }
            ImGui::SameLine();
            const bool del = ImGui::SmallButton(TR("Delete"));
            ImGui::PopID();
            if (del) {
                s.markers.erase(s.markers.begin() + static_cast<ptrdiff_t>(i--));
                c = true;
            }
        }
        if (ImGui::Button(TR("Add marker at my position")) && me) {
            MinimapMarker m;
            m.x = me->pos.x, m.y = me->pos.y, m.map_id = map;
            s.markers.push_back(m);
            c = true;
        }

        ImGui::SeparatorText(TR("Lines"));
        for (size_t i = 0; i < s.lines.size(); ++i) {
            auto& l = s.lines[i];
            ImGui::PushID(static_cast<int>(i) + 100000);
            c |= ImGui::Checkbox("##vis", &l.visible);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130);
            c |= ImGui::InputTextWithHint("##name", "name", &l.name);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150);
            c |= ImGui::InputFloat2("##from", &l.x1, "%.0f");
            ImGui::SameLine();
            if (me && ImGui::SmallButton(TR("Here##from"))) {
                l.x1 = me->pos.x, l.y1 = me->pos.y, l.map_id = map;
                c = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150);
            c |= ImGui::InputFloat2("##to", &l.x2, "%.0f");
            ImGui::SameLine();
            if (me && ImGui::SmallButton(TR("Here##to"))) {
                l.x2 = me->pos.x, l.y2 = me->pos.y, l.map_id = map;
                c = true;
            }
            ImGui::SameLine();
            c |= ui::ColorEdit("##col", &l.color);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            c |= ImGui::DragFloat("##thick", &l.thickness, 0.1f, 1.0f, 8.0f, TR("%.1f px"));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70);
            c |= ImGui::InputScalar("##map", ImGuiDataType_U32, &l.map_id);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Map id, 0 = every map"));
            ImGui::SameLine();
            const bool del = ImGui::SmallButton(TR("Delete"));
            ImGui::PopID();
            if (del) {
                s.lines.erase(s.lines.begin() + static_cast<ptrdiff_t>(i--));
                c = true;
            }
        }
        if (ImGui::Button(TR("Add line from my position")) && me) {
            MinimapLine l;
            l.x1 = l.x2 = me->pos.x, l.y1 = l.y2 = me->pos.y, l.map_id = map;
            s.lines.push_back(l);
            c = true;
        }
        ImGui::TextDisabled(TR("Current map id: %u"), map);
        return c;
    }

    void DrawEffects(ImDrawList* d, const View& v)
    {
        if (!settings_.show_enemy_effects && !settings_.show_ally_effects) return;
        aoe_effects::GetActive(effects_);
        const uint64_t now = GetTickCount64();
        for (const auto& e : effects_) {
            if (e.from_enemy ? !settings_.show_enemy_effects : !settings_.show_ally_effects) continue;
            const ImU32 base = e.from_enemy ? settings_.enemy_effect_color : settings_.ally_effect_color;
            const uint64_t age = now - e.start_ms;
            const float fade = e.duration_ms > age ? std::min(1.0f, static_cast<float>(e.duration_ms - age) / 1000.0f) : 0.0f;
            const ImVec2 s = v.ToScreen(e.x, e.y);
            const float r = e.range * v.k;
            d->AddCircleFilled(s, r, WithAlpha(base, fade * 0.3f), 48);
            d->AddCircle(s, r, WithAlpha(base, fade), 48, 1.5f);
        }
    }

    void DrawCustom(ImDrawList* d, const View& v)
    {
        if (!settings_.show_custom) return;
        for (const auto& l : settings_.lines) {
            if (!l.visible || !OnThisMap(l.map_id)) continue;
            d->AddLine(v.ToScreen(l.x1, l.y1), v.ToScreen(l.x2, l.y2), l.color, l.thickness);
        }
        for (const auto& m : settings_.markers) {
            if (!m.visible || !OnThisMap(m.map_id)) continue;
            const ImVec2 s = v.ToScreen(m.x, m.y);
            const float r = std::max(2.0f, m.size * v.k);
            if (m.filled) d->AddCircleFilled(s, r, m.color, 32);
            else d->AddCircle(s, r, m.color, 32, 2.0f);
        }
    }

    void DrawDrawings(ImDrawList* d, const View& v)
    {
        compass_drawings::Get(segments_, pings_);
        const uint64_t now = GetTickCount64();
        if (settings_.show_drawings) {
            for (const auto& seg : segments_) {
                d->AddLine(v.ToScreen(seg.a.x, seg.a.y), v.ToScreen(seg.b.x, seg.b.y),
                           WithAlpha(settings_.drawing_color, compass::LineAlpha(seg.start_ms, now)), 2.0f);
            }
        }
    }

    void DrawPings(ImDrawList* d, const View& v, ImVec2 p0, ImVec2 p1)
    {
        if (!settings_.show_pings) return;
        const uint64_t now = GetTickCount64();
        for (const auto& p : pings_) {
            float x = p.pos.x, y = p.pos.y;
            if (p.agent_id) {
                const GW::Agent* a = GW::Agents::GetAgentByID(p.agent_id);
                if (!a) continue;
                x = a->pos.x, y = a->pos.y;
            }
            ImVec2 s = v.ToScreen(x, y);
            // Out of view: at the edge, pointing the way.
            s.x = std::clamp(s.x, p0.x + 6, p1.x - 6);
            s.y = std::clamp(s.y, p0.y + 6, p1.y - 6);
            const ImU32 col = p.color ? FromArgb(p.color, settings_.ping_color) : settings_.ping_color;
            const uint64_t age = now - p.start_ms;
            const float t = static_cast<float>(age % 1000) / 1000.0f;
            const float life = p.duration_ms > age ? std::min(1.0f, static_cast<float>(p.duration_ms - age) / 500.0f) : 0.0f;
            d->AddCircle(s, 4.0f + t * 22.0f, WithAlpha(col, (1.0f - t) * life), 32, 2.5f);
            d->AddCircleFilled(s, 3.5f, WithAlpha(col, life), 12);
        }
    }

    void DrawSymbols(ImDrawList* d, const View& v, ImVec2 p0, ImVec2 p1)
    {
        const float dot = settings_.dot_size;
        if (settings_.show_hero_flags) {
            if (const auto* w = GW::GetWorldContext()) {
                const auto& all = w->all_flag;
                if (std::isfinite(all.x) && std::isfinite(all.y) && (all.x != 0 || all.y != 0)) {
                    DrawFlag(d, v.ToScreen(all.x, all.y), dot * 4.5f, settings_.all_flag_color, nullptr);
                }
                int n = 0;
                for (const auto& f : w->hero_flags) {
                    ++n;
                    if (!std::isfinite(f.flag.x) || !std::isfinite(f.flag.y) || (f.flag.x == 0 && f.flag.y == 0)) continue;
                    DrawFlag(d, v.ToScreen(f.flag.x, f.flag.y), dot * 3.5f, settings_.hero_flag_color, std::format("{}", n).c_str());
                }
            }
        }
        pathing::Vec2 quest;
        if (settings_.show_quest_marker && quest_route::QuestMarker(&quest)) {
            ImVec2 s = v.ToScreen(quest.x, quest.y);
            const bool inside = s.x >= p0.x && s.y >= p0.y && s.x <= p1.x && s.y <= p1.y;
            if (!inside) {
                // Like the compass: pinned to the edge in the marker's direction.
                const float hx = (p1.x - p0.x) / 2 - 9, hy = (p1.y - p0.y) / 2 - 9;
                const float dx = s.x - v.c.x, dy = s.y - v.c.y;
                const float f = std::min(hx / std::max(std::abs(dx), 0.001f), hy / std::max(std::abs(dy), 0.001f));
                s = ImVec2(v.c.x + dx * f, v.c.y + dy * f);
            }
            DrawStar(d, s, dot * (inside ? 2.6f : 2.0f), WithAlpha(settings_.quest_marker_color, inside ? 1.0f : 0.75f));
        }
    }

    void DrawMap(const GW::AgentLiving* me, bool layout)
    {
        const ImVec2 p0 = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        const ImVec2 p1(p0.x + size.x, p0.y + size.y);
        const float half = std::min(size.x, size.y) / 2;
        const float theta = settings_.rotate_with_camera ? std::numbers::pi_v<float> / 2 - GW::CameraMgr::GetYaw() : 0.0f;
        const View v{ImVec2(p0.x + size.x / 2, p0.y + size.y / 2), half / std::max(100.0f, settings_.range), std::cos(theta), std::sin(theta),
                     me->pos.x, me->pos.y};
        const ImVec2 c = v.c;
        const float k = v.k;
        auto to_screen = [&v](float gx, float gy) { return v.ToScreen(gx, gy); };

        auto* d = ImGui::GetWindowDrawList();
        d->PushClipRect(p0, p1, true);
        d->AddRectFilled(p0, p1, settings_.background, 10.0f);

        if (settings_.show_pathing) {
            const float reach = settings_.range * 1.5f;
            for (const auto& t : mg::PathingMap()) {
                if (std::min(t.yt, t.yb) > me->pos.y + reach || std::max(t.yt, t.yb) < me->pos.y - reach) continue;
                if (std::min(t.xtl, t.xbl) > me->pos.x + reach || std::max(t.xtr, t.xbr) < me->pos.x - reach) continue;
                d->AddQuadFilled(to_screen(t.xtl, t.yt), to_screen(t.xtr, t.yt), to_screen(t.xbr, t.yb), to_screen(t.xbl, t.yb), settings_.pathing);
            }
        }
        DrawEffects(d, v);
        DrawCustom(d, v);
        if (settings_.quest_path) {
            const auto& route = quest_route::Get();
            if (route.state == quest_route::State::Ready && route.points.size() >= 2) {
                std::vector<ImVec2> pts{to_screen(me->pos.x, me->pos.y)};
                for (size_t i = 1; i < route.points.size(); ++i) pts.push_back(to_screen(route.points[i].x, route.points[i].y));
                mg::DashedPolyline(d, pts, settings_.quest_path_color, 2.0f);
            }
        }
        if (settings_.show_ranges) {
            namespace R = GW::Constants::Range;
            for (const auto [r, col] : {std::pair{R::Earshot, IM_COL32(255, 255, 255, 60)}, std::pair{R::Spellcast, IM_COL32(120, 180, 255, 90)},
                                        std::pair{R::Compass, IM_COL32(255, 255, 255, 40)}}) {
                d->AddCircle(c, r * k, col, 64, 1.0f);
            }
        }
        DrawDrawings(d, v);

        const float dot = settings_.dot_size;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        uint32_t hovered = 0;
        float hovered_d = 12.0f * 12.0f;
        for (const auto& a : mg::Agents()) {
            if (a.kind == mg::AgentKind::Item && !settings_.show_items) continue;
            if (a.kind == mg::AgentKind::Gadget && !settings_.show_gadgets) continue;
            const ImVec2 s = to_screen(a.x, a.y);
            if (s.x < p0.x - 10 || s.y < p0.y - 10 || s.x > p1.x + 10 || s.y > p1.y + 10) continue;
            const ImU32 col = mg::KindColor(a.kind);
            const auto trader = settings_.show_traders ? TraderKind(a) : traders::Kind::None;
            const auto* collector = settings_.show_collectors && trader == traders::Kind::None ? CollectorOf(a) : nullptr;
            if (trader != traders::Kind::None) {
                DrawTraderBadge(d, s, trader, a.kind == mg::AgentKind::Target);
            }
            else if (collector) {
                const float bag = std::max(13.0f, dot * 4.2f);
                mg::DrawBag(d, s, bag, collectors::KindColor(*collector));
                if (a.kind == mg::AgentKind::Target) d->AddCircle(ImVec2(s.x, s.y + bag * 0.1f), bag * 0.7f, col, 0, 1.5f);
            }
            else switch (a.kind) {
            case mg::AgentKind::Self: {
                const float ang = me->rotation_angle + theta;
                const ImVec2 tip(s.x + std::cos(ang) * dot * 3, s.y - std::sin(ang) * dot * 3);
                const ImVec2 l(s.x + std::cos(ang + 2.5f) * dot * 2, s.y - std::sin(ang + 2.5f) * dot * 2);
                const ImVec2 r(s.x + std::cos(ang - 2.5f) * dot * 2, s.y - std::sin(ang - 2.5f) * dot * 2);
                d->AddTriangleFilled(tip, l, r, col);
                break;
            }
            case mg::AgentKind::Item:
            case mg::AgentKind::Gadget:
                d->AddRectFilled(ImVec2(s.x - dot * 0.6f, s.y - dot * 0.6f), ImVec2(s.x + dot * 0.6f, s.y + dot * 0.6f), col);
                break;
            case mg::AgentKind::Target:
                d->AddCircleFilled(s, dot * 1.2f, col);
                d->AddCircle(s, dot * 2.2f, col, 0, 1.5f);
                break;
            default:
                d->AddCircleFilled(s, a.boss ? dot * 1.5f : dot, col);
                if (a.boss) d->AddCircle(s, dot * 1.9f, IM_COL32(255, 255, 255, 160));
                break;
            }
            const float dx = s.x - mouse.x, dy = s.y - mouse.y;
            if (a.kind != mg::AgentKind::Self && dx * dx + dy * dy < hovered_d) {
                hovered_d = dx * dx + dy * dy;
                hovered = a.agent_id;
            }
        }
        DrawPings(d, v, p0, p1);
        DrawSymbols(d, v, p0, p1);
        // Preview of a line being laid out with Shift+drag.
        if (press_.active && press_.shift && press_.dragging) {
            d->AddLine(to_screen(press_.game.x, press_.game.y), mouse, IM_COL32(255, 255, 255, 200), 2.0f);
        }
        d->PopClipRect();

        ImGui::SetCursorScreenPos(p0);
        ImGui::InvisibleButton("##minimap", size);
        if (ImGui::IsItemHovered()) {
            const float wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0) {
                settings_.range = std::clamp(settings_.range * (wheel > 0 ? 0.85f : 1.18f), 500.0f, 10000.0f);
                RequestSave();
            }
            if (hovered) {
                const auto& name = game_text::AgentName(hovered);
                const auto it = trader_kinds_.find(hovered);
                const char* kind = it != trader_kinds_.end() && settings_.show_traders ? traders::KindName(it->second) : "";
                const auto col_it = collectors_.find(hovered);
                const auto* collector = settings_.show_collectors && col_it != collectors_.end() ? col_it->second : nullptr;
                if (collector && collectors::Shown(*collector, settings_.general_collectors, settings_.armor_collectors)) {
                    collector_card::Tooltip(*collector, game_text::MapName(static_cast<uint32_t>(GW::Map::GetMapID())));
                }
                else if (*kind && name.find(kind) == std::string::npos) ImGui::SetTooltip("%s\n%s", name.c_str(), kind);
                else if (!name.empty() && name != " ") ImGui::SetTooltip("%s", name.c_str());
            }
            else if (const auto* m = HoveredMarker(v, mouse)) {
                ImGui::SetTooltip("%s", m->name.c_str());
            }
        }
        if (!layout) HandleMouse(v, mouse, hovered);
    }

    // Which kind of trader a friendly NPC is, from its English name; remembered per map once the
    // name has been decoded.
    traders::Kind TraderKind(const mg::AgentDot& a)
    {
        if (a.kind != mg::AgentKind::Npc && a.kind != mg::AgentKind::Ally && a.kind != mg::AgentKind::Target) return traders::Kind::None;
        if (const uint32_t map = CurrentMap(); map != trader_map_) {
            trader_map_ = map;
            trader_kinds_.clear();
        }
        if (const auto it = trader_kinds_.find(a.agent_id); it != trader_kinds_.end()) return it->second;
        const auto& english = game_text::AgentName(a.agent_id, game_text::kEnglish);
        if (english.empty()) return traders::Kind::None;  // still decoding: ask again next frame
        const auto kind = traders::Classify(english);
        trader_kinds_.emplace(a.agent_id, kind);
        return kind;
    }

    // The collector a friendly NPC is, from its English name (nullptr for others and filtered-out
    // kinds); remembered per map like the traders.
    const collectors::Collector* CollectorOf(const mg::AgentDot& a)
    {
        if (a.kind != mg::AgentKind::Npc && a.kind != mg::AgentKind::Ally && a.kind != mg::AgentKind::Target) return nullptr;
        if (const uint32_t map = CurrentMap(); map != collector_map_) {
            collector_map_ = map;
            collectors_.clear();
        }
        const collectors::Collector* c = nullptr;
        if (const auto it = collectors_.find(a.agent_id); it != collectors_.end()) {
            c = it->second;
        }
        else {
            const auto& english = game_text::AgentName(a.agent_id, game_text::kEnglish);
            if (english.empty()) return nullptr;  // still decoding: ask again next frame
            c = collectors::Find(english, collector_map_);
            collectors_.emplace(a.agent_id, c);
        }
        return c && collectors::Shown(*c, settings_.general_collectors, settings_.armor_collectors) ? c : nullptr;
    }

    void DrawTraderBadge(ImDrawList* d, ImVec2 s, traders::Kind kind, bool target) const
    {
        ImFont* font = sdk::Host().font_bold;
        const float size = std::max(10.0f, settings_.dot_size * 3.0f);
        const char* label = traders::KindShort(kind);
        const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, label);
        const ImVec2 a(s.x - ts.x / 2 - 3, s.y - ts.y / 2 - 1), b(s.x + ts.x / 2 + 3, s.y + ts.y / 2 + 1);
        d->AddRectFilled(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 210), 4.0f);
        d->AddRectFilled(a, b, traders::KindColor(kind), 3.0f);
        d->AddText(font, size, ImVec2(s.x - ts.x / 2, s.y - ts.y / 2), IM_COL32(15, 15, 15, 255), label);
        if (target) d->AddRect(ImVec2(a.x - 3, a.y - 3), ImVec2(b.x + 3, b.y + 3), mg::KindColor(mg::AgentKind::Target), 5.0f, 1.5f);
    }

    const MinimapMarker* HoveredMarker(const View& v, ImVec2 mouse) const
    {
        if (!settings_.show_custom) return nullptr;
        for (const auto& m : settings_.markers) {
            if (!m.visible || m.name.empty() || !OnThisMap(m.map_id)) continue;
            const ImVec2 s = v.ToScreen(m.x, m.y);
            const float r = std::max(6.0f, m.size * v.k);
            const float dx = s.x - mouse.x, dy = s.y - mouse.y;
            if (dx * dx + dy * dy <= r * r) return &m;
        }
        return nullptr;
    }

    // Click: target the agent under the mouse, or ping the spot. Drag: draw for the party.
    // Shift+click adds a marker, Shift+drag a line.
    void HandleMouse(const View& v, ImVec2 mouse, uint32_t hovered)
    {
        if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            press_ = {};
            press_.active = true;
            press_.shift = ImGui::GetIO().KeyShift;
            press_.agent = hovered;
            press_.game = v.ToGame(mouse);
            if (!press_.shift && settings_.draw_for_party) compass_drawings::StrokeDown(press_.game.x, press_.game.y);
        }
        if (!press_.active) return;
        if (ImGui::IsItemActive()) {
            if (!press_.dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f)) press_.dragging = true;
            if (press_.dragging && !press_.shift && settings_.draw_for_party) {
                const auto p = v.ToGame(mouse);
                compass_drawings::StrokeMove(p.x, p.y);
            }
            return;
        }
        // Released.
        const auto press = press_;
        press_ = {};
        if (press.shift) {
            const auto end = v.ToGame(mouse);
            if (press.dragging) {
                MinimapLine l;
                l.x1 = press.game.x, l.y1 = press.game.y, l.x2 = end.x, l.y2 = end.y, l.map_id = CurrentMap();
                settings_.lines.push_back(l);
            }
            else {
                MinimapMarker m;
                m.x = press.game.x, m.y = press.game.y, m.map_id = CurrentMap();
                m.name = std::format("Marker {}", settings_.markers.size() + 1);
                settings_.markers.push_back(m);
            }
            RequestSave();
            return;
        }
        if (!press.dragging && press.agent && settings_.click_to_target) {
            compass_drawings::StrokeCancel();
            const uint32_t id = press.agent;
            GW::GameThread::Enqueue([id] { GW::Agents::ChangeTarget(id); });
            return;
        }
        if (settings_.draw_for_party) compass_drawings::StrokeUp();
    }

    struct Press {
        bool active = false;
        bool shift = false;
        bool dragging = false;
        uint32_t agent = 0;
        compass::Point game;
    };
    Press press_;

    uint32_t trader_map_ = 0;
    std::unordered_map<uint32_t, traders::Kind> trader_kinds_;  // agent id -> kind, on trader_map_
    uint32_t collector_map_ = 0;
    std::unordered_map<uint32_t, const collectors::Collector*> collectors_;  // agent id -> collector (or nullptr), on collector_map_

    std::atomic<bool> want_compass_hidden_ = false;
    bool compass_hidden_ = false;  // game thread
    std::vector<aoe_effects::ActiveEffect> effects_;
    std::vector<compass::Segment> segments_;
    std::vector<compass::Ping> pings_;
};

}

sdk::IModule* CreateMinimap()
{
    return new Minimap();
}

}
