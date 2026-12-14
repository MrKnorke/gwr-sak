// Port of GWToolbox++ HotkeysWindow / TBHotkey (MIT). Each hotkey: a key combination
// (keyboard or mouse 3-5), conditions (instance type, maps, profession, near an NPC) and
// one action. Hotkeys can also fire when you enter an outpost or explorable area, and
// can be sorted into groups that are switched on and off together.
#include "BuiltinModules.h"
#include "Core.h"
#include "ModuleManager.h"
#include "HotkeysApi.h"
#include "PconsApi.h"
#include "game/BuildLoader.h"
#include "game/ChatSuggest.h"
#include "game/GameText.h"
#include "game/GameUtil.h"

#include <gwr/KeyCombo.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <sstream>
#include <utility>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace hotkeys_impl {

// Saved as numbers: only append.
enum class Action : int {
    SendChat, UseItem, DropUseBuff, TargetNpc, Move, Dialog, ToggleModule, Pcons, LoadBuild, FlagHero,
    EquipItem, GameKey, CommandPet, ToggleGroup, ToggleAllWidgets, Count
};

constexpr std::array<const char*, static_cast<size_t>(Action::Count)> kActionNames = {
    "Send chat", "Use item", "Drop or use buff", "Target NPC", "Move to", "Send dialog", "Show/hide module", "Pcons on/off", "Load build", "Flag hero",
    "Equip item", "Send game key", "Command pet", "Hotkey group on/off", "All widgets on/off"};

// SendChat: the channel is saved as the first char of Hotkey::text.
constexpr char kChatChannels[] = {'!', '#', '@', '%', '$', '/'};
constexpr const char* kChatChannelNames[] = {"Local chat (all)", "Party chat", "Guild chat", "Alliance chat", "Trade chat", "Command (/)"};

int ChatChannelIndex(const std::string& text)
{
    if (text.empty()) return 0;
    const auto* end = std::end(kChatChannels);
    const auto* it = std::find(std::begin(kChatChannels), end, text.front());
    return it == end ? 0 : static_cast<int>(it - std::begin(kChatChannels));
}

// Message without its channel char.
std::string ChatBody(const std::string& text)
{
    if (text.empty()) return {};
    return std::ranges::find(kChatChannels, text.front()) != std::end(kChatChannels) ? text.substr(1) : text;
}

constexpr const char* kInstanceNames[] = {"Anywhere", "Outposts", "Explorable areas"};
constexpr const char* kToggleModes[] = {"Toggle", "On", "Off"};
constexpr const char* kProfessionNames[] = {"Any", "Warrior", "Ranger", "Monk", "Necromancer", "Mesmer", "Elementalist", "Assassin", "Ritualist", "Paragon", "Dervish"};
constexpr const char* kPetBehaviors[] = {"Fight", "Guard", "Avoid combat"};
// Index = GW::Constants::Bag; 0 is the equipped items (searched first when equipping by item).
constexpr const char* kBagNames[] = {"Equipped", "Backpack", "Belt pouch", "Bag 1", "Bag 2", "Equipment pack"};

struct Hotkey {
    std::string label;
    std::string keys;
    bool active = true;
    bool block_game = true;
    bool on_enter_outpost = false;
    bool on_enter_explorable = false;
    int instance = 0;    // 0 any, 1 outpost, 2 explorable
    int profession = 0;  // 0 any
    std::string map_ids;  // comma separated, empty = any map
    uint32_t near_npc = 0;     // NPC model id (Info module: Target model), 0 = no condition
    float near_range = 1012;   // gwinches; 1012 = earshot
    uint32_t group = 0;        // HotkeyGroup::id, 0 = no group

    int action = 0;
    std::string text;     // chat text (first char may be a channel: ! @ # $ % /), build code
    std::string ids;      // item model ids, skill id, npc model id, dialog id (hex ok)
    float x = 0, y = 0;   // move target
    bool to_target = false;
    std::string module;   // module id for ToggleModule
    int mode = 0;         // toggle / on / off
    int hero = 0;         // 0 all heroes, 1..7

    // EquipItem: by slot equips whatever lies there (same hotkey works on every
    // character); by item finds the chosen item wherever it is.
    bool equip_by_item = false;
    int bag = 1;                       // GW::Constants::Bag, 1 backpack .. 5 equipment pack
    int slot = 1;                      // 1..25
    uint32_t item_model = 0;
    std::vector<uint32_t> item_mods;   // the item's modifiers; tell items of one model apart
    std::string item_name;

    uint32_t game_key = GW::UI::ControlAction_ActivateWeaponSet1;  // GW::UI::ControlAction
    int behavior = 0;          // pet: fight, guard, avoid combat
    bool all_pets = false;     // pet: also your heroes' pets
    uint32_t target_group = 0; // ToggleGroup: HotkeyGroup::id
};

struct HotkeyGroup {
    uint32_t id = 0;
    std::string name;
    bool active = true;  // members only fire while their group is on
};

struct HotkeysSettings {
    std::vector<Hotkey> hotkeys;
    std::vector<HotkeyGroup> groups;
    bool show_message = true;
};

std::vector<uint32_t> ParseIds(const std::string& text)
{
    std::vector<uint32_t> out;
    std::stringstream ss(text);
    std::string token;
    while (std::getline(ss, token, ',')) {
        token = std::string(gwr::text::Trim(token));
        if (token.empty()) continue;
        try {
            out.push_back(static_cast<uint32_t>(std::stoul(token, nullptr, 0)));
        }
        catch (...) {
        }
    }
    return out;
}

// --- Game keys --------------------------------------------------------------------

struct GameKey {
    uint32_t action;
    std::string name;
};

