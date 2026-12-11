// Port of GWToolbox++ BondsWidget (MIT): one column per maintainable enchantment or
// refrain on your bar, one row per party member next to the party window. Click to
// cast, click an active bond to drop it. Skills show as their Gw.dat icons (abbreviations while loading).
#include "BuiltinModules.h"
#include "game/GameText.h"
#include "game/PartyWindow.h"
#include "game/SkillIcons.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <algorithm>
#include <array>
#include <map>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace bonds_impl {

using SkillID = GW::Constants::SkillID;

struct BondDef {
    SkillID id;
    bool enabled_by_default;
    bool refrain;
};

constexpr std::array kBonds = {
    BondDef{SkillID::Balthazars_Spirit, true, false},   BondDef{SkillID::Essence_Bond, true, false},
    BondDef{SkillID::Holy_Veil, true, false},            BondDef{SkillID::Life_Attunement, true, false},
    BondDef{SkillID::Life_Barrier, true, false},         BondDef{SkillID::Life_Bond, true, false},
    BondDef{SkillID::Live_Vicariously, true, false},     BondDef{SkillID::Mending, true, false},
    BondDef{SkillID::Protective_Bond, true, false},      BondDef{SkillID::Purifying_Veil, true, false},
    BondDef{SkillID::Retribution, true, false},          BondDef{SkillID::Strength_of_Honor, true, false},
    BondDef{SkillID::Succor, true, false},               BondDef{SkillID::Vital_Blessing, true, false},
    BondDef{SkillID::Watchful_Spirit, true, false},      BondDef{SkillID::Watchful_Intervention, false, false},
    BondDef{SkillID::Heroic_Refrain, true, true},        BondDef{SkillID::Burning_Refrain, true, true},
    BondDef{SkillID::Mending_Refrain, true, true},       BondDef{SkillID::Bladeturn_Refrain, true, true},
    BondDef{SkillID::Hasty_Refrain, true, true},         BondDef{SkillID::Aggressive_Refrain, false, true},
};

struct BondsSettings {
    uint32_t background = IM_COL32(0, 0, 0, 76);
    uint32_t low_attribute_overlay = IM_COL32(0, 0, 0, 76);
    bool click_to_cast = true;
    bool click_to_drop = true;
    bool show_allies = true;
    bool flip_bonds = false;
    bool hide_in_outpost = false;
    int user_offset = 64;
    bool overlay_party_window = false;
    std::map<std::string, bool> enabled;  // skill id -> on
};

class Bonds final : public sdk::ModuleBase<BondsSettings> {
public:
    Bonds() : ModuleBase("bonds") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        if (settings_.hide_in_outpost && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) return;
        const auto bonds = BarBonds();
        if (bonds.empty()) return;
        const auto& layout = party_window::Get();
        if (!layout) return;

        const float cell = layout->bars.front().max.y - layout->bars.front().min.y;
        const float width = cell * static_cast<float>(bonds.size());
        const float offset = static_cast<float>(std::abs(settings_.user_offset));
        float x;
        if (settings_.overlay_party_window) {
            x = settings_.user_offset < 0 ? layout->area_max.x - offset - width : layout->area_min.x + offset;
        }
        else {
            x = layout->area_min.x - offset - width;
            if (x < 0 || settings_.user_offset < 0) x = layout->area_max.x + offset;
        }

