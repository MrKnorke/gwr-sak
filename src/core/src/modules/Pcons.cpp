// Port of GWToolbox++ PconsWindow/Pcons (MIT): keeps the selected consumables up in
// explorable areas by using the next one from your bags when its effect runs out,
// refills your bags from Xunlai storage in outposts and remembers the selection per character.
#include "BuiltinModules.h"
#include "PconsApi.h"
#include "game/GameUtil.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/ItemIDs.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <map>
#include <optional>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace pcons_impl {

namespace I = GW::Constants::ItemID;
using SkillID = GW::Constants::SkillID;

enum class Kind { Generic, Cons, City, Alcohol, Lunar, Scroll };

struct PconDef {
    const char* id;
    const char* name;
    const char* abbrev;
    Kind kind;
    std::vector<int> items;      // model ids (points per use 1, alcohol handled separately)
    std::vector<SkillID> effects;
    int threshold;
};

const std::vector<PconDef>& Defs()
{
    static const std::vector<PconDef> defs = {
        {"trifecta", "Heroes' Trifecta", "Trifecta", Kind::Cons, {I::ConsTrifecta},
         {SkillID::Armor_of_Salvation_item_effect, SkillID::Grail_of_Might_item_effect, SkillID::Essence_of_Celerity_item_effect}, 5},
        {"feast", "Empowering Feast", "Feast", Kind::Generic, {I::ConsEmpoweringFeast},
         {SkillID::Well_Supplied, SkillID::Candy_Apple_skill, SkillID::Candy_Corn_skill, SkillID::Pie_Induced_Ecstasy, SkillID::Golden_Egg_skill,
          SkillID::Birthday_Cupcake_skill}, 5},
        {"essence", "Essence of Celerity", "Essence", Kind::Cons, {I::ConsEssence}, {SkillID::Essence_of_Celerity_item_effect}, 5},
        {"grail", "Grail of Might", "Grail", Kind::Cons, {I::ConsGrail}, {SkillID::Grail_of_Might_item_effect}, 5},
        {"armor", "Armor of Salvation", "Armor", Kind::Cons, {I::ConsArmor}, {SkillID::Armor_of_Salvation_item_effect}, 5},
        {"redrock", "Red Rock Candy", "Red Rock", Kind::Generic, {I::RRC}, {SkillID::Red_Rock_Candy_Rush}, 5},
        {"bluerock", "Blue Rock Candy", "Blue Rock", Kind::Generic, {I::BRC}, {SkillID::Blue_Rock_Candy_Rush}, 10},
        {"greenrock", "Green Rock Candy", "Green Rock", Kind::Generic, {I::GRC}, {SkillID::Green_Rock_Candy_Rush}, 15},
        {"egg", "Golden Egg", "Egg", Kind::Generic, {I::Eggs}, {SkillID::Golden_Egg_skill}, 20},
        {"apple", "Candy Apple", "Apple", Kind::Generic, {I::Apples}, {SkillID::Candy_Apple_skill}, 10},
        {"corn", "Candy Corn", "Corn", Kind::Generic, {I::Corns}, {SkillID::Candy_Corn_skill}, 10},
        {"cupcake", "Birthday Cupcake", "Cupcake", Kind::Generic, {I::Cupcakes}, {SkillID::Birthday_Cupcake_skill}, 10},
        {"pie", "Slice of Pumpkin Pie", "Pie", Kind::Generic, {I::Pies}, {SkillID::Pie_Induced_Ecstasy}, 10},
        {"warsupply", "War Supplies", "War Supply", Kind::Generic, {I::Warsupplies}, {SkillID::Well_Supplied}, 20},
        {"alcohol", "Alcohol", "Alcohol", Kind::Alcohol, {}, {}, 10},
        {"lunars", "Lunar Fortunes", "Lunars", Kind::Lunar,
         {I::LunarPig, I::LunarRat, I::LunarOx, I::LunarTiger, I::LunarDragon, I::LunarHorse, I::LunarRabbit, I::LunarSheep, I::LunarSnake,
          I::LunarMonkey, I::LunarRooster, I::LunarDog},
         {SkillID::Lunar_Blessing}, 10},
        {"city", "City speedboost", "City IMS", Kind::City,
         {I::CremeBrulee, I::ChocolateBunny, I::Fruitcake, I::SugaryBlueDrink, I::RedBeanCake, I::JarOfHoney, I::KrytalLokum, I::MandragorRootCake},
         {SkillID::Sugar_Rush_short, SkillID::Sugar_Rush_medium, SkillID::Sugar_Rush_long, SkillID::Sugar_Jolt_short, SkillID::Sugar_Jolt_long}, 20},
        {"kabob", "Drake Kabob", "Kabob", Kind::Generic, {I::Kabobs}, {SkillID::Drake_Skin}, 10},
        {"soup", "Bowl of Skalefin Soup", "Soup", Kind::Generic, {I::SkalefinSoup}, {SkillID::Skale_Vigor}, 10},
        {"salad", "Pahnai Salad", "Salad", Kind::Generic, {I::PahnaiSalad}, {SkillID::Pahnai_Salad_item_effect}, 10},
        {"scroll", "XP scroll", "XP scroll", Kind::Scroll,
         {I::ScrollOfAdventurersInsight, I::ScrollOfBerserkersInsight, I::ScrollOfHerosInsight, I::ScrollOfHuntersInsight, I::ScrollOfRampagersInsight,
          I::ScrollOfSlayersInsight, I::ScrollOfTheLightbringer},
         {SkillID::Adventurers_Insight, SkillID::Berserkers_Insight, SkillID::Heros_Insight, SkillID::Hunters_Insight, SkillID::Lightbringers_Insight,
          SkillID::Rampagers_Insight, SkillID::Slayers_Insight},
         20},
    };
    return defs;
}

