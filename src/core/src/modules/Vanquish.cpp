// Port of GWToolbox++ VanquishWidget (MIT): foes killed / total while vanquishing in
// Hard Mode. Ctrl+click posts the progress in party chat.
#include "BuiltinModules.h"
#include "game/GameUtil.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>

#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace vanquish_impl {

struct VanquishSettings {
    float size = 26.0f;
};

class Vanquish final : public sdk::ModuleBase<VanquishSettings> {
public:
    Vanquish() : ModuleBase("vanquish") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        const auto left = GW::Map::GetFoesToKill();
        const auto killed = GW::Map::GetFoesKilled();
        const bool active = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable && GW::PartyMgr::GetIsPartyInHardMode() && left > 0;
        if (!active && !sdk::LayoutMode()) return;
        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Vanquish##gwr", ImVec2(vp->Size.x - 260.0f, 220.0f))) {
            sdk::OutlinedText(sdk::Host().font_regular, 16.0f, ui::color::TextSecondary, TR("Vanquished"));
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, ui::color::Text, std::format("{} / {}", killed, killed + left).c_str());
            if (active && ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                game_util::QueueChat('#', std::format(L"We have vanquished {} {}! {} {} remaining.", killed, killed == 1 ? L"foe" : L"foes", left,
                                                      left == 1 ? L"foe" : L"foes"));
            }
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::SliderFloat(TR("Size"), &settings_.size, 14.0f, 72.0f, TR("%.0f px"))) RequestSave();
        ImGui::TextDisabled(TR("Shown in Hard Mode explorable areas with foes left to kill."));
    }
};

}

sdk::IModule* CreateVanquish()
{
    return new Vanquish();
}

}
