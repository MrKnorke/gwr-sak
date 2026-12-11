// Port of GWToolbox++ DangerRingsModule (MIT): enemy area effects (Meteor Shower, Fire Storm,
// Maelstrom, traps, ...) drawn as rings on the ground of the game world, so you see where not to
// stand. Drawn through world_renderer with the fixed-function pipeline instead of GWToolbox' shaders.
#include "BuiltinModules.h"
#include "game/AoeEffects.h"
#include "game/TerrainDrape.h"
#include "game/WorldOverlayLogic.h"
#include "game/WorldRenderer.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace danger_rings_impl {

namespace wr = world_renderer;

struct DangerRingsSettings {
    float render_max_distance = 5000.f;
    float fog_factor = 1.0f;
    float ring_thickness = 40.f;
    float rim_opacity = 0.9f;
    float fill_opacity = 0.35f;
    float edge_glow = 80.f;  // soft band fading out beyond the rim
    float z_lift = 8.f;  // above the floor against z-fighting (GW up is -z)
    float pulse_speed = 1.2f;
    float inside_boost = 1.8f;  // opacity multiplier while our character stands in the field (1 = off)
    uint32_t color_enemy = IM_COL32(235, 40, 40, 255);
    uint32_t color_ally = IM_COL32(40, 210, 70, 0);  // alpha 0: our own AoE hidden by default
};

constexpr int kMinSegments = 64;
constexpr int kMaxSegments = 512;
constexpr float kSampleSpacing = 25.f;
constexpr int kMaxBuildsPerFrame = 1;  // surface queries over all planes are bounded per frame
constexpr uint64_t kShownTimeout = 250;

class DangerRings;
DangerRings* g_self = nullptr;

class DangerRings final : public sdk::ModuleBase<DangerRingsSettings> {
public:
    DangerRings() : ModuleBase("danger_rings") {}

    void __cdecl Initialize() override
    {
        g_self = this;
        aoe_effects::Initialize();
        wr::RegisterDraw(&DangerRings::DrawInWorld);
    }

