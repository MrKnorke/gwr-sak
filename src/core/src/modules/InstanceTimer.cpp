#include "BuiltinModules.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Maps.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace instancetimer_impl {

using GW::Constants::MapID;
using GW::Constants::SkillID;

struct InstanceTimerSettings {
    bool milliseconds = false;
    bool hide_in_outposts = false;
    float size = 30.0f;
    // Area timers from GWToolbox's timer widget.
    float extra_size = 18.0f;
    bool show_deep_timer = true;
    bool show_urgoz_timer = true;
    bool show_doa_timer = true;
    bool show_dungeon_traps_timer = true;
    bool show_spirit_timers = true;
    std::vector<uint32_t> spirit_timers = {static_cast<uint32_t>(SkillID::Edge_of_Extinction),
                                           static_cast<uint32_t>(SkillID::Quickening_Zephyr)};
};

struct ExtraTimer {
    std::string text;
    ImU32 color = IM_COL32(255, 255, 255, 255);
};

struct SpiritEffect {
    SkillID skill;
    const char* name;
};

constexpr std::array kSpiritEffects{
    SpiritEffect{SkillID::Edge_of_Extinction, "EoE"},
    SpiritEffect{SkillID::Quickening_Zephyr, "QZ"},
    SpiritEffect{SkillID::Famine, "Famine"},
    SpiritEffect{SkillID::Symbiosis, "Symbiosis"},
    SpiritEffect{SkillID::Winnowing, "Winnowing"},
    SpiritEffect{SkillID::Union, "Union"},
    SpiritEffect{SkillID::Shelter, "Shelter"},
    SpiritEffect{SkillID::Displacement, "Displacement"},
    SpiritEffect{SkillID::Life, "Life"},
    SpiritEffect{SkillID::Recuperation, "Recuperation"},
    SpiritEffect{SkillID::Winds, "Winds"},
    SpiritEffect{SkillID::Frozen_Soil, "Frozen Soil"},
};

// Seconds between the DoA cave (Foundry/Veil) waves after the trigger dialogue.
constexpr std::array<uint32_t, 12> kCaveSpawnIntervals{12, 12, 12, 12, 12, 12, 10, 10, 10, 10, 10, 10};

constexpr ImU32 kGreen = IM_COL32(0, 255, 0, 255);
constexpr ImU32 kRed = IM_COL32(255, 0, 0, 255);
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);

bool InExplorable(MapID map)
{
    return GW::Map::GetMapID() == map && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
}

class InstanceTimer final : public sdk::ModuleBase<InstanceTimerSettings> {
public:
    InstanceTimer() : ModuleBase("instance_timer") {}

    void __cdecl Initialize() override
    {
        // DoA: the cave waves start with this NPC line.
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::DisplayDialogue>(
            &dialogue_entry_, [this](GW::HookStatus*, const GW::Packet::StoC::DisplayDialogue* packet) {
                if (GW::Map::GetMapID() == MapID::Domain_of_Anguish && packet->message[1] == 0x5765) {
                    cave_start_ = GW::Map::GetInstanceTime();
                }
            });
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::MapLoaded>(
            &map_entry_, [this](GW::HookStatus*, GW::Packet::StoC::MapLoaded*) {
                cave_start_ = 0;
                deep_start_.reset();
            }, 0x8000);
    }

    void __cdecl Terminate() override
    {
        GW::StoC::RemoveCallbacks(&dialogue_entry_);
        GW::StoC::RemoveCallbacks(&map_entry_);
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible || !GW::Map::GetIsMapLoaded()) return;
        const auto type = GW::Map::GetInstanceType();
        if (type == GW::Constants::InstanceType::Loading) return;
        if (settings_.hide_in_outposts && type == GW::Constants::InstanceType::Outpost && !sdk::LayoutMode()) return;

