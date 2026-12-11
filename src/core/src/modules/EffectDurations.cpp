// Port of GWToolbox++ EffectsMonitorWidget (MIT): remaining time written onto the
// game's effect icons, vanquish counter on the Hard Mode icon, the fix for the
// aspect effects of Urgoz/Deep that report no duration, and timers for the player's
// own spirits, injected as custom effects into the game's effect monitor like GWToolbox
// does (game/CustomEffects, a port of GW::Effects::AddCustomEffect).
#include "BuiltinModules.h"

#include "game/CustomEffects.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/GameEntities/Title.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace effectdurations_impl {

struct EffectDurationsSettings {
    float font_size = 18.0f;
    uint32_t color_text = IM_COL32_WHITE;
    uint32_t color_background = IM_COL32(0, 0, 0, 128);
    uint32_t color_shadow = IM_COL32_BLACK;
    int decimal_threshold = 600;
    int only_under_seconds = 3600;
    bool round_up = true;
    bool show_vanquish_counter = true;
    bool track_spirit_timers = true;
};

using GW::Constants::SkillID;

// Spirits whose timers are tracked, by the encoded name of the spirit agent (as in GWToolbox).
const std::unordered_map<uint32_t, SkillID> kSpiritNameToSkill = {
    {0x4063, SkillID::Shadowsong},     {0x4064, SkillID::Pain},         {0x406b, SkillID::Dissonance},
    {0x406f, SkillID::Disenchantment}, {0x4071, SkillID::Bloodsong},    {0x4072, SkillID::Wanderlust},
    {0xc537, SkillID::Anguish},        {0xc53a, SkillID::Gaze_of_Fury}, {0x11196, SkillID::Vampirism},
    {0x15c66, SkillID::Signet_of_Spirits},
};

bool IsSpiritSkill(SkillID id)
{
    return std::ranges::any_of(kSpiritNameToSkill, [id](const auto& kv) { return kv.second == id; });
}

bool IsAlliedSpirit(const GW::Agent* agent)
{
    return agent && GW::Agents::GetAgentMatchesFlags(agent, GW::AgentTargetFlags::Include_SpiritPet | GW::AgentTargetFlags::Exclude_DeadSpiritPet);
}

// Lifetime of the player's spirit in seconds, at the player's attribute rank (Vampirism: Sunspear rank).
float SpiritDuration(SkillID skill_id)
{
    const auto* skill = GW::SkillbarMgr::GetSkillConstantData(skill_id);
    if (!skill) return 60.0f;
    if (skill_id == SkillID::Shadowsong) return skill->const_effect;
    if (!skill->duration0) return 60.0f;
    const auto lerp = [skill](float rank, float max_rank) {
        return std::round(skill->duration0 + (static_cast<float>(skill->duration15) - skill->duration0) * rank / max_rank);
    };
    if (skill_id == SkillID::Vampirism) {
        constexpr uint32_t max_effective_rank = 5;
        uint32_t rank = 0;
        const auto* title = GW::PlayerMgr::GetTitleTrack(static_cast<GW::Constants::TitleID>(skill->title));
        const auto* world = GW::GetWorldContext();
        if (title && world && title->current_title_tier_index < world->title_tiers.size())
            rank = std::min(world->title_tiers[title->current_title_tier_index].tier_number, max_effective_rank);
        return lerp(static_cast<float>(rank), static_cast<float>(max_effective_rank));
    }
    const auto attribute = static_cast<size_t>(skill->attribute);
    const auto* attrs = GW::PartyMgr::GetAgentAttributes(GW::Agents::GetControlledCharacterId());
    const uint32_t level = attrs && attribute < 54 ? attrs[attribute].level : 0;
    return level ? lerp(static_cast<float>(level), 15.0f) : static_cast<float>(skill->duration0);
}

// The activation message and the spirit's spawn arrive in either order, at most this far apart.
constexpr DWORD kSpawnMatchWindowMs = 500;

