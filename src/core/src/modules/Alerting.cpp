// Alerting: full-screen cues about your own character. A red border flashes when a hit lands on you,
// the screen is tinted while your Health is low (two levels), and a short blue flash marks your Energy
// dropping below a threshold. A glowing ring around your character shows a Health-degenerating hex
// (purple ring) and a Health-degenerating condition (reddish fill inside the ring). Colors, sizes,
// thresholds and timings are configurable.
#include "BuiltinModules.h"
#include "game/WorldRenderer.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace alerting_impl {

namespace V = GW::Packet::StoC::GenericValueID;

struct AlertingSettings {
    bool hit_enabled = true;
    uint32_t hit_color = IM_COL32(230, 20, 20, 200);
    float hit_border_width = 60.f;  // px, the border fades out towards the screen centre
    int hit_duration_ms = 400;

    bool health_enabled = true;
    float health_low_pct = 66.f;
    uint32_t health_low_color = IM_COL32(255, 40, 40, 30);
    float health_critical_pct = 33.f;
    uint32_t health_critical_color = IM_COL32(110, 0, 0, 70);

    bool energy_enabled = true;
    float energy_low_pct = 50.f;
    uint32_t energy_color = IM_COL32(40, 110, 255, 70);
    int energy_flash_ms = 350;

    bool degen_enabled = true;
    float degen_diameter_cm = 10.f;  // outer size on screen
    float degen_width_cm = 1.f;      // ring thickness
    float degen_blur_cm = 0.35f;     // soft fade on each edge
    float degen_height = 80.f;       // ring centre above the character's feet, game units
    uint32_t degen_hex_color = IM_COL32(170, 60, 255, 230);
    uint32_t degen_condition_color = IM_COL32(230, 40, 40, 110);

    bool explorable_only = true;
};

constexpr uint64_t kPreviewMs = 3000;

