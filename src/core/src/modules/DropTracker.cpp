// Drop tracker: a log of everything that drops in explorable areas (items and gold), like the Drop Tracker
// of GWToolbox. Each entry keeps the time, map, item name, rarity and quantity; items reserved for other
// players are optional. The window filters by rarity and name, sums up the drops per item and exports the
// log as text.
#include "BuiltinModules.h"
#include "game/GameText.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <format>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace drop_tracker_impl {

using Clock = std::chrono::steady_clock;

enum Rarity : int { kWhite, kBlue, kPurple, kGold, kGreen, kRarities };

struct Drop {
    int64_t time = 0;       // unix time
    uint32_t map = 0;
    std::string name;       // in the game's language
    int rarity = kWhite;
    int quantity = 1;
    bool mine = true;       // false: reserved for another player
};

struct DropTrackerSettings {
    std::vector<Drop> log;
    bool record_others = false;  // also log items reserved for other players
    bool toast = false;          // short message for gold and green drops
    int max_entries = 2000;
    bool show_white = true, show_blue = true, show_purple = true, show_gold = true, show_green = true;
    bool summary = false;        // window: one line per item instead of one per drop
};

int RarityOf(const GW::Item& item)
{
    if ((item.interaction & 0x10) != 0) return kGreen;
    if ((item.interaction & 0x400000) != 0) return kPurple;
    if ((item.interaction & 0x20000) != 0) return kGold;
    if (item.single_item_name && item.single_item_name[0] == 0xA3F) return kBlue;
    return kWhite;
}

ImU32 RarityColor(int rarity)
{
    switch (rarity) {
    case kBlue: return IM_COL32(100, 170, 255, 255);
    case kPurple: return IM_COL32(190, 120, 255, 255);
    case kGold: return IM_COL32(255, 200, 40, 255);
    case kGreen: return IM_COL32(60, 220, 90, 255);
    default: return IM_COL32(235, 235, 235, 255);
    }
}

const char* RarityName(int rarity)
{
    switch (rarity) {
    case kBlue: return TR("Blue");
    case kPurple: return TR("Purple");
    case kGold: return TR("Gold");
    case kGreen: return TR("Green");
    default: return TR("White");
    }
}

