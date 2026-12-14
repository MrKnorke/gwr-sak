// Pre-Searing item collector: remembers every item the character has had in its bags, equipment or Xunlai
// storage in pre-Searing Ascalon - with its rarity, the best percentage of every upgrade line on it (runes,
// inscriptions, weapon upgrades) and the best weapon damage ever seen. Data per character, read from the
// game's own item descriptions (English), so no item tables are needed.
#include "BuiltinModules.h"
#include "ItemCollectorLogic.h"
#include "game/GameText.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PlayerMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace item_collector_impl {

namespace ic = gwr::item_collector;
using Bag = GW::Constants::Bag;
using Clock = std::chrono::steady_clock;

struct ItemCollectorSettings {
    std::map<std::string, std::vector<ic::Entry>> characters;
    bool only_pre_searing = true;  // record only while the character is in pre-Searing Ascalon
};

ic::Rarity RarityOf(const GW::Item* item)
{
    if ((item->interaction & 0x10) != 0) return ic::kGreen;
    if ((item->interaction & 0x400000) != 0) return ic::kPurple;
    if ((item->interaction & 0x20000) != 0) return ic::kGold;
    if (item->single_item_name && item->single_item_name[0] == 0xA3F) return ic::kBlue;
    return ic::kWhite;
}

ImU32 RarityColor(int r)
{
    switch (r) {
        case ic::kBlue: return IM_COL32(153, 238, 255, 255);
        case ic::kPurple: return IM_COL32(187, 137, 237, 255);
        case ic::kGold: return IM_COL32(255, 204, 86, 255);
        case ic::kGreen: return IM_COL32(25, 200, 25, 255);
        default: return IM_COL32(235, 235, 235, 255);
    }
}

const char* RarityLabel(int r)
{
    switch (r) {
        case ic::kBlue: return TR("Blue");
        case ic::kPurple: return TR("Purple");
        case ic::kGold: return TR("Gold");
        case ic::kGreen: return TR("Green");
        default: return TR("White");
    }
}

bool Ready(const std::string& s)
{
    return !s.empty() && s != " ";
}

class ItemCollector final : public sdk::ModuleBase<ItemCollectorSettings> {
public:
    ItemCollector() : ModuleBase("item_collector") {}

    void __cdecl Update(float) override
    {
        const auto now = Clock::now();
        if (now < next_scan_) return;
        next_scan_ = now + std::chrono::seconds(2);
        Scan();
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(520, 420), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Pre-Searing Collector##gwr"), visible)) DrawContent();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Record only in pre-Searing Ascalon"), &settings_.only_pre_searing)) RequestSave();
        size_t items = 0;
        for (const auto& [name, list] : settings_.characters) items += list.size();
        ImGui::TextWrapped(TR("%zu characters, %zu kinds of items recorded."), settings_.characters.size(), items);
    }

private:
    static std::string Me()
    {
        const wchar_t* me = GW::PlayerMgr::GetPlayerName();
        return me && *me ? text::Narrow(me) : std::string();
    }

    static bool InPreSearing()
    {
        const auto* info = GW::Map::GetMapInfo(GW::Map::GetMapID());
        return info && info->region == GW::Region_Presearing;
    }

