// Port of GWToolbox++ HeroBuildsWindow (MIT): hero team builds. Load kicks your heroes,
// adds the listed ones in order, loads their templates and sets their behaviour.
#include "BuiltinModules.h"
#include "game/BuildLoader.h"
#include "game/GameUtil.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Managers/MapMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace herobuilds_impl {

struct HeroEntry {
    uint32_t hero_id = 0;
    std::string code;
    int behavior = 1;
};

struct HeroTeam {
    std::string name = TR("New hero team");
    int mode = 0;  // 0 keep, 1 normal, 2 hard
    std::vector<HeroEntry> members;
};

struct HeroBuildsSettings {
    std::vector<HeroTeam> teams;
    bool kick_heroes_first = true;
};

constexpr const char* kBehaviors[] = {"Fight", "Guard", "Avoid combat"};
constexpr const char* kModes[] = {"Keep mode", "Normal mode", "Hard mode"};

class HeroBuilds final : public sdk::ModuleBase<HeroBuildsSettings> {
public:
    HeroBuilds() : ModuleBase("hero_builds") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(560, 380), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Hero Builds##gwr"), visible)) {
            ImGui::End();
            return;
        }
        bool changed = false;
        auto& teams = settings_.teams;
        ImGui::BeginChild("##teams", ImVec2(170 * sdk::Scale(), 0), ImGuiChildFlags_Borders);
        for (size_t i = 0; i < teams.size(); ++i) {
            if (ImGui::Selectable(std::format("{}##t{}", teams[i].name, i).c_str(), selected_ == static_cast<int>(i))) selected_ = static_cast<int>(i);
        }
        if (ImGui::Button(TR("+ Hero team"), ImVec2(-FLT_MIN, 0))) {
            teams.push_back({});
            selected_ = static_cast<int>(teams.size() - 1);
            editing_ = true;
            changed = true;
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##team");
        if (selected_ >= 0 && selected_ < static_cast<int>(teams.size())) changed |= DrawTeam(teams[static_cast<size_t>(selected_)]);
        else ui::TextSecondary(TR("Create a hero team on the left. Loading works in outposts."));
        ImGui::EndChild();
        ImGui::End();
        if (changed) RequestSave();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Kick all heroes before loading a team"), &settings_.kick_heroes_first)) RequestSave();
        ImGui::Text(TR("%zu hero teams saved."), settings_.teams.size());
    }

private:
    bool DrawTeam(HeroTeam& team)
    {
        bool changed = false;
        if (editing_) {
            ImGui::SetNextItemWidth(-130);
            changed |= ImGui::InputText("##name", &team.name);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::Combo("##mode", &team.mode, i18n::TrArray(kModes).data(), 3);
        }
        else {
            ui::Heading(team.name.c_str(), ui::kFontSizeTitle);
            ImGui::SameLine();
            ImGui::TextDisabled("%s", TR(kModes[std::clamp(team.mode, 0, 2)]));
        }
        int remove = -1;
        if (ImGui::BeginTable("##members", editing_ ? 4 : 3, ImGuiTableFlags_SizingStretchProp)) {
            for (size_t i = 0; i < team.members.size(); ++i) {
                auto& m = team.members[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (editing_) {
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (ImGui::BeginCombo("##hero", build_loader::HeroName(m.hero_id))) {
                        for (const auto id : build_loader::SelectableHeroes()) {
                            if (ImGui::Selectable(build_loader::HeroName(id), id == m.hero_id)) {
                                m.hero_id = id;
                                changed = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    changed |= ImGui::InputTextWithHint("##code", TR("Template code"), &m.code);
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(110);
                    changed |= ImGui::Combo("##beh", &m.behavior, i18n::TrArray(kBehaviors).data(), 3);
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("X")) remove = static_cast<int>(i);
                }
                else {
                    ImGui::TextUnformatted(build_loader::HeroName(m.hero_id));
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", TR(kBehaviors[std::clamp(m.behavior, 0, 2)]));
                    ImGui::TableNextColumn();
                    if (!m.code.empty() && ImGui::SmallButton(TR("Send"))) {
                        game_util::QueueChat('#', text::Widen(std::format("[{};{}]", build_loader::HeroName(m.hero_id), m.code)));
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (remove >= 0) {
            team.members.erase(team.members.begin() + remove);
            changed = true;
        }
        if (editing_) {
            if (team.members.size() < 8 && ImGui::Button(TR("+ Member"))) {
                team.members.push_back({1, {}, 1});
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Delete team"))) {
                settings_.teams.erase(settings_.teams.begin() + selected_);
                selected_ = -1;
                return true;
            }
        }
        else {
            const bool outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
            if (ui::PrimaryButton(TR("Load team"), "users", ImVec2(0, 0), outpost)) {
                std::vector<build_loader::Request> requests;
                for (const auto& m : team.members) requests.push_back({m.hero_id, m.code, m.behavior});
                build_loader::LoadTeam(requests, settings_.kick_heroes_first, team.mode);
            }
            if (!outpost) ui::HelpTooltip(TR("Heroes can only be changed in an outpost."));
        }
        ImGui::SameLine();
        if (ImGui::Button(editing_ ? TR("Done") : TR("Edit"))) editing_ = !editing_;
        return changed;
    }

    int selected_ = -1;
    bool editing_ = false;
};

}

sdk::IModule* CreateHeroBuilds()
{
    return new HeroBuilds();
}

}
