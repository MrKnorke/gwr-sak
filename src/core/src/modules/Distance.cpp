// Port of GWToolbox++ DistanceWidget (MIT): distance to your target, as percent of the
// compass range and in game units, colored by the range band it falls into.
#include "BuiltinModules.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>

#include <algorithm>
#include <array>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace distance_impl {

namespace R = GW::Constants::Range;

struct DistanceSettings {
    bool hide_in_outpost = false;
    float size_header = 16.0f;  // 0 = not drawn
    float size_percent = 32.0f;
    float size_absolute = 20.0f;
    uint32_t color_adjacent = IM_COL32_WHITE;
    uint32_t color_nearby = IM_COL32_WHITE;
    uint32_t color_area = IM_COL32_WHITE;
    uint32_t color_earshot = IM_COL32_WHITE;
    uint32_t color_cast = IM_COL32_WHITE;
    uint32_t color_spirit = IM_COL32_WHITE;
    uint32_t color_compass = IM_COL32_WHITE;
};

class Distance final : public sdk::ModuleBase<DistanceSettings> {
public:
    Distance() : ModuleBase("distance") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        const auto type = GW::Map::GetInstanceType();
        if (type == GW::Constants::InstanceType::Loading) return;
        if (settings_.hide_in_outpost && type == GW::Constants::InstanceType::Outpost) return;

        const GW::Agent* target = GW::Agents::GetTarget();
        const GW::Agent* me = target ? GW::Agents::GetObservingAgent() : nullptr;
        const bool has_distance = me && me != target;
        if (!has_distance && !sdk::LayoutMode()) return;

        const float dist = has_distance ? GW::GetDistance(me->pos, target->pos) : 0.0f;
        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Distance##gwr", ImVec2(vp->Size.x * 0.5f + 120.0f, 150.0f))) {
            const auto& host = sdk::Host();
            if (settings_.size_header > 0.0f) sdk::OutlinedText(host.font_bold, settings_.size_header, ui::color::Text, TR("Distance"));
            if (!has_distance) {
                sdk::OutlinedText(host.font_regular, std::max(14.0f, settings_.size_absolute), ui::color::TextMuted, TR("No target"));
            }
            else {
                if (settings_.size_percent > 0.0f) {
                    const auto text = std::format("{:.0f} %", dist * 100.0f / R::Compass);
                    sdk::OutlinedText(host.font_bold, settings_.size_percent, ColorFor(dist), text.c_str());
                }
                if (settings_.size_absolute > 0.0f) {
                    const auto text = std::format("{:.0f}", dist);
                    sdk::OutlinedText(host.font_regular, settings_.size_absolute, ui::color::Text, text.c_str());
                }
            }
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = ImGui::Checkbox(TR("Hide in outposts"), &s.hide_in_outpost);
        ImGui::SeparatorText(TR("Text sizes"));
        ImGui::TextDisabled(TR("0 hides that line."));
        c |= ImGui::SliderFloat(TR("'Distance' header"), &s.size_header, 0.0f, 64.0f, TR("%.0f px"));
        c |= ImGui::SliderFloat(TR("Percent value"), &s.size_percent, 0.0f, 96.0f, TR("%.0f px"));
        c |= ImGui::SliderFloat(TR("Absolute value"), &s.size_absolute, 0.0f, 64.0f, TR("%.0f px"));
        ImGui::SeparatorText(TR("Percent color by range"));
        for (const auto& band : Bands()) {
            const auto label = std::format("{} (up to {:.0f})", band.name, band.range);
            c |= ui::ColorEdit(label.c_str(), band.color);
        }
        if (ImGui::Button(TR("Suggested colors"))) {
            s.color_adjacent = IM_COL32(255, 80, 80, 255);
            s.color_nearby = IM_COL32(255, 150, 60, 255);
            s.color_area = IM_COL32(255, 220, 60, 255);
            s.color_earshot = IM_COL32(120, 230, 90, 255);
            s.color_cast = IM_COL32(80, 200, 255, 255);
            s.color_spirit = IM_COL32(170, 140, 255, 255);
            s.color_compass = IM_COL32_WHITE;
            c = true;
        }
        ui::HelpTooltip(TR("Gives each range band its own color instead of all white."));
        if (c) RequestSave();
    }

private:
    struct Band {
        const char* name;
        float range;
        uint32_t* color;
    };

    std::array<Band, 7> Bands()
    {
        auto& s = settings_;
        return {{{"Adjacent", R::Adjacent, &s.color_adjacent},
                 {"Nearby", R::Nearby, &s.color_nearby},
                 {"Area", R::Area, &s.color_area},
                 {"Earshot", R::Earshot, &s.color_earshot},
                 {"Cast", R::Spellcast, &s.color_cast},
                 {"Spirit", R::Spirit, &s.color_spirit},
                 {"Compass", R::Compass, &s.color_compass}}};
    }

    ImU32 ColorFor(float dist)
    {
        for (const auto& band : Bands()) {
            if (dist <= band.range) return *band.color;
        }
        return ui::color::Text;
    }
};

}

sdk::IModule* CreateDistance()
{
    return new Distance();
}

}