// The game's control actions with names; GWToolbox reads them from the client, here
// they are listed by hand from GWCA's ControlAction enum.
const std::vector<GameKey>& GameKeys()
{
    static const std::vector<GameKey> keys = [] {
        using namespace GW::UI;
        std::vector<GameKey> k;
        const auto add = [&](uint32_t action, std::string name) { k.push_back({action, std::move(name)}); };
        for (uint32_t i = 0; i < 4; ++i) add(ControlAction_ActivateWeaponSet1 + i, std::format("Activate weapon set {}", i + 1));
        add(ControlAction_CycleEquipment, "Cycle weapon sets");
        for (uint32_t i = 0; i < 8; ++i) add(ControlAction_UseSkill1 + i, std::format("Use skill {}", i + 1));
        add(ControlAction_Interact, "Interact / attack");
        add(ControlAction_Follow, "Follow");
        add(ControlAction_Autorun, "Autorun");
        add(ControlAction_CancelAction, "Cancel action");
        add(ControlAction_DropItem, "Drop bundle");
        add(ControlAction_MoveForward, "Move forward");
        add(ControlAction_MoveBackward, "Move backward");
        add(ControlAction_StrafeLeft, "Strafe left");
        add(ControlAction_StrafeRight, "Strafe right");
        add(ControlAction_TurnLeft, "Turn left");
        add(ControlAction_TurnRight, "Turn right");
        add(ControlAction_ReverseDirection, "Reverse direction");
        add(ControlAction_TargetNearestEnemy, "Target nearest enemy");
        add(ControlAction_TargetNextEnemy, "Target next enemy");
        add(ControlAction_TargetPreviousEnemy, "Target previous enemy");
        add(ControlAction_TargetPriorityTarget, "Target called target");
        add(ControlAction_TargetAllyNearest, "Target nearest ally");
        add(ControlAction_TargetNearestItem, "Target nearest item");
        add(ControlAction_TargetNextItem, "Target next item");
        add(ControlAction_TargetPreviousItem, "Target previous item");
        add(ControlAction_TargetSelf, "Target yourself");
        add(ControlAction_ClearTarget, "Clear target");
        add(ControlAction_TargetPartyMemberNext, "Target next party member");
        add(ControlAction_TargetPartyMemberPrevious, "Target previous party member");
        for (uint32_t i = 0; i < 12; ++i) {
            add(i < 8 ? ControlAction_TargetPartyMember1 + i : ControlAction_TargetPartyMember9 + (i - 8), std::format("Target party member {}", i + 1));
        }
        add(ControlAction_CommandParty, "Command party (flag all)");
        add(ControlAction_ClearPartyCommands, "Clear party commands");
        for (uint32_t i = 0; i < 7; ++i) {
            add(i < 3 ? ControlAction_CommandHero1 + i : ControlAction_CommandHero4 + (i - 3), std::format("Command hero {}", i + 1));
        }
        add(ControlAction_OpenPetCommander, "Open pet commander");
        for (uint32_t i = 0; i < 7; ++i) {
            add(i < 3 ? ControlAction_OpenHeroCommander1 + i : ControlAction_OpenHeroCommander4 + (i - 3), std::format("Open hero {} commander", i + 1));
        }
        for (uint32_t i = 0; i < 7; ++i) {
            add(i < 3 ? ControlAction_OpenHero1PetCommander + i : ControlAction_OpenHero4PetCommander + (i - 3), std::format("Open hero {} pet commander", i + 1));
        }
        for (uint32_t hero = 0; hero < 7; ++hero) {
            const uint32_t first = hero < 3 ? ControlAction_Hero1Skill1 + hero * 8 : ControlAction_Hero4Skill1 + (hero - 3) * 8;
            for (uint32_t s = 0; s < 8; ++s) add(first + s, std::format("Hero {} use skill {}", hero + 1, s + 1));
        }
        add(ControlAction_CloseAllPanels, "Close all panels");
        add(ControlAction_ToggleInventoryWindow, "Toggle inventory");
        add(ControlAction_ToggleAllBags, "Toggle all bags");
        add(ControlAction_OpenBackpack, "Open backpack");
        add(ControlAction_OpenBelt, "Open belt pouch");
        add(ControlAction_OpenBag1, "Open bag 1");
        add(ControlAction_OpenBag2, "Open bag 2");
        add(ControlAction_OpenSkillsAndAttributes, "Open skills and attributes");
        add(ControlAction_OpenTemplateManager, "Open template manager");
        add(ControlAction_OpenSaveEquipmentTemplate, "Save equipment template");
        add(ControlAction_OpenSaveSkillTemplate, "Save skill template");
        add(ControlAction_OpenHero, "Open hero panel");
        add(ControlAction_OpenParty, "Open party search");
        add(ControlAction_OpenGuild, "Open guild");
        add(ControlAction_OpenFriends, "Open friends");
        add(ControlAction_OpenQuestLog, "Open quest log");
        add(ControlAction_OpenWorldMap, "Open world map");
        add(ControlAction_OpenMissionMap, "Open mission map");
        add(ControlAction_OpenScoreChart, "Open score chart");
        add(ControlAction_OpenOptions, "Open options");
        add(ControlAction_OpenAlliance, "Open alliance");
        add(ControlAction_OpenChat, "Open chat");
        add(ControlAction_ChatReply, "Reply to whisper");
        add(ControlAction_ReverseCamera, "Reverse camera");
        add(ControlAction_CameraZoomIn, "Zoom in");
        add(ControlAction_CameraZoomOut, "Zoom out");
        add(ControlAction_ShowOthers, "Show others");
        add(ControlAction_ShowTargets, "Show targets");
        add(ControlAction_Screenshot, "Screenshot");
        return k;
    }();
    return keys;
}

std::string GameKeyName(uint32_t action)
{
    const auto& keys = GameKeys();
    const auto it = std::ranges::find(keys, action, &GameKey::action);
    return it != keys.end() ? std::string(TR(it->name)) : std::format("action 0x{:X}", action);
}

// --- Equip item -------------------------------------------------------------------

bool IsEquippable(const GW::Item* item)
{
    if (!item) return false;
    using T = GW::Constants::ItemType;
    switch (item->type) {
    case T::Axe: case T::Boots: case T::Bow: case T::Chestpiece: case T::Offhand: case T::Gloves:
    case T::Hammer: case T::Headpiece: case T::Leggings: case T::Wand: case T::Shield: case T::Staff:
    case T::Sword: case T::Daggers: case T::Scythe: case T::Spear: case T::Costume_Headpiece: case T::Costume:
        return true;
    default:
        return false;
    }
}

bool IsEquipped(const GW::Item* item)
{
    return item && item->bag && item->bag->bag_type == GW::Constants::BagType::Equipped;
}

std::string ItemName(const GW::Item* item)
{
    const wchar_t* enc = item->single_item_name ? item->single_item_name : item->complete_name_enc ? item->complete_name_enc : item->name_enc;
    const std::string& name = enc ? game_text::Decode(enc) : std::string();
    return name.empty() ? std::format("Item {}", item->model_id) : name;
}

std::vector<uint32_t> ItemMods(const GW::Item* item)
{
    std::vector<uint32_t> mods;
    if (item->mod_struct) {
        for (uint32_t i = 0; i < item->mod_struct_size; ++i) mods.push_back(item->mod_struct[i].mod);
    }
    return mods;
}

