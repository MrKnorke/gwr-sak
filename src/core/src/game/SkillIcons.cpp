#include "SkillIcons.h"

#include "GameText.h"
#include "GwDat.h"
#include "PartyWindow.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace gwr::core::skill_icons {

namespace {

using GW::Constants::SkillID;

constexpr uint32_t kLastSkillId = static_cast<uint32_t>(SkillID::Dhuums_Covenant_Broken);

std::unordered_map<std::string, uint32_t> g_ids;
std::vector<uint32_t> g_unresolved;
bool g_started = false;

void UpdateIndex()
{
    if (!g_started) {
        g_started = true;
        for (uint32_t id = 1; id <= kLastSkillId; ++id) {
            const auto* skill = GW::SkillbarMgr::GetSkillConstantData(static_cast<SkillID>(id));
            if (skill && skill->name) g_unresolved.push_back(id);
        }
    }
    if (g_unresolved.empty()) return;
    std::erase_if(g_unresolved, [](uint32_t id) {
        const auto& name = game_text::SkillName(id, game_text::kEnglish);
        if (name.empty()) return false;
        if (name == " ") return true;
        const auto* skill = GW::SkillbarMgr::GetSkillConstantData(static_cast<SkillID>(id));
        auto [it, inserted] = g_ids.try_emplace(name, id);
        // Monster and PvP copies share names with the player skill; keep the player one.
        if (!inserted && skill->IsPlayable() && !skill->IsPvP()) {
            const auto* existing = GW::SkillbarMgr::GetSkillConstantData(static_cast<SkillID>(it->second));
            if (!existing || !existing->IsPlayable() || existing->IsPvP()) it->second = id;
        }
        return true;
    });
}

}

ImTextureID Icon(uint32_t skill_id)
{
    const auto* data = skill_id ? GW::SkillbarMgr::GetSkillConstantData(static_cast<SkillID>(skill_id)) : nullptr;
    return data ? gw_dat::Texture(data->icon_file_id) : ImTextureID{};
}

void Draw(ImDrawList* draw, uint32_t skill_id, ImVec2 a, ImVec2 b, float font_scale)
{
    if (const ImTextureID icon = Icon(skill_id)) {
        draw->AddImage(ImTextureRef(icon), a, b);
        return;
    }
    const auto* data = GW::SkillbarMgr::GetSkillConstantData(static_cast<SkillID>(skill_id));
    const ImU32 color = party_window::ProfessionColor(data ? static_cast<uint32_t>(data->profession) : 0);
    const float h = b.y - a.y;
    draw->AddRectFilled(a, b, ui::WithAlpha(color, 0.85f), h * 0.15f);
    const auto abbrev = game_text::SkillAbbreviation(skill_id);
    ImFont* font = sdk::Host().font_bold;
    const float font_size = std::max(8.0f, h * font_scale);
    ImGui::PushFont(font, font_size);
    const ImVec2 ts = ImGui::CalcTextSize(abbrev.c_str());
    ImGui::PopFont();
    draw->AddText(font, font_size, ImVec2((a.x + b.x - ts.x) / 2, (a.y + b.y - ts.y) / 2), IM_COL32(0x10, 0x10, 0x10, 0xFF), abbrev.c_str());
}

uint32_t IdByEnglishName(const std::string& name)
{
    UpdateIndex();
    const auto it = g_ids.find(name);
    return it == g_ids.end() ? 0 : it->second;
}

}
