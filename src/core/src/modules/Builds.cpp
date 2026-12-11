// Port of GWToolbox++ BuildsWindow (MIT): team builds of skill templates. Click a
// name to post "[Name;code]" in party chat, Load to equip it, optional pcons per build.
#include "BuiltinModules.h"
#include "PconsApi.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/GameUtil.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace builds_impl {

struct BuildEntry {
    std::string name;
    std::string code;
    std::vector<std::string> pcons;
};

struct TeamBuild {
    std::string name = TR("New team build");
    bool show_numbers = true;
    std::vector<BuildEntry> builds;
};

struct BuildsSettings {
    std::vector<TeamBuild> teambuilds;
    bool auto_load_pcons = true;
    bool auto_send_pcons = true;
    bool order_by_name = false;
};

constexpr const char* kProfessions[] = {"", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};

std::string Describe(const std::string& code)
{
    GW::SkillbarMgr::SkillTemplate t{};
    if (code.empty() || !GW::SkillbarMgr::DecodeSkillTemplate(t, code.c_str())) return TR("Not a valid template code");
    const auto prim = static_cast<size_t>(t.primary);
    const auto sec = static_cast<size_t>(t.secondary);
    std::string out = std::format("{}/{}\n", prim < 11 ? kProfessions[prim] : "?", sec < 11 ? kProfessions[sec] : "?");
    for (const auto skill : t.skills) {
        const auto& name = game_text::SkillName(static_cast<uint32_t>(skill));
        out += "  " + (static_cast<uint32_t>(skill) == 0 ? std::string(TR("(empty)")) : name) + "\n";
    }
    return out;
}

std::wstring ChatCode(const BuildEntry& b, const std::string& fallback)
{
    const auto name = b.name.empty() ? fallback : b.name;
    if (b.code.empty()) return text::Widen(name.substr(0, 120));
    const size_t max_name = b.code.size() + 3 < 120 ? 120 - b.code.size() - 3 : 0;
    return text::Widen(std::format("[{};{}]", name.substr(0, max_name), b.code));
}

class Builds final : public sdk::ModuleBase<BuildsSettings> {
public:
    Builds() : ModuleBase("builds") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(560, 380), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Builds##gwr"), visible)) {
            ImGui::End();
            return;
        }
        bool changed = false;
        auto& tbs = settings_.teambuilds;

        ImGui::BeginChild("##list", ImVec2(170 * sdk::Scale(), 0), ImGuiChildFlags_Borders);
        std::vector<size_t> order(tbs.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        if (settings_.order_by_name) std::ranges::sort(order, [&](size_t a, size_t b) { return text::ToLowerAscii(tbs[a].name) < text::ToLowerAscii(tbs[b].name); });
        for (const auto i : order) {
            if (ImGui::Selectable(std::format("{}##tb{}", tbs[i].name, i).c_str(), selected_ == static_cast<int>(i))) selected_ = static_cast<int>(i);
        }
        if (ImGui::Button(TR("+ Team build"), ImVec2(-FLT_MIN, 0))) {
            tbs.push_back({});
            tbs.back().builds.push_back({});
            selected_ = static_cast<int>(tbs.size() - 1);
            editing_ = true;
            changed = true;
        }
        ImGui::EndChild();
        ImGui::SameLine();

        ImGui::BeginChild("##detail");
        if (selected_ >= 0 && selected_ < static_cast<int>(tbs.size())) changed |= DrawTeam(tbs[static_cast<size_t>(selected_)]);
        else ui::TextSecondary(TR("Pick a team build on the left or create one.\nPaste a [Name;code] build from chat with \"Add from clipboard\"."));
        ImGui::EndChild();
        ImGui::End();
        if (changed) RequestSave();
    }

    void __cdecl DrawSettings() override
    {
        bool c = false;
        c |= ui::CheckboxHelp(TR("Load pcons with a build"), &settings_.auto_load_pcons, TR("Loading a build turns on exactly its pcons in the Pcons module."));
        c |= ui::CheckboxHelp(TR("Send pcons with a build"), &settings_.auto_send_pcons, TR("Posting a build also posts its pcons in party chat."));
        c |= ImGui::Checkbox(TR("Sort team builds by name"), &settings_.order_by_name);
        ImGui::Text(TR("%zu team builds saved."), settings_.teambuilds.size());
        if (c) RequestSave();
    }