bool MatchesItem(const Hotkey& h, const GW::Item* item)
{
    if (!item || item->model_id != h.item_model || item->mod_struct_size != h.item_mods.size()) return false;
    return ItemMods(item) == h.item_mods;
}

template <class F>
void ForEachBagItem(F&& f)
{
    GW::Bag** bags = GW::Items::GetBagArray();
    if (!bags) return;
    // Equipped first, then the inventory bags, as GWToolbox searches.
    constexpr GW::Constants::Bag kOrder[] = {GW::Constants::Bag::Equipped_Items, GW::Constants::Bag::Backpack, GW::Constants::Bag::Belt_Pouch,
                                             GW::Constants::Bag::Bag_1, GW::Constants::Bag::Bag_2, GW::Constants::Bag::Equipment_Pack};
    for (const auto b : kOrder) {
        const GW::Bag* bag = bags[static_cast<size_t>(b)];
        if (!bag || !bag->items.valid()) continue;
        for (const GW::Item* item : bag->items) {
            if (item && f(b, item)) return;
        }
    }
}

// --- Conditions -------------------------------------------------------------------

bool IsNearNpc(uint32_t model_id, float range)
{
    const auto* me = GW::Agents::GetControlledCharacter();
    const auto* agents = me ? GW::Agents::GetAgentArray() : nullptr;
    if (!agents) return false;
    for (const GW::Agent* a : *agents) {
        const auto* living = a ? a->GetAsAgentLiving() : nullptr;
        if (!living || living->login_number || living->player_number != model_id) continue;
        if (game_util::Distance(me->pos.x, me->pos.y, a->pos.x, a->pos.y) < range) return true;
    }
    return false;
}

class Hotkeys;
Hotkeys* g_hotkeys = nullptr;

class Hotkeys final : public sdk::ModuleBase<HotkeysSettings> {
public:
    Hotkeys() : ModuleBase("hotkeys") {}

    void __cdecl Initialize() override { g_hotkeys = this; }
    void __cdecl Terminate() override { g_hotkeys = nullptr; }

    // --- hotkeys_api
    std::vector<std::string> ApiList() const
    {
        std::vector<std::string> out;
        for (const auto& h : settings_.hotkeys) out.push_back(Describe(h));
        return out;
    }
    bool ApiRun(size_t index, const std::string& name)
    {
        if (index >= settings_.hotkeys.size() || (!name.empty() && Describe(settings_.hotkeys[index]) != name)) {
            const auto it = std::ranges::find_if(settings_.hotkeys, [&](const Hotkey& h) { return Describe(h) == name; });
            if (it == settings_.hotkeys.end()) {
                sdk::Toast(sdk::LogLevel::Warn, TRF("Hotkey \"{}\" no longer exists", name));
                return false;
            }
            index = static_cast<size_t>(it - settings_.hotkeys.begin());
        }
        if (const char* skip = UnmetCondition(settings_.hotkeys[index])) {
            sdk::Toast(sdk::LogLevel::Warn, TRF("{} ignored: {}", Describe(settings_.hotkeys[index]), skip));
            return false;
        }
        Queue(index);
        return true;
    }

