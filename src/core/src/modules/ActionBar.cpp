// Action bars: as many small bars as you like, each with 1-8 slots. A slot holds a mini, a pcon,
// a summoning item, any usable item, a piece of equipment, a shortcut from the Hotkeys module, or a hero skill.
// Click a slot to use it, right-click to change it.
#include "BuiltinModules.h"
#include "HotkeysApi.h"
#include "PconsApi.h"
#include "game/GameText.h"
#include "game/BuildLoader.h"
#include "game/GwDat.h"
#include "game/SkillIcons.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <optional>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace actionbar_impl {

constexpr size_t kMaxSlots = 8;

enum class SlotKind : int { Empty = 0, Item = 1, Pcon = 2, Hotkey = 3, HeroSkill = 4 };
// How a hero skill slot aims: at your current target, at yourself, or at the called (team) target.
enum class HeroCast : int { Normal = 0, Self = 1, TeamTarget = 2 };

struct Slot {
    int kind = 0;                  // SlotKind
    std::string name;              // shown in the slot and its tooltip
    uint32_t model = 0;            // Item: model id
    uint32_t icon = 0;             // Item: Gw.dat file of its inventory picture
    std::vector<uint32_t> mods;    // Item: modifiers, tell items of one model apart (equipment)
    std::string ref;               // Pcon: pcon id; Hotkey: the hotkey's description
    int index = 0;                 // Hotkey: position in the hotkey list when it was chosen
    uint32_t hero_id = 0;          // HeroSkill: which hero (GW hero id)
    uint32_t skill_id = 0;         // HeroSkill: the skill
    int cast = 0;                  // HeroSkill: HeroCast
};

struct Bar {
    uint32_t id = 0;
    std::string name;
    int slots = 4;                 // 1..8
    bool visible = true;
    bool vertical = false;
    bool locked = false;           // right-click no longer changes the slots
    bool lock_position = false;    // bar cannot be moved and shows no layout frame
    int size = 44;                 // slot size in pixels at 100% UI scale
    std::vector<Slot> items;       // default slots, copied for a character seen for the first time
    std::map<std::string, std::vector<Slot>> items_by_character;  // each character's own slots, kMaxSlots long
};

struct ActionBarSettings {
    std::vector<Bar> bars;
    uint32_t next_id = 1;
};

// One item in your bags or worn, as of the last scan.
struct BagItem {
    uint32_t item_id = 0;
    uint32_t model = 0;
    uint32_t icon = 0;
    GW::Constants::ItemType type{};
    uint32_t quantity = 1;
    bool equipped = false;
    bool equippable = false;
    std::vector<uint32_t> mods;
    std::string name;
};

bool IsEquippable(GW::Constants::ItemType type)
{
    using T = GW::Constants::ItemType;
    switch (type) {
    case T::Axe: case T::Boots: case T::Bow: case T::Chestpiece: case T::Offhand: case T::Gloves:
    case T::Hammer: case T::Headpiece: case T::Leggings: case T::Wand: case T::Shield: case T::Staff:
    case T::Sword: case T::Daggers: case T::Scythe: case T::Spear: case T::Costume_Headpiece: case T::Costume:
        return true;
    default:
        return false;
    }
}

// What can sit in a slot: things you use (consumables, summoning items, scrolls, minis) and equipment.
bool IsSlotWorthy(GW::Constants::ItemType type)
{
    using T = GW::Constants::ItemType;
    return IsEquippable(type) || type == T::Usable || type == T::Minipet || type == T::Scroll;
}

// Gw.dat file of the item's inventory icon; armor keeps it in its composite model.
uint32_t IconFileId(const GW::Item* item)
{
    if (item->interaction & 4) {
        if (const auto* info = GW::Items::GetCompositeModelInfo(item->model_file_id)) {
            for (const size_t i : {size_t{10}, size_t{0}}) {
                if (info->file_ids[i]) return info->file_ids[i];
            }
        }
    }
    return item->model_file_id;
}