        ImGui::SetNextWindowPos(ImVec2(x, layout->area_min.y));
        ImGui::SetNextWindowSize(ImVec2(width, layout->area_max.y - layout->area_min.y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(4, 4));
        const bool clickable = settings_.click_to_cast || settings_.click_to_drop;
        ImGui::Begin("##gwr_bonds", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | (clickable ? 0 : ImGuiWindowFlags_NoInputs));
        ImGui::PopStyleVar(3);
        auto* draw = ImGui::GetWindowDrawList();

        auto cell_rect = [&](const party_window::Bar& bar, size_t column, ImVec2* min, ImVec2* max) {
            const size_t col = settings_.flip_bonds ? bonds.size() - 1 - column : column;
            *min = ImVec2(x + cell * static_cast<float>(col), bar.min.y);
            *max = ImVec2(min->x + cell, bar.min.y + cell);
        };
        auto column_of = [&](SkillID id) -> int {
            const auto it = std::ranges::find(bonds, id);
            return it == bonds.end() ? -1 : static_cast<int>(it - bonds.begin());
        };

        for (const auto& bar : layout->bars) {
            if (bar.ally && !settings_.show_allies) continue;
            draw->AddRectFilled(ImVec2(x, bar.min.y), ImVec2(x + width, bar.min.y + cell), settings_.background);
        }

        bool handled = false;
        const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered();
        if (const auto* buffs = GW::Effects::GetPlayerBuffs()) {
            for (const auto& buff : *buffs) {
                const int column = column_of(buff.skill_id);
                const auto* bar = layout->Find(buff.target_agent_id);
                if (column < 0 || !bar || (bar->ally && !settings_.show_allies)) continue;
                ImVec2 a, b;
                cell_rect(*bar, static_cast<size_t>(column), &a, &b);
                DrawSkill(draw, buff.skill_id, a, b, cell);
                if (!handled && clicked && ImGui::IsMouseHoveringRect(a, b, false)) {
                    if (settings_.click_to_drop) DropBuffs(buff.target_agent_id, buff.skill_id);
                    handled = true;
                }
            }
        }

        if (const auto* party_effects = GW::Effects::GetPartyEffectsArray()) {
            for (const auto& agent_effects : *party_effects) {
                if (!agent_effects.effects.valid()) continue;
                const auto* bar = layout->Find(agent_effects.agent_id);
                if (!bar) continue;
                for (const auto& effect : agent_effects.effects) {
                    const int column = column_of(effect.skill_id);
                    if (column < 0) continue;
                    const auto* data = GW::SkillbarMgr::GetSkillConstantData(effect.skill_id);
                    if (!data || data->duration0 == 0x20000) continue;
                    ImVec2 a, b;
                    cell_rect(*bar, static_cast<size_t>(column), &a, &b);
                    DrawSkill(draw, effect.skill_id, a, b, cell);
                    if (const auto* attrs = GW::PartyMgr::GetAgentAttributes(agent_effects.agent_id)) {
                        if (effect.attribute_level < attrs[static_cast<size_t>(data->attribute)].level) {
                            draw->AddRectFilled(a, b, settings_.low_attribute_overlay);
                        }
                    }
                }
            }
        }

        if (!handled) {
            for (const auto& bar : layout->bars) {
                if (bar.ally && !settings_.show_allies) continue;
                for (size_t column = 0; column < bonds.size(); ++column) {
                    ImVec2 a, b;
                    cell_rect(bar, column, &a, &b);
                    if (!ImGui::IsMouseHoveringRect(a, b, false)) continue;
                    draw->AddRect(a, b, IM_COL32_WHITE);
                    ImGui::SetTooltip("%s", game_text::SkillName(static_cast<uint32_t>(bonds[column])).c_str());
                    if (clicked && settings_.click_to_cast) UseBond(bar.agent_id, bonds[column]);
                }
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        if (BarBonds().empty()) {
            ImGui::TextColored(ui::ToVec4(ui::color::Warning), TR("Put a maintained enchantment or refrain on your skill bar to see the widget."));
        }
        c |= ImGui::Checkbox(TR("Hide in outposts"), &s.hide_in_outpost);
        c |= ui::CheckboxHelp(TR("On top of the health bars"), &s.overlay_party_window, TR("Off: next to the party window. On: over the health bars."));
        c |= ImGui::DragInt(TR("Offset from party window"), &s.user_offset);
        c |= ImGui::Checkbox(TR("Click to cast"), &s.click_to_cast);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Click to drop"), &s.click_to_drop);
        c |= ui::CheckboxHelp(TR("Show for allies"), &s.show_allies, TR("Allies shown in the party window, e.g. summoning stones."));
        c |= ImGui::Checkbox(TR("Flip order"), &s.flip_bonds);
        c |= ui::ColorEdit(TR("Background"), &s.background);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Low attribute overlay"), &s.low_attribute_overlay);
        ImGui::SeparatorText(TR("Tracked skills"));
        if (ImGui::BeginTable("##bonds", 2)) {
            for (const auto& def : kBonds) {
                ImGui::TableNextColumn();
                bool on = IsEnabled(def);
                const auto& name = game_text::SkillName(static_cast<uint32_t>(def.id));
                const auto label = (name.empty() ? std::to_string(static_cast<uint32_t>(def.id)) : name) + "##" + std::to_string(static_cast<uint32_t>(def.id));
                if (ImGui::Checkbox(label.c_str(), &on)) {
                    s.enabled[std::to_string(static_cast<uint32_t>(def.id))] = on;
                    c = true;
                }
                if (def.refrain) ui::HelpTooltip(TR("Refrains only show on you and your own heroes; the game does not tell other players' refrains."));
            }
            ImGui::EndTable();
        }
        if (c) RequestSave();
    }

private:
    bool IsEnabled(const BondDef& def) const
    {
        const auto it = settings_.enabled.find(std::to_string(static_cast<uint32_t>(def.id)));
        return it == settings_.enabled.end() ? def.enabled_by_default : it->second;
    }

    std::vector<SkillID> BarBonds() const
    {
        std::vector<SkillID> out;
        const GW::Skillbar* bar = GW::SkillbarMgr::GetPlayerSkillbar();
        if (!bar || !bar->IsValid()) return out;
        for (const auto& sk : bar->skills) {
            const auto it = std::ranges::find(kBonds, sk.skill_id, &BondDef::id);
            if (it != kBonds.end() && IsEnabled(*it)) out.push_back(sk.skill_id);
        }
        return out;
    }

    static void DrawSkill(ImDrawList* draw, SkillID id, ImVec2 a, ImVec2 b, float cell)
    {
        const float font_scale = 0.45f * cell / std::max(1.0f, b.y - a.y - 2);
        skill_icons::Draw(draw, static_cast<uint32_t>(id), ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1), font_scale);
    }

    static void UseBond(uint32_t agent_id, SkillID skill)
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable || GW::Map::GetIsObserving()) return;
        if (!GW::Agents::GetAgentByID(agent_id)) return;
        const int slot = GW::SkillbarMgr::GetSkillSlot(skill);
        const GW::Skillbar* bar = GW::SkillbarMgr::GetPlayerSkillbar();
        if (slot < 0 || !bar || !bar->IsValid() || bar->skills[slot].recharge != 0) return;
        GW::GameThread::Enqueue([slot, agent_id] { GW::SkillbarMgr::UseSkill(static_cast<uint32_t>(slot), agent_id); });
    }

    static void DropBuffs(uint32_t agent_id, SkillID skill)
    {
        const auto* buffs = GW::Effects::GetPlayerBuffs();
        if (!buffs) return;
        for (const auto& buff : *buffs) {
            if (buff.skill_id != skill || buff.target_agent_id != agent_id) continue;
            const auto id = buff.buff_id;
            GW::GameThread::Enqueue([id] { GW::Effects::DropBuff(id); });
        }
    }
};

}

sdk::IModule* CreateBonds()
{
    return new Bonds();
}

}
