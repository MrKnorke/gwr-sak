// Port of GWToolbox++ LatencyWidget (MIT): current and average ping read from the
// game's own latency display. Ctrl+click (in layout mode) or /ping posts it to party chat.
#include "BuiltinModules.h"
#include "game/GameUtil.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <algorithm>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace latency_impl {

struct LatencyFrameContext {
    void* vtable;
    uint32_t frame_id;
    void* h0008;
    uint32_t frame_id_dupe;
    GW::Array<uint32_t> h0010;
    uint32_t average_ping;
    uint32_t h0024;
    uint32_t current_ping;
    uint32_t h002C;
    uint32_t state;
    uint32_t h0034;
};
static_assert(sizeof(LatencyFrameContext) == 0x38);

const LatencyFrameContext* Context()
{
    GW::UI::Frame* frame = GW::UI::GetFrameByLabel(L"DnStat");
    return frame ? static_cast<const LatencyFrameContext*>(GW::UI::GetFrameContext(frame)) : nullptr;
}

uint32_t Ping()
{
    const auto* c = Context();
    return c ? c->current_ping : 0;
}

uint32_t AveragePing()
{
    const auto* c = Context();
    return c ? c->average_ping : 0;
}

void PostPing()
{
    game_util::QueueChat('#', std::format(L"Current Ping: {}ms, Avg Ping: {}ms", Ping(), AveragePing()));
}

struct LatencySettings {
    int red_threshold = 250;
    bool show_average = true;
    float size = 22.0f;
};

class Latency final : public sdk::ModuleBase<LatencySettings> {
public:
    Latency() : ModuleBase("latency") {}

    void __cdecl Initialize() override
    {
        GW::Chat::CreateCommand(&chat_entry_, L"ping", [](GW::HookStatus*, const wchar_t*, int, const LPWSTR*) { PostPing(); });
    }

    void __cdecl Terminate() override { GW::Chat::DeleteCommand(&chat_entry_); }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Latency##gwr", ImVec2(vp->Size.x - 140.0f, 110.0f))) {
            const uint32_t ping = Ping();
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, Color(ping), TRF("{} ms", ping).c_str());
            if (settings_.show_average) {
                const uint32_t avg = AveragePing();
                sdk::OutlinedText(sdk::Host().font_regular, settings_.size * 0.7f, Color(avg), TRF("avg {} ms", avg).c_str());
            }
            if (ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) PostPing();
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        bool c = ImGui::SliderInt(TR("Red from (ms)"), &settings_.red_threshold, 50, 1000);
        c |= ImGui::Checkbox(TR("Show average"), &settings_.show_average);
        c |= ImGui::SliderFloat(TR("Size"), &settings_.size, 12.0f, 64.0f, TR("%.0f px"));
        ImGui::TextDisabled(TR("/ping posts your ping in party chat."));
        if (c) RequestSave();
    }

private:
    ImU32 Color(uint32_t ping) const
    {
        const float x = std::clamp(static_cast<float>(ping) / static_cast<float>(std::max(1, settings_.red_threshold)), 0.0f, 1.0f);
        return ImGui::ColorConvertFloat4ToU32(ImVec4(std::min(1.0f, 2.0f * x), std::min(1.0f, 2.0f * (1.0f - x)), 0.0f, 1.0f));
    }

    GW::HookEntry chat_entry_;
};

}

sdk::IModule* CreateLatency()
{
    return new Latency();
}

}