std::string ItemName(const GW::Item* item)
{
    const wchar_t* enc = item->single_item_name ? item->single_item_name : item->complete_name_enc ? item->complete_name_enc : item->name_enc;
    const std::string name = enc ? game_text::Decode(enc) : std::string();
    return name.empty() ? std::format("Item {}", item->model_id) : name;
}

void EnsureSlots(Bar& bar)
{
    bar.items.resize(kMaxSlots);
    for (auto& entry : bar.items_by_character) entry.second.resize(kMaxSlots);
    bar.slots = std::clamp(bar.slots, 1, static_cast<int>(kMaxSlots));
    bar.size = std::clamp(bar.size, 24, 96);
}

class ActionBar final : public sdk::ModuleBase<ActionBarSettings> {
public:
    ActionBar() : ModuleBase("action_bar") {}

    void OnSettingsLoaded() override
    {
        for (auto& bar : settings_.bars) {
            EnsureSlots(bar);
            settings_.next_id = std::max(settings_.next_id, bar.id + 1);
        }
    }

    void __cdecl Update(float) override
    {
        if (const wchar_t* name = GW::PlayerMgr::GetPlayerName(); name && *name) character_ = text::Narrow(name);
        const auto now = std::chrono::steady_clock::now();
        if (now - last_scan_ >= std::chrono::milliseconds(400)) {
            last_scan_ = now;
            Scan();
        }
        TickEquip();
        TickRestoreTarget();
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        for (size_t b = 0; b < settings_.bars.size(); ++b) {
            if (settings_.bars[b].visible) DrawBar(b);
        }
    }

    void __cdecl DrawSettings() override
    {
        if (ui::PrimaryButton(TR("New action bar"), "plus")) {
            Bar bar;
            bar.id = settings_.next_id++;
            bar.name = TRF("Action bar {}", settings_.bars.size() + 1);
            EnsureSlots(bar);
            settings_.bars.push_back(std::move(bar));
            RequestSave();
        }
        ImGui::SameLine();
        ui::TextSecondary(TR("Click a slot to use it, right-click it in game to change it. While the Ctrl+F12 bar is open, drag a slot to move its bar."));
        int remove = -1;
        for (size_t b = 0; b < settings_.bars.size(); ++b) {
            auto& bar = settings_.bars[b];
            ImGui::PushID(static_cast<int>(bar.id));
            const auto header = std::format("{}###bar", bar.name.empty() ? TR("(unnamed)") : bar.name);
            if (ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                bool changed = false;
                ImGui::SetNextItemWidth(200 * sdk::Scale());
                changed |= ImGui::InputText(TR("Name"), &bar.name);
                ImGui::SetNextItemWidth(200 * sdk::Scale());
                changed |= ImGui::SliderInt(TR("Slots"), &bar.slots, 1, static_cast<int>(kMaxSlots));
                ImGui::SetNextItemWidth(200 * sdk::Scale());
                changed |= ImGui::SliderInt(TR("Slot size"), &bar.size, 24, 96);
                changed |= ImGui::Checkbox(TR("Shown"), &bar.visible);
                ImGui::SameLine();
                changed |= ImGui::Checkbox(TR("Vertical"), &bar.vertical);
                ImGui::SameLine();
                changed |= ImGui::Checkbox(TR("Lock slots"), &bar.locked);
                ui::HelpTooltip(TR("Locked bars cannot be changed by a right-click in game, only here."));
                changed |= ImGui::Checkbox(TR("Lock position"), &bar.lock_position);
                ui::HelpTooltip(TR("A bar with a locked position cannot be moved and shows no frame in layout mode."));
                EnsureSlots(bar);
                for (size_t i = 0; i < static_cast<size_t>(bar.slots); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    const auto label = std::format("{}: {}###slot", i + 1, SlotLabel(Items(bar)[i]));
                    if (ImGui::Button(label.c_str(), ImVec2(260 * sdk::Scale(), 0))) ImGui::OpenPopup("pick");
                    changed |= DrawPicker(Items(bar)[i]);
                    ImGui::PopID();
                }
                if (ImGui::SmallButton(TR("Delete this bar"))) remove = static_cast<int>(b);
                if (changed) RequestSave();
            }
            ImGui::PopID();
        }
        if (remove >= 0) {
            settings_.bars.erase(settings_.bars.begin() + remove);
            RequestSave();
        }
    }

private:
    // The slots of the character you are playing; a character seen for the first time starts with a copy of the defaults.
    std::vector<Slot>& Items(Bar& bar)
    {
        if (character_.empty()) return bar.items;
        auto it = bar.items_by_character.find(character_);
        if (it == bar.items_by_character.end()) {
            it = bar.items_by_character.emplace(character_, bar.items).first;
            it->second.resize(kMaxSlots);
        }
        return it->second;
    }