int AlcoholPoints(int model_id)
{
    switch (model_id) {
    case I::Eggnog: case I::DwarvenAle: case I::HuntersAle: case I::Absinthe: case I::WitchsBrew: case I::Ricewine:
    case I::ShamrockAle: case I::Cider: case I::BottleOfJuniberryGin: case I::BottleOfVabbianWine: case I::ZehtukasJug: return 1;
    case I::Grog: case I::SpikedEggnog: case I::AgedDwarvenAle: case I::AgedHuntersAle: case I::FlaskOfFirewater: case I::KrytanBrandy:
    case I::Keg: return 5;
    default: return 0;
    }
}

int Points(const PconDef& def, const GW::Item* item)
{
    if (!item) return 0;
    if (def.kind == Kind::Alcohol) return AlcoholPoints(static_cast<int>(item->model_id));
    return std::ranges::find(def.items, static_cast<int>(item->model_id)) != def.items.end() ? 1 : 0;
}

struct PconsSettings {
    bool enabled = false;  // master switch, like GWToolbox's big "Enabled" button
    std::map<std::string, bool> active;  // used when not per character, and copied for a character seen for the first time
    std::map<std::string, std::map<std::string, bool>> active_by_character;
    std::map<std::string, bool> hidden;
    std::map<std::string, int> thresholds;
    int delay_ms = 5000;
    int lunar_delay_ms = 500;
    bool disable_when_not_found = true;
    bool hide_city_in_explorable = false;
    bool per_character = true;
    bool refill_from_storage = false;
    bool show_storage_quantity = true;
    int columns = 4;
};

constexpr auto kFirstBag = GW::Constants::Bag::Backpack;
constexpr auto kLastBag = GW::Constants::Bag::Bag_2;
constexpr auto kFirstStorage = GW::Constants::Bag::Storage_1;
constexpr auto kLastStorage = GW::Constants::Bag::Storage_14;
constexpr uint32_t kMaxStack = 250;

class Pcons;
Pcons* g_pcons = nullptr;

class Pcons final : public sdk::ModuleBase<PconsSettings> {
public:
    Pcons() : ModuleBase("pcons") {}

