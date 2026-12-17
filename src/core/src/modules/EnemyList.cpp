// Enemies: the foes in the area, like the enemy list of GWToolbox++'s info windows. One row per kind of
// foe: level, how many are alive, the nearest one and its distance, creature type. A click targets the
// nearest. A second tab lists the pre-Searing spawn marks the World Map has recorded.
#include "BuiltinModules.h"
#include "EnemyLogic.h"
#include "EnemySpawnsApi.h"
#include "game/EnemyArmor.h"
#include "game/GameText.h"

#include <gwr/I18n.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace enemy_list_impl {

using Clock = std::chrono::steady_clock;

struct EnemyListSettings {
    bool only_in_range = false;  // only foes inside the compass
    bool by_distance = true;     // nearest first, else by name
    bool show_dead = false;      // keep fallen foes in the list
};

struct Row {
    std::string name;  // local, else English
    std::string type;  // creature type, may be empty
    uint32_t level_min = 0, level_max = 0;
    int alive = 0, dead = 0;
    bool boss = false;
    float nearest = 0;  // distance to the nearest living one
    uint32_t nearest_id = 0;
};

bool Ready(const std::string& s)
{
    return !s.empty() && s != " ";
}

std::string Lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

class EnemyList final : public sdk::ModuleBase<EnemyListSettings> {
public:
    EnemyList() : ModuleBase("enemy_list") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(460, 400), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Enemies##gwr"), visible)) {
            if (ImGui::BeginTabBar("##enemy_tabs")) {
                if (ImGui::BeginTabItem(TR("In this area"))) {
                    DrawLive();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(TR("Pre-Searing spawns"))) {
                    DrawSpawns();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        bool c = ImGui::Checkbox(TR("Only foes inside the compass"), &settings_.only_in_range);
        c |= ImGui::Checkbox(TR("Nearest first"), &settings_.by_distance);
        c |= ImGui::Checkbox(TR("Keep fallen foes in the list"), &settings_.show_dead);
        if (c) RequestSave();
    }

private:
    // The foes around now, grouped by name.
    void Scan()
    {
        rows_.clear();
        const GW::AgentArray* agents = GW::Agents::GetAgentArray();
        const GW::Agent* me = agents ? GW::Agents::GetObservingAgent() : nullptr;
        const auto type = GW::Map::GetInstanceType();
        if (!agents || !me || type != GW::Constants::InstanceType::Explorable) return;

        std::map<std::string, Row> by_name;
        const float range2 = GW::Constants::SqrRange::Compass;
        for (const GW::Agent* a : *agents) {
            const GW::AgentLiving* l = a ? a->GetAsAgentLiving() : nullptr;
            if (!l || l->IsPlayer() || l->allegiance != GW::Constants::Allegiance::Enemy) continue;
            const bool alive = l->GetIsAlive();
            if (!alive && !settings_.show_dead) continue;
            const float d2 = GW::GetSquareDistance(me->pos, l->pos);
            if (settings_.only_in_range && d2 > range2) continue;
            const std::string& english = game_text::AgentName(l->agent_id, game_text::kEnglish);
            const std::string& local = game_text::AgentName(l->agent_id);
            if (!Ready(english) && !Ready(local)) continue;  // names are still being decoded: next scan
            const std::string& shown = Ready(local) ? local : english;
            Row& r = by_name[Ready(english) ? english : shown];
            if (r.name.empty()) {
                r.name = shown;
                if (const auto* e = enemy_armor::Embedded().Find(english)) r.type = e->type;
                r.level_min = r.level_max = l->level;
                r.nearest = std::sqrt(d2);
            }
            r.level_min = std::min<uint32_t>(r.level_min, l->level);
            r.level_max = std::max<uint32_t>(r.level_max, l->level);
            r.boss |= l->GetHasBossGlow();
            if (alive) {
                const float d = std::sqrt(d2);
                if (r.alive == 0 || d < r.nearest) {
                    r.nearest = d;
                    r.nearest_id = l->agent_id;
                }
                ++r.alive;
            } else {
                ++r.dead;
            }
        }
        for (auto& [k, r] : by_name) rows_.push_back(std::move(r));
        if (settings_.by_distance) {
            std::ranges::sort(rows_, [](const Row& a, const Row& b) { return a.nearest < b.nearest; });
        }
    }

    void DrawLive()
    {
        const auto now = Clock::now();
        if (now >= next_scan_) {
            next_scan_ = now + std::chrono::milliseconds(250);
            Scan();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##enemy_search", TR("Search enemy or type"), &search_);
        if (rows_.empty()) {
            ImGui::TextWrapped("%s", TR("No enemies here. The list works in explorable areas."));
            return;
        }
        const std::string needle = Lower(search_);
        if (!ImGui::BeginTable("##enemy_table", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Enemy"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(TR("Level"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(TR("Count"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(TR("Distance"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (const Row& r : rows_) {
            if (!needle.empty() && Lower(r.name).find(needle) == std::string::npos && Lower(r.type).find(needle) == std::string::npos) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(r.name.c_str());
            const bool target = r.nearest_id != 0;
            ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Text);
            if (r.boss) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 200, 70, 255));
            if (ImGui::Selectable(r.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | (target ? 0 : ImGuiSelectableFlags_Disabled)) && target) {
                const uint32_t id = r.nearest_id;
                GW::GameThread::Enqueue([id] { GW::Agents::ChangeTarget(id); });
            }
            if (r.boss) ImGui::PopStyleColor();
            ImGui::PopStyleColor();
            ImGui::PopID();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Click to target the nearest one"));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(r.type.c_str());
            ImGui::TableNextColumn();
            if (r.level_min == r.level_max) ImGui::Text("%u", r.level_max);
            else ImGui::Text("%u-%u", r.level_min, r.level_max);
            ImGui::TableNextColumn();
            if (r.dead) ImGui::Text("%d (+%d)", r.alive, r.dead);
            else ImGui::Text("%d", r.alive);
            ImGui::TableNextColumn();
            if (target) ImGui::Text("%.0f", r.nearest);
        }
        ImGui::EndTable();
    }