class EffectDurations final : public sdk::ModuleBase<EffectDurationsSettings> {
public:
    EffectDurations() : ModuleBase("effect_durations") {}

    void __cdecl Initialize() override
    {
        GW::UI::RegisterUIMessageCallback(&effect_add_entry_, GW::UI::UIMessage::kEffectAdd,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) { OnEffectAdd(wparam); }, -0x6000);
        for (const auto msg : {GW::UI::UIMessage::kAgentSkillActivated, GW::UI::UIMessage::kAgentUpdate, GW::UI::UIMessage::kAgentDestroy}) {
            GW::UI::RegisterUIMessageCallback(&spirit_entry_, msg,
                                              [this](GW::HookStatus*, GW::UI::UIMessage m, void* wparam, void*) { OnSpiritMessage(m, wparam); }, 0x100);
        }
    }

    void __cdecl Terminate() override
    {
        GW::UI::RemoveUIMessageCallback(&effect_add_entry_);
        GW::UI::RemoveUIMessageCallback(&spirit_entry_);
        ClearSpirits();
    }

    void __cdecl Update(float delta) override
    {
        timer_ += delta;
        if (timer_ < 1.0f / 30.0f) return;
        timer_ = 0.0f;
        // Pending halves of a spirit spawn that never got their counterpart.
        const DWORD now_ms = GW::MemoryMgr::GetSkillTimer();
        if (pending_cast_.skill != SkillID::No_Skill && now_ms - pending_cast_.at > kSpawnMatchWindowMs) pending_cast_ = {};
        if (pending_agent_.skill != SkillID::No_Skill && now_ms - pending_agent_.at > kSpawnMatchWindowMs) pending_agent_ = {};
        if (!settings_.track_spirit_timers && !spirits_.empty()) ClearSpirits();
        // Spirits that died or were left behind on a map change.
        for (auto it = spirits_.begin(); it != spirits_.end();) {
            if (IsAlliedSpirit(GW::Agents::GetAgentByID(it->first))) {
                ++it;
                continue;
            }
            custom_effects::Remove(custom_effects::EffectId(it->second));
            it = spirits_.erase(it);
        }
        // Aspects (Urgoz's Warren, The Deep) come without a duration; they tick in 30 second cycles.
        for (auto it = aspect_started_.begin(); it != aspect_started_.end();) {
            auto* effect = GW::Effects::GetPlayerEffectBySkillId(static_cast<GW::Constants::SkillID>(it->first));
            if (!effect) {
                it = aspect_started_.erase(it);
                continue;
            }
            if (!effect->duration || effect->GetTimeElapsed() / 1000.0f > effect->duration) {
                const auto now = GW::MemoryMgr::GetSkillTimer();
                const long diff = static_cast<long>((now - it->second) / 1000);
                long duration = 30 - diff % 30;
                if (diff > 100) duration = std::min(duration, 30 - (diff - 100) % 30);
                if (diff > 200) duration = std::min(duration, 30 - (diff - 200) % 30);
                effect->timestamp = now;
                effect->duration = static_cast<float>(duration);
            }
            ++it;
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        GW::UI::Frame* effects_frame = GW::UI::GetFrameByLabel(L"Effects");
        if (!effects_frame) return;
        auto* draw = ImGui::GetBackgroundDrawList();

        if (settings_.show_vanquish_counter) {
            if (const auto* hard_mode = GW::UI::GetChildFrame(effects_frame, 1)) {
                if (const auto left = GW::Map::GetFoesToKill()) {
                    const auto killed = GW::Map::GetFoesKilled();
                    DrawOnFrame(draw, std::format("{}/{}", killed, killed + left), hard_mode);
                }
            }
        }

        const auto* effects = GW::Effects::GetPlayerEffects();
        std::vector<std::pair<GW::Constants::SkillID, DWORD>> longest;
        if (effects) for (const auto& effect : *effects) {
            if (effect.duration <= 0) continue;
            const auto remaining = effect.GetTimeRemaining();
            if (remaining <= 0) continue;
            const auto found = std::ranges::find(longest, effect.skill_id, &std::pair<GW::Constants::SkillID, DWORD>::first);
            if (found == longest.end()) longest.emplace_back(effect.skill_id, remaining);
            else found->second = std::max(found->second, remaining);
        }
        for (const auto& [skill_id, remaining] : longest) {
            const auto* frame = GW::UI::GetChildFrame(effects_frame, static_cast<uint32_t>(skill_id) + 0x4);
            if (!frame) continue;
            const auto text = UptimeText(static_cast<int>(remaining));
            if (!text.empty()) DrawOnFrame(draw, text, frame);
        }
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        c |= ImGui::SliderFloat(TR("Text size"), &s.font_size, 12.0f, 48.0f, "%.0f");
        c |= ui::ColorEdit(TR("Text"), &s.color_text);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Shadow"), &s.color_shadow);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Background"), &s.color_background);
        c |= ImGui::InputInt(TR("Hide durations over (s)"), &s.only_under_seconds);
        c |= ImGui::InputInt(TR("Decimals below (ms)"), &s.decimal_threshold);
        c |= ImGui::Checkbox(TR("Round up whole seconds"), &s.round_up);
        c |= ImGui::Checkbox(TR("Vanquish counter on the Hard Mode icon"), &s.show_vanquish_counter);
        c |= ui::CheckboxHelp(TR("Timers for your spirits"), &s.track_spirit_timers,
                              TR("Bloodsong, Pain, Vampirism and the other attack spirits you summon appear as effects in the game's effect monitor, with their remaining time."));
        if (c) RequestSave();
    }

