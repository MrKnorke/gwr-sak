// Port of GWToolbox++ SkillRangeRingsModule (MIT): while you hover a skill (skill bar, skills
// window, ...) its area is drawn as rings on the ground: AoE radius (around your target for targeted
// spells), earshot for shouts and chants, spirit range for rituals.
#include "BuiltinModules.h"
#include "game/TerrainDrape.h"
#include "game/WorldOverlayLogic.h"
#include "game/WorldRenderer.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace skill_range_rings_impl {

namespace wr = world_renderer;
namespace wo = world_overlay;

struct SkillRangeRingsSettings {
    float render_max_distance = 7000.f;
    float fog_factor = 0.6f;
    float ring_thickness = 24.f;
    float opacity = 0.7f;
    float z_lift = 5.f;
    bool aoe_at_target = true;
    bool fill_aoe = true;
    float fill_opacity = 0.3f;
    uint32_t color_aoe = IM_COL32(255, 120, 40, 255);
    uint32_t color_earshot = IM_COL32(80, 220, 120, 255);
    uint32_t color_effect = IM_COL32(190, 100, 255, 255);
};

constexpr int kMinSegments = 64;
constexpr int kMaxSegments = 512;
constexpr float kSampleSpacing = 25.f;
constexpr uint8_t kTargetNone = 0;  // Skill.target: no target (stances, flash enchantments)
constexpr float kAnchorMoveEpsilon = 1.f;
constexpr uint64_t kShownTimeout = 250;

// aoe_range is wrong in the game data, const_effect holds the radius.
constexpr GW::Constants::SkillID kStaleAoeRange[] = {GW::Constants::SkillID::Double_Dragon};

wo::SkillArea AreaOf(const GW::Skill& skill)
{
    using enum GW::Constants::SkillType;
    const auto type = skill.type;
    wo::SkillArea a;
    a.shout_like = type == Shout || type == Chant || type == EchoRefrain;
    a.ritual = type == Ritual;
    a.spell_like = type == Spell || type == Hex || type == Enchantment || type == Well || type == Signet || type == ItemSpell ||
                   type == WeaponSpell;
    a.targets_other = skill.target != kTargetNone;
    a.stale_aoe = std::ranges::find(kStaleAoeRange, skill.skill_id) != std::end(kStaleAoeRange);
    a.aoe_range = skill.aoe_range;
    a.const_effect = skill.const_effect;
    return a;
}

class SkillRangeRings;
SkillRangeRings* g_self = nullptr;

class SkillRangeRings final : public sdk::ModuleBase<SkillRangeRingsSettings> {
public:
    SkillRangeRings() : ModuleBase("skill_range_rings") {}

    void __cdecl Initialize() override
    {
        g_self = this;
        wr::RegisterDraw(&SkillRangeRings::DrawInWorld);
    }

    void __cdecl Terminate() override
    {
        wr::UnregisterDraw(&SkillRangeRings::DrawInWorld);
        Reset();
        g_self = nullptr;
    }

    void __cdecl Draw(bool* visible) override
    {
        if (*visible) shown_at_ = GetTickCount64();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        if (wr::HasFailed()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), TR("In-world drawing could not hook the game; rings are drawn on top of the HUD."));
        ImGui::TextWrapped(TR("Hover any skill (skill bar, skills window, ...) to see its ranges on the ground."));
        bool c = false, rebuild = false;
        rebuild |= ImGui::Checkbox(TR("Show the AoE ring at your current target"), &s.aoe_at_target);
        ImGui::SameLine();
        ImGui::TextDisabled(TR("(targeted area skills; off: always around you)"));
        rebuild |= ImGui::Checkbox(TR("Fill the AoE area"), &s.fill_aoe);
        if (s.fill_aoe)
            rebuild |= ImGui::DragFloat(TR("Fill opacity"), &s.fill_opacity, 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::DragFloat(TR("Maximum render distance"), &s.render_max_distance, 25.f, 10.f, 100000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Ring thickness"), &s.ring_thickness, 1.f, 4.f, 200.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Opacity"), &s.opacity, 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Height lift"), &s.z_lift, 0.5f, 0.f, 200.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Separator();
        rebuild |= ui::ColorEdit(TR("AoE radius"), &s.color_aoe);
        ImGui::SameLine();
        rebuild |= ui::ColorEdit(TR("Earshot (shouts, chants)"), &s.color_earshot);
        ImGui::SameLine();
        rebuild |= ui::ColorEdit(TR("Spirit range / constant effect"), &s.color_effect);
        if (rebuild) Reset();
        if (c || rebuild) RequestSave();
    }

protected:
    void OnSettingsLoaded() override { Reset(); }

private:
    static void DrawInWorld(IDirect3DDevice9* device)
    {
        if (g_self) g_self->Render(device);
    }

