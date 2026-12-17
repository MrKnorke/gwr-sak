// The history tab of easyQuest: a dated list of everything the character finishes - missions
// (normal/bonus/Hard Mode), vanquishes, dungeons and quests. Stored as GWR-History.json in
// Documents\Guild Wars, next to the Templates folder. (Formerly the separate History module.)
#pragma once

#include "HistoryMissionData.h"
#include "QuestWikiData.h"
#include "game/WikiCache.h"
#include <gwr/ui/Widgets.h>
#include "game/GameText.h"

#include <gwr/I18n.h>
#include <gwr/Json.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/Widget.h>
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
#include <tuple>
#include <vector>

namespace gwr::core {

inline namespace history_impl {

enum Kind : uint32_t { kMission, kBonus, kHardMode, kVanquish, kDungeon, kQuest, kKindCount };

// How an entry got into the history; `time` is when that happened.
//  kDone:   finished while playing on this PC (time = the moment it was finished)
//  kImport: the character's progress read in once, the first time the character was seen
//  kSync:   found on login but missing from the history, i.e. done on another PC or on mobile
enum Source : uint32_t { kDone, kImport, kSync };

struct HistoryEntry {
    uint32_t time = 0;  // unix seconds
    uint32_t kind = kMission;
    uint32_t map_id = 0;
    std::string name;       // quest name; empty = use the map name
    std::string character;
    uint32_t source = kDone;  // missing in old files: those entries were recorded live (or have time 0 = import)
};

struct HistoryFile {
    std::vector<HistoryEntry> entries;
    std::vector<std::string> backfilled;  // characters whose progress was imported once
};

inline std::filesystem::path HistoryPath()
{
    PWSTR docs = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) path = std::filesystem::path(docs) / L"Guild Wars";
    CoTaskMemFree(docs);
    return path / L"GWR-History.json";
}

inline bool BitAt(const GW::Array<uint32_t>& a, uint32_t index)
{
    const uint32_t word = index / 32;
    return word < a.size() && (a[word] >> (index % 32) & 1u);
}

inline const char* SourceLabel(uint32_t source)
{
    switch (source) {
        case kImport: return TR("Imported");
        case kSync: return TR("Diff sync");
        default: return TR("Completed on");
    }
}

// Creation time of a file (the history file is created by the first import), 0 if unknown.
inline uint32_t FileCreationTime(const std::filesystem::path& file)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) return 0;
    const uint64_t ft = (static_cast<uint64_t>(data.ftCreationTime.dwHighDateTime) << 32) | data.ftCreationTime.dwLowDateTime;
    constexpr uint64_t kEpoch = 116444736000000000ull;  // 1970-01-01 in FILETIME units
    return ft > kEpoch ? static_cast<uint32_t>((ft - kEpoch) / 10000000ull) : 0;
}

inline const char* KindLabel(uint32_t kind)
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

class QuestHistory {
public:
    void Initialize()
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

    void Terminate()
    {
        GW::StoC::RemoveCallbacks(&hook_);
        if (dirty_) Save();
    }