        const uint32_t ms = GW::Map::GetInstanceTime();
        const uint32_t s = ms / 1000;
        std::string text = s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, (s / 60) % 60, s % 60)
                                     : std::format("{:02}:{:02}", s / 60, s % 60);
        if (settings_.milliseconds) text += std::format(".{:03}", ms % 1000);

        std::vector<ExtraTimer> extras;
        if (settings_.extra_size > 0.0f) CollectExtraTimers(extras);

        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Instance Timer##gwr", ImVec2(vp->Size.x * 0.5f - 60.0f, 110.0f))) {
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, ui::color::Accent, text.c_str());
            for (const auto& extra : extras) {
                sdk::OutlinedText(sdk::Host().font_bold, settings_.extra_size, extra.color, extra.text.c_str());
            }
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::Checkbox(TR("Show milliseconds"), &settings_.milliseconds);
        changed |= ImGui::Checkbox(TR("Hide in outposts"), &settings_.hide_in_outposts);
        changed |= ImGui::SliderFloat(TR("Size"), &settings_.size, 12.0f, 72.0f, TR("%.0f px"));

        ImGui::SeparatorText(TR("Area timers"));
        changed |= ImGui::SliderFloat(TR("Area timer size"), &settings_.extra_size, 0.0f, 48.0f, settings_.extra_size > 0.0f ? TR("%.0f px") : "hidden");
        ui::HelpTooltip(TR("0 hides all area timers."));
        changed |= ui::CheckboxHelp(TR("Deep aspects"), &settings_.show_deep_timer,
                                    TR("The Deep: seconds until the next Exhaustion, Depletion or Scorpion aspect pulse."));
        changed |= ui::CheckboxHelp(TR("Urgoz doors"), &settings_.show_urgoz_timer,
                                    TR("Urgoz's Warren: whether the doors are open and the seconds until they switch."));
        changed |= ui::CheckboxHelp(TR("DoA cave waves"), &settings_.show_doa_timer,
                                    TR("Domain of Anguish: wave number and seconds until the next cave wave."));
        changed |= ui::CheckboxHelp(TR("Dungeon traps"), &settings_.show_dungeon_traps_timer,
                                    TR("Eye of the North dungeons: seconds until fire, ice and poison jets switch on or off."));
        changed |= ui::CheckboxHelp(TR("Spirit timers"), &settings_.show_spirit_timers, TR("Seconds until the chosen spirits' effects on you end."));
        if (settings_.show_spirit_timers) {
            ImGui::Indent();
            if (ImGui::BeginTable("##spirits", 3)) {
                for (const auto& spirit : kSpiritEffects) {
                    ImGui::TableNextColumn();
                    const auto id = static_cast<uint32_t>(spirit.skill);
                    bool on = std::ranges::find(settings_.spirit_timers, id) != settings_.spirit_timers.end();
                    if (ImGui::Checkbox(spirit.name, &on)) {
                        if (on) settings_.spirit_timers.push_back(id);
                        else std::erase(settings_.spirit_timers, id);
                        changed = true;
                    }
                }
                ImGui::EndTable();
            }
            ImGui::Unindent();
        }
        if (changed) RequestSave();
    }

