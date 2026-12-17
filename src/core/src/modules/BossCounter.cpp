// Boss counter: counts how often the character has killed each boss (named foe, recognised by its boss
// glow) and where. Kills are stored per character and per map; the window groups them by campaign,
// region and map, with filters for each level and a name search.
#include "BossCounterLogic.h"
#include "BuiltinModules.h"
#include "TravelApi.h"
#include "game/GameText.h"
#include "game/PartyWindow.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace boss_counter_impl {

namespace bc = gwr::boss_counter;
using Clock = std::chrono::steady_clock;

struct BossCounterSettings {
    std::map<std::string, std::vector<bc::Kill>> characters;
    bool toast = true;      // short message on screen when a boss dies
    bool grouped = true;    // window: grouped by campaign / region / map, else one line per boss
    bool by_kills = false;  // window: most kills first, else by name
    std::map<std::string, std::vector<bc::Pin>> pins;  // per character: counters shown on the game screen
    float pin_size = 24.0f;                             // font size of the number in those counters
};

// Campaign groups of the window, in this order.
enum Campaign : int { kProphecies, kFactions, kNightfall, kEotn, kOther, kCampaigns };

const char* CampaignName(int c)
{
    switch (c) {
    case kProphecies: return TR("Prophecies");
    case kFactions: return TR("Factions");
    case kNightfall: return TR("Nightfall");
    case kEotn: return TR("Eye of the North");
    default: return TR("Other regions");
    }
}

const char* RegionName(uint32_t region)
{
    switch (region) {
    case GW::Region_Presearing: return TR("Pre-Searing");
    case GW::Region_Ascalon: return TR("Ascalon");
    case GW::Region_NorthernShiverpeaks: return TR("Northern Shiverpeaks");
    case GW::Region_Kryta: return TR("Kryta");
    case GW::Region_Maguuma: return TR("Maguuma Jungle");
    case GW::Region_CrystalDesert: return TR("Crystal Desert");
    case GW::Region_FissureOfWoe: return TR("Fissure of Woe");
    case GW::Region_ShingJea: return TR("Shing Jea Island");
    case GW::Region_Kaineng: return TR("Kaineng City");
    case GW::Region_Kurzick: return TR("Echovald Forest");
    case GW::Region_Luxon: return TR("Jade Sea");
    case GW::Region_Istan: return TR("Istan");
    case GW::Region_Kourna: return TR("Kourna");
    case GW::Region_Vaabi: return TR("Vabbi");
    case GW::Region_Desolation: return TR("The Desolation");
    case GW::Region_DomainOfAnguish: return TR("Domain of Anguish");
    case GW::Region_TarnishedCoast: return TR("Tarnished Coast");
    case GW::Region_DepthsOfTyria: return TR("Depths of Tyria");
    case GW::Region_FarShiverpeaks: return TR("Far Shiverpeaks");
    case GW::Region_CharrHomelands: return TR("Charr Homelands");
    case GW::Region_BattleIslands: return TR("Battle Isles");
    default: return TR("Other regions");
    }
}

// Story order of the regions; regions not listed come after them.
int RegionRank(uint32_t region)
{
    static constexpr uint32_t kOrder[] = {
        GW::Region_Presearing,   GW::Region_Ascalon,        GW::Region_NorthernShiverpeaks, GW::Region_Kryta,         GW::Region_Maguuma,
        GW::Region_CrystalDesert, GW::Region_FissureOfWoe,  GW::Region_ShingJea,            GW::Region_Kaineng,       GW::Region_Kurzick,
        GW::Region_Luxon,        GW::Region_Istan,          GW::Region_Kourna,              GW::Region_Vaabi,         GW::Region_Desolation,
        GW::Region_DomainOfAnguish, GW::Region_DepthsOfTyria, GW::Region_FarShiverpeaks,    GW::Region_CharrHomelands, GW::Region_TarnishedCoast,
        GW::Region_BattleIslands,
    };
    const auto it = std::ranges::find(kOrder, region);
    return it != std::end(kOrder) ? static_cast<int>(it - std::begin(kOrder)) : 100 + static_cast<int>(region);
}

struct Location {
    int campaign = kOther;
    uint32_t region = 0;
    int region_rank = 0;
    uint32_t map = 0;
    std::string map_name;
};