    // The spawn marks of pre-Searing the World Map recorded: per area, each kind of foe once per radar radius.
    void DrawSpawns()
    {
        const auto seen = core::enemy_spawns::Seen();
        if (seen.empty()) {
            ImGui::TextWrapped("%s", TR("No spawns recorded yet. Play through pre-Searing Ascalon with the World Map module on: every kind of enemy is marked once per radar radius on the world map."));
            return;
        }
        struct Kind {
            int marks = 0;
            uint32_t level = 0;
        };
        std::map<uint32_t, std::map<std::string, Kind>> per_map;
        for (const auto& s : seen) {
            auto& k = per_map[s.map_id][s.kind];
            ++k.marks;
            if (!k.level || (s.level && s.level < k.level)) k.level = s.level;
        }
        ImGui::TextDisabled(TR("%zu marks in %zu areas. Shown on the world map as dots."), seen.size(), per_map.size());
        ImGui::BeginChild("##enemy_spawns", ImVec2(0, 0));
        for (const auto& [map_id, kinds] : per_map) {
            const auto& name = game_text::MapName(map_id);
            const std::string title = name.empty() ? std::format("Map {}", map_id) : name;
            if (!ImGui::CollapsingHeader(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;
            for (const auto& [kind, k] : kinds) {
                ImGui::BulletText("%s", kind.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled(TR("Level %u, %d marks"), k.level, k.marks);
            }
        }
        ImGui::EndChild();
    }

    std::vector<Row> rows_;
    std::string search_;
    Clock::time_point next_scan_{};
};

}  // namespace enemy_list_impl

sdk::IModule* CreateEnemyList()
{
    return new EnemyList();
}

}  // namespace gwr::core