private:
    struct PendingSpawn {
        SkillID skill = SkillID::No_Skill;
        DWORD at = 0;
        uint32_t agent_id = 0;
    };

    void TrackSpirit(uint32_t agent_id, SkillID skill)
    {
        // A new spirit of the same kind replaces the old one; its effect is restarted below.
        std::erase_if(spirits_, [&](const auto& kv) { return kv.second == skill && kv.first != agent_id; });
        custom_effects::Add(skill, SpiritDuration(skill));
        spirits_[agent_id] = skill;
    }

    void UntrackSpirit(uint32_t agent_id)
    {
        const auto it = spirits_.find(agent_id);
        if (it == spirits_.end()) return;
        custom_effects::Remove(custom_effects::EffectId(it->second));
        spirits_.erase(it);
    }

    void ClearSpirits()
    {
        for (const auto& [agent_id, skill] : spirits_) custom_effects::Remove(custom_effects::EffectId(skill));
        spirits_.clear();
        pending_cast_ = {};
        pending_agent_ = {};
    }

    void OnSpiritMessage(GW::UI::UIMessage message, void* wparam)
    {
        const DWORD now_ms = GW::MemoryMgr::GetSkillTimer();
        switch (message) {
        case GW::UI::UIMessage::kAgentSkillActivated: {
            if (!settings_.track_spirit_timers) break;
            const auto* packet = static_cast<GW::UI::UIPacket::kAgentSkillPacket*>(wparam);
            if (!packet || packet->agent_id != GW::Agents::GetControlledCharacterId() || !IsSpiritSkill(packet->skill_id)) break;
            // The spirit may have spawned before the activation message.
            if (pending_agent_.skill == packet->skill_id && now_ms - pending_agent_.at <= kSpawnMatchWindowMs &&
                IsAlliedSpirit(GW::Agents::GetAgentByID(pending_agent_.agent_id))) {
                TrackSpirit(pending_agent_.agent_id, packet->skill_id);
                pending_agent_ = {};
            } else {
                pending_cast_ = {packet->skill_id, now_ms, 0};
            }
            break;
        }
        case GW::UI::UIMessage::kAgentUpdate: {
            if (!settings_.track_spirit_timers) break;
            const auto agent_id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wparam));
            if (spirits_.contains(agent_id)) break;
            const auto* agent = GW::Agents::GetAgentByID(agent_id);
            if (!IsAlliedSpirit(agent)) break;
            const wchar_t* enc_name = GW::Agents::GetAgentEncName(agent);
            if (!enc_name) break;
            const auto found = kSpiritNameToSkill.find(GW::UI::EncStrToUInt32(enc_name));
            if (found == kSpiritNameToSkill.end()) break;
            if (pending_cast_.skill == SkillID::No_Skill) {
                pending_agent_ = {found->second, now_ms, agent_id}; // wait for the activation message
            } else if (now_ms - pending_cast_.at > kSpawnMatchWindowMs) {
                pending_cast_ = {};
            } else if (found->second == pending_cast_.skill) {
                TrackSpirit(agent_id, found->second);
                pending_cast_ = {};
            }
            break;
        }
        case GW::UI::UIMessage::kAgentDestroy:
            UntrackSpirit(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wparam)));
            break;
        default:
            break;
        }
    }


    void OnEffectAdd(void* wparam)
    {
        const auto* packet = static_cast<GW::UI::UIPacket::kEffectAdd*>(wparam);
        if (!packet || !packet->effect) return;
        switch (packet->effect->skill_id) {
        case GW::Constants::SkillID::Aspect_of_Exhaustion:
        case GW::Constants::SkillID::Aspect_of_Depletion_energy_loss:
        case GW::Constants::SkillID::Scorpion_Aspect:
            aspect_started_.try_emplace(static_cast<uint32_t>(packet->effect->skill_id), GW::MemoryMgr::GetSkillTimer());
            break;
        default:
            break;
        }
    }

    std::string UptimeText(int ms) const
    {
        ms = std::abs(ms);
        if (ms > settings_.only_under_seconds * 1000) return {};
        if (ms >= settings_.decimal_threshold) {
            if (settings_.round_up) ms += 1000;
            return std::to_string(ms / 1000);
        }
        return std::format("{:.1f}", ms / 1000.0);
    }

    void DrawOnFrame(ImDrawList* draw, const std::string& text, const GW::UI::Frame* frame) const
    {
        const auto* vp = ImGui::GetMainViewport();
        const auto br = frame->position.GetBottomRightOnScreen();
        const auto size = frame->position.GetSizeOnScreen();
        DrawLabel(draw, text, ImVec2(br.x + vp->Pos.x, br.y + vp->Pos.y), ImVec2(size.x, size.y));
    }

    // Text in the bottom right corner of a box of the given size ending at br, shrunk to fit its width.
    void DrawLabel(ImDrawList* draw, const std::string& text, ImVec2 br, ImVec2 size) const
    {
        ImFont* font = sdk::Host().font_bold;
        float font_size = settings_.font_size;
        ImGui::PushFont(font, font_size);
        ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        ImGui::PopFont();
        if (ts.x > size.x && ts.x > 0) {
            const float k = size.x / ts.x;
            font_size *= k;
            ts = ImVec2(ts.x * k, ts.y * k);
        }
        const ImVec2 pos(br.x - ts.x, br.y - ts.y);
        if (settings_.color_background >> IM_COL32_A_SHIFT) draw->AddRectFilled(pos, ImVec2(br.x, br.y), settings_.color_background);
        if (settings_.color_shadow >> IM_COL32_A_SHIFT) draw->AddText(font, font_size, ImVec2(pos.x + 1, pos.y + 1), settings_.color_shadow, text.c_str());
        draw->AddText(font, font_size, pos, settings_.color_text, text.c_str());
    }

    GW::HookEntry effect_add_entry_;
    GW::HookEntry spirit_entry_;
    std::unordered_map<uint32_t, DWORD> aspect_started_;
    std::unordered_map<uint32_t, SkillID> spirits_; // spirit kind by agent id
    PendingSpawn pending_cast_;  // activation seen, spirit not yet
    PendingSpawn pending_agent_; // spirit seen, activation not yet
    float timer_ = 0.0f;
};

}

sdk::IModule* CreateEffectDurations()
{
    return new EffectDurations();
}

}