std::string TimeText(int64_t t, bool with_date)
{
    const auto tt = static_cast<std::time_t>(t);
    std::tm tm{};
    if (t <= 0 || localtime_s(&tm, &tt) != 0) return "-";
    char buf[32];
    std::strftime(buf, sizeof(buf), with_date ? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S", &tm);
    return buf;
}

std::string Lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

class DropTracker final : public sdk::ModuleBase<DropTrackerSettings> {
public:
    DropTracker() : ModuleBase("drop_tracker") {}

    void __cdecl Update(float) override
    {
        const auto now = Clock::now();
        if (now < next_scan_) return;
        next_scan_ = now + std::chrono::milliseconds(200);
        Scan();
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Drop Tracker##gwr"), visible)) DrawContent();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Also record items reserved for other players"), &settings_.record_others)) RequestSave();
        if (ImGui::Checkbox(TR("Show a message for gold and green drops"), &settings_.toast)) RequestSave();
        ImGui::SetNextItemWidth(160.0f * sdk::Scale());
        if (ImGui::InputInt(TR("Entries kept"), &settings_.max_entries, 100, 500)) {
            settings_.max_entries = std::clamp(settings_.max_entries, 100, 20000);
            Trim();
            RequestSave();
        }
        ImGui::TextDisabled("%s", TRF("{} drops recorded.", settings_.log.size()).c_str());
    }

private:
    void Trim()
    {
        const auto max = static_cast<size_t>(std::max(settings_.max_entries, 100));
        if (settings_.log.size() > max) merge_.clear();
        if (settings_.log.size() > max) settings_.log.erase(settings_.log.begin(), settings_.log.end() - static_cast<std::ptrdiff_t>(max));
    }

    // Watches the item agents on the ground; every new one that appears after the area was entered is a drop.
    void Scan()
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable || !GW::Map::GetIsMapLoaded()) {
            seen_.clear();
            merge_.clear();
            baseline_ = true;
            map_ = 0;
            return;
        }
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        const uint32_t time = GW::Map::GetInstanceTime();
        if (map != map_ || time < time_) {  // new instance: agent ids start over
            seen_.clear();
            merge_.clear();
            baseline_ = true;
        }
        map_ = map;
        time_ = time;

        const GW::AgentArray* agents = GW::Agents::GetAgentArray();
        if (!agents) return;
        const uint32_t me = GW::Agents::GetControlledCharacterId();
        bool added = false;
        for (const GW::Agent* a : *agents) {
            const GW::AgentItem* ai = a ? a->GetAsAgentItem() : nullptr;
            if (!ai || seen_.contains(ai->agent_id)) continue;
            const GW::Item* item = GW::Items::GetItemById(ai->item_id);
            if (!item) continue;
            const auto type = static_cast<GW::Constants::ItemType>(item->type);
            if (type == GW::Constants::ItemType::Bundle || type == GW::Constants::ItemType::Quest_Item) {  // held items, quest items
                seen_.insert(ai->agent_id);
                continue;
            }
            if (baseline_) {  // lying there when we arrived
                seen_.insert(ai->agent_id);
                continue;
            }
            const bool mine = !ai->owner || ai->owner == me;
            if (!mine && !settings_.record_others) {
                seen_.insert(ai->agent_id);
                continue;
            }
            const wchar_t* enc = item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
            if (!enc || !*enc) {
                seen_.insert(ai->agent_id);
                continue;
            }
            const std::string& name = game_text::Decode(enc);
            if (name.empty()) continue;  // still being decoded: next scan
            seen_.insert(ai->agent_id);

            Drop d;
            d.time = static_cast<int64_t>(std::time(nullptr));
            d.map = map;
            d.name = name;
            d.rarity = RarityOf(*item);
            d.quantity = std::max<int>(1, item->quantity);
            d.mine = mine;
            if (settings_.toast && mine && (d.rarity == kGreen || item->model_id == 0)) {
                sdk::Toast(sdk::LogLevel::Info, d.name);
            }
            // Identical items (and gold) of this visit add up in one entry.
            const std::string key = std::format("{}|{}", d.name, d.mine);
            const auto it = merge_.find(key);
            if (it != merge_.end() && it->second < settings_.log.size() && settings_.log[it->second].name == d.name &&
                settings_.log[it->second].map == d.map) {
                Drop& old = settings_.log[it->second];
                old.quantity += d.quantity;
                old.time = d.time;
            } else {
                merge_[key] = settings_.log.size();
                settings_.log.push_back(std::move(d));
            }
            added = true;
        }
        baseline_ = false;
        if (added) {
            Trim();
            RequestSave();
        }
    }

    bool Visible(const Drop& d, const std::string& needle) const
    {
        const bool by_rarity[kRarities] = {settings_.show_white, settings_.show_blue, settings_.show_purple, settings_.show_gold, settings_.show_green};
        if (d.rarity < 0 || d.rarity >= kRarities || !by_rarity[d.rarity]) return false;
        if (here_only_ && d.map != static_cast<uint32_t>(GW::Map::GetMapID())) return false;
        return needle.empty() || Lower(d.name).find(needle) != std::string::npos;
    }

    void DrawContent()
    {
        bool changed = false;
        const struct {
            bool* flag;
            int rarity;
        } filters[] = {{&settings_.show_white, kWhite}, {&settings_.show_blue, kBlue}, {&settings_.show_purple, kPurple},
                       {&settings_.show_gold, kGold}, {&settings_.show_green, kGreen}};
        for (const auto& f : filters) {
            ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(f.rarity));
            changed |= ImGui::Checkbox(std::format("{}##dt_r{}", RarityName(f.rarity), f.rarity).c_str(), f.flag);
            ImGui::PopStyleColor();
            ImGui::SameLine();
        }
        ImGui::Checkbox(TR("This map only"), &here_only_);
        if (changed) RequestSave();

        ImGui::SetNextItemWidth(-260.0f * sdk::Scale());
        ImGui::InputTextWithHint("##dt_search", TR("Search item"), &search_);
        ImGui::SameLine();
        if (ImGui::Checkbox(TR("Summary"), &settings_.summary)) RequestSave();
        ImGui::SameLine();
        if (ImGui::Button(TR("Copy"))) ImGui::SetClipboardText(Export().c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Copies the shown drops to the clipboard as text"));
        ImGui::SameLine();
        if (ImGui::Button(TR("Clear"))) ImGui::OpenPopup(TR("Clear drop log?##dt_confirm"));
        if (ImGui::BeginPopupModal(TR("Clear drop log?##dt_confirm"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TRF("All {} recorded drops will be deleted.", settings_.log.size()).c_str());
            if (ImGui::Button(TR("Delete"))) {
                settings_.log.clear();
                merge_.clear();
                RequestSave();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        const std::string needle = Lower(search_);
        std::vector<const Drop*> shown;
        for (const auto& d : settings_.log) {
            if (Visible(d, needle)) shown.push_back(&d);
        }
        int items = 0;
        for (const auto* d : shown) items += d->quantity;
        ImGui::TextDisabled("%s", TRF("{} drops, {} items", shown.size(), items).c_str());

        if (settings_.summary) DrawSummary(shown);
        else DrawLog(shown);
    }

    void DrawLog(const std::vector<const Drop*>& shown)
    {
        if (!ImGui::BeginTable("##dt_log", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Time"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(TR("Item"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Qty"), ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn(TR("Rarity"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(TR("Where"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(shown.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const Drop& d = *shown[shown.size() - 1 - static_cast<size_t>(row)];  // newest first
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(TimeText(d.time, true).c_str());
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(d.rarity));
                ImGui::TextUnformatted(d.name.c_str());
                ImGui::PopStyleColor();
                if (!d.mine) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", TR("(other player)"));
                }
                ImGui::TableNextColumn();
                ImGui::Text("%d", d.quantity);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(RarityName(d.rarity));
                ImGui::TableNextColumn();
                const auto& map_name = game_text::MapName(d.map);
                ImGui::TextUnformatted(map_name.empty() ? std::format("Map {}", d.map).c_str() : map_name.c_str());
            }
        }
        ImGui::EndTable();
    }

    void DrawSummary(const std::vector<const Drop*>& shown)
    {
        struct Sum {
            int drops = 0;
            int quantity = 0;
            int rarity = kWhite;
        };
        std::map<std::string, Sum> sums;
        for (const auto* d : shown) {
            Sum& s = sums[d->name];
            ++s.drops;
            s.quantity += d->quantity;
            s.rarity = d->rarity;
        }
        std::vector<std::pair<const std::string*, const Sum*>> rows;
        for (const auto& [name, s] : sums) rows.emplace_back(&name, &s);
        std::ranges::sort(rows, [](const auto& a, const auto& b) {
            if (a.second->rarity != b.second->rarity) return a.second->rarity > b.second->rarity;
            if (a.second->quantity != b.second->quantity) return a.second->quantity > b.second->quantity;
            return *a.first < *b.first;
        });
        if (!ImGui::BeginTable("##dt_sum", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Item"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Drops"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn(TR("Qty"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableHeadersRow();
        for (const auto& [name, s] : rows) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(s->rarity));
            ImGui::TextUnformatted(name->c_str());
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            ImGui::Text("%d", s->drops);
            ImGui::TableNextColumn();
            ImGui::Text("%d", s->quantity);
        }
        ImGui::EndTable();
    }

    // The drops that pass the filters, oldest first, one line each.
    std::string Export() const
    {
        const std::string needle = Lower(search_);
        std::string out;
        for (const auto& d : settings_.log) {
            if (!Visible(d, needle)) continue;
            const auto& map_name = game_text::MapName(d.map);
            out += std::format("{}\t{}x {}\t{}\t{}\n", TimeText(d.time, true), d.quantity, d.name, RarityName(d.rarity), map_name);
        }
        return out;
    }

    Clock::time_point next_scan_{};
    std::unordered_set<uint32_t> seen_;
    std::map<std::string, size_t> merge_;  // item -> log index of this visit's entry
    bool baseline_ = true;
    uint32_t map_ = 0;
    uint32_t time_ = 0;

    std::string search_;
    bool here_only_ = false;
};

}  // namespace drop_tracker_impl

sdk::IModule* CreateDropTracker()
{
    return new DropTracker();
}

}  // namespace gwr::core