    void Scan()
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading || !GW::Map::GetIsMapLoaded()) return;
        const std::string who = Me();
        GW::Bag** bags = GW::Items::GetBagArray();
        if (who.empty() || !bags) return;
        if (settings_.only_pre_searing && !InPreSearing()) return;
        if (who != seen_for_) {
            seen_ids_.clear();
            seen_for_ = who;
        }

        auto& entries = settings_.characters[who];
        bool changed = false;
        const auto now = static_cast<int64_t>(std::time(nullptr));
        auto scan_bags = [&](size_t from, size_t to) {
            for (size_t b = from; b <= to; ++b) {
                if (!bags[b] || !bags[b]->items.valid()) continue;
                for (const GW::Item* item : bags[b]->items) {
                    if (item) changed |= Record(entries, item, now);
                }
            }
        };
        scan_bags(static_cast<size_t>(Bag::Backpack), static_cast<size_t>(Bag::Equipment_Pack));
        scan_bags(static_cast<size_t>(Bag::Equipped_Items), static_cast<size_t>(Bag::Equipped_Items));
        if (GW::Items::CanAccessXunlaiChest()) scan_bags(static_cast<size_t>(Bag::Storage_1), static_cast<size_t>(Bag::Storage_14));
        if (changed) RequestSave();
    }

    bool Record(std::vector<ic::Entry>& entries, const GW::Item* item, int64_t now)
    {
        const wchar_t* enc = item->GetIsStackable() && item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
        if (!enc || !*enc) return false;
        const std::string& name = game_text::Decode(enc, game_text::kEnglish);
        if (!Ready(name)) return false;  // still being decoded: next scan
        std::string markup;
        if (item->info_string && *item->info_string) {
            markup = game_text::DecodeMarkup(item->info_string, game_text::kEnglish);
            if (!Ready(markup)) return false;
        }

        const auto type = static_cast<uint32_t>(item->type);
        const int rarity = RarityOf(item);
        ic::Entry* e = ic::Find(entries, type, item->model_id, rarity);
        bool changed = false;
        if (!e) {
            entries.push_back({});
            e = &entries.back();
            e->name = name;
            e->type = type;
            e->model = item->model_id;
            e->rarity = rarity;
            e->first_seen = now;
            changed = true;
        }
        else if (name.size() < e->name.size()) {
            e->name = name;  // the plainest name wins (a modded weapon's name carries its prefix and suffix)
            changed = true;
        }
        if (seen_ids_.insert(item->item_id).second) {
            ++e->seen;
            changed = true;
        }
        if (!markup.empty()) changed |= ic::Merge(*e, ic::SplitLines(markup));
        return changed;
    }

    void DrawContent()
    {
        const std::string me = Me();
        if (selected_.empty() || !settings_.characters.contains(selected_)) selected_ = settings_.characters.contains(me) ? me : std::string();
        if (selected_.empty() && !settings_.characters.empty()) selected_ = settings_.characters.begin()->first;
        if (settings_.characters.empty()) {
            ImGui::TextWrapped("%s", TR("Nothing recorded yet. Items are recorded while you play in pre-Searing Ascalon: everything in your bags, equipment and Xunlai storage."));
            return;
        }

        ImGui::SetNextItemWidth(180.0f * sdk::Scale());
        if (ImGui::BeginCombo(TR("Character"), selected_.c_str())) {
            for (const auto& [name, list] : settings_.characters) {
                if (ImGui::Selectable(name.c_str(), name == selected_)) selected_ = name;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##ic_filter", TR("Search"), &filter_);
        for (int r = ic::kWhite; r <= ic::kGreen; ++r) {
            if (r) ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(r));
            ImGui::Checkbox(std::format("{}##icr{}", RarityLabel(r), r).c_str(), &show_rarity_[r]);
            ImGui::PopStyleColor();
        }

        const auto& entries = settings_.characters[selected_];
        if (ImGui::BeginTabBar("##ic_tabs")) {
            if (ImGui::BeginTabItem(std::format("{} ({})###ic_items", TR("Items"), entries.size()).c_str())) {
                DrawItems(entries);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(std::format("{}###ic_upgrades", TR("Upgrades")).c_str())) {
                DrawUpgrades(entries);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }

    bool Matches(const std::string& text) const
    {
        if (filter_.empty()) return true;
        const auto hay = text::ToLowerAscii(text);
        return hay.find(text::ToLowerAscii(filter_)) != std::string::npos;
    }

    void DrawItems(const std::vector<ic::Entry>& entries)
    {
        std::vector<const ic::Entry*> list;
        for (const auto& e : entries) {
            if (!show_rarity_[std::clamp(e.rarity, 0, 4)] || !Matches(e.name)) continue;
            list.push_back(&e);
        }
        std::ranges::sort(list, [](const ic::Entry* a, const ic::Entry* b) {
            return a->rarity != b->rarity ? a->rarity > b->rarity : a->name < b->name;
        });
        if (!ImGui::BeginTable("##ic_items_table", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Item"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Rarity"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(TR("Seen"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn(TR("Best damage"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableHeadersRow();
        for (const auto* e : list) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::PushID(e);
            ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(e->rarity));
            const bool open = e->stats.empty() ? (ImGui::TreeNodeEx(e->name.c_str(), ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanFullWidth), false)
                                               : ImGui::TreeNodeEx(e->name.c_str(), ImGuiTreeNodeFlags_SpanFullWidth);
            ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(RarityColor(e->rarity)), "%s", RarityLabel(e->rarity));
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%d", e->seen);
            ImGui::TableSetColumnIndex(3);
            if (e->best_max > 0) ImGui::Text("%d-%d", e->best_min, e->best_max);
            else ImGui::TextDisabled("-");
            if (open) {
                for (const auto& s : e->stats) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextDisabled("%s", s.text.c_str());
                    ImGui::TableSetColumnIndex(3);
                    ImGui::Text("%.0f", s.best);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    void DrawUpgrades(const std::vector<ic::Entry>& entries)
    {
        ImGui::TextDisabled("%s", TR("Best value found per upgrade line (runes, inscriptions, weapon upgrades)"));
        const auto ups = ic::Upgrades(entries);
        if (!ImGui::BeginTable("##ic_up_table", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Upgrade"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Best"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn(TR("Found on"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableHeadersRow();
        for (const auto& u : ups) {
            if (!Matches(u.stat.text) && !Matches(u.item)) continue;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(u.stat.text.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%.0f", u.stat.best);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(u.item.c_str());
        }
        ImGui::EndTable();
    }

    Clock::time_point next_scan_{};
    std::unordered_set<uint32_t> seen_ids_;
    std::string seen_for_;
    std::string selected_;
    std::string filter_;
    bool show_rarity_[5] = {true, true, true, true, true};
};

}  // namespace item_collector_impl

sdk::IModule* CreateItemCollector()
{
    return new ItemCollector();
}

}  // namespace gwr::core