    void __cdecl Terminate() override
    {
        wr::UnregisterDraw(&DangerRings::DrawInWorld);
        aoe_effects::Terminate();
        meshes_.clear();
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
        ImGui::TextWrapped(TR("Enemy area effects (Meteor Shower, Fire Storm, Maelstrom, Chaos Storm, Lava Font, traps, ...) as rings on the ground."));
        bool c = false, rebuild = false;
        c |= ImGui::DragFloat(TR("Maximum render distance"), &s.render_max_distance, 5.f, 10.f, 100000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Ring thickness"), &s.ring_thickness, 1.f, 5.f, 500.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Rim opacity"), &s.rim_opacity, 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Fill opacity"), &s.fill_opacity, 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Edge glow"), &s.edge_glow, 1.f, 0.f, 500.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        rebuild |= ImGui::DragFloat(TR("Height lift"), &s.z_lift, 0.5f, 0.f, 200.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::DragFloat(TR("Pulse speed"), &s.pulse_speed, 0.05f, 0.f, 5.f, TR("%.2f Hz"), ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::TextDisabled(TR("0 = no pulsing"));
        c |= ImGui::DragFloat(TR("Warning boost while inside"), &s.inside_boost, 0.05f, 1.f, 4.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::TextDisabled(TR("1 = off"));
        ImGui::Separator();
        rebuild |= ui::ColorEdit(TR("Enemy AoE"), &s.color_enemy);
        ImGui::SameLine();
        rebuild |= ui::ColorEdit(TR("Our AoE"), &s.color_ally);
        ImGui::TextDisabled(TR("Alpha 0 hides that side."));
        if (rebuild) meshes_.clear();
        if (c || rebuild) RequestSave();
    }

protected:
    void OnSettingsLoaded() override { meshes_.clear(); }

private:
    struct Mesh {
        float built_range = 0;
        std::vector<wr::Vertex> verts;  // alpha baked per band, scaled by the envelope each frame
    };

    static void DrawInWorld(IDirect3DDevice9* device)
    {
        if (g_self) g_self->Render(device);
    }

    int Segments(float radius) const
    {
        const float circumference = std::max(radius, settings_.ring_thickness) * 2.f * std::numbers::pi_v<float>;
        return std::clamp(static_cast<int>(std::ceil(circumference / kSampleSpacing)), kMinSegments, kMaxSegments);
    }

    void BuildMesh(const aoe_effects::ActiveEffect& effect, Mesh& mesh, uint32_t n_planes) const
    {
        const auto& s = settings_;
        mesh.built_range = effect.range;
        mesh.verts.clear();
        const int segments = Segments(effect.range);
        const float center_z = terrain_drape::SurfaceZ(effect.x, effect.y, n_planes);

        // Rings of the mesh: radius plus opacity. Fill fades in towards the rim, the rim is crisp
        // (inner edge softer than the outer), a glow band fades out beyond it. A radius appears twice
        // where the opacity jumps; the zero-width band between the copies is skipped.
        struct Ring {
            float r, opacity;
        };
        const float rim_in = std::max(0.f, effect.range - s.ring_thickness);
        std::vector<Ring> rings;
        const auto fill_at = [&](float r) { return s.fill_opacity * (0.3f + 0.7f * (rim_in > 0.f ? r / rim_in : 1.f)); };
        rings.push_back({0.f, fill_at(0.f)});
        for (float r = kSampleSpacing; r < rim_in; r += kSampleSpacing) rings.push_back({r, fill_at(r)});
        if (rim_in > 0.f) rings.push_back({rim_in, fill_at(rim_in)});
        rings.push_back({rim_in, s.rim_opacity * 0.55f});
        rings.push_back({effect.range, s.rim_opacity});
        if (s.edge_glow > 1.f) {
            rings.push_back({effect.range, s.rim_opacity * 0.5f});
            rings.push_back({effect.range + s.edge_glow, 0.f});
        }
        const auto n_rings = static_cast<int>(rings.size());

        std::vector<std::vector<wr::Vertex>> points(n_rings, std::vector<wr::Vertex>(segments));
        for (int r = 0; r < n_rings; ++r) {
            for (int i = 0; i < segments; ++i) {
                const float angle = static_cast<float>(i) * (2.f * std::numbers::pi_v<float> / static_cast<float>(segments));
                const float x = effect.x + std::cos(angle) * rings[r].r;
                const float y = effect.y + std::sin(angle) * rings[r].r;
                float z = rings[r].r > 0.f ? terrain_drape::SurfaceZ(x, y, n_planes) : center_z;
                if (z == 0.f) z = center_z;
                points[r][i] = {x, y, z, 0};
            }
        }

        // Conform to the terrain: a flat triangle between two samples cuts into a convex bump, so every
        // vertex takes the highest (smallest z, GW up is -z) height among itself and its neighbours.
        std::vector<std::vector<float>> z_final(n_rings, std::vector<float>(segments));
        for (int r = 0; r < n_rings; ++r) {
            for (int i = 0; i < segments; ++i) {
                float z = points[r][i].z;
                for (int dr = -1; dr <= 1; ++dr) {
                    const int rr = r + dr;
                    if (rr < 0 || rr >= n_rings) continue;
                    z = std::min(z, points[rr][i].z);
                    z = std::min(z, points[rr][(i + 1) % segments].z);
                    z = std::min(z, points[rr][(i + segments - 1) % segments].z);
                }
                z_final[r][i] = z - s.z_lift;
            }
        }

        const uint32_t base = effect.from_enemy ? s.color_enemy : s.color_ally;
        mesh.verts.reserve(static_cast<size_t>(n_rings - 1) * segments * 6);
        for (int band = 0; band < n_rings - 1; ++band) {
            if (rings[band].r == rings[band + 1].r) continue;
            const uint32_t col_in = wr::ToD3D(base, rings[band].opacity);
            const uint32_t col_out = wr::ToD3D(base, rings[band + 1].opacity);
            for (int i = 0; i < segments; ++i) {
                const int i1 = (i + 1) % segments;
                auto a = points[band][i], b = points[band + 1][i], c = points[band + 1][i1], d = points[band][i1];
                a.z = z_final[band][i];
                b.z = z_final[band + 1][i];
                c.z = z_final[band + 1][i1];
                d.z = z_final[band][i1];
                a.color = d.color = col_in;
                b.color = c.color = col_out;
                mesh.verts.insert(mesh.verts.end(), {a, b, c, a, c, d});
            }
        }
    }

    void Render(IDirect3DDevice9* device)
    {
        const auto now = GetTickCount64();
        if (now - shown_at_ > kShownTimeout || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) {
            meshes_.clear();
            return;
        }
        aoe_effects::GetActive(effects_);
        std::erase_if(meshes_, [this](const auto& entry) {
            return std::ranges::none_of(effects_, [&entry](const auto& e) { return e.uid == entry.first; });
        });
        if (effects_.empty()) return;

        const auto n_planes = terrain_drape::PathingPlaneCount();
        const float t_seconds = static_cast<float>(now % 3600000) / 1000.f;
        frame_.clear();
        int builds = 0;
        const GW::AgentLiving* me = GW::Agents::GetControlledCharacter();
        for (const auto& effect : effects_) {
            if (((effect.from_enemy ? settings_.color_enemy : settings_.color_ally) >> 24) == 0) continue;
            auto& mesh = meshes_[effect.uid];
            if (mesh.verts.empty() || mesh.built_range != effect.range) {
                if (!n_planes || builds >= kMaxBuildsPerFrame) continue;  // retry next frame
                BuildMesh(effect, mesh, n_planes);
                ++builds;
            }
            const float env = world_overlay::DangerEnvelope(static_cast<float>(now - effect.start_ms), static_cast<float>(effect.duration_ms),
                                                            t_seconds, settings_.pulse_speed);
            if (env <= 0.f) continue;
            float boost = 1.f;
            if (me && settings_.inside_boost > 1.f) {
                const float dx = me->pos.x - effect.x, dy = me->pos.y - effect.y;
                if (dx * dx + dy * dy < effect.range * effect.range) boost = settings_.inside_boost;
            }
            for (auto v : mesh.verts) {
                const auto a = std::min(255u, static_cast<uint32_t>(static_cast<float>(v.color >> 24) * env * boost));
                v.color = (v.color & 0x00FFFFFFu) | (a << 24);
                frame_.push_back(v);
            }
        }
        wr::DrawTriangles(device, frame_, true, settings_.render_max_distance, settings_.fog_factor);
    }

    std::unordered_map<uint64_t, Mesh> meshes_;
    std::vector<aoe_effects::ActiveEffect> effects_;
    std::vector<wr::Vertex> frame_;
    uint64_t shown_at_ = 0;
};

}

sdk::IModule* CreateDangerRings()
{
    return new DangerRings();
}

}
