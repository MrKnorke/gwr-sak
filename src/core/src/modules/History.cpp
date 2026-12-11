// History: a dated list of everything the character finishes - missions (normal/bonus/Hard Mode),
// vanquishes, dungeons and quests. Stored as GWR-History.json in Documents\Guild Wars, next to
// the Templates folder.
#include "BuiltinModules.h"
#include "HistoryMissionData.h"
#include "game/GameText.h"

#include <gwr/I18n.h>
#include <gwr/Json.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <imgui.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <format>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace history_impl {

enum Kind : uint32_t { kMission, kBonus, kHardMode, kVanquish, kDungeon, kQuest, kKindCount };

struct HistoryEntry {
    uint32_t time = 0;  // unix seconds
    uint32_t kind = kMission;
    uint32_t map_id = 0;
    std::string name;       // quest name; empty = use the map name
    std::string character;
};

struct HistoryFile {
    std::vector<HistoryEntry> entries;
    std::vector<std::string> quests_backfilled;  // characters whose main-quest predecessors were imported
    std::vector<std::string> backfilled;  // characters whose finished missions were imported
};

struct HistorySettings {
    int filter = -1;  // -1 = all, else Kind
};

std::filesystem::path HistoryPath()
{
    PWSTR docs = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) path = std::filesystem::path(docs) / L"Guild Wars";
    CoTaskMemFree(docs);
    return path / L"GWR-History.json";
}

bool BitAt(const GW::Array<uint32_t>& a, uint32_t index)
{
    const uint32_t word = index / 32;
    return word < a.size() && (a[word] >> (index % 32) & 1u);
}

const char* KindLabel(uint32_t kind)
{
    switch (kind) {
        case kMission: return TR("Mission");
        case kBonus: return TR("Mission bonus");
        case kHardMode: return TR("Hard Mode clear");
        case kVanquish: return TR("Vanquish");
        case kDungeon: return TR("Dungeon");
        default: return TR("Quest");
    }
}

class History final : public sdk::ModuleBase<HistorySettings> {
public:
    History() : ModuleBase("history") {}

    void __cdecl Initialize() override
    {
        Load();
        using namespace GW::Packet::StoC;
        GW::StoC::RegisterPostPacketCallback<VanquishComplete>(&hook_, [this](GW::HookStatus*, const VanquishComplete* p) {
            Add(kVanquish, p->map_id, {});
        });
        GW::StoC::RegisterPostPacketCallback<DungeonReward>(&hook_, [this](GW::HookStatus*, const DungeonReward*) {
            Add(kDungeon, static_cast<uint32_t>(GW::Map::GetMapID()), {});
        });
    }

    void __cdecl Terminate() override
    {
        GW::StoC::RemoveCallbacks(&hook_);
        if (dirty_) Save();
    }

