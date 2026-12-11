// cutSkip: skips cinematics automatically (like GWToolbox++'s "Automatically skip cinematics").
// Polls GW::Map::GetIsInCinematic() on the game thread and asks the game to skip once per
// cinematic, after an optional delay. In a party this is your skip vote; the cinematic ends
// when everyone has voted. A failed request is retried once a second.
#include "BuiltinModules.h"

#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Managers/MapMgr.h>

#include <Windows.h>

#include <gwr/I18n.h>

namespace gwr::core {

inline namespace cut_skip_impl {

struct CutSkipSettings {
    bool auto_skip = true;
    int delay_ms = 0;
    bool notify = false;
};

constexpr uint64_t kRetryMs = 1000;

class CutSkip final : public sdk::ModuleBase<CutSkipSettings> {
public:
    CutSkip() : ModuleBase("cut_skip") {}

    void __cdecl Update(float) override
    {
        if (!GW::Map::GetIsInCinematic()) {
            started_at_ = next_try_at_ = 0;
            requested_ = false;
            return;
        }
        const uint64_t now = GetTickCount64();
        if (!started_at_) started_at_ = now;
        if (!settings_.auto_skip || requested_) return;
        if (now - started_at_ < static_cast<uint64_t>(settings_.delay_ms) || now < next_try_at_) return;

        if (GW::Map::SkipCinematic()) {
            requested_ = true;
            ++skipped_;
            if (settings_.notify) sdk::Toast(sdk::LogLevel::Info, TR("Cinematic skipped"));
        }
        else {
            next_try_at_ = now + kRetryMs;
        }
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        ImGui::TextWrapped(TR("Skips cinematics automatically. In a party this counts as your skip vote; the cinematic ends once everyone has voted."));
        c |= ImGui::Checkbox(TR("Skip cinematics automatically"), &s.auto_skip);
        ImGui::BeginDisabled(!s.auto_skip);
        c |= ImGui::DragInt(TR("Delay before skipping"), &s.delay_ms, 50.f, 0, 10000, TR("%d ms"), ImGuiSliderFlags_AlwaysClamp);
        c |= ImGui::Checkbox(TR("Show a notice when a cinematic is skipped"), &s.notify);
        ImGui::EndDisabled();

        const bool in_cinematic = GW::Map::GetIsInCinematic();
        ImGui::BeginDisabled(!in_cinematic);
        if (ImGui::Button(TR("Skip now"))) GW::Map::SkipCinematic();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TRF("Skipped this session: {}", skipped_).c_str());
        if (c) RequestSave();
    }

private:
    uint64_t started_at_ = 0;
    uint64_t next_try_at_ = 0;
    bool requested_ = false;
    int skipped_ = 0;
};

}

sdk::IModule* CreateCutSkip()
{
    return new CutSkip();
}

}