    void Reset()
    {
        specs_.clear();
        verts_.clear();
        built_skill_ = 0;
    }

    uint32_t ColorOf(wo::RingKind kind) const
    {
        switch (kind) {
        case wo::RingKind::Earshot: return settings_.color_earshot;
        case wo::RingKind::Effect: return settings_.color_effect;
        default: return settings_.color_aoe;
        }
    }

    int Segments(float radius) const
    {
        const float circumference = std::max(radius, settings_.ring_thickness) * 2.f * std::numbers::pi_v<float>;
        return std::clamp(static_cast<int>(std::ceil(circumference / kSampleSpacing)), kMinSegments, kMaxSegments);
    }

    // One ring band, each vertex on the surface below it.
    void EmitBand(float cx, float cy, uint32_t n_planes, float ref_z, const wo::RingSpec& spec)
    {
        const auto& s = settings_;
        const float half = std::max(2.f, s.ring_thickness) * 0.5f;
        const float r_in = std::max(1.f, spec.radius - half);
        const float r_out = spec.radius + half;
        const uint32_t col = wr::ToD3D(ColorOf(spec.kind), s.opacity);
        const int segments = Segments(spec.radius);
        std::vector<wr::Vertex> inner(segments), outer(segments);
        for (int i = 0; i < segments; ++i) {
            const float angle = static_cast<float>(i) * (2.f * std::numbers::pi_v<float> / static_cast<float>(segments));
            const float ca = std::cos(angle), sa = std::sin(angle);
            const float xi = cx + ca * r_in, yi = cy + sa * r_in;
            const float xo = cx + ca * r_out, yo = cy + sa * r_out;
            const float zi = terrain_drape::SurfaceZ(xi, yi, n_planes);
            const float zo = terrain_drape::SurfaceZ(xo, yo, n_planes);
            inner[i] = {xi, yi, (zi != 0.f ? zi : ref_z) - s.z_lift, col};
            outer[i] = {xo, yo, (zo != 0.f ? zo : ref_z) - s.z_lift, col};
        }
        for (int i = 0; i < segments; ++i) {
            const int i1 = (i + 1) % segments;
            verts_.insert(verts_.end(), {inner[i], outer[i], outer[i1], inner[i], outer[i1], inner[i1]});
        }
    }

    // Filled disc: polar grid (concentric rows), each vertex draped on the surface below it.
    void EmitDisc(float cx, float cy, uint32_t n_planes, float ref_z, const wo::RingSpec& spec)
    {
        const auto& s = settings_;
        const uint32_t col = wr::ToD3D(ColorOf(spec.kind), s.fill_opacity);
        const int segments = Segments(spec.radius);
        const int rows = std::clamp(static_cast<int>(std::ceil(spec.radius / (kSampleSpacing * 2.f))), 2, 40);
        const auto at = [&](int row, int seg) {
            const float r = spec.radius * static_cast<float>(row) / static_cast<float>(rows);
            const float angle = static_cast<float>(seg % segments) * (2.f * std::numbers::pi_v<float> / static_cast<float>(segments));
            const float x = cx + std::cos(angle) * r, y = cy + std::sin(angle) * r;
            const float z = terrain_drape::SurfaceZ(x, y, n_planes);
            return wr::Vertex{x, y, (z != 0.f ? z : ref_z) - s.z_lift, col};
        };
        for (int row = 0; row < rows; ++row) {
            for (int i = 0; i < segments; ++i) {
                const auto a = at(row, i), b = at(row, i + 1), c = at(row + 1, i), d = at(row + 1, i + 1);
                if (row == 0) verts_.insert(verts_.end(), {a, c, d});
                else verts_.insert(verts_.end(), {a, c, d, a, d, b});
            }
        }
    }