private:
    bool DrawTeam(TeamBuild& tb)
    {
        bool changed = false;
        if (editing_) {
            ImGui::SetNextItemWidth(-160);
            changed |= ImGui::InputText("##tbname", &tb.name);
            ImGui::SameLine();
            changed |= ImGui::Checkbox(TR("Numbers"), &tb.show_numbers);
        }
        else {
            ui::Heading(tb.name.c_str(), ui::kFontSizeTitle);
        }

        int remove = -1;
        const bool pcons = pcons_api::Available();
        if (ImGui::BeginTable("##builds", editing_ ? 4 : 2, ImGuiTableFlags_SizingStretchProp)) {
            for (size_t i = 0; i < tb.builds.size(); ++i) {
                auto& b = tb.builds[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const auto label = (tb.show_numbers ? std::format("{}. ", i + 1) : std::string{}) + (b.name.empty() ? "(unnamed)" : b.name);
                if (editing_) {
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    changed |= ImGui::InputTextWithHint("##name", TR("Name"), &b.name);
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    changed |= ImGui::InputTextWithHint("##code", TR("Template code"), &b.code);
                    ImGui::TableNextColumn();
                    if (pcons && ImGui::SmallButton(TRF("Pcons ({})", b.pcons.size()).c_str())) ImGui::OpenPopup("pcons");
                    if (ImGui::BeginPopup("pcons")) {
                        for (const auto& [id, short_name] : pcons_api::List()) {
                            bool on = std::ranges::find(b.pcons, id) != b.pcons.end();
                            if (ImGui::Checkbox(short_name.c_str(), &on)) {
                                if (on) b.pcons.push_back(id);
                                else std::erase(b.pcons, id);
                                changed = true;
                            }
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("X")) remove = static_cast<int>(i);
                }
                else {
                    if (ImGui::Button(label.c_str(), ImVec2(-FLT_MIN, 0))) Send(tb, i);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Post in party chat\n%s"), Describe(b.code).c_str());
                    ImGui::TableNextColumn();
                    if (ImGui::Button(TR("Load"))) Load(b);
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (remove >= 0) {
            tb.builds.erase(tb.builds.begin() + remove);
            changed = true;
        }

        if (editing_) {
            if (ImGui::Button(TR("+ Build"))) {
                tb.builds.push_back({});
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Add from clipboard"))) {
                std::string name, code;
                const char* clip = ImGui::GetClipboardText();
                if (clip && build_loader::ParseChatBuild(clip, &name, &code)) {
                    tb.builds.push_back({name, code, {}});
                    changed = true;
                }
                else {
                    sdk::Toast(sdk::LogLevel::Warn, TR("Clipboard holds no build code"));
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Delete team build"))) ImGui::OpenPopup("delete?");
            if (ImGui::BeginPopup("delete?")) {
                ImGui::Text(TR("Delete \"%s\"?"), tb.name.c_str());
                if (ImGui::Button(TR("Delete"))) {
                    settings_.teambuilds.erase(settings_.teambuilds.begin() + selected_);
                    selected_ = -1;
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
                if (selected_ < 0) return true;
            }
        }
        else if (ui::SecondaryButton(TR("Send all"), "notes")) {
            game_util::QueueChat('#', text::Widen(tb.name));
            for (size_t i = 0; i < tb.builds.size(); ++i) Send(tb, i);
        }
        ImGui::SameLine();
        if (ImGui::Button(editing_ ? TR("Done") : TR("Edit"))) editing_ = !editing_;
        return changed;
    }

    void Send(const TeamBuild& tb, size_t i) const
    {
        const auto& b = tb.builds[i];
        game_util::QueueChat('#', ChatCode(b, std::format("{} {}", tb.name, i + 1)));
        if (!settings_.auto_send_pcons || b.pcons.empty()) return;
        std::string line = std::format("[Pcons][{}] ", b.name.empty() ? tb.name : b.name);
        bool first = true;
        for (const auto& [id, short_name] : pcons_api::List()) {
            if (std::ranges::find(b.pcons, id) == b.pcons.end()) continue;
            line += (first ? "" : ", ") + short_name;
            first = false;
        }
        game_util::QueueChat('#', text::Widen(line));
    }

    void Load(const BuildEntry& b) const
    {
        if (!b.code.empty()) build_loader::LoadPlayer(b.code);
        if (settings_.auto_load_pcons && !b.pcons.empty() && pcons_api::Available()) {
            for (const auto& [id, short_name] : pcons_api::List()) pcons_api::SetActive(id, std::ranges::find(b.pcons, id) != b.pcons.end());
        }
    }

    int selected_ = -1;
    bool editing_ = false;
};

}

sdk::IModule* CreateBuilds()
{
    return new Builds();
}

}