Location LocationOf(uint32_t map_id)
{
    Location l;
    l.map = map_id;
    const auto& name = game_text::MapName(map_id);
    l.map_name = name.empty() ? std::format("Map {}", map_id) : name;
    const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map_id));
    if (!info) {
        l.region = 0xFFFF;
        l.region_rank = RegionRank(l.region);
        return l;
    }
    l.region = static_cast<uint32_t>(info->region);
    l.region_rank = RegionRank(l.region);
    switch (l.region) {
    case GW::Region_Presearing: l.campaign = kProphecies; break;
    case GW::Region_DepthsOfTyria:
    case GW::Region_FarShiverpeaks:
    case GW::Region_CharrHomelands:
    case GW::Region_TarnishedCoast: l.campaign = kEotn; break;
    default:
        switch (info->campaign) {
        case GW::Constants::Campaign::Prophecies: l.campaign = kProphecies; break;
        case GW::Constants::Campaign::Factions: l.campaign = kFactions; break;
        case GW::Constants::Campaign::Nightfall: l.campaign = kNightfall; break;
        case GW::Constants::Campaign::EyeOfTheNorth: l.campaign = kEotn; break;
        default: l.campaign = kOther; break;
        }
    }
    return l;
}

std::string DateText(int64_t t)
{
    if (t <= 0) return "-";
    const auto tt = static_cast<std::time_t>(t);
    std::tm tm{};
    if (localtime_s(&tm, &tt) != 0) return "-";
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
    return buf;
}

bool Ready(const std::string& s)
{
    return !s.empty() && s != " ";
}

class BossCounter final : public sdk::ModuleBase<BossCounterSettings> {
public:
    BossCounter() : ModuleBase("boss_counter") {}

    void __cdecl Update(float) override
    {
        const auto now = Clock::now();
        if (now < next_scan_) return;
        next_scan_ = now + std::chrono::milliseconds(250);
        Scan();
    }