private:
    void CollectExtraTimers(std::vector<ExtraTimer>& out)
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) {
            deep_start_.reset();
            return;
        }
        if (settings_.show_deep_timer) {
            if (auto t = DeepTimer()) out.push_back(std::move(*t));
        } else {
            deep_start_.reset();
        }
        if (settings_.show_urgoz_timer) {
            if (auto t = UrgozTimer()) out.push_back(std::move(*t));
        }
        if (settings_.show_doa_timer) {
            if (auto t = DoaTimer()) out.push_back(std::move(*t));
        }
        if (settings_.show_dungeon_traps_timer) {
            if (auto t = TrapTimer()) out.push_back(std::move(*t));
        }
        if (settings_.show_spirit_timers) SpiritTimers(out);
    }

    static std::optional<ExtraTimer> UrgozTimer()
    {
        if (!InExplorable(MapID::Urgozs_Warren)) return std::nullopt;
        const uint32_t time = GW::Map::GetInstanceTime() / 1000;
        const uint32_t phase = (time - 1) % 25;
        if (phase < 15) return ExtraTimer{std::format("Open - {}", 15 - phase), kGreen};
        return ExtraTimer{TRF("Closed - {}", 25 - phase), kRed};
    }

    std::optional<ExtraTimer> DeepTimer()
    {
        if (!InExplorable(MapID::The_Deep)) {
            deep_start_.reset();
            return std::nullopt;
        }
        const GW::EffectArray* effects = GW::Effects::GetPlayerEffects();
        const char* aspect = nullptr;
        if (effects) {
            for (const auto& effect : *effects) {
                switch (effect.skill_id) {
                    case SkillID::Aspect_of_Exhaustion: aspect = "Exhaustion"; break;
                    case SkillID::Aspect_of_Depletion_energy_loss: aspect = "Depletion"; break;
                    case SkillID::Scorpion_Aspect: aspect = "Scorpion"; break;
                    default: break;
                }
                if (aspect) break;
            }
        }
        if (!aspect) {
            deep_start_.reset();
            return std::nullopt;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!deep_start_) deep_start_ = now;
        const long long diff = std::chrono::duration_cast<std::chrono::seconds>(now - *deep_start_).count();
        // Each aspect pulses every 30 s; a second and third aspect join after 100 and 200 s.
        long long timer = 30 - diff % 30;
        if (diff > 100) timer = std::min(timer, 30 - (diff - 100) % 30);
        if (diff > 200) timer = std::min(timer, 30 - (diff - 200) % 30);
        return ExtraTimer{std::format("{}: {}", aspect, timer), kWhite};
    }

    std::optional<ExtraTimer> DoaTimer() const
    {
        if (!InExplorable(MapID::Domain_of_Anguish) || cave_start_ == 0) return std::nullopt;
        const uint32_t time = GW::Map::GetInstanceTime();
        if (time < cave_start_) return std::nullopt;
        uint32_t since_wave = (time - cave_start_) / 1000;
        size_t wave = 0;
        for (; wave < kCaveSpawnIntervals.size(); ++wave) {
            if (since_wave < kCaveSpawnIntervals[wave]) break;
            since_wave -= kCaveSpawnIntervals[wave];
        }
        if (wave >= kCaveSpawnIntervals.size()) return std::nullopt;
        return ExtraTimer{TRF("Wave {}: {}", wave + 1, kCaveSpawnIntervals[wave] - since_wave), kWhite};
    }

    static std::optional<ExtraTimer> TrapTimer()
    {
        const char* trap = nullptr;
        switch (GW::Map::GetMapID()) {
            case MapID::Catacombs_of_Kathandrax_Level_1:
            case MapID::Catacombs_of_Kathandrax_Level_2:
            case MapID::Catacombs_of_Kathandrax_Level_3:
            case MapID::Bloodstone_Caves_Level_1:
            case MapID::Arachnis_Haunt_Level_2:
            case MapID::Oolas_Lab_Level_2: trap = "Fire Jet"; break;
            case MapID::Heart_of_the_Shiverpeaks_Level_3: trap = "Fire Spout"; break;
            case MapID::Shards_of_Orr_Level_3:
            case MapID::Cathedral_of_Flames_Level_3: trap = "Fire Trap"; break;
            case MapID::Sepulchre_of_Dragrimmar_Level_1:
            case MapID::Ravens_Point_Level_1:
            case MapID::Ravens_Point_Level_2:
            case MapID::Heart_of_the_Shiverpeaks_Level_1:
            case MapID::Darkrime_Delves_Level_2: trap = "Ice Jet"; break;
            case MapID::Darkrime_Delves_Level_1:
            case MapID::Secret_Lair_of_the_Snowmen: trap = "Ice Spout"; break;
            case MapID::Bogroot_Growths_Level_1:
            case MapID::Arachnis_Haunt_Level_1:
            case MapID::Shards_of_Orr_Level_1:
            case MapID::Shards_of_Orr_Level_2: trap = "Poison Jet"; break;
            case MapID::Bloodstone_Caves_Level_2: trap = "Poison Spout"; break;
            case MapID::Cathedral_of_Flames_Level_2:
            case MapID::Bloodstone_Caves_Level_3: trap = "Poison Trap"; break;
            default: return std::nullopt;
        }
        // Traps run a 20 s cycle: 10 s on, 10 s off.
        const uint32_t phase = GW::Map::GetInstanceTime() / 1000 % 20;
        if (phase < 10) return ExtraTimer{std::format("{}: {}", trap, 10 - phase), kGreen};
        return ExtraTimer{std::format("{}: {}", trap, 20 - phase), kRed};
    }

    void SpiritTimers(std::vector<ExtraTimer>& out) const
    {
        const GW::EffectArray* effects = GW::Effects::GetPlayerEffects();
        if (!effects) return;
        for (const auto& effect : *effects) {
            if (effect.duration <= 0.0f) continue;
            const auto id = static_cast<uint32_t>(effect.skill_id);
            if (std::ranges::find(settings_.spirit_timers, id) == settings_.spirit_timers.end()) continue;
            const auto spirit = std::ranges::find(kSpiritEffects, effect.skill_id, &SpiritEffect::skill);
            if (spirit == kSpiritEffects.end()) continue;
            out.push_back({std::format("{}: {}", spirit->name, effect.GetTimeRemaining() / 1000), kWhite});
        }
    }

    GW::HookEntry dialogue_entry_;
    GW::HookEntry map_entry_;
    uint32_t cave_start_ = 0;  // instance time of the DoA cave trigger
    std::optional<std::chrono::steady_clock::time_point> deep_start_;
};

}

sdk::IModule* CreateInstanceTimer()
{
    return new InstanceTimer();
}

}