    void OnSettingsLoaded() override { RebuildCombos(); }

    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t lparam) override
    {
        const uint32_t vk = keys::VirtualKeyFromMessage(message, wparam);
        if (!vk) return false;
        const bool repeat = (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && (lparam & (1 << 30));
        if (recording_ >= 0) {
            if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN) return true;
            if (vk == VK_ESCAPE) {
                recording_ = -1;
                return true;
            }
            if (static_cast<size_t>(recording_) < settings_.hotkeys.size()) {
                settings_.hotkeys[static_cast<size_t>(recording_)].keys = keys::DescribePressed(vk, lparam);
                RebuildCombos();
                RequestSave();
            }
            recording_ = -1;
            return true;
        }
        if (repeat) return false;
        bool block = false;
        for (size_t i = 0; i < settings_.hotkeys.size() && i < combos_.size(); ++i) {
            const auto& h = settings_.hotkeys[i];
            if (!h.active || !keys::Matches(combos_[i], vk)) continue;
            // Checked only once a hotkey matches, so the log says why a real press was ignored.
            const char* skip = GW::Chat::GetIsTyping()          ? "a game text field has focus"
                               : ImGui::GetIO().WantTextInput   ? "an overlay text field has focus"
                               : !GroupActive(h)                ? "its group is switched off"
                                                                : UnmetCondition(h);
            if (skip) {
                // Once per reason, so typing a bound letter in chat does not flood the log.
                if (skip != last_skip_) sdk::Log(sdk::LogLevel::Info, id_, "{} ignored: {}", Describe(h), skip);
                last_skip_ = skip;
                continue;
            }
            last_skip_ = nullptr;
            sdk::Log(sdk::LogLevel::Debug, id_, "{} triggered", Describe(h));
            Queue(i);
            block |= h.block_game;
        }
        return block;
    }

    void __cdecl Update(float) override
    {
        const auto type = GW::Map::GetInstanceType();
        const auto map = static_cast<uint32_t>(GW::Map::GetMapID());
        if (type != GW::Constants::InstanceType::Loading && (map != last_map_ || type != last_type_) && GW::Agents::GetControlledCharacter()) {
            last_map_ = map;
            last_type_ = type;
            for (size_t i = 0; i < settings_.hotkeys.size(); ++i) {
                const auto& h = settings_.hotkeys[i];
                const bool fire = (h.on_enter_outpost && type == GW::Constants::InstanceType::Outpost) ||
                                  (h.on_enter_explorable && type == GW::Constants::InstanceType::Explorable);
                if (h.active && fire && GroupActive(h) && !UnmetCondition(h)) Queue(i);
            }
        }
        std::deque<size_t> run;
        {
            std::scoped_lock lock(mutex_);
            run.swap(queue_);
        }
        for (const auto i : run) {
            if (i < settings_.hotkeys.size()) Execute(settings_.hotkeys[i]);
        }
        TickEquip();
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(540, 460), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Hotkeys##gwr"), visible)) {
            ImGui::End();
            return;
        }
        bool changed = false;
        if (ui::PrimaryButton(TR("Add hotkey"), "plus")) changed |= AddHotkey(0);
        ImGui::SameLine();
        if (ImGui::Button(TR("New group"))) {
            settings_.groups.push_back({NextGroupId(), std::format("Group {}", settings_.groups.size() + 1), true});
            changed = true;
        }
        ImGui::SameLine();
        ui::TextSecondary(TR("Hotkeys do nothing while you type in chat."));
        ImGui::Separator();

        int remove = -1, move_up = -1;
        for (size_t i = 0; i < settings_.hotkeys.size(); ++i) {
            if (FindGroup(settings_.hotkeys[i].group)) continue;  // drawn under its group
            changed |= DrawHotkey(i, &remove, &move_up);
        }
        int remove_group = -1;
        for (size_t g = 0; g < settings_.groups.size(); ++g) {
            auto& group = settings_.groups[g];
            ImGui::PushID(static_cast<int>(group.id) + 0x10000);
            changed |= ImGui::Checkbox("##group_active", &group.active);
            ui::HelpTooltip(TR("Hotkeys in a group only fire while the group is on."));
            ImGui::SameLine();
            const auto members = std::ranges::count(settings_.hotkeys, group.id, &Hotkey::group);
            const auto header = std::format("{} ({})###group", group.name.empty() ? TR("(unnamed group)") : group.name, members);
            if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::SetNextItemWidth(200);
                changed |= ImGui::InputTextWithHint("##group_name", TR("Group name"), &group.name);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Add hotkey here"))) changed |= AddHotkey(group.id);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Delete group"))) remove_group = static_cast<int>(g);
                ui::HelpTooltip(TR("Its hotkeys stay, without a group."));
                for (size_t i = 0; i < settings_.hotkeys.size(); ++i) {
                    if (settings_.hotkeys[i].group == group.id) changed |= DrawHotkey(i, &remove, &move_up);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        open_ = -1;
        if (move_up > 0) {
            // Swap with the previous hotkey shown in the same list (ungrouped or this group).
            const auto at = static_cast<size_t>(move_up);
            const auto gid = ListOf(settings_.hotkeys[at]);
            for (size_t j = at; j-- > 0;) {
                if (ListOf(settings_.hotkeys[j]) == gid) {
                    std::swap(settings_.hotkeys[at], settings_.hotkeys[j]);
                    changed = true;
                    break;
                }
            }
        }
        if (remove >= 0) {
            settings_.hotkeys.erase(settings_.hotkeys.begin() + remove);
            changed = true;
        }
        if (remove_group >= 0) {
            const auto gid = settings_.groups[static_cast<size_t>(remove_group)].id;
            for (auto& h : settings_.hotkeys) {
                if (h.group == gid) h.group = 0;
            }
            settings_.groups.erase(settings_.groups.begin() + remove_group);
            changed = true;
        }
        if (changed) {
            RebuildCombos();
            RequestSave();
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Show a message when a hotkey fires"), &settings_.show_message)) RequestSave();
        ImGui::Text(TR("%zu hotkeys in %zu groups. Edit them in the Hotkeys window."), settings_.hotkeys.size(), settings_.groups.size());
    }

private:
    struct PendingEquip {
        uint32_t item_id = 0;
        std::chrono::steady_clock::time_point start;
        std::chrono::steady_clock::time_point last_try;
    };

    std::string Describe(const Hotkey& h) const
    {
        if (!h.label.empty()) return h.label;
        switch (static_cast<Action>(h.action)) {
        case Action::SendChat: return TR("Chat: ") + h.text;
        case Action::UseItem: return TR("Use item ") + h.ids;
        case Action::DropUseBuff: return TR("Drop/use buff ") + game_text::SkillName(ParseIds(h.ids).empty() ? 0 : ParseIds(h.ids)[0]);
        case Action::TargetNpc: return TR("Target NPC ") + h.ids;
        case Action::Move: return h.to_target ? std::string(TR("Move to target")) : TRF("Move to {:.0f}, {:.0f}", h.x, h.y);
        case Action::Dialog: return TR("Dialog ") + h.ids;
        case Action::ToggleModule: return std::format("{} {}", TR(kToggleModes[std::clamp(h.mode, 0, 2)]), h.module);
        case Action::Pcons: return std::format("Pcons {}", TR(kToggleModes[std::clamp(h.mode, 0, 2)]));
        case Action::LoadBuild: return TR("Load build ") + h.text;
        case Action::FlagHero: return h.hero == 0 ? std::string(TR("Flag all heroes at target")) : TRF("Flag hero {} at target", h.hero);
        case Action::EquipItem:
            if (h.equip_by_item) return TR("Equip ") + (h.item_name.empty() ? std::string(TR("(no item chosen)")) : h.item_name);
            return TRF("Equip {} slot {}", TR(kBagNames[std::clamp(h.bag, 1, 5)]), h.slot);
        case Action::GameKey: return TR("Game key: ") + GameKeyName(h.game_key);
        case Action::CommandPet: return TRF("Pet: {}", TR(kPetBehaviors[std::clamp(h.behavior, 0, 2)]));
        case Action::ToggleGroup: {
            const auto* g = FindGroup(h.target_group);
            return TRF("{} group {}", TR(kToggleModes[std::clamp(h.mode, 0, 2)]), g ? g->name : std::string(TR("(none)")));
        }
        case Action::ToggleAllWidgets: return TRF("{} all widgets", TR(kToggleModes[std::clamp(h.mode, 0, 2)]));
        case Action::Count: break;
        }
        return "?";
    }

    bool DrawHotkey(size_t i, int* remove, int* move_up)
    {
        auto& h = settings_.hotkeys[i];
        bool changed = false;
        ImGui::PushID(static_cast<int>(i));
        changed |= ImGui::Checkbox("##active", &h.active);
        ImGui::SameLine();
        const bool valid = i < combos_.size() && combos_[i].valid();
        const auto header = std::format("{}  {}###hk", h.keys.empty() ? TR("(no key)") : h.keys, Describe(h));
        if (!valid && !h.keys.empty()) ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Error);
        if (open_ == static_cast<int>(i)) ImGui::SetNextItemOpen(true);
        const bool open = ImGui::CollapsingHeader(header.c_str());
        if (!valid && !h.keys.empty()) ImGui::PopStyleColor();
        if (open) {
            ImGui::Indent();
            changed |= DrawEditor(h, i, remove, move_up);
            ImGui::Unindent();
        }
        ImGui::PopID();
        return changed;
    }

    bool DrawEditor(Hotkey& h, size_t i, int* remove, int* move_up)
    {
        bool c = false;
        ImGui::SetNextItemWidth(180);
        c |= ImGui::InputTextWithHint("##keys", TR("e.g. Strg+F5, Mouse4"), &h.keys);
        ImGui::SameLine();
        if (ImGui::Button(recording_ == static_cast<int>(i) ? TR("Press a key... (Esc)") : TR("Record"))) recording_ = static_cast<int>(i);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Block key in game"), &h.block_game);
        c |= ImGui::InputTextWithHint(TR("Label"), "optional", &h.label);

        ImGui::SetNextItemWidth(200);
        c |= ImGui::Combo(TR("Action"), &h.action, i18n::TrArray(kActionNames).data(), static_cast<int>(kActionNames.size()));
        switch (static_cast<Action>(h.action)) {
        case Action::SendChat: {
            int channel = ChatChannelIndex(h.text);
            std::string body = ChatBody(h.text);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(160);
            const bool channel_changed = ImGui::Combo(TR("Channel"), &channel, i18n::TrArray(kChatChannelNames).data(), static_cast<int>(std::size(kChatChannelNames)));
            auto& suggest = suggest_[i];
            chat_suggest::BeforeInput(suggest);
            const bool body_changed = ImGui::InputTextWithHint(TR("Message"), channel == 5 ? TR("e.g. stuck, age") : TR("Text to send"), &body,
                                                               chat_suggest::kFlags, chat_suggest::Callback, &suggest);
            chat_suggest::Draw(suggest, channel == 5);
            // A leading slash makes it a command: switch to the command channel, which sends
            // the text without the slash.
            if (body_changed && body.starts_with('/')) {
                channel = 5;
                body.erase(0, 1);
            }
            if (channel_changed || body_changed) {
                h.text = kChatChannels[channel] + body;
                c = true;
            }
            break;
        }
        case Action::UseItem:
            c |= ImGui::InputTextWithHint(TR("Item model ids"), "e.g. 22752, 28431", &h.ids);
            ui::HelpTooltip(TR("Uses the first matching item in your bags. Model ids are on the wiki or in the Info module."));
            break;
        case Action::DropUseBuff:
            c |= ImGui::InputTextWithHint(TR("Skill id"), TR("e.g. 925 (Recall)"), &h.ids);
            ui::TextSecondary(TR("Drops the maintained enchantment if it is up, otherwise casts it on your target."));
            break;
        case Action::TargetNpc:
            c |= ImGui::InputTextWithHint(TR("NPC model id"), TR("Info module: Target model"), &h.ids);
            break;
        case Action::Move:
            c |= ImGui::Checkbox(TR("Move to current target"), &h.to_target);
            if (!h.to_target) {
                c |= ImGui::InputFloat("X", &h.x, 0, 0, "%.0f");
                c |= ImGui::InputFloat("Y", &h.y, 0, 0, "%.0f");
                if (ImGui::SmallButton(TR("Use my position"))) {
                    if (const auto* me = GW::Agents::GetControlledCharacter()) {
                        h.x = me->pos.x;
                        h.y = me->pos.y;
                        c = true;
                    }
                }
            }
            break;
        case Action::Dialog:
            c |= ImGui::InputTextWithHint(TR("Dialog id"), "e.g. 0x84", &h.ids);
            break;
        case Action::ToggleModule: {
            auto& modules = Modules();
            const auto& catalog = modules.Catalog();
            const auto current = std::ranges::find(catalog, h.module, &ModuleInfo::id);
            if (ImGui::BeginCombo(TR("Module"), current != catalog.end() ? TR(current->name) : TR("(choose)"))) {
                for (const auto& m : catalog) {
                    if (ImGui::Selectable(TR(m.name), m.id == h.module)) {
                        h.module = m.id;
                        c = true;
                    }
                }
                ImGui::EndCombo();
            }
            c |= ImGui::Combo(TR("Mode"), &h.mode, i18n::TrArray(kToggleModes).data(), 3);
            break;
        }
        case Action::Pcons:
            c |= ImGui::Combo(TR("Mode"), &h.mode, i18n::TrArray(kToggleModes).data(), 3);
            break;
        case Action::LoadBuild:
            c |= ImGui::InputTextWithHint(TR("Template code"), TR("or [Name;code]"), &h.text);
            break;
        case Action::FlagHero:
            c |= ImGui::SliderInt(TR("Hero (0 = all)"), &h.hero, 0, 7);
            ui::TextSecondary(TR("Flags at your target's position. Without a target the flag is removed."));
            break;
        case Action::EquipItem:
            c |= DrawEquipEditor(h);
            break;
        case Action::GameKey:
            c |= DrawGameKeyCombo(h);
            ui::TextSecondary(TR("Presses the game's own control, whatever key it is bound to in the game."));
            break;
        case Action::CommandPet:
            ImGui::SetNextItemWidth(200);
            c |= ImGui::Combo(TR("Behavior"), &h.behavior, i18n::TrArray(kPetBehaviors).data(), 3);
            c |= ImGui::Checkbox(TR("Also my heroes' pets"), &h.all_pets);
            break;
        case Action::ToggleGroup: {
            const auto* current = FindGroup(h.target_group);
            ImGui::SetNextItemWidth(200);
            if (ImGui::BeginCombo(TR("Group"), current ? current->name.c_str() : TR("(choose)"))) {
                for (const auto& g : settings_.groups) {
                    ImGui::PushID(static_cast<int>(g.id));
                    if (ImGui::Selectable(g.name.c_str(), g.id == h.target_group)) {
                        h.target_group = g.id;
                        c = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (settings_.groups.empty()) ui::TextSecondary(TR("Create a group with \"New group\" first."));
            c |= ImGui::Combo(TR("Mode"), &h.mode, i18n::TrArray(kToggleModes).data(), 3);
            break;
        }
        case Action::ToggleAllWidgets:
            c |= ImGui::Combo(TR("Mode"), &h.mode, i18n::TrArray(kToggleModes).data(), 3);
            ui::TextSecondary(TR("Shows or hides every enabled widget. Toggle brings back the ones that were visible before."));
            break;
        case Action::Count: break;
        }

        ImGui::SeparatorText(TR("Only when"));
        ImGui::SetNextItemWidth(160);
        c |= ImGui::Combo(TR("Where"), &h.instance, i18n::TrArray(kInstanceNames).data(), 3);
        ImGui::SetNextItemWidth(160);
        c |= ImGui::Combo(TR("Profession"), &h.profession, i18n::TrArray(kProfessionNames).data(), 11);
        c |= ImGui::InputTextWithHint(TR("Map ids"), TR("empty = every map"), &h.map_ids);
        c |= DrawNearNpcEditor(h);
        c |= ImGui::Checkbox(TR("Also fire when entering an outpost"), &h.on_enter_outpost);
        c |= ImGui::Checkbox(TR("Also fire when entering an explorable area"), &h.on_enter_explorable);

        const auto* group = FindGroup(h.group);
        ImGui::SetNextItemWidth(160);
        if (ImGui::BeginCombo(TR("Group"), group ? group->name.c_str() : TR("(no group)"))) {
            if (ImGui::Selectable(TR("(no group)"), !group)) {
                h.group = 0;
                c = true;
            }
            for (const auto& g : settings_.groups) {
                ImGui::PushID(static_cast<int>(g.id));
                if (ImGui::Selectable(g.name.c_str(), g.id == h.group)) {
                    h.group = g.id;
                    c = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }

        if (ImGui::SmallButton(TR("Run now"))) Queue(i);
        const auto list = ListOf(h);
        bool first = true;
        for (size_t j = 0; j < i; ++j) first &= ListOf(settings_.hotkeys[j]) != list;
        if (!first) {
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Move up"))) *move_up = static_cast<int>(i);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Delete"))) *remove = static_cast<int>(i);
        ImGui::Spacing();
        return c;
    }

    bool DrawEquipEditor(Hotkey& h)
    {
        bool c = false;
        int by = h.equip_by_item ? 1 : 0;
        ImGui::TextUnformatted(TR("Equip by:"));
        ImGui::SameLine();
        c |= ImGui::RadioButton(TR("Slot"), &by, 0);
        ui::HelpTooltip(TR("Equips whatever lies in that bag slot. The same hotkey works on every character."));
        ImGui::SameLine();
        c |= ImGui::RadioButton(TR("Item"), &by, 1);
        ui::HelpTooltip(TR("Finds the chosen item wherever it is in your bags."));
        h.equip_by_item = by == 1;
        if (!h.equip_by_item) {
            ImGui::SetNextItemWidth(160);
            if (ImGui::BeginCombo(TR("Bag"), TR(kBagNames[std::clamp(h.bag, 1, 5)]))) {
                for (int b = 1; b <= 5; ++b) {
                    if (ImGui::Selectable(TR(kBagNames[b]), h.bag == b)) {
                        h.bag = b;
                        c = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(160);
            if (ImGui::InputInt(TR("Slot (1-25)"), &h.slot)) {
                h.slot = std::clamp(h.slot, 1, 25);
                c = true;
            }
            return c;
        }
        ImGui::TextUnformatted(h.item_model ? h.item_name.c_str() : TR("No item chosen"));
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Choose..."))) ImGui::OpenPopup("choose_item");
        if (ImGui::BeginPopup("choose_item")) {
            int shown = 0;
            int last_bag = -1;
            ForEachBagItem([&](GW::Constants::Bag bag, const GW::Item* item) {
                if (!IsEquippable(item)) return false;
                if (static_cast<int>(bag) != last_bag) {
                    last_bag = static_cast<int>(bag);
                    ImGui::SeparatorText(TR(kBagNames[bag == GW::Constants::Bag::Equipped_Items ? 0 : static_cast<size_t>(bag)]));
                }
                const auto name = ItemName(item);
                ImGui::PushID(static_cast<int>(item->item_id));
                if (ImGui::Selectable(name.c_str(), MatchesItem(h, item))) {
                    h.item_model = item->model_id;
                    h.item_mods = ItemMods(item);
                    h.item_name = name;
                    c = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
                ++shown;
                return false;
            });
            if (!shown) ui::TextSecondary(TR("No weapons or armor in your bags."));
            ImGui::EndPopup();
        }
        return c;
    }

    static bool DrawGameKeyCombo(Hotkey& h)
    {
        static std::string filter;
        bool c = false;
        ImGui::SetNextItemWidth(260);
        if (ImGui::BeginCombo(TR("Game key"), GameKeyName(h.game_key).c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) {
                filter.clear();
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##filter", TR("Search"), &filter);
            for (const auto& key : GameKeys()) {
                if (!filter.empty() && !text::ContainsIgnoreCase(key.name, filter) && !text::ContainsIgnoreCase(TR(key.name), filter)) continue;
                if (ImGui::Selectable(TR(key.name), key.action == h.game_key)) {
                    h.game_key = key.action;
                    c = true;
                }
            }
            ImGui::EndCombo();
        }
        return c;
    }

    static bool DrawNearNpcEditor(Hotkey& h)
    {
        bool c = false;
        ImGui::SetNextItemWidth(100);
        c |= ImGui::InputScalar("##near_npc", ImGuiDataType_U32, &h.near_npc);
        ImGui::SameLine();
        ImGui::TextUnformatted(TR("Near NPC (model id, 0 = anywhere)"));
        ui::HelpTooltip(TR("Only fires within the range of an NPC with this model id (Info module: Target model)."));
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Use target"))) {
            const auto* t = GW::Agents::GetTarget();
            const auto* living = t ? t->GetAsAgentLiving() : nullptr;
            if (living && !living->login_number) {
                h.near_npc = living->player_number;
                c = true;
            }
            else {
                sdk::Toast(sdk::LogLevel::Warn, TR("Target an NPC first"));
            }
        }
        if (h.near_npc) {
            ImGui::SetNextItemWidth(100);
            if (ImGui::InputFloat(TR("Range (gwinches)"), &h.near_range, 0, 0, "%.0f")) {
                h.near_range = std::max(h.near_range, 0.0f);
                c = true;
            }
            ui::HelpTooltip(TR("Adjacent 166, nearby 252, in the area 322, earshot 1012, spellcasting 1248, compass 5000."));
        }
        return c;
    }

    bool AddHotkey(uint32_t group)
    {
        Hotkey h;
        h.group = group;
        settings_.hotkeys.push_back(std::move(h));
        open_ = static_cast<int>(settings_.hotkeys.size() - 1);
        return true;
    }

    uint32_t NextGroupId() const
    {
        uint32_t id = 0;
        for (const auto& g : settings_.groups) id = std::max(id, g.id);
        return id + 1;
    }

    const HotkeyGroup* FindGroup(uint32_t id) const
    {
        if (!id) return nullptr;
        const auto it = std::ranges::find(settings_.groups, id, &HotkeyGroup::id);
        return it != settings_.groups.end() ? &*it : nullptr;
    }

    HotkeyGroup* FindGroup(uint32_t id)
    {
        return const_cast<HotkeyGroup*>(std::as_const(*this).FindGroup(id));
    }

    // The list a hotkey is drawn in: its group, or 0 when it has none (or it was deleted).
    uint32_t ListOf(const Hotkey& h) const { return FindGroup(h.group) ? h.group : 0; }

    bool GroupActive(const Hotkey& h) const
    {
        const auto* g = FindGroup(h.group);
        return !g || g->active;
    }

    void RebuildCombos()
    {
        combos_.clear();
        for (const auto& h : settings_.hotkeys) combos_.push_back(keys::ParseCombo(h.keys));
    }

    void Queue(size_t i)
    {
        std::scoped_lock lock(mutex_);
        queue_.push_back(i);
    }

    // nullptr when the hotkey may fire here, else the reason it may not.
    static const char* UnmetCondition(const Hotkey& h)
    {
        const auto type = GW::Map::GetInstanceType();
        if (type == GW::Constants::InstanceType::Loading) return "the map is loading";
        if (h.instance == 1 && type != GW::Constants::InstanceType::Outpost) return "it only fires in outposts";
        if (h.instance == 2 && type != GW::Constants::InstanceType::Explorable) return "it only fires in explorable areas";
        if (h.profession > 0) {
            const auto* me = GW::Agents::GetControlledCharacter();
            if (!me || static_cast<int>(me->primary) != h.profession) return "it is for another profession";
        }
        if (!h.map_ids.empty()) {
            const auto ids = ParseIds(h.map_ids);
            if (std::ranges::find(ids, static_cast<uint32_t>(GW::Map::GetMapID())) == ids.end()) return "it is for other maps";
        }
        if (h.near_npc && h.near_range > 0 && !IsNearNpc(h.near_npc, h.near_range)) return "you are not near its NPC";
        return nullptr;
    }

    void Notify(const Hotkey& h) const
    {
        if (settings_.show_message) sdk::Toast(sdk::LogLevel::Debug, TR("Hotkey: ") + Describe(h));
    }

    const GW::Item* FindEquipItem(const Hotkey& h) const
    {
        if (!h.equip_by_item) {
            const auto bag_id = static_cast<GW::Constants::Bag>(std::clamp(h.bag, 1, 5));
            const GW::Bag* bag = GW::Items::GetBag(bag_id);
            if (!bag || !bag->items.valid() || h.slot < 1 || static_cast<size_t>(h.slot) > bag->items.size()) {
                sdk::Toast(sdk::LogLevel::Warn, TRF("Hotkey: no {} slot {}", kBagNames[static_cast<size_t>(bag_id)], h.slot));
                return nullptr;
            }
            const GW::Item* item = bag->items[static_cast<size_t>(h.slot) - 1];
            if (!item) sdk::Toast(sdk::LogLevel::Warn, TRF("Hotkey: {} slot {} is empty", kBagNames[static_cast<size_t>(bag_id)], h.slot));
            return item;
        }
        if (!h.item_model) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: no item chosen to equip"));
            return nullptr;
        }
        const GW::Item* found = nullptr;
        ForEachBagItem([&](GW::Constants::Bag, const GW::Item* item) {
            if (!MatchesItem(h, item)) return false;
            found = item;
            return true;
        });
        if (!found) sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: ") + h.item_name + TR(" is not in your bags"));
        return found;
    }

    // Equipping fails while casting, attacking or knocked down; like GWToolbox, keep
    // trying for a few seconds and step in place to break an attack.
    void TickEquip()
    {
        if (!equip_) return;
        const auto now = std::chrono::steady_clock::now();
        const auto fail = [&] {
            sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: could not equip the item"));
            equip_.reset();
        };
        if (now - equip_->start > std::chrono::seconds(5)) return fail();
        const GW::Item* item = GW::Items::GetItemById(equip_->item_id);
        if (!IsEquippable(item)) return fail();
        if (IsEquipped(item)) {
            equip_.reset();
            return;
        }
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me || !me->GetIsAlive()) return fail();
        const GW::Skillbar* bar = GW::SkillbarMgr::GetPlayerSkillbar();
        if (me->GetIsKnockedDown() || (bar && bar->cast_array.size()) || me->skill || !me->model_state) return;
        if (now - equip_->last_try < std::chrono::milliseconds(500)) return;
        equip_->last_try = now;
        if (me->GetIsIdle() || me->GetIsMoving()) GW::Items::EquipItem(item);
        else GW::Agents::Move(me->pos.x, me->pos.y);
    }

    void Execute(const Hotkey& h)
    {
        const auto ids = ParseIds(h.ids);
        switch (static_cast<Action>(h.action)) {
        case Action::SendChat: {
            const std::string body = ChatBody(h.text);
            if (body.empty()) return;
            game_util::QueueChat(kChatChannels[ChatChannelIndex(h.text)], text::Widen(body));
            break;
        }
        case Action::UseItem: {
            GW::Bag** bags = GW::Items::GetBagArray();
            if (!bags) return;
            for (auto b = static_cast<size_t>(GW::Constants::Bag::Backpack); b <= static_cast<size_t>(GW::Constants::Bag::Equipment_Pack); ++b) {
                if (!bags[b] || !bags[b]->items.valid()) continue;
                for (const GW::Item* item : bags[b]->items) {
                    if (item && std::ranges::find(ids, item->model_id) != ids.end()) {
                        GW::Items::UseItem(item);
                        Notify(h);
                        return;
                    }
                }
            }
            sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: item not found in your bags"));
            return;
        }
        case Action::DropUseBuff: {
            if (ids.empty()) return;
            const auto skill = static_cast<GW::Constants::SkillID>(ids[0]);
            if (const auto* buff = GW::Effects::GetPlayerBuffBySkillId(skill)) {
                GW::Effects::DropBuff(buff->buff_id);
            }
            else {
                const int slot = GW::SkillbarMgr::GetSkillSlot(skill);
                if (slot < 0) {
                    sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: that skill is not on your bar"));
                    return;
                }
                GW::SkillbarMgr::UseSkill(static_cast<uint32_t>(slot), GW::Agents::GetTargetId());
            }
            break;
        }
        case Action::TargetNpc: {
            if (ids.empty()) return;
            const auto* me = GW::Agents::GetControlledCharacter();
            const auto* agents = GW::Agents::GetAgentArray();
            if (!me || !agents) return;
            const GW::Agent* best = nullptr;
            float best_d = 0;
            for (const GW::Agent* a : *agents) {
                const auto* living = a ? a->GetAsAgentLiving() : nullptr;
                if (!living || living->GetIsDead() || std::ranges::find(ids, static_cast<uint32_t>(living->player_number)) == ids.end()) continue;
                const float d = game_util::Distance(me->pos.x, me->pos.y, a->pos.x, a->pos.y);
                if (!best || d < best_d) {
                    best = a;
                    best_d = d;
                }
            }
            if (!best) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: no such NPC nearby"));
                return;
            }
            GW::Agents::ChangeTarget(best);
            break;
        }
        case Action::Move: {
            float x = h.x, y = h.y;
            if (h.to_target) {
                const auto* t = GW::Agents::GetTarget();
                if (!t) return;
                x = t->pos.x;
                y = t->pos.y;
            }
            GW::Agents::Move(x, y);
            break;
        }
        case Action::Dialog:
            if (!ids.empty()) GW::Agents::SendDialog(ids[0]);
            break;
        case Action::ToggleModule: {
            if (h.module.empty()) return;
            auto& modules = Modules();
            auto& state = modules.GetProfile().modules[h.module];
            state.visible = h.mode == 0 ? !state.visible : h.mode == 1;
            modules.MarkProfileDirty();
            break;
        }
        case Action::Pcons:
            if (!pcons_api::Available()) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: the Pcons module is not enabled"));
                return;
            }
            pcons_api::SetMasterEnabled(h.mode == 0 ? !pcons_api::MasterEnabled() : h.mode == 1);
            sdk::Toast(sdk::LogLevel::Info, pcons_api::MasterEnabled() ? TR("Pcons enabled") : TR("Pcons disabled"));
            return;
        case Action::LoadBuild: {
            std::string name, code;
            if (build_loader::ParseChatBuild(h.text, &name, &code)) build_loader::LoadPlayer(code);
            break;
        }
        case Action::FlagHero: {
            const auto* t = GW::Agents::GetTarget();
            if (!t) {
                if (h.hero == 0) GW::PartyMgr::UnflagAll();
                else GW::PartyMgr::UnflagHero(static_cast<uint32_t>(h.hero));
            }
            else if (h.hero == 0) {
                GW::PartyMgr::FlagAll(GW::GamePos(t->pos.x, t->pos.y, t->pos.zplane));
            }
            else {
                GW::PartyMgr::FlagHero(static_cast<uint32_t>(h.hero), GW::GamePos(t->pos.x, t->pos.y, t->pos.zplane));
            }
            break;
        }
        case Action::EquipItem: {
            const GW::Item* item = FindEquipItem(h);
            if (!item) return;
            if (!IsEquippable(item)) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: ") + ItemName(item) + TR(" cannot be equipped"));
                return;
            }
            if (IsEquipped(item)) return;
            const auto now = std::chrono::steady_clock::now();
            equip_ = PendingEquip{item->item_id, now, now - std::chrono::seconds(1)};
            TickEquip();
            break;
        }
        case Action::GameKey: {
            const auto key = static_cast<GW::UI::ControlAction>(h.game_key);
            // As GWToolbox: some controls are handled by the game frame's child, others
            // by its parent; each ignores the ones it does not handle.
            if (GW::UI::Frame* frame = GW::UI::GetFrameByLabel(L"Game")) {
                GW::UI::Keypress(key, GW::UI::GetChildFrame(frame, 6));
                GW::UI::Keypress(key, GW::UI::GetParentFrame(frame));
            }
            else {
                GW::UI::Keypress(key);
            }
            break;
        }
        case Action::CommandPet: {
            const auto* me = GW::Agents::GetControlledCharacter();
            const auto* world = GW::GetWorldContext();
            if (!me || !world || !world->pets.valid()) return;
            // A hero's pet belongs to the hero; with all_pets every pet of the party is
            // commanded, as GWToolbox does.
            bool any = false;
            for (const auto& pet : world->pets) {
                if (!h.all_pets && pet.owner_agent_id != me->agent_id) continue;
                GW::PartyMgr::SetPetBehavior(pet.owner_agent_id, static_cast<GW::HeroBehavior>(std::clamp(h.behavior, 0, 2)));
                any = true;
            }
            if (!any) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: you have no pet"));
                return;
            }
            break;
        }
        case Action::ToggleGroup: {
            auto* g = FindGroup(h.target_group);
            if (!g) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Hotkey: that hotkey group no longer exists"));
                return;
            }
            g->active = h.mode == 0 ? !g->active : h.mode == 1;
            RequestSave();
            sdk::Toast(sdk::LogLevel::Info, TRF("Hotkey group {} {}", g->name, g->active ? "on" : "off"));
            return;
        }
        case Action::ToggleAllWidgets: {
            auto& modules = Modules();
            auto& profile = modules.GetProfile();
            std::vector<ModuleState*> widgets;
            std::vector<std::string> wids;
            bool any_visible = false;
            for (const auto& m : modules.Catalog()) {
                if (m.category != Category::Widget || !profile.IsEnabled(m.id)) continue;
                auto& state = profile.modules[m.id];
                widgets.push_back(&state);
                wids.push_back(m.id);
                any_visible |= state.visible;
            }
            const bool show = h.mode == 0 ? !any_visible : h.mode == 1;
            if (!show) {
                hidden_widgets_.clear();
                for (size_t i = 0; i < widgets.size(); ++i) {
                    if (widgets[i]->visible) hidden_widgets_.push_back(wids[i]);
                    widgets[i]->visible = false;
                }
            }
            else {
                // Back to what was shown before the last "off"; everything if nothing is remembered.
                for (size_t i = 0; i < widgets.size(); ++i) {
                    widgets[i]->visible = hidden_widgets_.empty() || std::ranges::find(hidden_widgets_, wids[i]) != hidden_widgets_.end();
                }
                hidden_widgets_.clear();
            }
            modules.MarkProfileDirty();
            sdk::Toast(sdk::LogLevel::Info, show ? TR("Widgets shown") : TR("Widgets hidden"));
            return;
        }
        case Action::Count: return;
        }
        Notify(h);
    }

    std::vector<keys::Combo> combos_;
    std::mutex mutex_;
    std::deque<size_t> queue_;
    std::vector<std::string> hidden_widgets_;  // widgets that were visible before "all widgets off"
    std::optional<PendingEquip> equip_;
    int recording_ = -1;
    int open_ = -1;
    std::map<size_t, chat_suggest::State> suggest_;  // command autocomplete of the chat message fields, by hotkey index
    const char* last_skip_ = nullptr;
    uint32_t last_map_ = 0;
    GW::Constants::InstanceType last_type_ = GW::Constants::InstanceType::Loading;
};

}

namespace hotkeys_api {

bool Available()
{
    return g_hotkeys != nullptr;
}

std::vector<std::string> List()
{
    return g_hotkeys ? g_hotkeys->ApiList() : std::vector<std::string>{};
}

bool Run(size_t index, const std::string& name)
{
    return g_hotkeys && g_hotkeys->ApiRun(index, name);
}

}

sdk::IModule* CreateHotkeys()
{
    return new Hotkeys();
}

}