    void Update(float dt)
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            if (dirty_) Save();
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
            StartSession();
        }
        PollMissions(*world);
        PollQuests();
        if (highlight_dirty_) ComputeHighlights();
    }

    // The history table; `filter` is -1 for all kinds, else a Kind. Returns whether the filter changed.
    bool DrawTab(int& filter)
    {
        bool changed = false;
        const char* labels[] = {TR("All"), TR("Mission"), TR("Mission bonus"), TR("Hard Mode clear"), TR("Vanquish"), TR("Dungeon"), TR("Quest")};
        ImGui::SetNextItemWidth(180 * sdk::Scale());
        int idx = filter + 1;
        if (ImGui::Combo("##filter", &idx, labels, static_cast<int>(std::size(labels)))) {
            filter = idx - 1;
            changed = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%zu", entries_.size());
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Success), "%s", TR("Green: furthest mission and quest per campaign"));
        if (ImGui::BeginTable("##history", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn(TR("Date"), ImGuiTableColumnFlags_WidthFixed, 215 * sdk::Scale());
            ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 110 * sdk::Scale());
            ImGui::TableSetupColumn(TR("Name"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(TR("Character"), ImGuiTableColumnFlags_WidthFixed, 120 * sdk::Scale());
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
                if (filter >= 0 && it->kind != static_cast<uint32_t>(filter)) continue;
                ImGui::TableNextRow();
                const bool latest = it->character == character_ &&
                                    ((it->kind == kMission && highlight_missions_.contains(it->map_id)) ||
                                     (it->kind == kQuest && highlight_quests_.contains(it->name)));
                if (latest) ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Success);
                ImGui::TableNextColumn();
                const auto tt = static_cast<std::time_t>(it->time);
                std::tm t{};
                localtime_s(&t, &tt);
                const std::string when = it->time == 0 ? std::format("{} {}", SourceLabel(it->source), TR("unknown"))
                                                       : std::format("{} {:04}-{:02}-{:02} {:02}:{:02}", SourceLabel(it->source), t.tm_year + 1900,
                                                                     t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
                const bool picked = has_selected_ && selected_.character == it->character && selected_.kind == it->kind &&
                                    selected_.map_id == it->map_id && selected_.name == it->name;
                ImGui::PushID(&*it);
                if (ImGui::Selectable(when.c_str(), picked, ImGuiSelectableFlags_SpanAllColumns)) {
                    selected_ = *it;
                    has_selected_ = true;
                }
                ImGui::PopID();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Imported: read in once from the character's progress.\nDiff sync: found on login, done on another PC or on mobile.\nCompleted on: finished while playing here."));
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
        return changed;
    }

    // The right column of the tab: what the wiki says about the clicked entry.
    void DrawDetails()
    {
        if (!has_selected_) {
            ImGui::TextDisabled("%s", TR("Click an entry to read its description here."));
            return;
        }
        const auto& e = selected_;
        std::string title = e.name;
        if (title.empty()) title = game_text::MapName(e.map_id);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), "%s", title.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) {
            has_selected_ = false;
            return;
        }
        ImGui::TextDisabled("%s - %s", KindLabel(e.kind), e.character.c_str());
        const std::string page = WikiTitle(e);
        if (page.empty()) {
            ImGui::TextDisabled("%s", TR("Loading the walkthrough from the wiki..."));
            return;
        }
        const auto& lookup = wiki_cache::Shared().Get(page);
        if (lookup.state == wiki_cache::State::Loading) {
            ImGui::TextDisabled("%s", TR("Loading the walkthrough from the wiki..."));
            return;
        }
        ImGui::PushTextWrapPos(0.0f);
        if (lookup.state == wiki_cache::State::Failed || (lookup.page.walkthrough.empty() && lookup.page.infobox.empty() && lookup.page.notes.empty())) {
            ImGui::TextDisabled("%s", lookup.state == wiki_cache::State::Failed ? TR("The walkthrough could not be loaded.")
                                                                               : TR("The wiki page has no walkthrough."));
            ImGui::PopTextWrapPos();
            if (ui::WikiButton()) wiki_cache::Open(page);
            return;
        }
        ImGui::Spacing();
        for (const auto& [k, v] : lookup.page.infobox) ImGui::Text("%s: %s", k.c_str(), v.c_str());
        const float indent = ImGui::GetStyle().IndentSpacing;
        for (const auto& b : lookup.page.walkthrough) {
            using Kind = wiki::TextBlock::Kind;
            if (b.kind == Kind::Heading) {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(b.level <= 3 ? ui::color::Accent : ui::color::TextSecondary), "%s", b.text.c_str());
                continue;
            }
            const float x = indent * static_cast<float>(b.level + (b.kind == Kind::Bullet ? 1 : 0));
            if (x > 0) ImGui::Indent(x);
            if (b.kind == Kind::Bullet) {
                ImGui::Bullet();
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(b.text.c_str());
            if (x > 0) ImGui::Unindent(x);
        }
        for (const auto& n : lookup.page.notes) {
            ImGui::Bullet();
            ImGui::SameLine();
            ImGui::TextUnformatted(n.c_str());
        }
        ImGui::PopTextWrapPos();
        if (ui::WikiButton()) wiki_cache::Open(page);
    }

    void DrawSettings()
    {
        ImGui::TextWrapped(TR("Completed missions, Hard Mode clears, vanquishes, dungeons and quests are listed with their date. Saved to: %s"),
                           HistoryPath().string().c_str());
        ImGui::TextWrapped("%s", TR("A character's progress is read in once. After that, each login only adds what is missing (progress made on another PC or on mobile), and anything finished here is added right away."));
        if (ImGui::Button(TR("Clear history"))) ImGui::OpenPopup("clear_history?");
        if (ImGui::BeginPopup("clear_history?")) {
            ImGui::TextUnformatted(TR("Delete the whole history?"));
            if (ImGui::Button(TR("Delete"))) {
                entries_.clear();
                backfilled_.clear();  // read the progress in again
                if (!character_.empty()) StartSession();
                Save();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

private:
    // English wiki page of an entry: missions, vanquishes and dungeons by their map, quests by their
    // English name (the history stores the game language's name; the mission table maps German ones).
    static std::string WikiTitle(const HistoryEntry& e)
    {
        if (e.kind != kQuest) return game_text::MapName(e.map_id, game_text::kEnglish);
        std::string english = e.name;
        for (const auto& row : Csv()) {
            if (row.kind == "quest" && (row.de == e.name || row.en == e.name)) {
                english = row.en;
                break;
            }
        }
        std::string lower = english;
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const auto& p : quest_wiki_data::kQuestPages) {
            std::string n = p.name;
            std::ranges::transform(n, n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (n == lower) return p.page;
        }
        return english;
    }

    // Polls after a login during which differences to the history count as import/sync rather than
    // as finished here: the world arrays can fill in over the first moments.
    static constexpr int kSyncPolls = 10;

    void StartSession()
    {
        phase_ = std::ranges::contains(backfilled_, character_) ? kSync : kImport;
        sync_polls_ = kSyncPolls;
        quests_pending_ = true;
        quest_source_ = phase_;
    }

    void Add(uint32_t kind, uint32_t map_id, std::string name, uint32_t source = kDone)
    {
        const auto now = static_cast<uint32_t>(std::time(nullptr));
        // No duplicates: the same event arrives twice (packet and world state), a turned-in quest may
        // already be derived from the missions, a vanquish packet repeats on every clear.
        if (std::ranges::any_of(entries_, [&](const HistoryEntry& e) {
                return e.kind == kind && e.character == character_ && (kind == kQuest ? e.name == name : e.map_id == map_id);
            })) return;
        entries_.push_back({now, kind, map_id, std::move(name), character_, source});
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
        // The history itself is the reference: whatever the game marks as finished but the history
        // lacks is added. Right after login that is the first import or a diff sync (progress made on
        // another PC / on mobile); later it was finished here and now. The game stores no dates, so
        // the time is when it was found.
        std::set<std::pair<uint32_t, uint32_t>> known;
        for (const auto& e : entries_) {
            if (e.character == character_ && e.kind != kQuest) known.emplace(e.kind, e.map_id);
        }
        const uint32_t source = phase_;
        bool new_mission = false;
        // Map by map, so a mission synced together with its bonus / Hard Mode clear stays together.
        std::set<uint32_t> maps;
        for (const auto* v : {&now.done, &now.bonus, &now.hm, &now.vanq, &now.dungeon}) maps.insert(v->begin(), v->end());
        for (auto m : maps) {
            const auto diff = [&](Kind k, const std::vector<uint32_t>& set) {
                if (!std::ranges::contains(set, m) || known.contains({k, m})) return;
                Add(k, m, {}, source);
                if (k == kMission) new_mission = true;
            };
            diff(kMission, now.done);
            diff(kBonus, now.bonus);
            diff(kHardMode, now.hm);
            diff(kVanquish, now.vanq);
            diff(kDungeon, now.dungeon);
        }
        if (!std::ranges::contains(backfilled_, character_)) {
            backfilled_.push_back(character_);
            dirty_ = true;
        }
        done_ = std::move(now.done);
        if (new_mission) {
            quests_pending_ = true;
            quest_source_ = source == kDone ? kSync : source;  // derived quests were not seen being finished
        }
        if (quests_pending_) BackfillQuests();
        if (sync_polls_ > 0 && --sync_polls_ == 0) phase_ = kDone;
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
        const auto ids_by_name = MissionNameTable();
        const auto& csv = Csv();
        bool all_found = true;
        for (const auto& row : csv) {
            if (row.kind == "mission" && !ids_by_name.contains(row.en)) all_found = false;
        }
        if (!all_found && ++backfill_tries_ < 15) return;  // names still decoding; retry next poll

        const auto now = static_cast<uint32_t>(std::time(nullptr));
        std::map<std::string, int> done_step;  // campaign -> highest finished mission step
        std::map<std::pair<std::string, int>, uint32_t> step_map;  // campaign+step -> a map of that step
        for (const auto& row : csv) {
            if (row.kind != "mission") continue;
            const auto it = ids_by_name.find(row.en);
            if (it == ids_by_name.end()) continue;
            step_map.emplace(std::pair{row.campaign, row.step}, it->second.front());
            for (auto id : it->second) {
                if (std::ranges::contains(done_, id)) done_step[row.campaign] = std::max(done_step[row.campaign], row.step);
            }
        }
        for (const auto& row : csv) {
            if (row.kind != "quest" || !row.use) continue;
            const auto d = done_step.find(row.campaign);
            if (d == done_step.end() || row.step > d->second) continue;
            if (std::ranges::any_of(entries_, [&](const HistoryEntry& e) { return e.kind == kQuest && e.name == row.de && e.character == character_; })) continue;
            const auto m = step_map.find({row.campaign, row.step});
            entries_.push_back({now, kQuest, m == step_map.end() ? 0 : m->second, row.de, character_, quest_source_});
        }
        quests_pending_ = false;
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
        }
        // Older files stored the first import with time 0; date those by the file's creation.
        const uint32_t created = FileCreationTime(HistoryPath());
        for (auto& e : entries_) {
            if (e.time != 0) continue;
            e.source = kImport;
            e.time = created;
            dirty_ = true;
        }
        std::ranges::stable_sort(entries_, {}, &HistoryEntry::time);
        // Drop duplicates older versions could write (keeps the earliest).
        std::set<std::tuple<std::string, uint32_t, uint32_t, std::string>> seen;
        const auto before = entries_.size();
        std::erase_if(entries_, [&](const HistoryEntry& e) {
            return !seen.emplace(e.character, e.kind, e.kind == kQuest ? 0u : e.map_id, e.kind == kQuest ? e.name : std::string{}).second;
        });
        if (entries_.size() != before) dirty_ = true;
    }

    void Save()
    {
        dirty_ = false;
        std::error_code ec;
        std::filesystem::create_directories(HistoryPath().parent_path(), ec);
        json::WriteFile(HistoryPath(), HistoryFile{entries_, backfilled_});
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
    int backfill_tries_ = 0;
    int highlight_tries_ = 0;
    bool highlight_dirty_ = true;
    std::set<uint32_t> highlight_missions_;
    std::set<std::string> highlight_quests_;
    std::map<uint32_t, QuestState> quests_;
    std::vector<uint32_t> done_;  // finished missions of the current character, last poll
    std::string character_;
    HistoryEntry selected_;
    bool has_selected_ = false;
    uint32_t phase_ = kImport;          // source for differences found now
    int sync_polls_ = 0;
    bool quests_pending_ = false;       // re-derive main quests from finished missions
    uint32_t quest_source_ = kImport;
    bool dirty_ = false;
    float poll_ = 0;
};

}

}
