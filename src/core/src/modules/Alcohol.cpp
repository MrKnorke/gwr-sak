// Port of GWToolbox++ AlcoholWidget (MIT): time left on your current alcohol level,
// tracked from the game's post-processing packets (lunars and salads filtered out).
#include "BuiltinModules.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Title.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <ctime>
#include <format>
#include <utility>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace alcohol_impl {

struct AlcoholSettings {
    bool only_when_drunk = true;
    float size = 30.0f;
};

uint32_t DrunkardPoints()
{
    const auto* game = GW::GetGameContext();
    if (!game || !game->world || !game->world->titles.valid()) return 0;
    constexpr auto idx = std::to_underlying(GW::Constants::TitleID::Drunkard);
    return game->world->titles.size() > idx ? game->world->titles[idx].current_points : 0;
}

class Alcohol final : public sdk::ModuleBase<AlcoholSettings> {
public:
    Alcohol() : ModuleBase("alcohol") {}

    void __cdecl Initialize() override
    {
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::PostProcess>(
            &entry_, [this](GW::HookStatus*, GW::Packet::StoC::PostProcess* p) { OnPostProcess(p->level, p->tint); }, -0x8000);
    }

    void __cdecl Terminate() override { GW::StoC::RemoveCallbacks(&entry_); }

    void __cdecl Update(float) override
    {
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        if (map == map_) return;
        last_drink_ = 0;
        seconds_ = level_ = prev_tint6_level_ = 0;
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Loading) {
            map_ = map;
            prev_points_ = DrunkardPoints();
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return;
        long left = 0;
        if (level_ != 0) {
            left = static_cast<long>(last_drink_ + seconds_) - static_cast<long>(std::time(nullptr));
            if (left < 0) level_ = 0;  // the game does not always send the "sober" packet
        }
        if (settings_.only_when_drunk && level_ == 0 && !sdk::LayoutMode()) return;
        left = std::max(0L, left);
        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Alcohol##gwr", ImVec2(vp->Size.x - 220.0f, 160.0f))) {
            sdk::OutlinedText(sdk::Host().font_regular, 16.0f, ui::color::TextSecondary, TRF("Alcohol level {}", level_).c_str());
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, ui::color::Text, std::format("{}:{:02}", left / 60 % 60, left % 60).c_str());
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        bool c = ImGui::Checkbox(TR("Only show while drunk"), &settings_.only_when_drunk);
        c |= ImGui::SliderFloat(TR("Size"), &settings_.size, 14.0f, 72.0f, TR("%.0f px"));
        ImGui::TextDisabled(TR("Only shown in explorable areas."));
        if (c) RequestSave();
    }

private:
    void OnPostProcess(uint32_t level, uint32_t tint)
    {
        if (tint == 8 && level == 5) return;  // Pahnai salad
        const uint32_t points = DrunkardPoints();
        const uint32_t gained = points > prev_points_ ? points - prev_points_ : 0;
        prev_points_ = points;
        if (tint == 6) {
            // Lunars jump straight to level 5 without gaining Drunkard points; real alcohol climbs 1..5.
            if (level == 5 && (prev_tint6_level_ + 1 < level || (prev_tint6_level_ == 5 && gained < 1))) {
                prev_tint6_level_ = level;
                return;
            }
            prev_tint6_level_ = level;
        }
        const auto now = std::time(nullptr);
        if (level > level_) {
            if (level_) seconds_ = static_cast<long>(seconds_ + last_drink_ - now);
            seconds_ += 60 * static_cast<long>(level - level_);
        }
        else {
            seconds_ = 60 * static_cast<long>(level);
        }
        last_drink_ = now;
        level_ = level;
    }

    GW::HookEntry entry_;
    uint32_t map_ = 0;
    uint32_t level_ = 0;
    uint32_t prev_tint6_level_ = 0;
    uint32_t prev_points_ = 0;
    long seconds_ = 0;
    std::time_t last_drink_ = 0;
};

}

sdk::IModule* CreateAlcohol()
{
    return new Alcohol();
}

}
