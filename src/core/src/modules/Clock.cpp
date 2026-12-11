#include "BuiltinModules.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <Windows.h>

#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace clock_impl {

struct ClockSettings {
    bool hours24 = true;
    bool seconds = false;
    float size = 26.0f;
};

class Clock final : public sdk::ModuleBase<ClockSettings> {
public:
    Clock() : ModuleBase("clock") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        SYSTEMTIME t{};
        GetLocalTime(&t);
        std::string text;
        const int hour = settings_.hours24 ? t.wHour : (t.wHour % 12 == 0 ? 12 : t.wHour % 12);
        text = settings_.seconds ? std::format("{:02}:{:02}:{:02}", hour, t.wMinute, t.wSecond) : std::format("{:02}:{:02}", hour, t.wMinute);
        if (!settings_.hours24) text += t.wHour < 12 ? " AM" : " PM";

        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Clock##gwr", ImVec2(vp->Size.x - 180.0f, 70.0f))) {
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, ui::color::Text, text.c_str());
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::Checkbox(TR("24 hour format"), &settings_.hours24);
        changed |= ImGui::Checkbox(TR("Show seconds"), &settings_.seconds);
        changed |= ImGui::SliderFloat(TR("Size"), &settings_.size, 12.0f, 72.0f, TR("%.0f px"));
        if (changed) RequestSave();
    }
};

}

sdk::IModule* CreateClock()
{
    return new Clock();
}

}