    void __cdecl Initialize() override { g_pcons = this; }
    void __cdecl Terminate() override { g_pcons = nullptr; }

    void __cdecl Update(float) override
    {
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        const auto type = GW::Map::GetInstanceType();
        if (map != last_map_ || type != last_type_) {
            last_map_ = map;
            last_type_ = type;
            counts_checked_ = false;
        }
        if (type == GW::Constants::InstanceType::Loading || GW::Map::GetIsObserving()) {
            StopRefill();
            return;
        }
        if (!counts_checked_) {
            if (!CountAll()) return;
            counts_checked_ = true;
            if (const wchar_t* name = GW::PlayerMgr::GetPlayerName(); name && *name) character_ = text::Narrow(name);
            if (type == GW::Constants::InstanceType::Outpost && settings_.enabled) {
                // Like GWToolbox, warn about low stocks only after the refill had its chance.
                if (settings_.refill_from_storage) StartRefill(true);
                else WarnLow();
            }
        }
        if (type == GW::Constants::InstanceType::Outpost) UpdateRefill();
        if (!settings_.enabled || GW::Map::GetIsInCinematic()) return;
        const GW::AgentLiving* me = GW::Agents::GetControlledCharacter();
        if (!me || me->GetIsDead()) return;
        const auto now = std::chrono::steady_clock::now();
        for (const auto& def : Defs()) {
            if (!IsActive(def)) continue;
            const auto delay = std::chrono::milliseconds(def.kind == Kind::Lunar ? settings_.lunar_delay_ms : settings_.delay_ms);
            if (now - last_used_[def.id] < delay) continue;
            if (!CanUseHere(def, type) || !NeedsUse(def, me)) continue;
            const bool used = UseOne(def);
            last_used_[def.id] = now;
            CountAll();
            if (!used || quantity_[def.id] == 0) {
                sdk::Toast(sdk::LogLevel::Warn, used ? TRF("Just used the last {}", def.name) : TRF("No {} found in your bags", def.name));
                if (!used && settings_.disable_when_not_found) ActiveMap()[def.id] = false;
                RequestSave();
            }
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(340, 0), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Pcons##gwr"), visible, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::End();
            return;
        }
        const float s = sdk::Scale();
        const float total_w = 340.0f * s;
        if (settings_.enabled ? ui::PrimaryButton(TR("Pcons enabled"), "check", ImVec2(total_w, 0)) : ui::SecondaryButton(TR("Pcons disabled"), "power", ImVec2(total_w, 0))) {
            SetMasterEnabled(!settings_.enabled);
        }
        const auto type = GW::Map::GetInstanceType();
        const bool in_outpost = type == GW::Constants::InstanceType::Outpost;
        if (settings_.per_character && !character_.empty()) ImGui::TextDisabled(TR("Selection for %s"), character_.c_str());
        if (in_outpost) {
            if (refilling_) {
                if (ImGui::SmallButton(TR("Stop refilling"))) StopRefill();
            }
            else if (ImGui::SmallButton(TR("Refill from storage"))) {
                StartRefill(false);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Moves active pcons from Xunlai storage into your bags until their warn threshold is reached."));
        }
        const int cols = std::clamp(settings_.columns, 1, 8);
        const float cell_w = (total_w - ImGui::GetStyle().ItemSpacing.x * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        int shown = 0;
        for (const auto& def : Defs()) {
            if (IsHidden(def)) continue;
            if (def.kind == Kind::City && settings_.hide_city_in_explorable && type == GW::Constants::InstanceType::Explorable) continue;
            if (shown % cols) ImGui::SameLine();
            ++shown;
            const bool active = IsActive(def);
            const int qty = quantity_.contains(def.id) ? quantity_.at(def.id) : 0;
            const bool low = qty < Threshold(def);
            ImGui::PushID(def.id);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 size(cell_w, ImGui::GetFrameHeight() * 1.9f);
            if (ImGui::InvisibleButton("##p", size)) SetActive(def.id, !active);
            const bool hovered = ImGui::IsItemHovered();
            auto* draw = ImGui::GetWindowDrawList();
            const ImVec2 e(p.x + size.x, p.y + size.y);
            draw->AddRectFilled(p, e, active ? ui::color::AccentSoft : hovered ? ui::color::SurfaceHover : ui::color::SurfaceRaised, 6.0f * s);
            if (active) draw->AddRect(p, e, settings_.enabled ? ui::color::Accent : ui::color::TextMuted, 6.0f * s, 1.5f);
            draw->AddText(ImVec2(p.x + 6 * s, p.y + 3 * s), active ? ui::color::Text : ui::color::TextSecondary, def.abbrev);
            const auto qty_text = std::to_string(qty);
            const float qty_y = p.y + size.y - ImGui::GetTextLineHeight() - 3 * s;
            draw->AddText(ImVec2(p.x + 6 * s, qty_y), low ? ui::color::Warning : ui::color::TextMuted, qty_text.c_str());
            const int stored = storage_.contains(def.id) ? storage_.at(def.id) : 0;
            const bool show_stored = in_outpost && settings_.show_storage_quantity;
            if (show_stored) {
                const auto stored_text = std::format("+{}", stored);
                const float tw = ImGui::CalcTextSize(stored_text.c_str()).x;
                draw->AddText(ImVec2(e.x - tw - 6 * s, qty_y), ui::color::TextMuted, stored_text.c_str());
            }
            if (hovered) {
                ImGui::SetTooltip(TR("%s\n%d in your bags (warn below %d)%s\nClick to %s"), def.name, qty, Threshold(def),
                                  show_stored ? TRF("\n{} in storage", stored).c_str() : "", active ? TR("turn off") : TR("turn on"));
            }
            ImGui::PopID();
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        ui::TextSecondary(TR("Selected consumables are used automatically in explorable areas whenever their effect is missing (city speed boosts in outposts while you move)."));
        c |= ImGui::SliderInt(TR("Delay between uses (ms)"), &s.delay_ms, 1000, 10000);
        c |= ImGui::SliderInt(TR("Lunar delay (ms)"), &s.lunar_delay_ms, 100, 5000);
        c |= ImGui::Checkbox(TR("Turn a pcon off when none are left"), &s.disable_when_not_found);
        c |= ImGui::Checkbox(TR("Hide city speed boost in explorable areas"), &s.hide_city_in_explorable);
        c |= ui::CheckboxHelp(TR("Remember the selection per character"), &s.per_character,
                              TR("Each character keeps its own active pcons. A character seen for the first time starts with the shared selection."));
        c |= ui::CheckboxHelp(TR("Refill from storage"), &s.refill_from_storage,
                              TR("In outposts, active pcons below their warn threshold are moved from Xunlai storage into your bags."));
        c |= ImGui::Checkbox(TR("Show the storage quantity in outposts"), &s.show_storage_quantity);
        c |= ImGui::SliderInt(TR("Columns"), &s.columns, 1, 8);
        if (ImGui::BeginTable("##defs", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn(TR("Show"));
            ImGui::TableSetupColumn(TR("Consumable"));
            ImGui::TableSetupColumn(TR("Warn below"));
            ImGui::TableHeadersRow();
            for (const auto& def : Defs()) {
                ImGui::PushID(def.id);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                bool show = !IsHidden(def);
                if (ImGui::Checkbox("##show", &show)) {
                    s.hidden[def.id] = !show;
                    c = true;
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(def.name);
                ImGui::TableNextColumn();
                int t = Threshold(def);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputInt("##t", &t, 0)) {
                    s.thresholds[def.id] = std::max(0, t);
                    c = true;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (c) RequestSave();
    }

    // --- pcons_api
    bool MasterEnabled() const { return settings_.enabled; }
    void SetMasterEnabled(bool on)
    {
        settings_.enabled = on;
        RequestSave();
        if (on && settings_.refill_from_storage) StartRefill(false);
        if (!on) StopRefill();
    }
    bool IsActiveId(const std::string& id) const
    {
        const auto& active = ActiveMapView();
        const auto it = active.find(id);
        return it != active.end() && it->second;
    }
    void SetActive(const std::string& id, bool on)
    {
        ActiveMap()[id] = on;
        RequestSave();
        if (on && settings_.enabled && settings_.refill_from_storage) StartRefill(false);
    }

private:
    // The active flags that apply to the character you are playing.
    const std::map<std::string, bool>& ActiveMapView() const
    {
        if (settings_.per_character && !character_.empty()) {
            if (const auto it = settings_.active_by_character.find(character_); it != settings_.active_by_character.end()) return it->second;
        }
        return settings_.active;
    }
    std::map<std::string, bool>& ActiveMap()
    {
        if (!settings_.per_character || character_.empty()) return settings_.active;
        auto it = settings_.active_by_character.find(character_);
        if (it == settings_.active_by_character.end()) it = settings_.active_by_character.emplace(character_, settings_.active).first;
        return it->second;
    }

    bool IsActive(const PconDef& def) const
    {
        const auto& active = ActiveMapView();
        const auto it = active.find(def.id);
        return it != active.end() && it->second && !IsHidden(def);
    }
    bool IsHidden(const PconDef& def) const
    {
        const auto it = settings_.hidden.find(def.id);
        return it != settings_.hidden.end() && it->second;
    }
    int Threshold(const PconDef& def) const
    {
        const auto it = settings_.thresholds.find(def.id);
        return it == settings_.thresholds.end() ? def.threshold : it->second;
    }

    static bool CanUseHere(const PconDef& def, GW::Constants::InstanceType type)
    {
        if (def.kind == Kind::City) return type == GW::Constants::InstanceType::Outpost;
        return type == GW::Constants::InstanceType::Explorable;
    }

    static bool HasEffect(SkillID id)
    {
        const auto* effects = GW::Effects::GetPlayerEffects();
        if (!effects) return false;
        return std::ranges::any_of(*effects, [id](const GW::Effect& e) { return e.skill_id == id && e.GetTimeRemaining() >= 1000; });
    }

    static bool NeedsUse(const PconDef& def, const GW::AgentLiving* me)
    {
        switch (def.kind) {
        case Kind::Alcohol: return GW::Effects::GetAlcoholLevel() <= 1;
        case Kind::Lunar: return GW::Effects::GetPlayerEffectBySkillId(SkillID::Lunar_Blessing) == nullptr;
        case Kind::City:
            if (me->move_x == 0.0f && me->move_y == 0.0f) return false;
            return std::ranges::none_of(def.effects, HasEffect);
        case Kind::Scroll: return std::ranges::none_of(def.effects, HasEffect);
        case Kind::Cons:
            // Consets only work while the whole party is alive and loaded.
            if (!GW::PartyMgr::GetIsPartyLoaded()) return false;
            for (const auto id : game_util::PartyAgentIds()) {
                const auto* a = GW::Agents::GetAgentByID(id);
                const auto* living = a ? a->GetAsAgentLiving() : nullptr;
                if (!living || living->GetIsDead()) return false;
            }
            [[fallthrough]];
        case Kind::Generic: return std::ranges::any_of(def.effects, [](SkillID id) { return !HasEffect(id); });
        }
        return false;
    }

    template <class Fn>
    static bool ForEachItem(Fn&& fn, GW::Constants::Bag first = kFirstBag, GW::Constants::Bag last = kLastBag)
    {
        GW::Bag** bags = GW::Items::GetBagArray();
        if (!bags) return false;
        for (auto bag_id = static_cast<size_t>(first); bag_id <= static_cast<size_t>(last); ++bag_id) {
            GW::Bag* bag = bags[bag_id];
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (item && fn(item)) return true;
            }
        }
        return true;
    }

    static bool UseOne(const PconDef& def)
    {
        bool used = false;
        ForEachItem([&](const GW::Item* item) {
            if (Points(def, item) == 0) return false;
            used = GW::Items::UseItem(item);
            return used;
        });
        return used;
    }

    bool CountAll()
    {
        std::map<std::string, int> counts;
        const bool ok = ForEachItem([&](const GW::Item* item) {
            for (const auto& def : Defs()) {
                if (const int pts = Points(def, item)) counts[def.id] += pts * item->quantity;
            }
            return false;
        });
        if (!ok) return false;
        for (const auto& def : Defs()) quantity_[def.id] = counts[def.id];
        std::map<std::string, int> stored;
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
            ForEachItem([&](const GW::Item* item) {
                for (const auto& def : Defs()) {
                    if (const int pts = Points(def, item)) stored[def.id] += pts * item->quantity;
                }
                return false;
            }, kFirstStorage, kLastStorage);
        }
        for (const auto& def : Defs()) storage_[def.id] = stored[def.id];
        return true;
    }

    // --- Refill from storage (GWToolbox Pcon::UpdateRefill): one move at a time, each awaited
    // until the server confirms it, so the next search sees the stacks as they really are.
    struct PendingMove {
        GW::Constants::Bag bag;
        uint32_t slot;
        uint32_t model_id;
        uint32_t expected_quantity;
        std::chrono::steady_clock::time_point started;
    };

    void StartRefill(bool warn_after)
    {
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return;
        refilling_ = true;
        warn_after_refill_ |= warn_after;
        move_.reset();
    }

    void StopRefill()
    {
        refilling_ = false;
        warn_after_refill_ = false;
        move_.reset();
    }

    void FinishRefill()
    {
        const bool warn = warn_after_refill_;
        StopRefill();
        CountAll();
        if (warn) WarnLow();
    }

    void UpdateRefill()
    {
        if (!refilling_) return;
        GW::Bag** bags = GW::Items::GetBagArray();
        if (!bags) return;
        const auto now = std::chrono::steady_clock::now();
        if (move_) {
            const GW::Bag* bag = bags[static_cast<size_t>(move_->bag)];
            const GW::Item* item = bag && bag->items.valid() && move_->slot < bag->items.size() ? bag->items[move_->slot] : nullptr;
            if (!item || item->model_id != move_->model_id || item->quantity != move_->expected_quantity) {
                if (now - move_->started < std::chrono::seconds(5)) return;  // still waiting for the server
                sdk::Toast(sdk::LogLevel::Warn, TR("Refilling pcons timed out"));
                FinishRefill();
                return;
            }
            move_.reset();
        }
        CountAll();
        for (const auto& def : Defs()) {
            if (!IsActive(def)) continue;
            const int needed = Threshold(def) - quantity_[def.id];
            if (needed <= 0 || storage_[def.id] <= 0) continue;
            switch (MoveOneFromStorage(def, needed)) {
            case MoveResult::Moved: return;
            case MoveResult::NoSpace:
                sdk::Toast(sdk::LogLevel::Warn, TRF("No room in your bags to refill {}", def.name));
                FinishRefill();
                return;
            case MoveResult::NothingToMove: break;
            }
        }
        FinishRefill();
    }

    enum class MoveResult { Moved, NoSpace, NothingToMove };

    MoveResult MoveOneFromStorage(const PconDef& def, int points_needed)
    {
        GW::Bag** bags = GW::Items::GetBagArray();
        if (!bags) return MoveResult::NothingToMove;
        // Prefer kinds you already carry (e.g. the same alcohol or city sweet), then anything that fits.
        std::vector<uint32_t> preferred;
        ForEachItem([&](const GW::Item* item) {
            if (Points(def, item) > 0 && std::ranges::find(preferred, item->model_id) == preferred.end()) preferred.push_back(item->model_id);
            return false;
        });
        preferred.push_back(0);
        for (const uint32_t model : preferred) {
            const GW::Item* source = nullptr;
            ForEachItem([&](const GW::Item* item) {
                if (Points(def, item) == 0 || (model != 0 && item->model_id != model)) return false;
                source = item;
                return true;
            }, kFirstStorage, kLastStorage);
            if (!source) continue;
            GW::Bag* to_bag = nullptr;
            uint32_t to_slot = 0;
            uint32_t to_quantity = 0;
            if (!FindInventorySlot(source, &to_bag, &to_slot, &to_quantity)) return MoveResult::NoSpace;
            const int per_item = Points(def, source);
            uint32_t count = static_cast<uint32_t>((points_needed + per_item - 1) / per_item);
            count = std::min({count, static_cast<uint32_t>(source->quantity), kMaxStack - to_quantity});
            if (count == 0 || !GW::Items::MoveItem(source, to_bag, to_slot, count)) return MoveResult::NothingToMove;
            move_ = PendingMove{to_bag->bag_id(), to_slot, source->model_id, to_quantity + count, std::chrono::steady_clock::now()};
            return MoveResult::Moved;
        }
        return MoveResult::NothingToMove;
    }

    // A stack of the same item with room left, else the last empty slot (pcons live at the bottom of the bags).
    static bool FindInventorySlot(const GW::Item* like, GW::Bag** out_bag, uint32_t* out_slot, uint32_t* out_quantity)
    {
        GW::Bag** bags = GW::Items::GetBagArray();
        if (!bags) return false;
        GW::Bag* empty_bag = nullptr;
        uint32_t empty_slot = 0;
        for (auto bag_id = static_cast<size_t>(kLastBag); bag_id >= static_cast<size_t>(kFirstBag); --bag_id) {
            GW::Bag* bag = bags[bag_id];
            if (!bag || !bag->items.valid()) continue;
            for (size_t i = bag->items.size(); i > 0; --i) {
                const GW::Item* item = bag->items[i - 1];
                if (!item) {
                    if (!empty_bag) {
                        empty_bag = bag;
                        empty_slot = static_cast<uint32_t>(i - 1);
                    }
                    continue;
                }
                if (item->model_id != like->model_id || item->mod_struct_size != like->mod_struct_size || item->quantity >= kMaxStack) continue;
                *out_bag = bag;
                *out_slot = static_cast<uint32_t>(i - 1);
                *out_quantity = item->quantity;
                return true;
            }
        }
        if (!empty_bag) return false;
        *out_bag = empty_bag;
        *out_slot = empty_slot;
        *out_quantity = 0;
        return true;
    }

    void WarnLow()
    {
        for (const auto& def : Defs()) {
            if (!IsActive(def)) continue;
            const int qty = quantity_[def.id];
            if (qty == 0) sdk::Toast(sdk::LogLevel::Warn, TRF("No {} left", def.name));
            else if (qty < Threshold(def)) sdk::Toast(sdk::LogLevel::Warn, TRF("Low on {} ({})", def.name, qty));
        }
    }

    std::map<std::string, int> quantity_;
    std::map<std::string, int> storage_;
    std::string character_;
    bool refilling_ = false;
    bool warn_after_refill_ = false;
    std::optional<PendingMove> move_;
    std::map<std::string, std::chrono::steady_clock::time_point> last_used_;
    uint32_t last_map_ = 0;
    GW::Constants::InstanceType last_type_ = GW::Constants::InstanceType::Loading;
    bool counts_checked_ = false;
};

}

namespace pcons_api {

bool Available()
{
    return g_pcons != nullptr;
}

bool MasterEnabled()
{
    return g_pcons && g_pcons->MasterEnabled();
}

void SetMasterEnabled(bool enabled)
{
    if (g_pcons) g_pcons->SetMasterEnabled(enabled);
}

void SetActive(const std::string& id, bool active)
{
    if (g_pcons) g_pcons->SetActive(id, active);
}

bool IsActive(const std::string& id)
{
    return g_pcons && g_pcons->IsActiveId(id);
}

std::vector<std::pair<std::string, std::string>> List()
{
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& def : Defs()) out.emplace_back(def.id, def.abbrev);
    return out;
}

}

sdk::IModule* CreatePcons()
{
    return new Pcons();
}

}