    void __cdecl Update(float dt) override
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            if (dirty_) Save();
            baseline_ = false;  // re-read after every load, the world arrays change
            return;
        }
        poll_ -= dt;
        if (poll_ > 0) return;
        poll_ = 1.0f;
        const auto* world = GW::GetWorldContext();
        const auto* ch = GW::GetCharContext();
        if (!world || !ch || !ch->player_name[0]) return;
        const std::string name = text::Narrow(ch->player_name);
        if (character_ != name) {
            character_ = name;
            highlight_dirty_ = true;
            quests_.clear();
            baseline_ = false;
        }
        PollMissions(*world);
        PollQuests();
        if (highlight_dirty_) ComputeHighlights();
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(520 * sdk::Scale(), 360 * sdk::Scale()), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("History##gwr"), visible)) {
            const char* labels[] = {TR("All"), TR("Mission"), TR("Mission bonus"), TR("Hard Mode clear"), TR("Vanquish"), TR("Dungeon"), TR("Quest")};
            ImGui::SetNextItemWidth(180 * sdk::Scale());
            int idx = settings_.filter + 1;
            if (ImGui::Combo("##filter", &idx, labels, static_cast<int>(std::size(labels)))) {
                settings_.filter = idx - 1;
                RequestSave();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%zu", entries_.size());
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Success), "%s", TR("Green: furthest mission and quest per campaign"));
            if (ImGui::BeginTable("##history", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(TR("Date"), ImGuiTableColumnFlags_WidthFixed, 130 * sdk::Scale());
                ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 110 * sdk::Scale());
                ImGui::TableSetupColumn(TR("Name"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(TR("Character"), ImGuiTableColumnFlags_WidthFixed, 120 * sdk::Scale());
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();
                for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
                    if (settings_.filter >= 0 && it->kind != static_cast<uint32_t>(settings_.filter)) continue;
                    ImGui::TableNextRow();
                    const bool latest = it->character == character_ &&
                                        ((it->kind == kMission && highlight_missions_.contains(it->map_id)) ||
                                         (it->kind == kQuest && highlight_quests_.contains(it->name)));
                    if (latest) ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Success);
                    ImGui::TableNextColumn();
                    const auto tt = static_cast<std::time_t>(it->time);
                    std::tm t{};
                    localtime_s(&t, &tt);
                    if (it->time == 0) ImGui::TextDisabled("%s", TR("unknown"));
                    else ImGui::Text("%04d-%02d-%02d %02d:%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(KindLabel(it->kind));
                    ImGui::TableNextColumn();
                    if (!it->name.empty()) ImGui::TextUnformatted(it->name.c_str());
                    else {
                        const auto& map = game_text::MapName(it->map_id);
                        ImGui::TextUnformatted(map.empty() ? "..." : map.c_str());
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(it->character.c_str());
                    if (latest) ImGui::PopStyleColor();
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        ImGui::TextWrapped(TR("Completed missions, Hard Mode clears, vanquishes, dungeons and quests are listed with their date. Saved to: %s"),
                           HistoryPath().string().c_str());
        if (ImGui::Button(TR("Clear history"))) ImGui::OpenPopup("clear_history?");
        if (ImGui::BeginPopup("clear_history?")) {
            ImGui::TextUnformatted(TR("Delete the whole history?"));
            if (ImGui::Button(TR("Delete"))) {
                entries_.clear();
                Save();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

private:
    void Add(uint32_t kind, uint32_t map_id, std::string name)
    {
        const auto now = static_cast<uint32_t>(std::time(nullptr));
        // The same event can arrive twice (packet and world state); keep one.
        for (auto it = entries_.rbegin(); it != entries_.rend() && now - it->time < 120; ++it) {
            if (it->kind == kind && it->map_id == map_id && it->name == name && it->character == character_) return;
        }
        entries_.push_back({now, kind, map_id, std::move(name), character_});
        dirty_ = true;
        highlight_dirty_ = true;
    }

    void PollMissions(const GW::WorldContext& w)
    {
        Snapshot now;
        for (uint32_t map = 1; map < 1024; ++map) {
            const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map));
            if (!info) continue;
            if (info->type == GW::RegionType::ExplorableZone) {
                if (info->GetIsOnWorldMap() && BitAt(w.vanquished_areas, map)) now.vanq.push_back(map);
                continue;
            }
            if (info->type == GW::RegionType::Dungeon) {
                if (BitAt(w.missions_completed, map)) now.dungeon.push_back(map);
                continue;
            }
            if (info->type != GW::RegionType::CooperativeMission && info->type != GW::RegionType::MissionOutpost) continue;
            if (BitAt(w.missions_completed, map)) now.done.push_back(map);
            if (BitAt(w.missions_bonus, map)) now.bonus.push_back(map);
            if (BitAt(w.missions_completed_hm, map)) now.hm.push_back(map);
        }
        if (baseline_) {
            for (auto m : now.vanq) if (!std::ranges::contains(last_.vanq, m)) Add(kVanquish, m, {});
            for (auto m : now.dungeon) if (!std::ranges::contains(last_.dungeon, m)) Add(kDungeon, m, {});
            for (auto m : now.done) if (!std::ranges::contains(last_.done, m)) Add(kMission, m, {});
            for (auto m : now.bonus) if (!std::ranges::contains(last_.bonus, m)) Add(kBonus, m, {});
            for (auto m : now.hm) if (!std::ranges::contains(last_.hm, m)) Add(kHardMode, m, {});
        }
        // First time we see this character: import everything the save already marks as finished.
        // The game stores no dates, so these entries have time 0 and show as "unknown".
        if (!baseline_ && !std::ranges::contains(backfilled_, character_)) {
            const auto raw = [&](Kind k, const std::vector<uint32_t>& maps) {
                for (auto m : maps) entries_.push_back({0, k, m, {}, character_});
            };
            raw(kMission, now.done);
            raw(kBonus, now.bonus);
            raw(kHardMode, now.hm);
            raw(kVanquish, now.vanq);
            raw(kDungeon, now.dungeon);
            backfilled_.push_back(character_);
            std::ranges::stable_sort(entries_, {}, &HistoryEntry::time);
            dirty_ = true;
            highlight_dirty_ = true;
        }
        last_ = std::move(now);
        baseline_ = true;
        BackfillQuests();
    }

    struct CsvRow {
        std::string campaign, kind, de, en;
        int step = 0;
        bool use = false;
    };

    static const std::vector<CsvRow>& Csv()
    {
        static const std::vector<CsvRow> rows = [] {
            std::vector<CsvRow> out;
            std::string_view text = kMissionQuestCsv;
            bool header = true;
            while (!text.empty()) {
                const auto nl = text.find('\n');
                const std::string line(text.substr(0, nl));
                text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
                if (header) { header = false; continue; }
                std::vector<std::string> f;
                size_t from = 0;
                for (;;) {
                    const auto semi = line.find(';', from);
                    f.push_back(line.substr(from, semi == std::string::npos ? semi : semi - from));
                    if (semi == std::string::npos) break;
                    from = semi + 1;
                }
                if (f.size() < 6) continue;
                out.push_back({f[0], f[1], f[3], f[4], std::atoi(f[2].c_str()), f[5] == "1"});
            }
            return out;
        }();
        return rows;
    }

    // Main quests lead up to the next mission, so every quest before a finished mission is done.
    // The game keeps no list of finished quests; this derives them from the mission table
    // (assets/history/mission_quests.csv). Needs the English map names, which decode asynchronously.
    // Marks the furthest finished mission and main quest per campaign (progress order from the CSV).
    void ComputeHighlights()
    {
        const auto ids_by_name = MissionNameTable();
        const auto& csv = Csv();
        std::map<uint32_t, std::pair<std::string, int>> mission_of;  // map id -> campaign, step
        bool all_found = true;
        for (const auto& row : csv) {
            if (row.kind != "mission") continue;
            const auto it = ids_by_name.find(row.en);
            if (it == ids_by_name.end()) { all_found = false; continue; }
            for (auto id : it->second) mission_of[id] = {row.campaign, row.step};
        }
        std::map<std::string, std::pair<int, int>> quest_of;  // name -> step, csv index
        std::map<std::string, std::string> quest_campaign;
        int idx = 0;
        for (const auto& row : csv) {
            ++idx;
            if (row.kind != "quest" || !row.use) continue;
            quest_of[row.de] = {row.step, idx};
            quest_campaign[row.de] = row.campaign;
        }
        std::map<std::string, std::pair<int, uint32_t>> best_m;
        std::map<std::string, std::pair<std::pair<int, int>, std::string>> best_q;
        for (const auto& e : entries_) {
            if (e.character != character_) continue;
            if (e.kind == kMission) {
                const auto m = mission_of.find(e.map_id);
                if (m == mission_of.end()) continue;
                auto& b = best_m[m->second.first];
                if (m->second.second >= b.first) b = {m->second.second, e.map_id};
            } else if (e.kind == kQuest) {
                const auto q = quest_of.find(e.name);
                if (q == quest_of.end()) continue;
                auto& b = best_q[quest_campaign[e.name]];
                if (b.second.empty() || q->second > b.first) b = {q->second, e.name};
            }
        }
        highlight_missions_.clear();
        highlight_quests_.clear();
        for (const auto& [_, b] : best_m) highlight_missions_.insert(b.second);
        for (const auto& [_, b] : best_q) highlight_quests_.insert(b.second);
        if (all_found || ++highlight_tries_ >= 15) {
            highlight_dirty_ = false;
            highlight_tries_ = 0;
        }
    }

    static std::map<std::string, std::vector<uint32_t>> MissionNameTable()
    {
        std::map<std::string, std::vector<uint32_t>> ids_by_name;
        for (uint32_t map = 1; map < 1024; ++map) {
            const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map));
            if (!info || (info->type != GW::RegionType::CooperativeMission && info->type != GW::RegionType::MissionOutpost)) continue;
            const auto& name = game_text::MapName(map, game_text::kEnglish);
            if (!name.empty()) ids_by_name[name].push_back(map);
        }
        return ids_by_name;
    }

    void BackfillQuests()
    {
        if (std::ranges::contains(quests_backfilled_, character_)) return;
        const auto ids_by_name = MissionNameTable();
        const auto& csv = Csv();
        bool all_found = true;
        for (const auto& row : csv) {
            if (row.kind == "mission" && !ids_by_name.contains(row.en)) all_found = false;
        }
        if (!all_found && ++backfill_tries_ < 15) return;  // names still decoding; retry next poll

        std::map<std::string, int> done_step;  // campaign -> highest finished mission step
        std::map<std::pair<std::string, int>, uint32_t> step_map;  // campaign+step -> a map of that step
        for (const auto& row : csv) {
            if (row.kind != "mission") continue;
            const auto it = ids_by_name.find(row.en);
            if (it == ids_by_name.end()) continue;
            step_map.emplace(std::pair{row.campaign, row.step}, it->second.front());
            for (auto id : it->second) {
                if (std::ranges::contains(last_.done, id)) done_step[row.campaign] = std::max(done_step[row.campaign], row.step);
            }
        }
        for (const auto& row : csv) {
            if (row.kind != "quest" || !row.use) continue;
            const auto d = done_step.find(row.campaign);
            if (d == done_step.end() || row.step > d->second) continue;
            if (std::ranges::any_of(entries_, [&](const HistoryEntry& e) { return e.kind == kQuest && e.name == row.de && e.character == character_; })) continue;
            const auto m = step_map.find({row.campaign, row.step});
            entries_.push_back({0, kQuest, m == step_map.end() ? 0 : m->second, row.de, character_});
        }
        quests_backfilled_.push_back(character_);
        highlight_dirty_ = true;
        backfill_tries_ = 0;
        std::ranges::stable_sort(entries_, {}, &HistoryEntry::time);
        dirty_ = true;
    }

    void PollQuests()
    {
        const auto* log = GW::QuestMgr::GetQuestLog();
        if (!log || !log->valid()) return;
        std::map<uint32_t, QuestState> now;
        for (size_t i = 0; i < log->size(); ++i) {
            GW::Quest q = (*log)[i];
            auto& st = now[static_cast<uint32_t>(q.quest_id)];
            const auto prev = quests_.find(static_cast<uint32_t>(q.quest_id));
            if (prev != quests_.end()) st = prev->second;
            st.map = static_cast<uint32_t>(q.map_from);
            if (q.IsCompleted()) st.completed = true;
            if (st.name.empty() && q.name) st.name = game_text::Decode(q.name);
        }
        // A quest that was ready for hand-in and has left the log was turned in (not abandoned).
        if (log->size() > 0) {
            for (const auto& [id, st] : quests_) {
                if (st.completed && !now.contains(id)) Add(kQuest, st.map, st.name.empty() ? std::format("#{}", id) : st.name);
            }
            quests_ = std::move(now);
        }
    }

    void Load()
    {
        HistoryFile f;
        if (json::ReadFile(HistoryPath(), f)) {
            entries_ = std::move(f.entries);
            backfilled_ = std::move(f.backfilled);
            quests_backfilled_ = std::move(f.quests_backfilled);
        }
        std::ranges::stable_sort(entries_, {}, &HistoryEntry::time);
    }

    void Save()
    {
        dirty_ = false;
        std::error_code ec;
        std::filesystem::create_directories(HistoryPath().parent_path(), ec);
        json::WriteFile(HistoryPath(), HistoryFile{entries_, quests_backfilled_, backfilled_});
    }

    struct Snapshot {
        std::vector<uint32_t> done, bonus, hm, vanq, dungeon;
    };
    struct QuestState {
        bool completed = false;
        uint32_t map = 0;
        std::string name;
    };

    GW::HookEntry hook_;
    std::vector<HistoryEntry> entries_;
    std::vector<std::string> backfilled_;
    std::vector<std::string> quests_backfilled_;
    int backfill_tries_ = 0;
    int highlight_tries_ = 0;
    bool highlight_dirty_ = true;
    std::set<uint32_t> highlight_missions_;
    std::set<std::string> highlight_quests_;
    std::map<uint32_t, QuestState> quests_;
    Snapshot last_;
    std::string character_;
    bool baseline_ = false;
    bool dirty_ = false;
    float poll_ = 0;
};

}

sdk::IModule* CreateHistory()
{
    return new History();
}

}