    void Render(IDirect3DDevice9* device)
    {
        const GW::Skill* skill = nullptr;
        const GW::AgentLiving* me = nullptr;
        if (GetTickCount64() - shown_at_ <= kShownTimeout && GW::Map::GetInstanceType() != GW::Constants::InstanceType::Loading) {
            me = GW::Agents::GetControlledCharacter();
            if (me) skill = GW::SkillbarMgr::GetHoveredSkill();
        }
        if (!skill || !me) {
            if (built_skill_) Reset();
            return;
        }
        const auto skill_id = static_cast<uint32_t>(skill->skill_id);
        if (skill_id != built_skill_) {
            specs_ = wo::SkillRings(AreaOf(*skill));
            built_skill_ = skill_id;
            verts_.clear();
        }
        if (specs_.empty()) return;

        // Re-drape only when an anchor moves; otherwise reuse the geometry.
        const GW::Agent* target = GW::Agents::GetTarget();
        const bool tgt_valid = settings_.aoe_at_target && target && target->agent_id != me->agent_id;
        const uint32_t target_id = tgt_valid ? target->agent_id : 0;
        const auto moved = [](float ax, float ay, float bx, float by) {
            return std::fabs(ax - bx) > kAnchorMoveEpsilon || std::fabs(ay - by) > kAnchorMoveEpsilon;
        };
        const bool rebuild = verts_.empty() || target_id != built_target_id_ || moved(me->pos.x, me->pos.y, built_me_x_, built_me_y_) ||
                             (tgt_valid && moved(target->pos.x, target->pos.y, built_target_x_, built_target_y_));
        if (rebuild) {
            const auto n_planes = terrain_drape::PathingPlaneCount();
            verts_.clear();
            for (const auto& spec : specs_) {
                const GW::Agent* anchor = spec.at_target && tgt_valid ? target : static_cast<const GW::Agent*>(me);
                const float ref = terrain_drape::SurfaceZ(anchor->pos.x, anchor->pos.y, n_planes);
                const float ref_z = ref != 0.f ? ref : anchor->z;
                if (settings_.fill_aoe && spec.kind == wo::RingKind::Aoe) EmitDisc(anchor->pos.x, anchor->pos.y, n_planes, ref_z, spec);
                EmitBand(anchor->pos.x, anchor->pos.y, n_planes, ref_z, spec);
            }
            built_me_x_ = me->pos.x;
            built_me_y_ = me->pos.y;
            built_target_id_ = target_id;
            built_target_x_ = tgt_valid ? target->pos.x : 0.f;
            built_target_y_ = tgt_valid ? target->pos.y : 0.f;
        }
        wr::DrawTriangles(device, verts_, true, settings_.render_max_distance, settings_.fog_factor);
    }

    std::vector<wo::RingSpec> specs_;
    std::vector<wr::Vertex> verts_;
    uint32_t built_skill_ = 0;
    uint32_t built_target_id_ = 0;
    float built_me_x_ = 0, built_me_y_ = 0, built_target_x_ = 0, built_target_y_ = 0;
    uint64_t shown_at_ = 0;
};

}

sdk::IModule* CreateSkillRangeRings()
{
    return new SkillRangeRings();
}

}