    void __cdecl Draw(bool* visible) override
    {
        DrawPins();
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(560, 460), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Boss Counter##gwr"), visible)) DrawContent();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Show a message when a boss dies"), &settings_.toast)) RequestSave();
        if (ImGui::SliderFloat(TR("Size of counters on screen"), &settings_.pin_size, 14.0f, 72.0f, TR("%.0f px"))) RequestSave();
        int kills = 0;
        size_t bosses = 0;
        for (const auto& [name, list] : settings_.characters) {
            bosses += list.size();
            for (const auto& k : list) kills += k.kills;
        }
        ImGui::TextWrapped("%s", TRF("{} characters, {} kills recorded.", settings_.characters.size(), kills).c_str());
        if (settings_.characters.empty()) return;

        ImGui::SetNextItemWidth(180.0f * sdk::Scale());
        if (!settings_.characters.contains(delete_who_)) delete_who_ = settings_.characters.begin()->first;
        if (ImGui::BeginCombo("##bc_delete_who", delete_who_.c_str())) {
            for (const auto& [name, list] : settings_.characters) {
                if (ImGui::Selectable(name.c_str(), name == delete_who_)) delete_who_ = name;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Delete records"))) ImGui::OpenPopup(TR("Delete boss kills?##bc_confirm"));
        if (ImGui::BeginPopupModal(TR("Delete boss kills?##bc_confirm"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TRF("All boss kills of {} will be deleted.", delete_who_).c_str());
            if (ImGui::Button(TR("Delete"))) {
                settings_.characters.erase(delete_who_);
                RequestSave();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

private:
    struct Tracked {
        uint16_t model = 0;
        bool alive = false;    // seen alive in this instance: only then a death counts
        bool counted = false;  // its death is already counted
    };

    static std::string Me()
    {
        const wchar_t* me = GW::PlayerMgr::GetPlayerName();
        return me && *me ? text::Narrow(me) : std::string();
    }

    // Watches every enemy with a boss glow; one that was alive and is now dead counts as killed.
    void Scan()
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable || !GW::Map::GetIsMapLoaded()) {
            tracked_.clear();
            tracked_map_ = 0;
            return;
        }
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        const uint32_t time = GW::Map::GetInstanceTime();
        if (map != tracked_map_ || time < tracked_time_) tracked_.clear();  // new instance: agent ids start over
        tracked_map_ = map;
        tracked_time_ = time;

        const std::string who = Me();
        const GW::AgentArray* agents = GW::Agents::GetAgentArray();
        if (who.empty() || !agents) return;

        for (const GW::Agent* a : *agents) {
            const GW::AgentLiving* l = a ? a->GetAsAgentLiving() : nullptr;
            if (!l || l->IsPlayer() || !l->GetHasBossGlow() || l->allegiance != GW::Constants::Allegiance::Enemy) continue;
            Tracked& t = tracked_[l->agent_id];
            if (t.model != l->player_number) t = Tracked{l->player_number};  // id taken by another agent
            if (l->GetIsAlive()) {
                t.alive = true;
                t.counted = false;  // resurrected: may be killed again
                (void)game_text::AgentName(l->agent_id, game_text::kEnglish);  // start decoding the names early
                (void)game_text::AgentName(l->agent_id);
                continue;
            }
            if (!t.alive || t.counted || !(l->GetIsDead() || l->GetIsDeadByTypeMap())) continue;
            const std::string& english = game_text::AgentName(l->agent_id, game_text::kEnglish);
            if (!Ready(english)) continue;  // name still being decoded: next scan
            const std::string& local = game_text::AgentName(l->agent_id);
            t.counted = true;

            auto& kills = settings_.characters[who];
            const auto now = static_cast<int64_t>(std::time(nullptr));
            bc::Record(kills, english, Ready(local) ? local : english, map, static_cast<uint32_t>(l->primary),
                       GW::PartyMgr::GetIsPartyInHardMode(), now);
            RequestSave();
            if (settings_.toast) {
                const int total = bc::TotalOf(kills, english);
                sdk::Toast(sdk::LogLevel::Info, TRF("{} defeated ({}x)", Ready(local) ? local : english, total));
            }
        }
    }

    // ---- window -------------------------------------------------------------------------------------

    void DrawContent()
    {
        const std::string me = Me();
        if (selected_.empty() || !settings_.characters.contains(selected_)) selected_ = settings_.characters.contains(me) ? me : std::string();
        if (selected_.empty() && !settings_.characters.empty()) selected_ = settings_.characters.begin()->first;
        if (settings_.characters.empty()) {
            ImGui::TextWrapped("%s", TR("No boss killed yet. Every boss (named foe with a boss glow) that dies in your explorable area is counted here, per character and per map."));
            return;
        }

        const float s = sdk::Scale();
        ImGui::SetNextItemWidth(180.0f * s);
        if (ImGui::BeginCombo(TR("Character"), selected_.c_str())) {
            for (const auto& [name, list] : settings_.characters) {
                if (ImGui::Selectable(name.c_str(), name == selected_)) selected_ = name;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##bc_search", TR("Search boss"), &search_);

        const auto& kills = settings_.characters[selected_];
        std::unordered_map<uint32_t, Location> locs;
        for (const auto& k : kills) {
            if (!locs.contains(k.map)) locs.emplace(k.map, LocationOf(k.map));
        }
        DrawFilters(kills, locs);

        if (ImGui::Checkbox(TR("Group by campaign, region and map"), &settings_.grouped)) RequestSave();
        ImGui::SameLine();
        if (ImGui::Checkbox(TR("Most kills first"), &settings_.by_kills)) RequestSave();

        // Kills that pass the filters and the search.
        const std::string needle = bc::Lower(search_);
        std::vector<const bc::Kill*> list;
        for (const auto& k : kills) {
            const Location& l = locs.at(k.map);
            if (filter_campaign_ >= 0 && l.campaign != filter_campaign_) continue;
            if (filter_region_ >= 0 && l.region != static_cast<uint32_t>(filter_region_)) continue;
            if (filter_map_ && k.map != filter_map_) continue;
            if (!bc::Matches(k, needle)) continue;
            list.push_back(&k);
        }
        int total = 0, hm = 0;
        for (const auto* k : list) {
            total += k->kills;
            hm += k->hard_mode;
        }
        const auto totals = bc::Totals(list);
        ImGui::TextDisabled("%s", TRF("{} bosses, {} kills ({} in Hard Mode)", totals.size(), total, hm).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TR("- double-click: show on screen, right-click: menu"));

        if (settings_.grouped) DrawGrouped(list, locs, kills, !needle.empty());
        else DrawFlat(totals, locs);
    }

    void DrawFilters(const std::vector<bc::Kill>& kills, const std::unordered_map<uint32_t, Location>& locs)
    {
        const float w = 150.0f * sdk::Scale();
        // Campaign
        bool present[kCampaigns] = {};
        for (const auto& k : kills) present[locs.at(k.map).campaign] = true;
        ImGui::SetNextItemWidth(w);
        if (ImGui::BeginCombo("##bc_campaign", filter_campaign_ < 0 ? TR("All campaigns") : CampaignName(filter_campaign_))) {
            if (ImGui::Selectable(TR("All campaigns"), filter_campaign_ < 0)) SetFilter(-1, -1, 0);
            for (int c = 0; c < kCampaigns; ++c) {
                if (present[c] && ImGui::Selectable(CampaignName(c), filter_campaign_ == c)) SetFilter(c, -1, 0);
            }
            ImGui::EndCombo();
        }
        // Region (only those of the chosen campaign)
        std::vector<std::pair<int, uint32_t>> regions;  // rank, region
        for (const auto& k : kills) {
            const Location& l = locs.at(k.map);
            if (filter_campaign_ >= 0 && l.campaign != filter_campaign_) continue;
            if (std::ranges::find(regions, std::pair{l.region_rank, l.region}) == regions.end()) regions.emplace_back(l.region_rank, l.region);
        }
        std::ranges::sort(regions);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w);
        if (ImGui::BeginCombo("##bc_region", filter_region_ < 0 ? TR("All regions") : RegionName(static_cast<uint32_t>(filter_region_)))) {
            if (ImGui::Selectable(TR("All regions"), filter_region_ < 0)) SetFilter(filter_campaign_, -1, 0);
            for (const auto& [rank, region] : regions) {
                if (ImGui::Selectable(std::format("{}##bcr{}", RegionName(region), region).c_str(), filter_region_ == static_cast<int>(region))) {
                    SetFilter(filter_campaign_, static_cast<int>(region), 0);
                }
            }
            ImGui::EndCombo();
        }
        // Map (only those of the chosen campaign and region)
        std::vector<const Location*> maps;
        for (const auto& [id, l] : locs) {
            if (filter_campaign_ >= 0 && l.campaign != filter_campaign_) continue;
            if (filter_region_ >= 0 && l.region != static_cast<uint32_t>(filter_region_)) continue;
            maps.push_back(&l);
        }
        std::ranges::sort(maps, [](const Location* a, const Location* b) { return a->map_name < b->map_name; });
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w);
        const auto chosen = locs.find(filter_map_);
        const std::string map_label = filter_map_ == 0 ? TR("All maps") : chosen != locs.end() ? chosen->second.map_name : game_text::MapName(filter_map_);
        if (ImGui::BeginCombo("##bc_map", map_label.c_str())) {
            if (ImGui::Selectable(TR("All maps"), filter_map_ == 0)) filter_map_ = 0;
            for (const auto* l : maps) {
                if (ImGui::Selectable(std::format("{}##bcm{}", l->map_name, l->map).c_str(), filter_map_ == l->map)) filter_map_ = l->map;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Current map"))) {
            const Location here = LocationOf(static_cast<uint32_t>(GW::Map::GetMapID()));
            SetFilter(here.campaign, static_cast<int>(here.region), here.map);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Show only the bosses of the map you are in"));
        if (filter_campaign_ >= 0 || filter_region_ >= 0 || filter_map_) {
            ImGui::SameLine();
            if (ImGui::Button(TR("Reset"))) SetFilter(-1, -1, 0);
        }
    }

    void SetFilter(int campaign, int region, uint32_t map)
    {
        filter_campaign_ = campaign;
        filter_region_ = region;
        filter_map_ = map;
    }

    bool BeginBossTable(const char* id, bool where_column)
    {
        const int columns = where_column ? 6 : 5;
        if (!ImGui::BeginTable(id, columns, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return false;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Boss"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Prof."), ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn(TR("Kills"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn(TR("HM"), ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn(TR("Last kill"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
        if (where_column) ImGui::TableSetupColumn(TR("Where"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableHeadersRow();
        return true;
    }

    static void ProfessionCell(uint32_t profession)
    {
        if (profession == 0 || profession > 10) {
            ImGui::TextDisabled("-");
            return;
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(party_window::ProfessionColor(profession)), "%s", i18n::ProfessionShort(profession));
    }

    void SortBosses(std::vector<const bc::Kill*>::iterator from, std::vector<const bc::Kill*>::iterator to) const
    {
        std::sort(from, to, [&](const bc::Kill* a, const bc::Kill* b) {
            if (settings_.by_kills && a->kills != b->kills) return a->kills > b->kills;
            return bc::Display(*a) < bc::Display(*b);
        });
    }

    // Tree rows campaign > region > map > boss in one table; group rows show the kills below them.
    void DrawGrouped(std::vector<const bc::Kill*> list, const std::unordered_map<uint32_t, Location>& locs, const std::vector<bc::Kill>& all,
                     bool expand)
    {
        std::ranges::stable_sort(list, [&](const bc::Kill* a, const bc::Kill* b) {
            const Location& la = locs.at(a->map);
            const Location& lb = locs.at(b->map);
            if (la.campaign != lb.campaign) return la.campaign < lb.campaign;
            if (la.region_rank != lb.region_rank) return la.region_rank < lb.region_rank;
            if (la.map_name != lb.map_name) return la.map_name < lb.map_name;
            return la.map < lb.map;
        });
        if (!BeginBossTable("##bc_grouped", false)) return;

        const auto group_row = [&](const char* label, size_t from, size_t to, int level) {
            int kills = 0, hm = 0;
            int64_t last = 0;
            for (size_t i = from; i < to; ++i) {
                kills += list[i]->kills;
                hm += list[i]->hard_mode;
                last = std::max(last, list[i]->last);
            }
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (expand) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | (level < 2 ? ImGuiTreeNodeFlags_DefaultOpen : 0);
            if (level == 0) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 204, 86, 255));
            const bool open = ImGui::TreeNodeEx(std::format("{} ({})", label, to - from).c_str(), flags);
            if (level == 0) ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%d", kills);
            ImGui::TableSetColumnIndex(3);
            if (hm) ImGui::Text("%d", hm);
            ImGui::TableSetColumnIndex(4);
            ImGui::TextDisabled("%s", DateText(last).c_str());
            return open;
        };

        size_t c0 = 0;
        while (c0 < list.size()) {
            const int campaign = locs.at(list[c0]->map).campaign;
            size_t c1 = c0;
            while (c1 < list.size() && locs.at(list[c1]->map).campaign == campaign) ++c1;
            ImGui::PushID(campaign);
            if (group_row(CampaignName(campaign), c0, c1, 0)) {
                size_t r0 = c0;
                while (r0 < c1) {
                    const uint32_t region = locs.at(list[r0]->map).region;
                    size_t r1 = r0;
                    while (r1 < c1 && locs.at(list[r1]->map).region == region) ++r1;
                    ImGui::PushID(static_cast<int>(region));
                    if (group_row(RegionName(region), r0, r1, 1)) {
                        size_t m0 = r0;
                        while (m0 < r1) {
                            const uint32_t map = list[m0]->map;
                            size_t m1 = m0;
                            while (m1 < r1 && list[m1]->map == map) ++m1;
                            ImGui::PushID(static_cast<int>(map));
                            if (group_row(locs.at(map).map_name.c_str(), m0, m1, 2)) {
                                SortBosses(list.begin() + static_cast<std::ptrdiff_t>(m0), list.begin() + static_cast<std::ptrdiff_t>(m1));
                                for (size_t i = m0; i < m1; ++i) BossRow(*list[i], all);
                                ImGui::TreePop();
                            }
                            ImGui::PopID();
                            m0 = m1;
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                    r0 = r1;
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
            c0 = c1;
        }
        ImGui::EndTable();
    }

    void BossRow(const bc::Kill& k, const std::vector<bc::Kill>& all)
    {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::PushID(&k);
        const bool pinned = IsPinned(selected_, k.name, k.map);
        if (pinned) ImGui::PushStyleColor(ImGuiCol_Text, kPinnedColor);
        ImGui::TreeNodeEx(bc::Display(k).c_str(), ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAllColumns);
        if (pinned) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) TogglePin(selected_, k.name, k.map);
        if (ImGui::BeginPopupContextItem("##bc_row_menu")) {
            CounterMenu(selected_, k.name, bc::Display(k), k.map, k.map);
            ImGui::EndPopup();
        }
        else if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            if (k.local != k.name && !k.local.empty()) ImGui::TextDisabled("%s", k.name.c_str());
            ImGui::TextUnformatted(TRF("First kill: {}", DateText(k.first)).c_str());
            ImGui::TextUnformatted(TRF("All maps: {} kills", bc::TotalOf(all, k.name)).c_str());
            ImGui::EndTooltip();
        }
        ImGui::PopID();
        ImGui::TableSetColumnIndex(1);
        ProfessionCell(k.profession);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%d", k.kills);
        ImGui::TableSetColumnIndex(3);
        if (k.hard_mode) ImGui::Text("%d", k.hard_mode);
        ImGui::TableSetColumnIndex(4);
        ImGui::TextDisabled("%s", DateText(k.last).c_str());
    }

    // One line per boss over every map that passes the filters.
    void DrawFlat(std::vector<bc::Total> totals, const std::unordered_map<uint32_t, Location>& locs)
    {
        std::ranges::sort(totals, [&](const bc::Total& a, const bc::Total& b) {
            if (settings_.by_kills && a.kills != b.kills) return a.kills > b.kills;
            const auto& da = a.local.empty() ? a.name : a.local;
            const auto& db = b.local.empty() ? b.name : b.local;
            return da < db;
        });
        if (!BeginBossTable("##bc_flat", true)) return;
        for (const auto& t : totals) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            const std::string& shown = t.local.empty() ? t.name : t.local;
            const bool pinned = IsPinned(selected_, t.name, 0);
            ImGui::PushID(t.name.c_str());
            if (pinned) ImGui::PushStyleColor(ImGuiCol_Text, kPinnedColor);
            ImGui::Selectable(shown.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
            if (pinned) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) TogglePin(selected_, t.name, 0);
            if (ImGui::BeginPopupContextItem("##bc_row_menu")) {
                CounterMenu(selected_, t.name, shown, 0, t.last_map);
                ImGui::EndPopup();
            }
            else if (ImGui::IsItemHovered() && !t.local.empty() && t.local != t.name) ImGui::SetTooltip("%s", t.name.c_str());
            ImGui::PopID();
            ImGui::TableSetColumnIndex(1);
            ProfessionCell(t.profession);
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%d", t.kills);
            ImGui::TableSetColumnIndex(3);
            if (t.hard_mode) ImGui::Text("%d", t.hard_mode);
            ImGui::TableSetColumnIndex(4);
            ImGui::TextDisabled("%s", DateText(t.last).c_str());
            ImGui::TableSetColumnIndex(5);
            const auto name_of = [&](uint32_t map) -> const std::string& { return locs.at(map).map_name; };
            if (t.maps.size() == 1) ImGui::TextUnformatted(name_of(t.maps.front()).c_str());
            else {
                ImGui::TextUnformatted(TRF("{} +{}", name_of(t.maps.front()), t.maps.size() - 1).c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    for (const uint32_t m : t.maps) ImGui::TextUnformatted(name_of(m).c_str());
                    ImGui::EndTooltip();
                }
            }
        }
        ImGui::EndTable();
    }

    // ---- counters on the game screen and the right-click menu ---------------------------------------

    static constexpr ImU32 kPinnedColor = IM_COL32(120, 200, 255, 255);

    bool IsPinned(const std::string& who, const std::string& name, uint32_t map) const
    {
        const auto it = settings_.pins.find(who);
        return it != settings_.pins.end() && std::ranges::any_of(it->second, [&](const bc::Pin& p) { return bc::SamePin(p, name, map); });
    }

    void TogglePin(const std::string& who, const std::string& name, uint32_t map)
    {
        auto& pins = settings_.pins[who];
        if (std::erase_if(pins, [&](const bc::Pin& p) { return bc::SamePin(p, name, map); }) == 0) pins.push_back({name, map});
        if (pins.empty()) settings_.pins.erase(who);
        RequestSave();
    }

    // The right-click menu of a counter (list row or counter on screen). `travel_map`: the map whose
    // nearest outpost the travel entry goes to.
    void CounterMenu(const std::string& who, const std::string& name, const std::string& shown, uint32_t map, uint32_t travel_map)
    {
        ImGui::TextDisabled("%s", shown.c_str());
        if (map) ImGui::TextDisabled("%s", LocationOf(map).map_name.c_str());
        ImGui::Separator();
        const bool pinned = IsPinned(who, name, map);
        if (ImGui::MenuItem(pinned ? TR("Hide from screen") : TR("Show on screen"))) TogglePin(who, name, map);
        if (ImGui::BeginMenu(TR("Reset counter"))) {
            const auto it = settings_.characters.find(who);
            const int count = it != settings_.characters.end() ? bc::Count(it->second, name, map) : 0;
            if (ImGui::MenuItem(TRF("Set {} kills to 0", count).c_str(), nullptr, false, count > 0) && it != settings_.characters.end()) {
                if (bc::Reset(it->second, name, map)) RequestSave();
            }
            ImGui::EndMenu();
        }
        uint32_t outpost = 0;
        float x = 0, y = 0;
        if (travel_map && travel_api::OutpostFor(travel_map, &outpost, &x, &y)) {
            if (ImGui::MenuItem(TRF("Travel to {}", game_text::MapName(outpost)).c_str())) travel_api::TravelToMap(travel_map);
        }
        else {
            ImGui::MenuItem(TR("No unlocked outpost nearby"), nullptr, false, false);
        }
    }

    // The pinned counters of the character you play, each a small window on the game screen: drag it
    // to move it, right-click for the menu.
    void DrawPins()
    {
        if (settings_.pins.empty() || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        // Every pinned counter is shown, also one pinned from another character's list in the window
        // (it shows that character's kills), so a pin never silently stays hidden.
        const auto all_pins = settings_.pins;  // a copy: the menu may remove a pin
        const auto* vp = ImGui::GetMainViewport();
        size_t i = 0;
        for (const auto& [who, pins] : all_pins) {
        static const std::vector<bc::Kill> kNone;
        const auto cit = settings_.characters.find(who);
        const auto& kills = cit != settings_.characters.end() ? cit->second : kNone;
        for (const auto& pin : pins) {
            ++i;
            std::string shown = pin.name;
            for (const auto& k : kills) {
                if (k.name == pin.name && !k.local.empty()) shown = k.local;
            }
            ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - 300.0f, vp->Pos.y + 280.0f + 64.0f * static_cast<float>(i)), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowBgAlpha(0.35f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 4));
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoCollapse |
                                           ImGuiWindowFlags_NoScrollbar;
            if (ImGui::Begin(std::format("BossCounterPin##{}|{}@{}", who, pin.name, pin.map).c_str(), nullptr, flags)) {
                sdk::OutlinedText(sdk::Host().font_regular, 15.0f, ui::color::TextSecondary, shown.c_str());
                if (pin.map) sdk::OutlinedText(sdk::Host().font_regular, 13.0f, ui::color::TextSecondary, LocationOf(pin.map).map_name.c_str());
                sdk::OutlinedText(sdk::Host().font_bold, settings_.pin_size, ui::color::Text, std::to_string(bc::Count(kills, pin.name, pin.map)).c_str());
                if (ImGui::BeginPopupContextWindow("##bc_pin_menu")) {
                    CounterMenu(who, pin.name, shown, pin.map, pin.map ? pin.map : bc::LastMap(kills, pin.name));
                    ImGui::EndPopup();
                }
            }
            ImGui::End();
            ImGui::PopStyleVar();
        }
        }
    }

    Clock::time_point next_scan_{};
    std::unordered_map<uint32_t, Tracked> tracked_;
    uint32_t tracked_map_ = 0;
    uint32_t tracked_time_ = 0;

    std::string selected_;
    std::string search_;
    std::string delete_who_;
    int filter_campaign_ = -1;
    int filter_region_ = -1;
    uint32_t filter_map_ = 0;
};

}  // namespace boss_counter_impl

sdk::IModule* CreateBossCounter()
{
    return new BossCounter();
}

}  // namespace gwr::core