    struct PendingEquip {
        uint32_t item_id = 0;
        std::chrono::steady_clock::time_point start;
        std::chrono::steady_clock::time_point last_try;
    };

    // --- Bags ---------------------------------------------------------------------

    void Scan()
    {
        bag_items_.clear();
        if (!GW::Agents::GetControlledCharacter()) return;
        GW::Bag** bags = GW::Items::GetBagArray();
        if (!bags) return;
        constexpr GW::Constants::Bag kOrder[] = {GW::Constants::Bag::Equipped_Items, GW::Constants::Bag::Backpack, GW::Constants::Bag::Belt_Pouch,
                                                 GW::Constants::Bag::Bag_1, GW::Constants::Bag::Bag_2, GW::Constants::Bag::Equipment_Pack};
        for (const auto b : kOrder) {
            const GW::Bag* bag = bags[static_cast<size_t>(b)];
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!item || !IsSlotWorthy(item->type)) continue;
                BagItem entry;
                entry.item_id = item->item_id;
                entry.model = item->model_id;
                entry.icon = IconFileId(item);
                entry.type = item->type;
                entry.quantity = std::max<uint32_t>(item->quantity, 1);
                entry.equipped = b == GW::Constants::Bag::Equipped_Items;
                entry.equippable = IsEquippable(item->type);
                if (item->mod_struct) {
                    for (uint32_t i = 0; i < item->mod_struct_size; ++i) entry.mods.push_back(item->mod_struct[i].mod);
                }
                entry.name = ItemName(item);
                bag_items_.push_back(std::move(entry));
            }
        }
    }

    static bool Matches(const Slot& slot, const BagItem& item, bool exact_mods)
    {
        if (item.model != slot.model) return false;
        return !exact_mods || item.mods == slot.mods;
    }

    // Equipment is told apart by its modifiers (two swords of one model are not the same item);
    // everything else only by model.
    const BagItem* FindItem(const Slot& slot) const
    {
        const bool gear = std::ranges::any_of(bag_items_, [&](const BagItem& i) { return i.model == slot.model && i.equippable; });
        const BagItem* best = nullptr;
        for (const auto& item : bag_items_) {
            if (!Matches(slot, item, gear)) continue;
            if (!best || (item.equipped && !best->equipped)) best = &item;
        }
        return best;
    }

    uint32_t CountItems(const Slot& slot) const
    {
        uint32_t total = 0;
        for (const auto& item : bag_items_) {
            if (item.model == slot.model && !item.equippable) total += item.quantity;
        }
        return total;
    }

    // --- Slots --------------------------------------------------------------------

    std::string SlotLabel(const Slot& slot) const
    {
        switch (static_cast<SlotKind>(slot.kind)) {
        case SlotKind::Item: return slot.name.empty() ? std::string(TR("(item)")) : slot.name;
        case SlotKind::Pcon: return TR("Pcon: ") + slot.name;
        case SlotKind::Hotkey: return TR("Shortcut: ") + slot.ref;
        case SlotKind::HeroSkill: {
            const char* how = slot.cast == static_cast<int>(HeroCast::Self) ? TR("on yourself")
                              : slot.cast == static_cast<int>(HeroCast::TeamTarget) ? TR("on the team target") : TR("on your target");
            return std::format("{}: {} ({})", build_loader::HeroName(slot.hero_id), slot.name, how);
        }
        default: return TR("(empty)");
        }
    }

    void Activate(Slot& slot)
    {
        if (!sdk::GameplayAllowed()) return;
        switch (static_cast<SlotKind>(slot.kind)) {
        case SlotKind::Item: {
            const BagItem* item = FindItem(slot);
            if (!item) {
                sdk::Toast(sdk::LogLevel::Warn, TRF("{} is not in your bags", slot.name));
                return;
            }
            if (item->equippable) {
                if (item->equipped) return;
                equip_ = PendingEquip{item->item_id, std::chrono::steady_clock::now(), {}};
                return;
            }
            // Draw runs on the render thread; the game only accepts item use on its own thread.
            GW::GameThread::Enqueue([id = item->item_id] {
                if (const GW::Item* real = GW::Items::GetItemById(id)) GW::Items::UseItem(real);
            });
            break;
        }
        case SlotKind::Pcon:
            if (!pcons_api::Available()) {
                sdk::Toast(sdk::LogLevel::Warn, TR("The Pcons module is off"));
                return;
            }
            pcons_api::SetActive(slot.ref, !pcons_api::IsActive(slot.ref));
            if (!pcons_api::MasterEnabled()) sdk::Toast(sdk::LogLevel::Info, TR("Pcons are switched off at the top of the Pcons window"));
            break;
        case SlotKind::Hotkey:
            if (!hotkeys_api::Available()) {
                sdk::Toast(sdk::LogLevel::Warn, TR("The Hotkeys module is off"));
                return;
            }
            hotkeys_api::Run(static_cast<size_t>(std::max(slot.index, 0)), slot.ref);
            break;
        case SlotKind::HeroSkill: CastHeroSkill(slot); break;
        default: break;
        }
    }

    // The hero's number (1-7) among your own heroes and the skill's position on its bar.
    struct HeroSkillRef {
        int number = 0;
        int position = -1;
        const GW::SkillbarSkill* skill = nullptr;
        const GW::Skillbar* bar = nullptr;
    };

    static std::vector<std::pair<uint32_t, uint32_t>> MyHeroes()  // hero id, agent id
    {
        std::vector<std::pair<uint32_t, uint32_t>> out;
        const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
        if (!party) return out;
        const uint32_t me = static_cast<uint32_t>(GW::PlayerMgr::GetPlayerNumber());
        for (const auto& h : party->heroes) {
            if (h.owner_player_id == me) out.emplace_back(static_cast<uint32_t>(h.hero_id), h.agent_id);
        }
        return out;
    }

    static HeroSkillRef FindHeroSkill(const Slot& slot)
    {
        HeroSkillRef ref;
        const auto heroes = MyHeroes();
        for (size_t n = 0; n < heroes.size(); ++n) {
            if (heroes[n].first != slot.hero_id) continue;
            const GW::Skillbar* bar = GW::SkillbarMgr::GetSkillbar(heroes[n].second);
            if (!bar || !bar->IsValid()) return ref;
            for (int i = 0; i < 8; ++i) {
                if (static_cast<uint32_t>(bar->skills[i].skill_id) != slot.skill_id) continue;
                ref.number = static_cast<int>(n) + 1;
                ref.position = i;
                ref.skill = &bar->skills[i];
                ref.bar = bar;
                return ref;
            }
            return ref;
        }
        return ref;
    }

    // Aims (yourself / called target), presses the game's own hero skill key, and gives the old target back.
    void CastHeroSkill(const Slot& slot)
    {
        const HeroSkillRef ref = FindHeroSkill(slot);
        if (ref.number < 1 || ref.number > 7 || ref.position < 0) {
            sdk::Toast(sdk::LogLevel::Warn, TRF("{} is not in your party", build_loader::HeroName(slot.hero_id)));
            return;
        }
        const uint32_t h = static_cast<uint32_t>(ref.number - 1);
        const uint32_t first = h < 3 ? GW::UI::ControlAction_Hero1Skill1 + h * 8 : GW::UI::ControlAction_Hero4Skill1 + (h - 3) * 8;
        const uint32_t action = first + static_cast<uint32_t>(ref.position);
        const int cast = slot.cast;
        const uint32_t previous = GW::Agents::GetTargetId();
        if (cast != static_cast<int>(HeroCast::Normal)) restore_target_ = {previous, std::chrono::steady_clock::now() + std::chrono::milliseconds(700)};
        GW::GameThread::Enqueue([action, cast] {
            if (cast == static_cast<int>(HeroCast::Self)) {
                if (const auto* me = GW::Agents::GetControlledCharacter()) GW::Agents::ChangeTarget(me->agent_id);
            }
            else if (cast == static_cast<int>(HeroCast::TeamTarget)) {
                GW::UI::Keypress(GW::UI::ControlAction_TargetPriorityTarget);
            }
            // The target change needs a frame to settle before the hero skill reads it.
            GW::GameThread::Enqueue([action] { GW::UI::Keypress(static_cast<GW::UI::ControlAction>(action)); });
        });
    }

    void TickRestoreTarget()
    {
        if (!restore_target_.first && restore_target_.second == std::chrono::steady_clock::time_point{}) return;
        if (std::chrono::steady_clock::now() < restore_target_.second) return;
        const uint32_t id = restore_target_.first;
        restore_target_ = {};
        if (id && id != GW::Agents::GetTargetId()) GW::GameThread::Enqueue([id] { GW::Agents::ChangeTarget(id); });
    }

    // Equipping fails while casting or attacking; keep trying for a few seconds.
    void TickEquip()
    {
        if (!equip_) return;
        const auto now = std::chrono::steady_clock::now();
        const GW::Item* item = GW::Items::GetItemById(equip_->item_id);
        if (now - equip_->start > std::chrono::seconds(5) || !item || !IsEquippable(item->type)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Could not equip the item"));
            equip_.reset();
            return;
        }
        if (item->bag && item->bag->bag_type == GW::Constants::BagType::Equipped) {
            equip_.reset();
            return;
        }
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me || !me->GetIsAlive()) {
            equip_.reset();
            return;
        }
        const GW::Skillbar* bar = GW::SkillbarMgr::GetPlayerSkillbar();
        if (me->GetIsKnockedDown() || (bar && bar->cast_array.size()) || me->skill || !me->model_state) return;
        if (now - equip_->last_try < std::chrono::milliseconds(500)) return;
        equip_->last_try = now;
        if (me->GetIsIdle() || me->GetIsMoving()) GW::Items::EquipItem(item);
        else GW::Agents::Move(me->pos.x, me->pos.y);
    }

    // The popup that assigns a slot. Returns true when the slot changed.
    bool DrawPicker(Slot& slot)
    {
        bool changed = false;
        if (!ImGui::BeginPopup("pick")) return false;
        if (ImGui::Selectable(TR("Clear slot"))) {
            slot = Slot{};
            changed = true;
        }
        ImGui::Separator();
        if (ImGui::BeginTabBar("##kinds")) {
            if (ImGui::BeginTabItem(TR("Items"))) {
                ImGui::SetNextItemWidth(260 * sdk::Scale());
                ImGui::InputTextWithHint("##filter", TR("Search"), &filter_);
                ui::TextSecondary(TR("Minis, summoning items, consumables and equipment in your bags or worn."));
                ImGui::BeginChild("##items", ImVec2(320 * sdk::Scale(), 220 * sdk::Scale()));
                std::vector<const BagItem*> seen;
                for (const auto& item : bag_items_) {
                    if (!filter_.empty() && !text::ContainsIgnoreCase(item.name, filter_)) continue;
                    // One line per model for stackables and minis, one per item for equipment.
                    const bool dup = std::ranges::any_of(seen, [&](const BagItem* s) {
                        return s->model == item.model && (!item.equippable || s->mods == item.mods);
                    });
                    if (dup) continue;
                    seen.push_back(&item);
                    const auto label = std::format("{}{}###{}", item.name, item.equipped ? TR("  (worn)") : "", item.item_id);
                    if (ImGui::Selectable(label.c_str())) {
                        slot = Slot{};
                        slot.kind = static_cast<int>(SlotKind::Item);
                        slot.model = item.model;
                        slot.icon = item.icon;
                        slot.name = item.name;
                        if (item.equippable) slot.mods = item.mods;
                        changed = true;
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Pcons"))) {
                if (!pcons_api::Available()) ui::TextSecondary(TR("Switch on the Pcons module to use pcons here."));
                ImGui::BeginChild("##pcons", ImVec2(320 * sdk::Scale(), 240 * sdk::Scale()));
                for (const auto& [id, name] : pcons_api::List()) {
                    if (ImGui::Selectable(name.c_str())) {
                        slot = Slot{};
                        slot.kind = static_cast<int>(SlotKind::Pcon);
                        slot.ref = id;
                        slot.name = name;
                        changed = true;
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Shortcuts"))) {
                if (!hotkeys_api::Available()) ui::TextSecondary(TR("Switch on the Hotkeys module to use its shortcuts here."));
                ui::TextSecondary(TR("The slot runs the hotkey, you do not need to press its key."));
                ImGui::BeginChild("##hotkeys", ImVec2(320 * sdk::Scale(), 220 * sdk::Scale()));
                const auto list = hotkeys_api::List();
                for (size_t i = 0; i < list.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(list[i].c_str())) {
                        slot = Slot{};
                        slot.kind = static_cast<int>(SlotKind::Hotkey);
                        slot.ref = list[i];
                        slot.name = list[i];
                        slot.index = static_cast<int>(i);
                        changed = true;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Hero skills"))) {
                ui::TextSecondary(TR("A skill of one of your heroes. The hero casts it when you click the slot."));
                bool mode_changed = false;
                mode_changed |= ImGui::RadioButton(TR("Normal"), &pick_cast_, static_cast<int>(HeroCast::Normal));
                ImGui::SameLine();
                mode_changed |= ImGui::RadioButton(TR("On yourself"), &pick_cast_, static_cast<int>(HeroCast::Self));
                ImGui::SameLine();
                mode_changed |= ImGui::RadioButton(TR("On team target"), &pick_cast_, static_cast<int>(HeroCast::TeamTarget));
                ui::HelpTooltip(TR("Normal: your current target. On yourself: targets you first. On team target: targets the called target first. Your old target comes back afterwards."));
                if (mode_changed && slot.kind == static_cast<int>(SlotKind::HeroSkill)) {
                    slot.cast = pick_cast_;
                    changed = true;
                }
                const auto heroes = MyHeroes();
                if (heroes.empty()) ui::TextSecondary(TR("You have no heroes in your party."));
                ImGui::BeginChild("##heroskills", ImVec2(320 * sdk::Scale(), 220 * sdk::Scale()));
                for (const auto& [hero_id, agent_id] : heroes) {
                    const GW::Skillbar* bar = GW::SkillbarMgr::GetSkillbar(agent_id);
                    if (!bar || !bar->IsValid()) continue;
                    ImGui::SeparatorText(build_loader::HeroName(hero_id));
                    for (int i = 0; i < 8; ++i) {
                        const uint32_t id = static_cast<uint32_t>(bar->skills[i].skill_id);
                        if (!id) continue;
                        const std::string name = game_text::SkillName(id);
                        const auto label = std::format("{}###{}_{}", name, hero_id, i);
                        if (ImGui::Selectable(label.c_str())) {
                            slot = Slot{};
                            slot.kind = static_cast<int>(SlotKind::HeroSkill);
                            slot.hero_id = hero_id;
                            slot.skill_id = id;
                            slot.cast = pick_cast_;
                            slot.name = name;
                            changed = true;
                            ImGui::CloseCurrentPopup();
                        }
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndPopup();
        return changed;
    }

    // --- Drawing ------------------------------------------------------------------

    void DrawBar(size_t b)
    {
        auto& bar = settings_.bars[b];
        EnsureSlots(bar);
        const bool layout = sdk::LayoutMode() && !bar.lock_position;
        const float s = sdk::Scale();
        const float size = static_cast<float>(bar.size) * s;
        const float gap = 4.0f * s;
        const auto window_name = std::format("##actionbar{}", bar.id);

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoCollapse |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (!layout) flags |= ImGuiWindowFlags_NoMove;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        // New bars start stacked at the bottom left, not on top of each other.
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + 300.0f * s, vp->Pos.y + vp->Size.y - (120.0f + 60.0f * static_cast<float>(b)) * s), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowBgAlpha(layout ? 0.55f : 0.35f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, layout ? 1.0f : 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4 * s, 4 * s));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        const bool open = ImGui::Begin(window_name.c_str(), nullptr, flags);
        ImGui::PopStyleVar(3);
        if (open) {
            bool changed = false;
            for (size_t i = 0; i < static_cast<size_t>(bar.slots); ++i) {
                if (i > 0 && !bar.vertical) ImGui::SameLine();
                ImGui::PushID(static_cast<int>(i));
                changed |= DrawSlot(bar, Items(bar)[i], i, size, layout);
                ImGui::PopID();
            }
            if (layout) ImGui::TextDisabled("%s", bar.name.c_str());
            if (changed) RequestSave();
        }
        ImGui::End();
    }

    bool DrawSlot(Bar& bar, Slot& slot, size_t index, float size, bool layout)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 q(p.x + size, p.y + size);
        ImGui::InvisibleButton("##slot", ImVec2(size, size), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool hovered = ImGui::IsItemHovered();
        const bool empty = slot.kind == static_cast<int>(SlotKind::Empty);

        // State of the slot: lit when a pcon is on or the gear is worn, dimmed when the item is gone.
        bool lit = false, missing = false, backfilled = false;
        uint32_t count = 0;
        uint32_t recharge = 0;
        switch (static_cast<SlotKind>(slot.kind)) {
        case SlotKind::Item: {
            const BagItem* item = FindItem(slot);
            missing = !item;
            if (item && item->icon && slot.icon != item->icon) {  // slots saved before pictures existed
                slot.icon = item->icon;
                backfilled = true;
            }
            lit = item && item->equipped;
            if (item && !item->equippable) count = CountItems(slot);
            break;
        }
        case SlotKind::Pcon: lit = pcons_api::Available() && pcons_api::IsActive(slot.ref); break;
        case SlotKind::HeroSkill: {
            const HeroSkillRef ref = FindHeroSkill(slot);
            missing = !ref.skill;
            if (ref.skill) recharge = ref.skill->GetRecharge();
            break;
        }
        default: break;
        }

        auto* draw = ImGui::GetWindowDrawList();
        const ImU32 fill = hovered ? IM_COL32(70, 78, 96, 230) : IM_COL32(32, 36, 46, 215);
        const ImU32 edge = lit ? IM_COL32(90, 200, 120, 255) : hovered ? IM_COL32(170, 180, 205, 255) : IM_COL32(95, 100, 115, 255);
        draw->AddRectFilled(p, q, fill, 4.0f);
        draw->AddRect(p, q, edge, 4.0f, lit ? 2.5f : 1.0f, 0);
        if (empty) {
            draw->AddText(ImVec2(p.x + size * 0.5f - ImGui::CalcTextSize("+").x * 0.5f, p.y + size * 0.5f - ImGui::GetFontSize() * 0.5f),
                          IM_COL32(120, 125, 140, 200), "+");
        }
        else {
            const ImU32 text_color = missing ? IM_COL32(150, 150, 150, 170) : IM_COL32(235, 235, 240, 255);
            const float wrap = size - 6.0f;
            const ImTextureID icon = slot.kind == static_cast<int>(SlotKind::Item) && slot.icon ? gw_dat::ItemIcon(slot.icon) : ImTextureID{};
            if (slot.kind == static_cast<int>(SlotKind::HeroSkill)) {
                skill_icons::Draw(draw, slot.skill_id, ImVec2(p.x + 2, p.y + 2), ImVec2(q.x - 2, q.y - 2));
                if (missing) draw->AddRectFilled(p, q, IM_COL32(0, 0, 0, 150), 4.0f);
                if (recharge) {
                    draw->AddRectFilled(p, q, IM_COL32(0, 0, 0, 150), 4.0f);
                    const uint32_t secs = (recharge + 999u) / 1000u;
                    const std::string cd = secs >= 60 ? std::format("{}m", (secs + 59) / 60) : std::to_string(secs);
                    const ImVec2 ts = ImGui::CalcTextSize(cd.c_str());
                    draw->AddText(ImVec2(p.x + (size - ts.x) * 0.5f, p.y + (size - ts.y) * 0.5f), IM_COL32_WHITE, cd.c_str());
                }
                // Corner mark: S = on yourself, T = on the team target.
                if (slot.cast != static_cast<int>(HeroCast::Normal)) {
                    const char* mark = slot.cast == static_cast<int>(HeroCast::Self) ? "S" : "T";
                    draw->AddText(ImVec2(q.x - ImGui::CalcTextSize(mark).x - 3, p.y + 1), IM_COL32(255, 220, 120, 255), mark);
                }
            }
            else if (icon) {
                const float pad = 3.0f;
                draw->AddImage(ImTextureRef(icon), ImVec2(p.x + pad, p.y + pad), ImVec2(q.x - pad, q.y - pad), ImVec2(0, 0), ImVec2(1, 1),
                               missing ? IM_COL32(255, 255, 255, 90) : IM_COL32_WHITE);
            }
            else {
                draw->PushClipRect(ImVec2(p.x + 2, p.y + 2), ImVec2(q.x - 2, q.y - 2), true);
                draw->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.85f, ImVec2(p.x + 3, p.y + 3), text_color, SlotShortName(slot).c_str(), nullptr, wrap);
                draw->PopClipRect();
            }
            if (count > 1 || (count == 0 && slot.kind == static_cast<int>(SlotKind::Item) && missing)) {
                const auto badge = std::to_string(count);
                const ImVec2 ts = ImGui::CalcTextSize(badge.c_str());
                draw->AddText(ImVec2(q.x - ts.x - 3, q.y - ts.y - 2), missing ? IM_COL32(230, 90, 90, 255) : IM_COL32(255, 220, 120, 255), badge.c_str());
            }
        }

        if (hovered) {
            ImGui::SetTooltip("%s", (empty ? std::string(TR("Right-click to choose")) : SlotLabel(slot)).c_str());
        }
        bool changed = backfilled;
        // Slots work whether or not the Ctrl+F12 bar is open (it is open by default after login).
        // While it is open, dragging a slot moves its bar, so a slot fires on release instead of on press.
        auto& io = ImGui::GetIO();
        bool left_click = false;
        if (layout) {
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                const ImVec2 pos = ImGui::GetWindowPos();
                ImGui::SetWindowPos(ImVec2(pos.x + io.MouseDelta.x, pos.y + io.MouseDelta.y));
            }
            const float threshold = io.MouseDragThreshold;
            left_click = ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && hovered &&
                         io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < threshold * threshold;
        }
        else {
            left_click = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        }
        if (left_click && !empty) Activate(slot);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !bar.locked) ImGui::OpenPopup("pick");
        else if (left_click && empty && !bar.locked) ImGui::OpenPopup("pick");
        changed |= DrawPicker(slot);
        (void)index;
        return changed;
    }

    // What fits in a slot: the item name without parentheses, kept short by the clip rect.
    static std::string SlotShortName(const Slot& slot)
    {
        std::string name = slot.name;
        if (slot.kind == static_cast<int>(SlotKind::Hotkey) && name.empty()) name = slot.ref;
        return name;
    }

    std::vector<BagItem> bag_items_;
    std::chrono::steady_clock::time_point last_scan_{};
    std::string character_;
    std::optional<PendingEquip> equip_;
    std::string filter_;
    int pick_cast_ = 0;
    std::pair<uint32_t, std::chrono::steady_clock::time_point> restore_target_{};
};

}

sdk::IModule* CreateActionBar()
{
    return new ActionBar();
}

}
