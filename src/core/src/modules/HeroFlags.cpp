// Hero flags: a second row of flag buttons for heroes 4-7 under the game's compass (the game only has
// buttons for 1-3), a red X flag that clears all flags, and optionally removing flags automatically
// when you get too far from them. Works with the game's own compass (the buttons sit below it and
// are not shown while the compass is hidden, e.g. by the Minimap).
#include "BuiltinModules.h"

#include "game/WorldRenderer.h"

#include <gwr/I18n.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <utility>

namespace gwr::core {

inline namespace hero_flags_impl {

struct HeroFlagsSettings {
    bool show_buttons = true;       // flags for heroes 4-7 and "clear all" under the compass
    float buttons_x = 0.0f;         // fine-tuning of the second flag row, in pixels
    float buttons_y = 0.0f;
    int auto_clear = 0;             // remove flags when you are too far from them: 0 off, 1 earshot, 2 compass range
};

ImU32 WithAlpha(ImU32 col, float factor)
{
    const auto a = static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(factor, 0.0f, 1.0f);
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
}

// Multiplies the RGB of `col` by `f` (alpha unchanged).
ImU32 Shade(ImU32 col, float f)
{
    auto ch = [&](int shift) {
        const float v = static_cast<float>((col >> shift) & 0xFF) * f;
        return static_cast<ImU32>(std::clamp(v, 0.0f, 255.0f)) << shift;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | (col & IM_COL32_A_MASK);
}

void DrawFlag(ImDrawList* d, ImVec2 s, float h, ImU32 col, const char* label)
{
    const ImVec2 top(s.x, s.y - h);
    d->AddLine(s, top, IM_COL32(20, 20, 20, 230), 2.0f);
    d->AddTriangleFilled(top, ImVec2(top.x + h * 0.7f, top.y + h * 0.22f), ImVec2(top.x, top.y + h * 0.45f), col);
    if (label && *label) d->AddText(ImVec2(top.x + h * 0.75f, top.y - 2), col, label);
}

// A flag button in the look of the game's own flag buttons (all, 1, 2, 3): a light pole with a dark
// outline, a waving flag in `col` and `label` (a hero number or an X) bottom right of the pole.
bool FlagButton(const char* id, ImVec2 p, float size, ImU32 col, ImU32 text_col, const char* label, bool enabled)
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

// The disc of the game's compass on screen, if it is shown. The frame is taller than the disc:
// the disc fills the top square of the frame, less a small margin (as GWToolbox snaps to it).
bool CompassRect(ImVec2* pos, ImVec2* size)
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

bool PickGround(ImVec2 mouse, const GW::AgentLiving* me, float& x, float& y)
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

class HeroFlags final : public sdk::ModuleBase<HeroFlagsSettings> {
public:
    HeroFlags() : ModuleBase("hero_flags") {}

    void OnSettingsLoaded() override
    {
        settings_.auto_clear = std::clamp(settings_.auto_clear, 0, 2);
        if (!std::isfinite(settings_.buttons_x)) settings_.buttons_x = 0.0f;
        if (!std::isfinite(settings_.buttons_y)) settings_.buttons_y = 0.0f;
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) {
            placing_hero_ = 0;
            return;
        }
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me) return;

        DrawFlagPlacement(me);
        AutoClearFarFlags(me);
        if (!settings_.show_buttons) return;
        ImVec2 pos, size;
        if (CompassRect(&pos, &size)) DrawButtons(pos, size);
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

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        c |= ui::CheckboxHelp(TR("Flag buttons for heroes 4-7"), &s.show_buttons,
                              TR("A second row of flag buttons for heroes 4 to 7 under the game's own flag buttons, and a red X flag "
                                 "to the right that clears all flags. Shown below the game's compass, so not while the Minimap hides it."));
        ImGui::BeginDisabled(!s.show_buttons);
        ImGui::Indent();
        ImGui::SetNextItemWidth(180);
        c |= ImGui::SliderFloat(TR("Flag buttons: horizontal"), &s.buttons_x, -150.0f, 150.0f, TR("%.0f px"));
        ImGui::SetNextItemWidth(180);
        c |= ImGui::SliderFloat(TR("Flag buttons: vertical"), &s.buttons_y, -150.0f, 150.0f, TR("%.0f px"));
        ImGui::Unindent();
        ImGui::EndDisabled();
        {
            const char* modes[] = {TR("Off"), TR("Earshot"), TR("Compass range")};
            ImGui::SetNextItemWidth(180);
            c |= ImGui::Combo(TR("Clear flags when too far"), &s.auto_clear, modes, IM_ARRAYSIZE(modes));
            ui::HelpTooltip(TR("Removes hero flags automatically when you are farther from them than the earshot (about 1000) or "
                               "the compass range (5000). The all-heroes flag is removed together with the single ones."));
        }
        if (c) RequestSave();
    }

private:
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

    // Removes hero flags that are farther from you than the chosen range (earshot / compass). The
    // all-heroes flag can only be removed together with the single flags, so it is cleared only if
    // it is out of range itself.
    void AutoClearFarFlags(const GW::AgentLiving* me)
    {
        if (settings_.auto_clear <= 0 || !sdk::GameplayAllowed()) return;
        const double now = ImGui::GetTime();
        if (now < next_flag_check_) return;
        next_flag_check_ = now + 0.5;  // the game needs a moment to drop the flag; do not queue it every frame

        const auto* world = GW::GetWorldContext();
        if (!world) return;
        const float range = settings_.auto_clear == 1 ? GW::Constants::Range::Earshot : GW::Constants::Range::Compass;
        auto too_far = [&](float x, float y) {
            return std::isfinite(x) && std::isfinite(y) && (x != 0 || y != 0) && std::hypot(x - me->pos.x, y - me->pos.y) > range;
        };

        if (world->all_flag.x != 0 && too_far(world->all_flag.x, world->all_flag.y)) {
            GW::GameThread::Enqueue([] { GW::PartyMgr::UnflagAll(); });
            return;
        }
        if (!world->hero_flags.valid()) return;
        for (size_t i = 0; i < world->hero_flags.size(); ++i) {
            const auto& f = world->hero_flags[i].flag;
            if (!too_far(f.x, f.y)) continue;
            const auto hero = static_cast<uint32_t>(i + 1);
            GW::GameThread::Enqueue([hero] { GW::PartyMgr::UnflagHero(hero); });
        }
    }

    // Under the game's compass: heroes 4-7 directly below the game's own row (all, 1, 2, 3), and to the
    // right of it a red flag with an X that clears all flags. The position is an estimate from the
    // game's layout; the settings fine-tune it. Unverified in game.
    void DrawButtons(ImVec2 map_pos, ImVec2 map_size)
    {
        const float s = sdk::Scale();
        const float size = 30.0f * s;
        const float step = 34.0f * s;
        const float row1_h = 44.0f * s;  // the game's own row (all, 1, 2, 3) under the disc
        const float cx = map_pos.x + map_size.x / 2;
        const float x0 = cx - step * 2 + settings_.buttons_x;
        const float y0 = map_pos.y + map_size.y + row1_h + 4.0f * s + settings_.buttons_y;

        // Only heroes that are in the party get a button; without any hero the X goes away as well.
        const uint32_t heroes = GW::PartyMgr::GetPartyHeroCount();
        if (heroes == 0) return;
        const auto* world = GW::GetWorldContext();
        const bool allowed = sdk::GameplayAllowed();

        ImGui::SetNextWindowPos(ImVec2(x0 - 2, y0 - 2));
        ImGui::SetNextWindowSize(ImVec2(step * 5 + 6, size + row1_h * 0.5f + 6));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##gwr_hero_flags", nullptr, flags)) {
            for (int i = 0; i < 4; ++i) {
                const int hero = 4 + i;
                if (static_cast<uint32_t>(hero) > heroes) break;  // heroes fill the slots in order
                bool flagged = false;
                if (world && world->hero_flags.valid() && static_cast<size_t>(hero) <= world->hero_flags.size()) {
                    const auto& f = world->hero_flags[hero - 1].flag;
                    flagged = std::isfinite(f.x) && std::isfinite(f.y) && (f.x != 0 || f.y != 0);
                }
                const std::string id = std::format("##hf{}", hero);
                const std::string label = std::to_string(hero);
                // Like the game: white when not flagged, green (flag and number) when flagged.
                const ImU32 col = flagged ? IM_COL32(60, 200, 40, 255) : IM_COL32(240, 240, 232, 255);
                if (FlagButton(id.c_str(), ImVec2(x0 + step * i, y0), size, col, col, label.c_str(), allowed)) {
                    placing_hero_ = hero;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("%s", TRF("Flag hero {}: click, then click the ground", hero).c_str());
                }
            }
            // The clear button sits to the right, vertically between the two flag rows.
            const ImVec2 xp(x0 + step * 4 + 2 * s, y0 - row1_h * 0.5f);
            if (FlagButton("##hfclear", xp, size, IM_COL32(215, 40, 40, 255), IM_COL32(255, 255, 255, 255), "X", allowed)) {
                placing_hero_ = 0;
                GW::GameThread::Enqueue([] { GW::PartyMgr::UnflagAll(); });
            }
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
    double next_flag_check_ = 0.0;
};

}  // namespace hero_flags_impl

sdk::IModule* CreateHeroFlags()
{
    return new HeroFlags();
}

}  // namespace gwr::core
