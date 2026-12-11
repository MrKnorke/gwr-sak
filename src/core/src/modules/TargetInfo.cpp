// Port of GWToolbox++ TargetInfoWindow (MIT): looks up the targeted NPC or object on
// the Guild Wars Wiki and shows its infobox, skills (with their Gw.dat icons), drops, armor and notes.
#include "BuiltinModules.h"
#include "game/GameText.h"
#include "game/SkillIcons.h"
#include "game/WikiCache.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>

#include <imgui.h>

#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace targetinfo_impl {

struct TargetInfoSettings {
    bool auto_collapse = true;
};

using wiki_cache::State;

class TargetInfo final : public sdk::ModuleBase<TargetInfoSettings> {
public:
    TargetInfo() : ModuleBase("target_info") {}

    void __cdecl Terminate() override { wiki_cache::Shared().Join(); }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        const GW::Agent* target = GW::Agents::GetTarget();
        const bool valid = target && ((target->GetIsLivingType() && target->GetAsAgentLiving()->IsNPC()) || target->GetIsGadgetType());
        std::string name;
        if (valid) name = game_text::AgentName(target->agent_id, game_text::kEnglish);
        const bool has_name = valid && !name.empty() && name != " ";
        const wiki_cache::Lookup* info = has_name ? &wiki_cache::Shared().Get(name) : nullptr;

        const auto title = std::format("Target Info - {}###gwr_target_info", info ? info->name : "(no target)");
        ImGui::SetNextWindowSize(ImVec2(380, 300), ImGuiCond_FirstUseEver);
        if (settings_.auto_collapse) {
            if (!valid) ImGui::SetNextWindowCollapsed(true, ImGuiCond_Always);
            else if (was_collapsed_) ImGui::SetNextWindowCollapsed(false, ImGuiCond_Always);
        }
        was_collapsed_ = !valid;
        if (!ImGui::Begin(title.c_str(), visible)) {
            ImGui::End();
            return;
        }
        if (!info) {
            ui::TextSecondary(valid ? TR("Reading name...") : TR("Target an NPC or object to look it up on the Guild Wars Wiki."));
        }
        else if (info->state == State::Loading) {
            ui::TextSecondary(TR("Loading wiki page..."));
        }
        else {
            ImGui::PushFont(sdk::Host().font_bold, ui::kFontSizeTitle);
            ImGui::TextUnformatted(info->name.c_str());
            ImGui::PopFont();
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Wiki"))) wiki_cache::Open(info->name);
            if (info->state == State::Failed) ImGui::TextColored(ui::ToVec4(ui::color::Error), TR("Could not load the wiki: %s"), info->error.c_str());
            else DrawPage(info->page);
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Collapse the window without a target"), &settings_.auto_collapse)) RequestSave();
        ui::TextSecondary(TR("Pages are fetched from wiki.guildwars.com (English names) and cached until the module is reloaded."));
    }

private:
    static void LinkList(const char* heading, const std::vector<wiki::Entry>& items)
    {
        if (items.empty()) return;
        ImGui::SeparatorText(heading);
        for (const auto& item : items) {
            const auto label = item.detail.empty() ? item.name : item.name + " " + item.detail;
            if (ImGui::Selectable(label.c_str())) wiki_cache::Open(item.name);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open on the wiki"));
        }
    }

    // Like LinkList, with the skill's icon in front (the wiki names skills in English).
    static void SkillList(const char* heading, const std::vector<wiki::Entry>& items)
    {
        if (items.empty()) return;
        ImGui::SeparatorText(heading);
        const float h = ImGui::GetTextLineHeight() * 1.5f;
        for (const auto& item : items) {
            ImGui::PushID(&item);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(h, h));
            if (const uint32_t id = skill_icons::IdByEnglishName(item.name)) skill_icons::Draw(ImGui::GetWindowDrawList(), id, p, ImVec2(p.x + h, p.y + h), 0.4f);
            ImGui::SameLine();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (h - ImGui::GetTextLineHeight()) / 2);
            const auto label = item.detail.empty() ? item.name : item.name + " " + item.detail;
            if (ImGui::Selectable(label.c_str())) wiki_cache::Open(item.name);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open on the wiki"));
            ImGui::PopID();
        }
    }

    static void DrawPage(const wiki::Page& page)
    {
        if (page.Empty()) {
            ui::TextSecondary(TR("The wiki has no details for this name."));
            return;
        }
        if (!page.infobox.empty() && ImGui::BeginTable("##infobox", 2, ImGuiTableFlags_SizingStretchProp)) {
            for (const auto& [key, value] : page.infobox) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", key.c_str());
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", value.c_str());
            }
            ImGui::EndTable();
        }
        SkillList(TR("Skills used"), page.skills_used);
        SkillList(TR("Skills offered"), page.skills_offered);
        LinkList(TR("Items dropped"), page.items_dropped);
        if (!page.armor.empty()) {
            ImGui::SeparatorText(TR("Armor ratings"));
            for (const auto& [type, value] : page.armor) WrappedBullet(type + ": " + value);
        }
        if (!page.notes.empty()) {
            ImGui::SeparatorText(TR("Notes"));
            for (const auto& n : page.notes) WrappedBullet(n);
        }
    }

    // ImGui::BulletText never wraps; this keeps long lines inside the window, with
    // continuation lines indented under the first.
    static void WrappedBullet(const std::string& text)
    {
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(text.c_str(), text.c_str() + text.size());
        ImGui::PopTextWrapPos();
    }

    bool was_collapsed_ = false;
};

}

sdk::IModule* CreateTargetInfo()
{
    return new TargetInfo();
}

}