ImU32 ScaleAlpha(ImU32 color, float factor)
{
    const auto a = static_cast<uint32_t>(static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(factor, 0.f, 1.f));
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

class Alerting final : public sdk::ModuleBase<AlertingSettings> {
public:
    Alerting() : ModuleBase("alerting") {}

    void __cdecl Initialize() override
    {
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericModifier>(
            &modifier_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericModifier* p) { OnModifier(*p); }, 0x8000);
    }

    void __cdecl Terminate() override { GW::StoC::RemoveCallbacks(&modifier_entry_); }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        const auto type = GW::Map::GetInstanceType();
        if (type == GW::Constants::InstanceType::Loading) return;
        const bool previewing = GetTickCount64() < degen_preview_until_;
        if (settings_.explorable_only && type != GW::Constants::InstanceType::Explorable && !previewing) {
            energy_armed_ = true;
            return;
        }
        const auto* agent = GW::Agents::GetControlledCharacter();
        const auto* me = agent ? agent->GetAsAgentLiving() : nullptr;
        if (!me || me->GetIsDead()) {
            energy_armed_ = true;
            return;
        }

        const auto& s = settings_;
        const auto now = GetTickCount64();
        const auto* vp = ImGui::GetMainViewport();
        const ImVec2 p0 = vp->Pos;
        const ImVec2 p1(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
        auto* draw = ImGui::GetBackgroundDrawList();

        // Low Health tint: critical overrides low.
        if (s.health_enabled) {
            const float hp = me->hp * 100.f;
            if (hp < s.health_critical_pct) draw->AddRectFilled(p0, p1, s.health_critical_color);
            else if (hp < s.health_low_pct) draw->AddRectFilled(p0, p1, s.health_low_color);
        }

        // Energy flash once per crossing below the threshold; re-armed when it is back above.
        if (s.energy_enabled && me->max_energy > 0) {
            const float energy = me->energy * 100.f;
            if (energy < s.energy_low_pct) {
                if (energy_armed_) {
                    energy_flash_at_ = now;
                    energy_armed_ = false;
                }
            } else {
                energy_armed_ = true;
            }
            const auto age = now - energy_flash_at_;
            if (energy_flash_at_ && age < static_cast<uint64_t>(s.energy_flash_ms)) {
                draw->AddRectFilled(p0, p1, ScaleAlpha(s.energy_color, 1.f - static_cast<float>(age) / static_cast<float>(s.energy_flash_ms)));
            }
        }

        // Degeneration ring around the character.
        if (s.degen_enabled) {
            const bool preview = now < degen_preview_until_;
            const bool hex = preview || me->GetIsDegenHexed();
            const bool condition = preview || HasDegenCondition(*me);
            if (hex || condition) DrawDegenRing(draw, *me, vp->Pos, hex, condition);
        }

        // Hit border.
        const auto hit_at = hit_at_.load(std::memory_order_relaxed);
        if (s.hit_enabled && hit_at && now - hit_at < static_cast<uint64_t>(s.hit_duration_ms)) {
            const float fade = 1.f - static_cast<float>(now - hit_at) / static_cast<float>(s.hit_duration_ms);
            DrawBorder(draw, p0, p1, std::min(s.hit_border_width, std::min(vp->Size.x, vp->Size.y) / 2.f), ScaleAlpha(s.hit_color, fade));
        }
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        ImGui::TextWrapped(TR("Screen cues about your own character: a red border when you take damage, a tint while your Health is low and a short flash when your Energy drops low."));
        c |= ImGui::Checkbox(TR("Only in explorable areas"), &s.explorable_only);

        ImGui::SeparatorText(TR("Damage taken"));
        c |= ImGui::Checkbox(TR("Flash border on hit"), &s.hit_enabled);
        c |= ui::ColorEdit(TR("Border color"), &s.hit_color);
        c |= ImGui::DragFloat(TR("Border width"), &s.hit_border_width, 1.f, 5.f, 400.f, TR("%.0f px"), ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::DragInt(TR("Border duration"), &s.hit_duration_ms, 10.f, 50, 3000, TR("%d ms"), ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::Button(TR("Test##hit"))) hit_at_ = GetTickCount64();

        ImGui::SeparatorText(TR("Low Health"));
        c |= ImGui::Checkbox(TR("Tint screen on low Health"), &s.health_enabled);
        c |= ImGui::DragFloat(TR("Low below"), &s.health_low_pct, 0.5f, 0.f, 100.f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Low tint"), &s.health_low_color);
        c |= ImGui::DragFloat(TR("Critical below"), &s.health_critical_pct, 0.5f, 0.f, 100.f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Critical tint"), &s.health_critical_color);

        ImGui::SeparatorText(TR("Low Energy"));
        c |= ImGui::Checkbox(TR("Flash screen on low Energy"), &s.energy_enabled);
        c |= ImGui::DragFloat(TR("Energy below"), &s.energy_low_pct, 0.5f, 0.f, 100.f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Flash color"), &s.energy_color);
        c |= ImGui::DragInt(TR("Flash duration"), &s.energy_flash_ms, 10.f, 50, 3000, TR("%d ms"), ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::Button(TR("Test##energy"))) energy_flash_at_ = GetTickCount64();

        ImGui::SeparatorText(TR("Health degeneration"));
        c |= ImGui::Checkbox(TR("Ring around your character"), &s.degen_enabled);
        ImGui::TextDisabled(TR("Purple ring: a hex degenerates your Health. Reddish inside: a condition does\n(Bleeding, Poison, Disease, Burning)."));
        c |= ui::ColorEdit(TR("Hex ring color"), &s.degen_hex_color);
        c |= ui::ColorEdit(TR("Condition fill color"), &s.degen_condition_color);
        c |= ImGui::DragFloat(TR("Diameter"), &s.degen_diameter_cm, 0.1f, 1.f, 50.f, TR("%.1f cm"), ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::DragFloat(TR("Ring width"), &s.degen_width_cm, 0.05f, 0.1f, 10.f, TR("%.2f cm"), ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::DragFloat(TR("Edge blur"), &s.degen_blur_cm, 0.05f, 0.f, 5.f, TR("%.2f cm"), ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::DragFloat(TR("Height above feet"), &s.degen_height, 1.f, 0.f, 300.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::TextDisabled(TR("Centimetres assume %.0f px per inch (Windows display scaling)."), PixelsPerInch());
        if (ImGui::Button(TR("Test##degen"))) degen_preview_until_ = GetTickCount64() + kPreviewMs;

        ImGui::TextDisabled(TR("Alpha of each color sets how strong it is."));
        if (c) RequestSave();
    }

private:
    void OnModifier(const GW::Packet::StoC::GenericModifier& p)
    {
        if (p.type != V::damage && p.type != V::critical && p.type != V::armorignoring) return;
        if (p.value >= 0.f) return;  // positive values are healing
        if (p.target_id == 0 || p.target_id != GW::Agents::GetControlledCharacterId()) return;
        hit_at_.store(GetTickCount64(), std::memory_order_relaxed);
    }

    static bool HasDegenCondition(const GW::AgentLiving& me)
    {
        if (me.GetIsBleeding() || me.GetIsPoisoned()) return true;
        // Burning and Disease have no flag of their own: look them up in the player's effects.
        const auto* effects = GW::Effects::GetPlayerEffects();
        if (!effects) return false;
        using S = GW::Constants::SkillID;
        return std::ranges::any_of(*effects, [](const GW::Effect& e) {
            return e.skill_id == S::Burning || e.skill_id == S::Disease || e.skill_id == S::Poison || e.skill_id == S::Bleeding;
        });
    }

    static float PixelsPerInch()
    {
        static float dpi = [] {
            HDC dc = GetDC(nullptr);
            const int v = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
            if (dc) ReleaseDC(nullptr, dc);
            return static_cast<float>(v > 0 ? v : 96);
        }();
        return dpi;
    }

    void DrawDegenRing(ImDrawList* draw, const GW::AgentLiving& me, ImVec2 origin, bool hex, bool condition) const
    {
        const auto& s = settings_;
        float sx = 0.f, sy = 0.f;
        if (!world_renderer::WorldToScreen(me.pos.x, me.pos.y, me.z - s.degen_height, sx, sy)) return;
        const ImVec2 c(origin.x + sx, origin.y + sy);
        const float px_per_cm = PixelsPerInch() / 2.54f;
        const float r_out = s.degen_diameter_cm * 0.5f * px_per_cm;
        const float width = std::min(s.degen_width_cm * px_per_cm, r_out);
        const float blur = s.degen_blur_cm * px_per_cm;
        const float r_in = r_out - width;

        if (condition) {
            // Reddish disc filling the inside of the ring, its edge fading into the ring.
            const float edge = r_in + width * 0.5f;
            SoftBand(draw, c, 0.f, 0.f, std::max(0.f, edge - blur), edge, s.degen_condition_color);
        }
        if (hex) {
            // Solid core between the blurred inner and outer edges.
            const float half_blur = std::min(blur, width) * 0.5f;
            SoftBand(draw, c, std::max(0.f, r_in - half_blur), r_in + half_blur, r_out - half_blur, r_out + half_blur, s.degen_hex_color);
        }
    }

    // Annulus with alpha 0 at r0, full from r1 to r2 and 0 again at r3 (r0 <= r1 <= r2 <= r3).
    static void SoftBand(ImDrawList* draw, ImVec2 c, float r0, float r1, float r2, float r3, ImU32 col)
    {
        if ((col & IM_COL32_A_MASK) == 0 || r3 <= 0.f) return;
        const ImU32 clear = col & ~IM_COL32_A_MASK;
        const float radii[4] = {r0, r1, r2, r3};
        const ImU32 cols[4] = {r0 == r1 ? col : clear, col, col, clear};
        const int segments = std::clamp(static_cast<int>(r3 * 0.75f), 48, 256);
        const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
        draw->PrimReserve(segments * 3 * 6, segments * 4);
        const auto first = static_cast<unsigned>(draw->_VtxCurrentIdx);
        for (int i = 0; i < segments; ++i) {
            const float a = static_cast<float>(i) * 2.f * std::numbers::pi_v<float> / static_cast<float>(segments);
            const float ca = std::cos(a), sa = std::sin(a);
            for (int k = 0; k < 4; ++k) draw->PrimWriteVtx(ImVec2(c.x + ca * radii[k], c.y + sa * radii[k]), uv, cols[k]);
        }
        for (int i = 0; i < segments; ++i) {
            const unsigned v0 = first + static_cast<unsigned>(i) * 4u;
            const unsigned v1 = first + static_cast<unsigned>((i + 1) % segments) * 4u;
            for (unsigned k = 0; k < 3; ++k) {
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(v0 + k));
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(v0 + k + 1));
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(v1 + k + 1));
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(v0 + k));
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(v1 + k + 1));
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(v1 + k));
            }
        }
    }

    // Four edge bands fading from the color at the screen edge to transparent inwards.
    static void DrawBorder(ImDrawList* draw, ImVec2 p0, ImVec2 p1, float w, ImU32 col)
    {
        const ImU32 clear = col & ~IM_COL32_A_MASK;
        draw->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + w), col, col, clear, clear);                 // top
        draw->AddRectFilledMultiColor(ImVec2(p0.x, p1.y - w), p1, clear, clear, col, col);                 // bottom
        draw->AddRectFilledMultiColor(p0, ImVec2(p0.x + w, p1.y), col, clear, clear, col);                 // left
        draw->AddRectFilledMultiColor(ImVec2(p1.x - w, p0.y), p1, clear, col, col, clear);                 // right
    }

    GW::HookEntry modifier_entry_;
    std::atomic<uint64_t> hit_at_{0};
    uint64_t energy_flash_at_ = 0;
    uint64_t degen_preview_until_ = 0;
    bool energy_armed_ = true;
};

}

sdk::IModule* CreateAlerting()
{
    return new Alerting();
}

}
