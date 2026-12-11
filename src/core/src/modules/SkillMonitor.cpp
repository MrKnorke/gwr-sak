// Port of GWToolbox++ SkillMonitorWidget (MIT): the last skills each party member used,
// next to (or over) the party window's health bars, framed by outcome (casting, completed,
// cancelled, interrupted), plus a cast bar along the bottom of the health bar for long casts.
#include "BuiltinModules.h"
#include "game/PartyWindow.h"
#include "game/SkillIcons.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Packets/StoC.h>
#include <GWCA/Utilities/Hook.h>

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace skill_monitor_impl {

using SkillID = GW::Constants::SkillID;

enum class Status { Casting, Completed, Cancelled, Interrupted };

struct Activation {
    SkillID id;
    Status status;
    uint64_t last_update;  // GetTickCount64
    uint64_t cast_start;
    float cast_time;  // seconds
};

struct SkillMonitorSettings {
    bool hide_in_outpost = false;
    bool show_allies = false;
    uint32_t background = IM_COL32(0, 0, 0, 76);
    int user_offset = -1;
    bool flip_direction = false;
    bool overlay_party_window = false;

    int cast_indicator_threshold = 1000;  // ms
    int cast_indicator_height = 3;
    uint32_t cast_indicator_color = IM_COL32(55, 153, 30, 255);

    int border_thickness = 2;
    uint32_t color_completed = IM_COL32(219, 157, 14, 255);
    uint32_t color_casting = IM_COL32(55, 153, 30, 255);
    uint32_t color_cancelled = IM_COL32(71, 24, 102, 255);
    uint32_t color_interrupted = IM_COL32(71, 24, 102, 255);

    int history_length = 5;
    int history_timeout = 5000;  // ms, 0 = keep
};

class SkillMonitor final : public sdk::ModuleBase<SkillMonitorSettings> {
public:
    SkillMonitor() : ModuleBase("skill_monitor") {}

    void __cdecl Initialize() override
    {
        using M = GW::UI::UIMessage;
        for (const auto id : {M::kAgentSkillActivated, M::kAgentSkillActivatedInstantly, M::kAgentSkillCancelled, M::kAgentSkillInterrupted,
                              M::kAgentSkillStartedCast}) {
            GW::UI::RegisterUIMessageCallback(&ui_entry_, id, [this](GW::HookStatus*, GW::UI::UIMessage msg, void* wparam, void*) { OnUIMessage(msg, wparam); },
                                              0x4000);
        }
        // The client posts kAgentSkillInterrupted for real interrupts and plain self-cancels alike
        // (kAgentSkillCancelled is never sent); only the server's "interrupted" value tells them apart.
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValue>(&value_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericValue* p) {
            if (p->value_id != GW::Packet::StoC::GenericValueID::interrupted) return;
            std::scoped_lock lock(mutex_);
            interrupted_[p->agent_id] = true;
        });
    }

    void __cdecl Terminate() override
    {
        GW::UI::RemoveUIMessageCallback(&ui_entry_);
        GW::StoC::RemoveCallbacks(&value_entry_);
    }

    void __cdecl Update(float) override
    {
        const uint64_t now = GetTickCount64();
        const bool loading = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading;
        const size_t length = static_cast<size_t>(std::max(0, settings_.history_length));
        const uint64_t timeout = static_cast<uint64_t>(std::max(0, settings_.history_timeout));
        std::scoped_lock lock(mutex_);
        if (loading) {
            history_.clear();
            cast_times_.clear();
            interrupted_.clear();
            return;
        }
        for (auto it = history_.begin(); it != history_.end();) {
            auto& list = it->second;
            if (list.size() > length) list.erase(list.begin(), list.begin() + static_cast<ptrdiff_t>(list.size() - length));
            if (timeout) std::erase_if(list, [&](const Activation& a) { return now - a.last_update > timeout; });
            it = list.empty() ? history_.erase(it) : std::next(it);
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        const auto type = GW::Map::GetInstanceType();
        if (type == GW::Constants::InstanceType::Loading) return;
        if (settings_.hide_in_outpost && type == GW::Constants::InstanceType::Outpost) return;
        const auto& layout = party_window::Get();
        if (!layout || layout->bars.empty() || settings_.history_length <= 0) return;

        const auto& s = settings_;
        const float cell = layout->bars.front().max.y - layout->bars.front().min.y;
        const float width = cell * static_cast<float>(s.history_length);
        const float offset = static_cast<float>(std::abs(s.user_offset));
        float x;
        if (s.overlay_party_window) {
            x = s.user_offset < 0 ? layout->area_max.x - offset - width : layout->area_min.x + offset;
        }
        else {
            x = layout->area_min.x - offset - width;
            if (x < 0 || s.user_offset < 0) x = layout->area_max.x + offset;
        }

        ImGui::SetNextWindowPos(ImVec2(x, layout->area_min.y));
        ImGui::SetNextWindowSize(ImVec2(width, layout->area_max.y - layout->area_min.y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(4, 4));
        ImGui::Begin("##gwr_skill_monitor", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::PopStyleVar(3);
        auto* draw = ImGui::GetWindowDrawList();
        auto* background = ImGui::GetBackgroundDrawList();
        const uint64_t now = GetTickCount64();
        const bool cast_bar = ((s.cast_indicator_color >> IM_COL32_A_SHIFT) & 0xFF) != 0 && s.cast_indicator_height > 0;

        std::scoped_lock lock(mutex_);
        for (const auto& bar : layout->bars) {
            if (bar.ally && !s.show_allies) continue;
            const float y = bar.min.y;
            draw->AddRectFilled(ImVec2(x, y), ImVec2(x + width, y + cell), s.background);
            const auto it = history_.find(bar.agent_id);
            if (it == history_.end()) continue;
            const auto& list = it->second;
            for (size_t i = 0; i < list.size() && i < static_cast<size_t>(s.history_length); ++i) {
                const auto& a = list[i];
                const float fi = static_cast<float>(i);
                const ImVec2 tl(s.flip_direction ? x + fi * cell : x + width - (fi + 1.0f) * cell, y);
                const ImVec2 br(tl.x + cell, tl.y + cell);
                skill_icons::Draw(draw, static_cast<uint32_t>(a.id), tl, br);
                if (s.border_thickness > 0) {
                    const float t = static_cast<float>(s.border_thickness);
                    draw->AddRect(ImVec2(tl.x + t * 0.5f, tl.y + t * 0.5f), ImVec2(br.x - t * 0.5f, br.y - t * 0.5f), ColorOf(a.status), 0.0f, t);
                }
                if (cast_bar && a.status == Status::Casting && a.cast_time * 1000.0f >= static_cast<float>(s.cast_indicator_threshold)) {
                    const float done = std::min(static_cast<float>(now - a.cast_start) / (a.cast_time * 1000.0f), 1.0f);
                    const float h = static_cast<float>(s.cast_indicator_height);
                    background->AddRectFilled(ImVec2(bar.min.x, bar.max.y - h), ImVec2(bar.min.x + (bar.max.x - bar.min.x) * done, bar.max.y),
                                              s.cast_indicator_color);
                }
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = ImGui::Checkbox(TR("Hide in outposts"), &s.hide_in_outpost);
        c |= ui::CheckboxHelp(TR("Show for allies"), &s.show_allies, TR("Allies, pets and summons shown in the party window."));
        c |= ImGui::Checkbox(TR("Flip history direction (left/right)"), &s.flip_direction);
        c |= ui::CheckboxHelp(TR("On top of the health bars"), &s.overlay_party_window, TR("Off: next to the party window. On: over the health bars."));
        c |= ImGui::DragInt(TR("Offset from party window"), &s.user_offset);
        ui::HelpTooltip(TR("Distance from the party window; negative puts it on the right side."));
        c |= ui::ColorEdit(TR("Background"), &s.background);

        ImGui::SeparatorText(TR("History"));
        c |= ImGui::SliderInt(TR("Length"), &s.history_length, 1, 25);
        c |= ImGui::DragInt(TR("Timeout"), &s.history_timeout, 10.0f, 0, 600000, TR("%d ms"));
        ui::HelpTooltip(TR("After this time a skill leaves the history. 0 keeps it until it is pushed out."));

        ImGui::SeparatorText(TR("Cast indicator"));
        c |= ImGui::DragInt(TR("Threshold"), &s.cast_indicator_threshold, 10.0f, 0, 60000, TR("%d ms"));
        ui::HelpTooltip(TR("Minimum cast time for the bar along the bottom of the health bar. Instant skills never show it."));
        c |= ImGui::SliderInt(TR("Height"), &s.cast_indicator_height, 0, 20, TR("%d px"));
        c |= ui::ColorEdit(TR("Color"), &s.cast_indicator_color);

        ImGui::SeparatorText(TR("Status border"));
        c |= ImGui::SliderInt(TR("Thickness"), &s.border_thickness, 0, 8, TR("%d px"));
        ui::HelpTooltip(TR("0 turns the border off."));
        if (s.border_thickness > 0) {
            c |= ui::ColorEdit(TR("Completed"), &s.color_completed);
            ImGui::SameLine();
            c |= ui::ColorEdit(TR("Casting"), &s.color_casting);
            c |= ui::ColorEdit(TR("Cancelled"), &s.color_cancelled);
            ImGui::SameLine();
            c |= ui::ColorEdit(TR("Interrupted"), &s.color_interrupted);
        }
        if (c) RequestSave();
    }

private:
    ImU32 ColorOf(Status status) const
    {
        switch (status) {
        case Status::Casting: return settings_.color_casting;
        case Status::Completed: return settings_.color_completed;
        case Status::Cancelled: return settings_.color_cancelled;
        case Status::Interrupted: return settings_.color_interrupted;
        }
        return 0;
    }

    // Game thread.
    void OnUIMessage(GW::UI::UIMessage msg, void* wparam)
    {
        if (!wparam) return;
        using M = GW::UI::UIMessage;
        std::scoped_lock lock(mutex_);
        switch (msg) {
        case M::kAgentSkillStartedCast: {
            const auto* p = static_cast<const GW::UI::UIPacket::kAgentSkillStartedCast*>(wparam);
            cast_times_[p->agent_id] = p->duration;
            const uint64_t now = GetTickCount64();
            history_[p->agent_id].push_back({p->skill_id, Status::Casting, now, now, p->duration});
        } break;
        case M::kAgentSkillActivated:
        case M::kAgentSkillActivatedInstantly: {
            const auto* p = static_cast<const GW::UI::UIPacket::kAgentSkillPacket*>(wparam);
            Finish(p->agent_id, p->skill_id, Status::Completed);
        } break;
        case M::kAgentSkillCancelled:
        case M::kAgentSkillInterrupted: {
            const auto* p = static_cast<const GW::UI::UIPacket::kAgentSkillPacket*>(wparam);
            auto status = Status::Cancelled;
            if (const auto it = interrupted_.find(p->agent_id); it != interrupted_.end()) {
                if (it->second) status = Status::Interrupted;
                interrupted_.erase(it);
            }
            Finish(p->agent_id, p->skill_id, status);
        } break;
        default: break;
        }
    }

    // Marks the running cast of this skill as ended, or adds an entry when there was none (instant skills).
    void Finish(uint32_t agent_id, SkillID skill_id, Status status)
    {
        auto& list = history_[agent_id];
        const auto casting = std::ranges::find_if(list, [&](const Activation& a) { return a.status == Status::Casting && a.id == skill_id; });
        if (casting != list.end()) {
            casting->status = status;
            cast_times_.erase(agent_id);
            return;
        }
        float cast_time = 0.0f;
        if (const auto it = cast_times_.find(agent_id); it != cast_times_.end()) cast_time = it->second;
        else if (const auto* data = GW::SkillbarMgr::GetSkillConstantData(skill_id)) cast_time = data->activation;
        const uint64_t now = GetTickCount64();
        list.push_back({skill_id, status, now, now, cast_time});
    }

    GW::HookEntry ui_entry_;
    GW::HookEntry value_entry_;
    std::mutex mutex_;
    std::unordered_map<uint32_t, std::vector<Activation>> history_;
    std::unordered_map<uint32_t, float> cast_times_;
    std::unordered_map<uint32_t, bool> interrupted_;
};

}

sdk::IModule* CreateSkillMonitor()
{
    return new SkillMonitor();
}

}
