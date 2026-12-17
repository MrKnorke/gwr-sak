// Port of the GWToolbox++ InventoryManager (MIT), the parts that are most used:
//  - Ctrl+click an item to move it between your bags and Xunlai storage (in outposts),
//    completing existing stacks first, materials into the material storage;
//    Ctrl+Shift+click a stack to choose how many to move.
//  - Salvage all: Ctrl+click a salvage kit (or /salvage) lists the items it
//    would salvage, you untick what to keep, then they are salvaged one by one with
//    material salvage chosen automatically.
//  - Sort: merges partial stacks and orders your bags (or storage) by kind, rarity and
//    item (/sort, /sort storage). One move at a time, each confirmed by the game.
//  - Keep salvaging / identifying: after the first item salvaged or identified with a kit (or
//    a double-click on the kit in the overview), every item you click in your bags is salvaged
//    or identified with the same kit; right-click (or Esc) ends it.
//  - Inventory overview (/inventory): all bags, all storage panes or the material storage in
//    one grid, with what each item is worth (merchant and trader), what it salvages into and
//    which collectors trade for it (Guild Wars Wiki), Nicholas the Traveler included.
#include "BuiltinModules.h"
#include "DailyQuestsData.h"
#include "DailyRotation.h"
#include "InventoryLogic.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/GwDat.h"
#include "game/Http.h"
#include "game/PartyWindow.h"
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Hero.h>
#include "game/WikiCache.h"
#include "game/WorldOverlayLogic.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/ItemIDs.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Guild.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/GuildMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MerchantMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Packets/StoC.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include <imgui.h>

#include <Windows.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace inventory_manager_impl {

using Bag = GW::Constants::Bag;
using ItemType = GW::Constants::ItemType;
using Clock = std::chrono::steady_clock;
namespace inv = gwr::inventory;

// Account overview: what each character carries, remembered from outposts.
struct StoredItem {
    std::string name;
    uint32_t model_id = 0;
    uint32_t quantity = 1;
    std::string place;  // Bags, Equipped, Storage, Materials
    int group = -1;     // inv::Group, -1 = unknown (stored before the filters existed)
};

struct CharacterInventory {
    int64_t updated = 0;
    std::vector<StoredItem> items;
};

struct InventoryManagerSettings {
    bool move_on_ctrl_click = true;
    bool split_on_ctrl_shift_click = true;
    bool move_to_open_storage_pane = true;
    bool move_materials_to_open_storage_pane = false;
    bool salvage_all_on_ctrl_click = true;
    bool salvage_white = true;
    bool salvage_blue = true;
    bool salvage_purple = true;
    bool salvage_gold = false;
    bool salvage_rare_materials = false;
    bool salvage_from_backpack = true;
    bool salvage_from_belt_pouch = true;
    bool salvage_from_bag_1 = true;
    bool salvage_from_bag_2 = true;
    bool salvage_next_kit = true;
    bool sort_backpack = true;
    bool sort_belt_pouch = true;
    bool sort_bag_1 = true;
    bool sort_bag_2 = true;
    bool sort_merge_stacks = true;
    bool repeat_salvage = true;
    bool repeat_identify = true;
    bool drop_on_drag_out = true;  // overview: an item dragged out of the window and let go is dropped
    bool info_on_right_click = true;  // right-click an item in the game's bags / storage: item info menu
    // Slot overlay: colored frames around items in the game's own inventory window (GWToolbox Inventory Overlay)
    bool overlay_enabled = true;
    bool overlay_in_outpost = true;
    bool overlay_in_explorable = true;
    bool overlay_usable = true;
    bool overlay_starred = true;
    bool overlay_unidentified = false;
    bool overlay_blue = false;
    bool overlay_purple = false;
    bool overlay_gold = false;
    bool overlay_green = false;
    // Inventory overview window
    int overview_view = 0;          // OverviewView
    int overview_columns = 0;       // 0 = as many as fit
    float overview_tile = 44.0f;
    bool overview_pane_rows = true;  // every bag / storage pane starts a new row with its name
    bool overview_tile_values = true;
    bool overview_trader_prices = true;
    // Items marked with a star (see StarKey): never salvaged, sold, dropped or destroyed; moving them to storage asks first.
    std::vector<uint64_t> starred;
    // Account overview data (the former Account Inventory module)
    std::map<std::string, CharacterInventory> characters;
    std::vector<StoredItem> storage;  // shared Xunlai storage (account wide)
    int64_t storage_updated = 0;
};

// --- item facts (InventoryItem in GWToolbox)

const GW::ItemModifier* Modifier(const GW::Item* item, uint32_t identifier)
{
    for (size_t i = 0; item->mod_struct && i < item->mod_struct_size; ++i) {
        if (item->mod_struct[i].identifier() == identifier) return &item->mod_struct[i];
    }
    return nullptr;
}

uint32_t KitKind(const GW::Item* item)
{
    const auto* mod = Modifier(item, 0x25E8);
    return mod ? mod->arg1() : 0;  // 1 identification, 2 expert salvage, 3 salvage, 6 perfect salvage
}

bool IsSalvageKit(const GW::Item* item)
{
    const auto kind = KitKind(item);
    return kind == 2 || kind == 3;
}

bool IsIdentificationKit(const GW::Item* item)
{
    return KitKind(item) == 1;
}

bool IsLesserKit(const GW::Item* item)
{
    return KitKind(item) == 3;
}

// Any kit that salvages, perfect salvage kits included (Keep salvaging).
bool IsAnySalvageKit(const GW::Item* item)
{
    const auto kind = KitKind(item);
    return kind == 2 || kind == 3 || kind == 6;
}

bool IsRareMaterial(const GW::Item* item)
{
    const auto* mod = Modifier(item, 0x2508);
    return mod && mod->arg1() > 11;
}

bool IsIdentified(const GW::Item* item)
{
    return (item->interaction & 1) != 0;
}

bool IsGreen(const GW::Item* item)
{
    return (item->interaction & 0x10) != 0;
}

bool IsUsable(const GW::Item* item)
{
    return (item->interaction & 0x1000000) != 0;
}

inv::Rarity RarityOf(const GW::Item* item)
{
    if (IsGreen(item)) return inv::Rarity::Green;
    if ((item->interaction & 0x400000) != 0) return inv::Rarity::Purple;
    if ((item->interaction & 0x20000) != 0) return inv::Rarity::Gold;
    if (item->single_item_name && item->single_item_name[0] == 0xA3F) return inv::Rarity::Blue;
    return inv::Rarity::White;
}

bool IsWeapon(const GW::Item* item)
{
    switch (item->type) {
    case ItemType::Axe: case ItemType::Sword: case ItemType::Shield: case ItemType::Scythe: case ItemType::Bow: case ItemType::Wand:
    case ItemType::Staff: case ItemType::Offhand: case ItemType::Daggers: case ItemType::Hammer: case ItemType::Spear: return true;
    default: return false;
    }
}

bool IsArmor(const GW::Item* item)
{
    switch (item->type) {
    case ItemType::Headpiece: case ItemType::Chestpiece: case ItemType::Leggings: case ItemType::Boots: case ItemType::Gloves: return true;
    default: return false;
    }
}

bool IsInventoryItem(const GW::Item* item)
{
    return item->bag && (item->bag->IsInventoryBag() || item->bag->bag_type == GW::Constants::BagType::Equipped);
}

bool IsSalvagable(const GW::Item* item)
{
    if (!GW::Items::GetItemFormula(item)) return false;
    if (IsUsable(item) || IsGreen(item)) return false;
    if (!item->bag || (!item->bag->IsInventoryBag() && !item->bag->IsStorageBag())) return false;
    if (item->bag->bag_id() == Bag::Equipment_Pack) return false;
    switch (item->type) {
    case ItemType::Trophy: return RarityOf(item) == inv::Rarity::White && item->info_string && item->is_material_salvageable;
    case ItemType::Salvage:
    case ItemType::CC_Shards: return true;
    case ItemType::Materials_Zcoins: return item->is_material_salvageable != 0;
    default: break;
    }
    return IsWeapon(item) || IsArmor(item);
}

// Runes and insignias, unlike weapon upgrades, are sold by the rune traders: their mods
// have a Kamadan trader quote.
bool IsRuneOrInsignia(const GW::Item* item)
{
    std::vector<uint32_t> mods;
    for (size_t i = 0; item->mod_struct && i < item->mod_struct_size; ++i) mods.push_back(item->mod_struct[i].mod);
    return world_overlay::TraderPriceId(static_cast<uint32_t>(item->type), item->model_id, mods) != nullptr;
}

// Imperial, Battle, Ministerial and other commendations are spent like coins at the
// quartermasters. GWCA has no model ids for them, so they are told by their English name
// (empty until the game has decoded it).
bool IsCommendation(const GW::Item* item)
{
    const wchar_t* enc = item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
    if (!enc || !*enc) return false;
    return game_text::Decode(enc, game_text::kEnglish).find("Commendation") != std::string::npos;
}

inv::Group GroupOfKind(const GW::Item* item);

inv::Group GroupOf(const GW::Item* item)
{
    if (item->equipped) return inv::Group::WeaponSet;
    return GroupOfKind(item);
}

// The group by what the item is, ignoring whether it is part of the equipped weapon set.
inv::Group GroupOfKind(const GW::Item* item)
{
    if (IsCommendation(item)) return inv::Group::Currency;
    switch (item->type) {
    case ItemType::Kit:
    case ItemType::Key: return inv::Group::Kit;
    case ItemType::Usable:
    case ItemType::Scroll:
    case ItemType::Present: return inv::Group::Consumable;
    case ItemType::Rune_Mod: return IsRuneOrInsignia(item) ? inv::Group::Rune : inv::Group::Upgrade;
    case ItemType::Minipet: return inv::Group::Miniature;
    case ItemType::Gold_Coin: return inv::Group::Currency;
    case ItemType::Salvage:
    case ItemType::CC_Shards: return inv::Group::Salvage;
    case ItemType::Materials_Zcoins:
        if (!item->GetIsMaterial()) return inv::Group::Currency;  // Zaishen coins
        return IsRareMaterial(item) ? inv::Group::RareMaterial : inv::Group::Material;
    case ItemType::Trophy: return inv::Group::Trophy;
    case ItemType::Dye: return inv::Group::Dye;
    case ItemType::Quest_Item:
    case ItemType::Bundle:
    case ItemType::Storybook: return inv::Group::Quest;
    default: break;
    }
    if (IsWeapon(item)) return inv::Group::Weapon;
    if (IsArmor(item)) return inv::Group::Armor;
    return inv::Group::Other;
}

uint32_t DyeBits(const GW::Item* item)
{
    uint32_t bits = 0;
    memcpy(&bits, &item->dye, sizeof(item->dye));
    return bits;
}

// Dye vials share one icon (a red vial); the colour is in the item's dye data. 0 = not a dye.
ImU32 DyeColorOf(const GW::Item* item)
{
    if (!item || item->type != ItemType::Dye) return 0;
    switch (static_cast<int>(item->dye.dye1)) {
    case 2: return IM_COL32(0x2E, 0x5B, 0xFF, 0xFF);   // blue
    case 3: return IM_COL32(0x2E, 0xB8, 0x3C, 0xFF);   // green
    case 4: return IM_COL32(0x8A, 0x3C, 0xC8, 0xFF);   // purple
    case 5: return IM_COL32(0xD8, 0x2A, 0x2A, 0xFF);   // red
    case 6: return IM_COL32(0xF0, 0xD8, 0x2A, 0xFF);   // yellow
    case 7: return IM_COL32(0x7A, 0x4A, 0x24, 0xFF);   // brown
    case 8: return IM_COL32(0xF0, 0x8A, 0x1E, 0xFF);   // orange
    case 9: return IM_COL32(0xC4, 0xC8, 0xD0, 0xFF);   // silver
    case 10: return IM_COL32(0x16, 0x16, 0x1A, 0xFF);  // black
    case 11: return IM_COL32(0x80, 0x80, 0x84, 0xFF);  // gray
    case 12: return IM_COL32(0xF4, 0xF4, 0xF4, 0xFF);  // white
    case 13: return IM_COL32(0xF0, 0x7A, 0xB4, 0xFF);  // pink
    default: return 0;
    }
}

// Paints the dye colour over the vial's liquid (lower middle of the icon).
void DrawDyeLiquid(ImDrawList* draw, ImVec2 a, ImVec2 b, ImU32 color)
{
    if (!color) return;
    const float w = b.x - a.x, h = b.y - a.y;
    draw->AddRectFilled(ImVec2(a.x + w * 0.28f, a.y + h * 0.42f), ImVec2(a.x + w * 0.72f, a.y + h * 0.84f), color, w * 0.14f);
}

// Item ids change between sessions, so a star is remembered by what the item is: model, type and mods
// (plus the name for stackables). Identical copies of an item share their star. Identifying an item
// keeps its star: the name is left out for items that do not stack.
// Stars are per character: the character's name is part of the key, so a star never shows on another character.
uint64_t StarKey(const GW::Item* item)
{
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    for (const wchar_t* c = GW::PlayerMgr::GetPlayerName(); c && *c; ++c) mix(*c);
    mix(0xFFFF);
    mix(item->model_id);
    mix(item->model_file_id);
    mix(static_cast<uint64_t>(item->type));
    if (item->GetIsStackable()) {
        for (const wchar_t* c = item->name_enc; c && *c; ++c) mix(*c);
    }
    for (size_t i = 0; item->mod_struct && i < item->mod_struct_size; ++i) mix(item->mod_struct[i].mod);
    return h;
}

std::unordered_set<uint64_t>& StarSet()
{
    static std::unordered_set<uint64_t> set;
    return set;
}

bool IsStarred(const GW::Item* item)
{
    return item && StarSet().contains(StarKey(item));
}

// A five-pointed star, for starred tiles.
void DrawStar(ImDrawList* draw, ImVec2 c, float r, ImU32 fill)
{
    ImVec2 pts[10];
    for (int i = 0; i < 10; ++i) {
        const float angle = -1.5707963f + static_cast<float>(i) * 0.6283185f;
        const float rad = i % 2 == 0 ? r : r * 0.45f;
        pts[i] = ImVec2(c.x + std::cos(angle) * rad, c.y + std::sin(angle) * rad);
    }
    draw->AddConvexPolyFilled(pts, 10, fill);
    draw->AddPolyline(pts, 10, IM_COL32(0, 0, 0, 200), 1.0f, ImDrawFlags_Closed);
}

bool IsSameItem(const GW::Item* a, const GW::Item* b)
{
    if (!a || !b) return false;
    if (a->model_file_id && a->model_file_id != b->model_file_id) return false;
    if (a->type == ItemType::Dye && DyeBits(a) != DyeBits(b)) return false;
    if (!a->name_enc || !b->name_enc) return a->name_enc == b->name_enc;
    return wcscmp(a->name_enc, b->name_enc) == 0;
}

uint16_t MaxSlotSize(const GW::Bag* bag)
{
    return bag && bag->IsMaterialStorage() ? static_cast<uint16_t>(GW::Items::GetMaterialStorageStackSize()) : 250;
}

bool IsMapReady()
{
    return GW::Map::GetInstanceType() != GW::Constants::InstanceType::Loading && !GW::Map::GetIsObserving();
}

std::string ItemName(const GW::Item* item)
{
    const wchar_t* enc = item->complete_name_enc ? item->complete_name_enc : item->name_enc;
    std::string name = enc ? game_text::Decode(enc) : std::string();
    if (name.empty()) name = std::format("Item {}", item->model_id);
    return name;
}

ImU32 RarityColor(inv::Rarity r)
{
    switch (r) {
    case inv::Rarity::Blue: return IM_COL32(153, 238, 255, 255);
    case inv::Rarity::Purple: return IM_COL32(187, 137, 237, 255);
    case inv::Rarity::Gold: return IM_COL32(255, 204, 86, 255);
    case inv::Rarity::Green: return IM_COL32(25, 200, 25, 255);
    default: return ui::color::Text;
    }
}

// --- item details for the overview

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

// English name for the wiki: the singular of stackables, the base name (no prefix/suffix) of the rest.
std::string WikiName(const GW::Item* item)
{
    const wchar_t* enc = item->GetIsStackable() && item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
    if (!enc || !*enc) return {};
    const std::string& name = game_text::Decode(enc, game_text::kEnglish);
    return name == " " ? std::string() : name;
}

// Name as the game shows it, without the stack size.
std::string DisplayName(const GW::Item* item)
{
    if (item->single_item_name && *item->single_item_name) {
        const std::string& name = game_text::Decode(item->single_item_name);
        if (!name.empty() && name != " ") return name;
    }
    return ItemName(item);
}

// --- slot overlay: the game's inventory slot frames (InvSlot.cpp), tracked by id as they are created and destroyed

GW::UI::UIInteractionCallback g_slot_func = nullptr;
GW::UI::UIInteractionCallback g_slot_ret = nullptr;
std::mutex g_slot_mutex;
std::vector<uint32_t> g_slot_frames;

void __cdecl OnInventorySlot(GW::UI::InteractionMessage* message, void* wparam, void* lparam)
{
    GW::Hook::EnterHook();
    if (message && message->message_id == GW::UI::UIMessage::kDestroyFrame) {
        std::lock_guard lock(g_slot_mutex);
        std::erase(g_slot_frames, message->frame_id);
    }
    g_slot_ret(message, wparam, lparam);
    if (message && message->message_id == GW::UI::UIMessage::kInitFrame) {
        std::lock_guard lock(g_slot_mutex);
        g_slot_frames.push_back(message->frame_id);
    }
    GW::Hook::LeaveHook();
}

void InstallSlotHook()
{
    if (g_slot_func) return;
    const uintptr_t assertion = GW::Scanner::FindAssertion("InvSlot.cpp", "!m_dragOverlayTexture", 0, 0);
    const uintptr_t func = assertion ? GW::Scanner::ToFunctionStart(assertion, 0xfff) : 0;
    if (!func) {
        sdk::Log(sdk::LogLevel::Warn, "inventory_manager", "inventory slot callback not found: no slot overlay");
        return;
    }
    g_slot_func = reinterpret_cast<GW::UI::UIInteractionCallback>(func);
    if (GW::Hook::CreateHook(&g_slot_func, &OnInventorySlot, &g_slot_ret) != 0) {
        sdk::Log(sdk::LogLevel::Warn, "inventory_manager", "could not hook the inventory slot callback");
        g_slot_func = nullptr;
        return;
    }
    GW::Hook::EnableHooks(g_slot_func);
}

void RemoveSlotHook()
{
    if (!g_slot_func) return;
    GW::Hook::DisableHooks(g_slot_func);
    GW::Hook::RemoveHook(g_slot_func);
    g_slot_func = nullptr;
    std::lock_guard lock(g_slot_mutex);
    g_slot_frames.clear();
}

// --- merchant sell list: starred items get no row (GWToolbox "hide from merchant window")

using AddVendorRowFn = void(__fastcall*)(void* ecx, void* edx, uint32_t frame, uint32_t item_id);
AddVendorRowFn g_vendor_row_func = nullptr;
AddVendorRowFn g_vendor_row_ret = nullptr;
std::atomic<GW::Merchant::TransactionType> g_vendor_tab{};  // tab the vendor window shows (kVendorWindow)

void __fastcall OnAddVendorRow(void* ecx, void* edx, uint32_t frame, uint32_t item_id)
{
    GW::Hook::EnterHook();
    const auto tab = g_vendor_tab.load();
    const bool sell_tab = tab == GW::Merchant::TransactionType::MerchantSell || tab == GW::Merchant::TransactionType::TraderSell;
    if (!(sell_tab && IsStarred(GW::Items::GetItemById(item_id)))) g_vendor_row_ret(ecx, edx, frame, item_id);
    GW::Hook::LeaveHook();
}

void InstallVendorRowHook()
{
    if (g_vendor_row_func) return;
    const uintptr_t found = GW::Scanner::Find("\x83\xc4\x04\x80\x78\x04\x06\x0f\x84\xd3\x00\x00\x00\x6a\x02\xff\x37", nullptr, -0x10);
    if (!found) {
        sdk::Log(sdk::LogLevel::Warn, "inventory_manager", "merchant list row function not found: starred items stay in the sell list");
        return;
    }
    g_vendor_row_func = reinterpret_cast<AddVendorRowFn>(found);
    if (GW::Hook::CreateHook(&g_vendor_row_func, &OnAddVendorRow, &g_vendor_row_ret) != 0) {
        sdk::Log(sdk::LogLevel::Warn, "inventory_manager", "could not hook the merchant list row function");
        g_vendor_row_func = nullptr;
        return;
    }
    GW::Hook::EnableHooks(g_vendor_row_func);
}

void RemoveVendorRowHook()
{
    if (!g_vendor_row_func) return;
    GW::Hook::DisableHooks(g_vendor_row_func);
    GW::Hook::RemoveHook(g_vendor_row_func);
    g_vendor_row_func = nullptr;
}

const GW::Item* SlotItem(const GW::UI::Frame* frame)
{
    if (!(frame && frame->tooltip_info && frame->tooltip_info->payload && frame->tooltip_info->payload_len >= sizeof(uint32_t))) return nullptr;
    return GW::Items::GetItemById(frame->tooltip_info->payload[0]);
}

struct NicholasVisit {
    size_t weeks = 0;  // 0 = this week
    uint32_t quantity = 0;
    GW::Constants::MapID map = GW::Constants::MapID::None;
};

// When Nicholas the Traveler next collects this item (he wants it by its plural name).
std::optional<NicholasVisit> NextNicholasVisit(const GW::Item* item)
{
    if (!item->name_enc || !*item->name_enc) return std::nullopt;
    constexpr size_t count = std::size(daily::kNicholasTraveller);
    const size_t now = daily::Index(std::time(nullptr), daily::kNicholasEpoch, daily::kWeek, count);
    std::optional<NicholasVisit> best;
    for (size_t i = 0; i < count; ++i) {
        const auto& e = daily::kNicholasTraveller[i];
        if (!e.name || wcscmp(e.name, item->name_enc) != 0) continue;
        const size_t weeks = inv::WeeksUntil(i, now, count);
        if (!best || weeks < best->weeks) best = NicholasVisit{weeks, e.quantity, e.map};
    }
    return best;
}

// --- moving items (move_item_to_storage / move_item_to_inventory in GWToolbox)
//
// Several moves can be sent in one frame before the game updates the bags, so moves
// still on their way are remembered per target slot.

class Mover {
public:
    // Returns how many were not moved.
    uint16_t Move(const GW::Item* item, uint16_t quantity, const InventoryManagerSettings& s)
    {
        uint16_t remaining = std::min(item->quantity, quantity);
        const bool unclaimed = item->bag && item->bag->bag_id() == Bag::Unclaimed_Items;
        if (IsInventoryItem(item)) {
            remaining -= ToStorage(item, remaining, s);
        }
        else {
            remaining -= ToInventory(item, remaining);
            if (remaining && unclaimed) remaining -= ToStorage(item, remaining, s);
        }
        pending_.clear();
        return remaining;
    }

    uint16_t ToInventory(const GW::Item* item, uint16_t quantity)
    {
        const uint16_t to_move = std::min(item->quantity, quantity);
        uint16_t remaining = to_move;
        remaining -= CompleteStacks(item, Bag::Backpack, Bag::Bag_2, remaining);
        while (remaining) {
            const uint16_t moved = ToEmptySlot(item, Bag::Backpack, Bag::Bag_2, remaining);
            if (!moved) break;
            remaining -= moved;
        }
        return to_move - remaining;
    }

    // Every material in the bags into the material storage, like the Xunlai window's button.
    // Returns {stacks moved (fully or partly), stacks left because their slot is full}.
    std::pair<int, int> StoreAllMaterials()
    {
        int moved = 0, full = 0;
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Bag_2); ++id) {
            GW::Bag* bag = GW::Items::GetBag(static_cast<Bag>(id));
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!item || !item->GetIsMaterial() || GW::Items::GetMaterialSlot(item) == GW::Constants::MaterialSlot::Count) continue;
                if (IsStarred(item)) continue;
                if (ToMaterialStorage(item)) ++moved;
                else ++full;
            }
        }
        pending_.clear();
        return {moved, full};
    }

private:
    struct Pending {
        uint32_t item_id = 0;
        uint16_t quantity = 0;
        Clock::time_point at;
    };

    static uint32_t Key(Bag bag, size_t slot) { return static_cast<uint32_t>(bag) << 16 | static_cast<uint32_t>(slot); }

    const Pending* Find(Bag bag, size_t slot) const
    {
        const auto it = pending_.find(Key(bag, slot));
        if (it == pending_.end() || Clock::now() - it->second.at > std::chrono::seconds(3)) return nullptr;
        return &it->second;
    }

    uint16_t PendingQuantity(Bag bag, size_t slot) const
    {
        const auto* p = Find(bag, slot);
        return p ? p->quantity : 0;
    }

    void AddPending(Bag bag, size_t slot, uint16_t quantity, uint32_t item_id)
    {
        auto& p = pending_[Key(bag, slot)];
        p = {item_id, static_cast<uint16_t>(PendingQuantity(bag, slot) + quantity), Clock::now()};
    }

    uint16_t ToMaterialStorage(const GW::Item* item)
    {
        const auto material = GW::Items::GetMaterialSlot(item);
        if (material == GW::Constants::MaterialSlot::Count) return 0;
        const auto slot = static_cast<uint32_t>(material);
        const GW::Bag* pane = GW::Items::GetBag(Bag::Material_Storage);
        if (!pane) return 0;
        int space = MaxSlotSize(pane);
        if (const GW::Item* existing = GW::Items::GetItemBySlot(pane, slot + 1)) space -= existing->quantity;
        space -= PendingQuantity(Bag::Material_Storage, slot);
        const auto will_move = static_cast<uint16_t>(std::clamp<int>(item->quantity, 0, std::max(space, 0)));
        if (will_move) {
            AddPending(Bag::Material_Storage, slot, will_move, item->item_id);
            GW::Items::MoveItem(item, Bag::Material_Storage, slot, will_move);
        }
        return will_move;
    }

    uint16_t CompleteStacks(const GW::Item* item, Bag first, Bag last, uint16_t quantity)
    {
        if (!item->GetIsStackable()) return 0;
        const uint16_t to_move = std::min(item->quantity, quantity);
        uint16_t remaining = to_move;
        for (auto id = static_cast<int>(first); id <= static_cast<int>(last) && remaining; ++id) {
            const auto bag_id = static_cast<Bag>(id);
            GW::Bag* bag = GW::Items::GetBag(bag_id);
            if (!bag || !bag->items.valid()) continue;
            const uint16_t max = MaxSlotSize(bag);
            for (size_t slot = 0; slot < bag->items.size() && remaining; ++slot) {
                const GW::Item* other = bag->items[slot];
                if (!other || other == item || !IsSameItem(item, other) || other->quantity >= max) continue;
                const int available = max - other->quantity - PendingQuantity(bag_id, slot);
                const auto will_move = static_cast<uint16_t>(std::clamp<int>(available, 0, remaining));
                if (!will_move) continue;
                GW::Items::MoveItem(item, other, will_move);
                AddPending(bag_id, slot, will_move, item->item_id);
                remaining -= will_move;
            }
        }
        return to_move - remaining;
    }

    uint16_t ToEmptySlot(const GW::Item* item, Bag first, Bag last, uint16_t quantity)
    {
        quantity = std::min(item->quantity, quantity);
        for (auto id = static_cast<int>(first); id <= static_cast<int>(last); ++id) {
            const auto bag_id = static_cast<Bag>(id);
            GW::Bag* bag = GW::Items::GetBag(bag_id);
            if (!bag || !bag->items.valid()) continue;
            const uint16_t max = MaxSlotSize(bag);
            for (size_t slot = 0; slot < bag->items.size(); ++slot) {
                if (bag->items[slot]) continue;
                const auto* pending = Find(bag_id, slot);
                if (pending) {
                    // Empty, but something is already on its way here: only the same stackable item may join it.
                    if (!item->GetIsStackable() || !IsSameItem(item, GW::Items::GetItemById(pending->item_id))) continue;
                }
                const int available = max - (pending ? pending->quantity : 0);
                const auto will_move = static_cast<uint16_t>(std::clamp<int>(available, 0, quantity));
                if (!will_move) continue;
                AddPending(bag_id, slot, will_move, item->item_id);
                GW::Items::MoveItem(item, bag, static_cast<uint32_t>(slot), will_move);
                return will_move;
            }
        }
        return 0;
    }

    uint16_t ToStoragePage(const GW::Item* item, GW::Constants::StoragePane page, uint16_t quantity)
    {
        const uint16_t to_move = std::min(item->quantity, quantity);
        uint16_t remaining = to_move;
        if (page == GW::Constants::StoragePane::Material_Storage) {
            if (!item->GetIsMaterial()) return 0;
            remaining -= ToMaterialStorage(item);
        }
        if (page > GW::Constants::StoragePane::Storage_14) return to_move - remaining;
        const auto bag = static_cast<Bag>(static_cast<int>(Bag::Storage_1) + static_cast<int>(page));
        if (remaining) remaining -= CompleteStacks(item, bag, bag, remaining);
        if (remaining) remaining -= ToEmptySlot(item, bag, bag, remaining);
        return to_move - remaining;
    }

    uint16_t ToStorage(const GW::Item* item, uint16_t quantity, const InventoryManagerSettings& s)
    {
        const uint16_t to_move = std::min(item->quantity, quantity);
        uint16_t remaining = to_move;
        const bool storage_open = GW::Items::GetIsStorageOpen();
        if (remaining && storage_open && item->GetIsMaterial() && s.move_materials_to_open_storage_pane) {
            remaining -= ToStoragePage(item, GW::Items::GetStoragePage(), remaining);
        }
        if (remaining && item->GetIsMaterial()) remaining -= ToMaterialStorage(item);
        if (remaining && storage_open && s.move_to_open_storage_pane) {
            remaining -= ToStoragePage(item, GW::Items::GetStoragePage(), remaining);
        }
        if (remaining) remaining -= CompleteStacks(item, Bag::Storage_1, Bag::Storage_14, remaining);
        while (remaining) {
            const uint16_t moved = ToEmptySlot(item, Bag::Storage_1, Bag::Storage_14, remaining);
            if (!moved) break;
            remaining -= moved;
        }
        return to_move - remaining;
    }

    std::unordered_map<uint32_t, Pending> pending_;
};

// --- the module

struct SalvageCandidate {
    uint32_t item_id = 0;
    Bag bag = Bag::None;
    uint32_t slot = 0;
    std::string name;
    inv::Rarity rarity = inv::Rarity::White;
    bool proceed = true;
    std::string wiki_name;  // English, for the wiki
    // Names are decoded by the game in the background: until then they are empty, so keep the
    // encoded strings and decode again while drawing.
    std::wstring name_enc;
    std::wstring wiki_enc;
    uint32_t model_id = 0;
    bool name_final = false;

    void ResolveNames()
    {
        if (!name_final && !name_enc.empty()) {
            if (const std::string& decoded = game_text::Decode(name_enc); !decoded.empty()) {
                name = decoded;
                name_final = true;
            }
        }
        if (name.empty()) name = std::format("Item {}", model_id);
        if (wiki_name.empty() && !wiki_enc.empty()) {
            const std::string& w = game_text::Decode(wiki_enc, game_text::kEnglish);
            if (!w.empty() && w != " ") wiki_name = w;
        }
    }
};

enum class OverviewView : int { Bags, Storage, Materials, Everything };

// One slot of the overview grid, copied out of the game so storage stays visible (as last
// seen) where Xunlai cannot be reached.
struct Tile {
    uint32_t item_id = 0;  // 0: empty slot
    Bag bag = Bag::None;
    uint32_t slot = 0;
    uint32_t icon_file = 0;
    ImU32 dye_color = 0;  // dye vials: liquid colour, 0 = none
    ItemType type = ItemType::Unknown;
    inv::Rarity rarity = inv::Rarity::White;
    uint16_t quantity = 0;
    uint16_t value = 0;  // what a merchant pays for one
    bool identified = true;
    bool material = false;
    bool rare_material = false;
    bool kit = false;
    bool starred = false;
    uint64_t star_key = 0;
    std::string name;       // as the game shows it
    std::string wiki_name;  // English, for the wiki
    std::string search;     // lower case name + wiki name
    std::wstring info_enc;  // the game's encoded item description (damage, mods, requirements)
    const char* trader_id = nullptr;  // Kamadan trader quote id (materials, runes, insignias)
    std::vector<uint32_t> salvage;    // material slots it salvages into
    std::optional<NicholasVisit> nicholas;
    uint32_t trader_price = 0;  // quote for one (common materials: for 10), 0 = none
};

struct Pane {
    Bag bag = Bag::None;
    std::string title;
    std::vector<Tile> tiles;
    bool stale = false;  // storage seen earlier, not readable here
};

// Used on another item (the game asks which one): runes, insignias, weapon upgrades, dyes.
bool NeedsTargetItem(ItemType type)
{
    return type == ItemType::Rune_Mod || type == ItemType::Dye;
}

bool EquipsOnUse(ItemType type)
{
    switch (type) {
    case ItemType::Axe: case ItemType::Boots: case ItemType::Bow: case ItemType::Chestpiece: case ItemType::Offhand:
    case ItemType::Gloves: case ItemType::Hammer: case ItemType::Headpiece: case ItemType::Leggings: case ItemType::Wand:
    case ItemType::Shield: case ItemType::Staff: case ItemType::Sword: case ItemType::Daggers: case ItemType::Scythe:
    case ItemType::Spear: case ItemType::Costume_Headpiece: case ItemType::Costume:
        return true;
    default:
        return false;
    }
}

// What a hero can be given: weapons, off-hands and shields (heroes keep their own armor).
bool IsHeroEquippable(ItemType type)
{
    switch (type) {
    case ItemType::Axe: case ItemType::Bow: case ItemType::Offhand: case ItemType::Hammer: case ItemType::Wand:
    case ItemType::Shield: case ItemType::Staff: case ItemType::Sword: case ItemType::Daggers: case ItemType::Scythe:
    case ItemType::Spear:
        return true;
    default:
        return false;
    }
}

const char* BagTitle(Bag bag)
{
    switch (bag) {
    case Bag::Backpack: return "Backpack";
    case Bag::Belt_Pouch: return TR("Belt Pouch");
    case Bag::Bag_1: return TR("Bag 1");
    case Bag::Bag_2: return TR("Bag 2");
    case Bag::Equipment_Pack: return "Equipment Pack";
    case Bag::Material_Storage: return TR("Material Storage");
    default: return nullptr;
    }
}

// The Equipped_Items bag, by index (GetItemBySlot counts from 1).
enum EquippedIndex : uint32_t {
    kEqWeapon,
    kEqOffhand,
    kEqChest,
    kEqLegs,
    kEqHead,
    kEqFeet,
    kEqHands,
    kEqCostume,
    kEqCostumeHead,
    kEquippedSlots
};

Tile MakeTile(const GW::Item* item, Bag bag, uint32_t slot)
{
    Tile t;
    t.bag = bag;
    t.slot = slot;
    if (!item) return t;
    t.item_id = item->item_id;
    t.icon_file = IconFileId(item);
    t.dye_color = DyeColorOf(item);
    t.type = item->type;
    t.rarity = RarityOf(item);
    t.quantity = item->quantity;
    t.value = item->value;
    t.identified = IsIdentified(item) || t.rarity == inv::Rarity::White;
    t.material = item->GetIsMaterial();
    t.rare_material = IsRareMaterial(item);
    t.kit = KitKind(item) != 0;
    t.star_key = StarKey(item);
    t.starred = StarSet().contains(t.star_key);
    t.name = DisplayName(item);
    t.wiki_name = WikiName(item);
    t.search = text::ToLowerAscii(t.name + "\n" + t.wiki_name);
    if (item->info_string) t.info_enc = item->info_string;
    std::vector<uint32_t> mods;
    for (size_t i = 0; item->mod_struct && i < item->mod_struct_size; ++i) mods.push_back(item->mod_struct[i].mod);
    t.trader_id = world_overlay::TraderPriceId(static_cast<uint32_t>(item->type), item->model_id, mods);
    if (IsSalvagable(item)) {
        if (const auto* formula = GW::Items::GetItemFormula(item)) {
            for (uint32_t i = 0; formula->material_cost_buffer && i < formula->material_cost_count; ++i) {
                const auto material = static_cast<uint32_t>(formula->material_cost_buffer[i].material);
                if (inv::MaterialName(material) && std::ranges::find(t.salvage, material) == t.salvage.end()) t.salvage.push_back(material);
            }
        }
    }
    t.nicholas = NextNicholasVisit(item);
    return t;
}

// Item types worth a wiki lookup while hovering: the ones collectors and traders take.
bool MayHaveCollectors(const Tile& t)
{
    switch (t.type) {
    case ItemType::Trophy:
    case ItemType::Usable:
    case ItemType::Quest_Item:
    case ItemType::CC_Shards:
    case ItemType::Present: return true;
    case ItemType::Materials_Zcoins: return !t.material;
    default: return t.nicholas.has_value();
    }
}

// Wiki page of the trader that buys and sells the item, if it is traded for gold.
const char* TraderPage(const Tile& t)
{
    if (!t.trader_id) return nullptr;
    if (t.type == ItemType::Materials_Zcoins) return t.rare_material ? "Rare Material Trader" : "Material Trader";
    if (t.type == ItemType::Rune_Mod) return "Rune Trader";
    return "Trader";
}

class InventoryManager;
InventoryManager* g_inventory = nullptr;

class InventoryManager final : public sdk::ModuleBase<InventoryManagerSettings> {
public:
    InventoryManager() : ModuleBase("inventory_manager") {}

    void __cdecl Initialize() override
    {
        g_inventory = this;
        InstallSlotHook();
        InstallVendorRowHook();
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kVendorWindow,
                                          [](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
                                              if (wparam) g_vendor_tab = static_cast<const GW::UI::UIPacket::kVendorWindow*>(wparam)->transaction_type;
                                          }, -0x8000);
        GW::Items::RegisterItemClickCallback(&click_entry_, [this](GW::HookStatus* status, GW::UI::UIPacket::kMouseAction* action, GW::Item* item) {
            OnItemClick(status, action, item);
        });
        GW::Chat::CreateCommand(&chat_entry_, L"sort", OnChatCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"salvage", OnChatCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"inventory", OnChatCommand);
        // Keep salvaging: armed once the game starts a salvage you began with a kit.
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kPreStartSalvage,
                                          [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                                              if (!status->blocked && wparam) OnSalvageStarted(static_cast<const uint32_t*>(wparam));
                                          }, 0x8000);
        // Starred items: no salvaging, no selling; a move into storage asks first. Before the game handles them.
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kPreStartSalvage,
                                          [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                                              if (!wparam) return;
                                              if (IsStarred(GW::Items::GetItemById(static_cast<const uint32_t*>(wparam)[0]))) {
                                                  status->blocked = true;
                                                  sdk::Toast(sdk::LogLevel::Warn, TR("Starred items are not salvaged"));
                                              }
                                          }, -0x8000);
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kSendMerchantTransactItem,
                                          [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                                              const auto* packet = static_cast<const GW::UI::UIPacket::kSendMerchantTransactItem*>(wparam);
                                              if (!packet || (packet->type != GW::Merchant::TransactionType::MerchantSell && packet->type != GW::Merchant::TransactionType::TraderSell)) return;
                                              for (uint32_t i = 0; packet->give.item_ids && i < packet->give.item_count; ++i) {
                                                  if (!IsStarred(GW::Items::GetItemById(packet->give.item_ids[i]))) continue;
                                                  status->blocked = true;
                                                  sdk::Toast(sdk::LogLevel::Warn, TR("Starred items are not sold"));
                                                  return;
                                              }
                                          }, -0x8000);
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kSendMoveItem,
                                          [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                                              const auto* packet = static_cast<const GW::UI::UIPacket::kSendMoveItem*>(wparam);
                                              if (!packet) return;
                                              const GW::Item* item = GW::Items::GetItemById(packet->item_id);
                                              if (!item || !item->bag || !IsInventoryItem(item) || !IsStarred(item) || StarApproved(item->item_id)) return;
                                              if (!InStorage(static_cast<Bag>(packet->bag_index))) return;
                                              status->blocked = true;
                                              const uint32_t id = item->item_id, quantity = packet->quantity, bag = packet->bag_index, slot = packet->slot;
                                              AskStarMove(item, [id, quantity, bag, slot] {
                                                  if (const GW::Item* it = GW::Items::GetItemById(id)) GW::Items::MoveItem(it, static_cast<Bag>(bag), slot, quantity);
                                              });
                                          }, -0x8000);
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kSendUseItem,
                                          [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                                              OnUseItem(status, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wparam)));
                                          }, -0x8000);
        // While equipping for a hero, the game asks "which agent is the inventory showing?": answer with the hero.
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kGetInventoryAgentId,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void*, void* lparam) {
                                              if (equip_agent_ && lparam) *static_cast<uint32_t*>(lparam) = equip_agent_;
                                          }, 0x4000);
        // Keep identifying: armed once the game identifies an item you clicked with a kit.
        GW::UI::RegisterUIMessageCallback(&ui_entry_, GW::UI::UIMessage::kIdentifyItem,
                                          [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                                              if (!status->blocked && wparam) OnIdentifyStarted(static_cast<const GW::UI::UIPacket::kUseKitOnItem*>(wparam));
                                          }, 0x8000);
        // Salvage all: what the server says about the salvage session, into the log (Salvage all only
        // stopped after the first item in game and the cause was never seen).
        namespace P = GW::Packet::StoC;
        constexpr int kAfterGame = 0x8000;
        GW::StoC::RegisterPacketCallback<P::SalvageSession>(&salvage_packet_entry_, [this](GW::HookStatus*, P::SalvageSession* p) {
            if (salvage_running_) SalvageTrace("server: session {} opened for item {} ({} upgrades)", p->salvage_session_id, p->salvage_item_id, p->salvagable_count);
        }, kAfterGame);
        GW::StoC::RegisterPacketCallback<P::SalvageSessionCancel>(&salvage_packet_entry_, [this](GW::HookStatus*, P::SalvageSessionCancel*) {
            if (salvage_running_) SalvageTrace("server: session cancelled");
        }, kAfterGame);
        GW::StoC::RegisterPacketCallback<P::SalvageSessionDone>(&salvage_packet_entry_, [this](GW::HookStatus*, P::SalvageSessionDone*) {
            if (salvage_running_) SalvageTrace("server: session done");
        }, kAfterGame);
        GW::StoC::RegisterPacketCallback<P::SalvageSessionSuccess>(&salvage_packet_entry_, [this](GW::HookStatus*, P::SalvageSessionSuccess*) {
            if (salvage_running_) SalvageTrace("server: salvage success");
        }, kAfterGame);
        GW::StoC::RegisterPacketCallback<P::SalvageSessionItemKept>(&salvage_packet_entry_, [this](GW::HookStatus*, P::SalvageSessionItemKept*) {
            if (salvage_running_) SalvageTrace("server: item kept");
        }, kAfterGame);
    }

    void OnSettingsLoaded() override
    {
        StarSet() = std::unordered_set<uint64_t>(settings_.starred.begin(), settings_.starred.end());
    }

    void __cdecl Terminate() override
    {
        RemoveSlotHook();
        RemoveVendorRowHook();
        GW::Items::RemoveItemClickCallback(&click_entry_);
        GW::UI::RemoveUIMessageCallback(&ui_entry_);
        GW::StoC::RemoveCallbacks(&salvage_packet_entry_);
        GW::Chat::DeleteCommand(&chat_entry_);
        if (salvage_running_) GW::Items::SalvageSessionCancel();
        if (price_thread_.joinable()) price_thread_.join();
        wiki_.Join();
        g_inventory = nullptr;
    }

    void __cdecl Update(float) override
    {
        if (split_request_.item_id) {
            const auto req = std::exchange(split_request_, {});
            if (req.to_bag != Bag::None) {
                DropMove(req.item_id, req.to_bag, req.to_slot, static_cast<uint16_t>(req.quantity));
            }
            else if (const GW::Item* item = GW::Items::GetItemById(req.item_id); item && CanMoveToFromStorage()) {
                mover_.Move(item, static_cast<uint16_t>(req.quantity), settings_);
            }
        }
        if (star_confirmed_) std::exchange(star_confirmed_, nullptr)();
        if (std::exchange(open_salvage_request_, false)) OpenSalvageAll(0, std::exchange(salvage_trophies_request_, false));
        if (sort_request_ != SortTarget::None) StartSort(std::exchange(sort_request_, SortTarget::None));
        if (salvage_running_) ContinueSalvage();
        if (sort_target_ != SortTarget::None) ContinueSort();
        if (repeat_kit_) CheckRepeatKit();
        if (ident_kit_) CheckIdentKit();
        if (ident_all_running_) ContinueIdentifyAll();
        if (drop_.item_id) ContinueDrop();
        if (drink_model_) ContinueDrink();
        if (apply_item_ && Clock::now() - apply_at_ > std::chrono::milliseconds(500)) {
            const GW::UI::WindowPosition* pos = GW::UI::GetWindowPosition(GW::UI::WindowID_InventoryBags);
            const GW::Item* item = GW::Items::GetItemById(std::exchange(apply_item_, 0u));
            if (item && NeedsTargetItem(item->type) && pos && pos->visible()) {
                GW::Items::UseItem(item);
                sdk::Toast(sdk::LogLevel::Info, TR("Now click the item in the game's inventory to apply it"));
            }
        }
        if (std::exchange(account_scan_request_, false)) ScanAccount(true);
        else if (const auto now = Clock::now(); now >= account_next_scan_) {
            account_next_scan_ = now + std::chrono::seconds(10);
            if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) ScanAccount();
        }
    }

    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t lparam) override
    {
        if (message == WM_LBUTTONDOWN) left_down_at_ = ImVec2(static_cast<float>(GET_X_LPARAM(lparam)), static_cast<float>(GET_Y_LPARAM(lparam)));
        // Right-click (or Esc) ends Keep salvaging / identifying; the right-click is not passed on
        // to the camera. Over our own windows ImGui takes the click: see StopToolOnImGuiInput.
        if (ToolActive() && (message == WM_RBUTTONDOWN || (message == WM_KEYDOWN && wparam == VK_ESCAPE))) {
            RequestStopTool();
            return message == WM_RBUTTONDOWN;
        }
        // Right-click an item in the game's bags or storage: its info as a context menu.
        if (message == WM_RBUTTONUP && std::exchange(eat_right_up_, false)) return true;
        if (message == WM_RBUTTONDOWN && settings_.info_on_right_click && !ImGui::GetIO().WantCaptureMouse) {
            if (const GW::Item* item = GW::Items::GetHoveredItem(); item && item->bag) {
                info_request_ = {item->bag->bag_id(), item->slot, item->item_id};
                eat_right_up_ = true;
                return true;  // not passed on to the camera
            }
        }
        // The material storage pane does not send item clicks: catch Ctrl+click there ourselves.
        if (message != WM_LBUTTONDOWN || !settings_.move_on_ctrl_click || GetKeyState(VK_CONTROL) >= 0) return false;
        const GW::Item* item = GW::Items::GetHoveredItem();
        if (!item || !item->bag || !item->bag->IsMaterialStorage()) return false;
        const uint32_t id = item->item_id;
        const bool shift = GetKeyState(VK_SHIFT) < 0;
        GW::GameThread::Enqueue([id, shift] {
            if (g_inventory) g_inventory->CtrlClickMove(GW::Items::GetItemById(id), shift);
        });
        return false;
    }

    void __cdecl Draw(bool* visible) override
    {
        StopToolOnImGuiInput();
        DrawSalvagePopup();
        DrawSplitPopup();
        DrawDropDestroyPopup();
        DrawStarMovePopup();
        DrawRepeatBadge();
        DrawItemInfoMenu();
        DrawSlotOverlay();
        // The module's window is the Inventory overview (/inventory toggles it).
        if (std::exchange(toggle_overview_request_, false)) *visible = !*visible;
        // Hidden (not closed) while the world map is up, so it does not cover the map.
        if (*visible && !GW::UI::GetIsWorldMapShowing()) DrawOverview(visible);
        DrawAccountWindow();
        DropDraggedOutItem();
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) swallow_right_release_ = false;
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        if (!ImGui::BeginTabBar("##invtabs")) return;
        if (ImGui::BeginTabItem(TR("Inventory"))) {
        ImGui::SeparatorText(TR("Ctrl+click"));
        c |= ui::CheckboxHelp(TR("Move items with Ctrl+click"), &s.move_on_ctrl_click,
                              TR("In outposts, Ctrl+click an item to move it from your bags to Xunlai storage or back.\n"
                              "Existing stacks are filled first; materials go to the material storage."));
        c |= ui::CheckboxHelp(TR("Ctrl+Shift+click asks how many"), &s.split_on_ctrl_shift_click, TR("Ctrl+Shift+click a stack to move only part of it."));
        c |= ImGui::Checkbox(TR("Prefer the open storage pane"), &s.move_to_open_storage_pane);
        c |= ImGui::Checkbox(TR("Materials too (instead of the material storage)"), &s.move_materials_to_open_storage_pane);
        c |= ui::CheckboxHelp(TR("Salvage all with Ctrl+click on a salvage kit"), &s.salvage_all_on_ctrl_click,
                              TR("Ctrl+click a salvage kit in your bags to open the Salvage all list."));
        ImGui::SeparatorText(TR("Salvage all"));
        ui::TextSecondary(TR("Only identified items are salvaged; armor, customized items and weapon sets are never offered."));
        c |= ImGui::Checkbox(TR("White"), &s.salvage_white);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Blue"), &s.salvage_blue);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Purple"), &s.salvage_purple);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Gold"), &s.salvage_gold);
        c |= ImGui::Checkbox(TR("Salvage rare materials"), &s.salvage_rare_materials);
        ImGui::TextUnformatted(TR("Salvage from:"));
        c |= ImGui::Checkbox(TR("Backpack##salv"), &s.salvage_from_backpack);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Belt Pouch##salv"), &s.salvage_from_belt_pouch);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Bag 1##salv"), &s.salvage_from_bag_1);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Bag 2##salv"), &s.salvage_from_bag_2);
        c |= ui::CheckboxHelp(TR("Continue with the next kit"), &s.salvage_next_kit, TR("When the kit runs out, carry on with another salvage kit from your bags."));
        ImGui::SeparatorText(TR("Keep salvaging"));
        c |= ui::CheckboxHelp(TR("Keep the salvage kit in hand"), &s.repeat_salvage,
                              TR("After you salvage an item with a kit (double-click the kit, click the item), every item you click\n"
                              "in your bags is salvaged with the same kit: no need to use the kit again for each item.\n"
                              "Click another salvage kit to switch kits. Right-click or Esc stops.\n"
                              "Customized items and weapon sets are never salvaged this way."));
        c |= ui::CheckboxHelp(TR("Keep the identification kit in hand"), &s.repeat_identify,
                              TR("After you identify an item with a kit, every item you click in your bags is identified\n"
                              "with the same kit. Right-click or Esc stops.\n"
                              "In the Inventory overview, double-click an identification or salvage kit to start."));
        ImGui::SeparatorText(TR("Item info"));
        c |= ui::CheckboxHelp(TR("Right-click an item for its info"), &s.info_on_right_click,
                              TR("Right-click an item in your bags or storage to see what it is worth, what it salvages into\n"
                              "and which collectors and traders take it."));
        ImGui::SeparatorText(TR("Slot overlay"));
        c |= ui::CheckboxHelp(TR("Frame items in the game's inventory"), &s.overlay_enabled,
                              TR("Draws a colored frame around chosen items in the game's own inventory window,\n"
                              "so you spot them at a glance."));
        ImGui::BeginDisabled(!s.overlay_enabled);
        c |= ImGui::Checkbox(TR("In outposts"), &s.overlay_in_outpost);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("In explorable areas"), &s.overlay_in_explorable);
        c |= ui::CheckboxHelp(TR("Consumables"), &s.overlay_usable, TR("Consumable items, in gold."));
        c |= ui::CheckboxHelp(TR("Starred items"), &s.overlay_starred, TR("Items marked with a star, in pink."));
        c |= ui::CheckboxHelp(TR("Unidentified items"), &s.overlay_unidentified, TR("Items that are not identified yet, in grey."));
        ImGui::TextUnformatted(TR("By rarity:"));
        c |= ImGui::Checkbox(TR("Blue##ovl"), &s.overlay_blue);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Purple##ovl"), &s.overlay_purple);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Gold##ovl"), &s.overlay_gold);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Green##ovl"), &s.overlay_green);
        ImGui::EndDisabled();
        ImGui::SeparatorText(TR("Inventory overview"));
        c |= ui::CheckboxHelp(TR("Drag an item out of the window to drop it"), &s.drop_on_drag_out,
                              TR("In explorable areas, an item from your bags dragged out of the Inventory overview and let go\n"
                              "is dropped on the ground (Shift: choose how many of a stack)."));
        c |= ui::CheckboxHelp(TR("Load trader prices"), &s.overview_trader_prices,
                              TR("Material, rune and insignia prices from kamadan.gwtoolbox.com (the same quotes the Price Checker uses)."));
        ImGui::SeparatorText(TR("Sort"));
        ui::TextSecondary(TR("Bags, from the front: quest items, weapons and offhands, salvage items, armor, trophies, dyes, other.\n"
                          "From the back: weapon set gear, kits, consumables, upgrades, materials.\n"
                          "Storage, from the front: currencies, trophies, dyes, quest items, tools, other.\n"
                          "From the back: miniatures, consumables, runes, weapon upgrades, weapons.\n"
                          "Free slots in between; rarer items first. /sort sorts your bags, /sort storage the Xunlai storage."));
        ImGui::TextUnformatted(TR("Sort these bags:"));
        c |= ImGui::Checkbox(TR("Backpack##sort"), &s.sort_backpack);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Belt Pouch##sort"), &s.sort_belt_pouch);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Bag 1##sort"), &s.sort_bag_1);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Bag 2##sort"), &s.sort_bag_2);
        c |= ImGui::Checkbox(TR("Merge partial stacks first"), &s.sort_merge_stacks);
        ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Account Inventory"))) {
        std::string remove;
        for (const auto& [who, inv] : settings_.characters) {
            ImGui::PushID(who.c_str());
            std::tm tm{};
            const std::time_t t = inv.updated;
            localtime_s(&tm, &t);
            ImGui::Text(TR("%s: %zu items, %02d.%02d. %02d:%02d"), who.c_str(), inv.items.size(), tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Forget"))) remove = who;
            ImGui::PopID();
        }
        if (!remove.empty()) {
            settings_.characters.erase(remove);
            c = true;
        }
        ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        if (c) RequestSave();
    }

private:
    // --- Account overview (window opened from the Inventory overview's top row)

    static const char* PlaceOf(size_t bag)
    {
        if (bag >= static_cast<size_t>(Bag::Backpack) && bag <= static_cast<size_t>(Bag::Equipment_Pack)) return TR("Bags");
        if (bag == static_cast<size_t>(Bag::Equipped_Items)) return TR("Equipped");
        if (bag == static_cast<size_t>(Bag::Material_Storage)) return TR("Materials");
        return TR("Storage");
    }

    void DrawAccountWindow()
    {
        if (!account_visible_) return;
        ImGui::SetNextWindowSize(ImVec2(620, 440), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Account Inventory##gwr"), &account_visible_)) {
            ImGui::End();
            return;
        }
        ui::SearchBox("##ai", &account_filter_, TR("Search all characters and storage..."), ImGui::GetContentRegionAvail().x - 110);
        ImGui::SameLine();
        if (ImGui::Button(TR("Scan now"))) account_scan_request_ = true;
        DrawAccountFilters();
        ui::TextSecondary(TR("%zu characters known. Visit an outpost with each character to add it; storage is read when you can access Xunlai."),
                          settings_.characters.size());
        if (ImGui::BeginTable("##items", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn(TR("Item"));
            ImGui::TableSetupColumn(TR("Qty"), ImGuiTableColumnFlags_WidthFixed, 45);
            ImGui::TableSetupColumn(TR("Where"));
            ImGui::TableSetupColumn(TR("Character"));
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            const auto f = text::ToLowerAscii(account_filter_);
            auto row = [&](const StoredItem& it, const std::string& who) {
                if (account_category_ > 0 && !AccountCategoryHas(account_category_, it.group)) return;
                if (!f.empty() && text::ToLowerAscii(it.name).find(f) == std::string::npos && text::ToLowerAscii(who).find(f) == std::string::npos) return;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(it.name.empty() ? TRF("Item {}", it.model_id).c_str() : it.name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%u", it.quantity);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(it.place.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(who.c_str());
            };
            for (const auto& it : settings_.storage) row(it, TR("(Storage)"));
            for (const auto& [who, inv] : settings_.characters) {
                for (const auto& it : inv.items) row(it, who);
            }
            ImGui::EndTable();
        }
        ImGui::End();
    }

    // Filter chips above the account list: one category at a time (0 = all).
    static constexpr int kAccountCategories = 12;

    static const char* AccountCategoryName(int c)
    {
        switch (c) {
        case 0: return TR("All");
        case 1: return TR("Weapons");
        case 2: return TR("Armor");
        case 3: return TR("Runes / Insignias");
        case 4: return TR("Upgrades / Inscriptions");
        case 5: return TR("Currency");
        case 6: return TR("Materials");
        case 7: return TR("Dyes");
        case 8: return TR("Trophies");
        case 9: return TR("Consumables");
        case 10: return TR("Kits");
        default: return TR("Other");
        }
    }

    static bool AccountCategoryHas(int category, int group)
    {
        using G = inv::Group;
        if (group < 0) return false;
        const auto g = static_cast<G>(group);
        switch (category) {
        case 1: return g == G::Weapon || g == G::WeaponSet;
        case 2: return g == G::Armor;
        case 3: return g == G::Rune;
        case 4: return g == G::Upgrade;
        case 5: return g == G::Currency;
        case 6: return g == G::Material || g == G::RareMaterial;
        case 7: return g == G::Dye;
        case 8: return g == G::Trophy;
        case 9: return g == G::Consumable;
        case 10: return g == G::Kit;
        default: return g == G::Other || g == G::Quest || g == G::Salvage || g == G::Miniature;
        }
    }

    void DrawAccountFilters()
    {
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        const ImGuiStyle& st = ImGui::GetStyle();
        for (int i = 0; i < kAccountCategories; ++i) {
            const char* label = AccountCategoryName(i);
            const float w = ImGui::CalcTextSize(label).x + st.FramePadding.x * 2.4f;
            if (i) {
                if (ImGui::GetCursorPosX() + st.ItemSpacing.x + w <= right) ImGui::SameLine();
            }
            if (ui::Chip(label, account_category_ == i)) account_category_ = i;
        }
    }

    void ScanAccount(bool manual = false)
    {
        const wchar_t* me = GW::PlayerMgr::GetPlayerName();
        GW::Bag** bags = GW::Items::GetBagArray();
        if (!me || !*me || !bags) {
            if (manual) sdk::Toast(sdk::LogLevel::Warn, TR("Not ready: log in with a character first"));
            return;
        }
        const auto who = text::Narrow(me);
        bool names_ready = true;
        auto collect = [&](size_t from, size_t to, std::vector<StoredItem>& out) {
            for (size_t b = from; b <= to; ++b) {
                if (!bags[b] || !bags[b]->items.valid()) continue;
                for (const GW::Item* item : bags[b]->items) {
                    if (!item) continue;
                    StoredItem si{{}, item->model_id, item->quantity, PlaceOf(b), static_cast<int>(GroupOfKind(item))};
                    if (item->single_item_name) {
                        si.name = game_text::Decode(item->single_item_name);
                        if (si.name.empty() || si.name == " ") names_ready = false;
                    }
                    out.push_back(std::move(si));
                }
            }
        };
        std::vector<StoredItem> mine;
        collect(static_cast<size_t>(Bag::Backpack), static_cast<size_t>(Bag::Equipment_Pack), mine);
        collect(static_cast<size_t>(Bag::Equipped_Items), static_cast<size_t>(Bag::Equipped_Items), mine);
        std::vector<StoredItem> storage;
        const bool storage_ok = GW::Items::CanAccessXunlaiChest();
        if (storage_ok) collect(static_cast<size_t>(Bag::Material_Storage), static_cast<size_t>(Bag::Storage_14), storage);
        if (!names_ready && !manual) {
            account_next_scan_ = Clock::now() + std::chrono::seconds(1);  // names are still being decoded
            return;
        }
        const auto now = static_cast<int64_t>(std::time(nullptr));
        settings_.characters[who] = {now, std::move(mine)};
        if (storage_ok && !storage.empty()) {
            settings_.storage = std::move(storage);
            settings_.storage_updated = now;
        }
        RequestSave();
        if (manual) {
            sdk::Toast(sdk::LogLevel::Info, TRF("Scanned {}: {} items{}", who, settings_.characters[who].items.size(),
                                                storage_ok ? "" : TR(" (storage only in an outpost at Xunlai)")));
        }
    }

    bool account_visible_ = false;
    int account_category_ = 0;
    bool account_scan_request_ = false;
    std::string account_filter_;
    Clock::time_point account_next_scan_{};

    enum class SortTarget { None, Bags, Storage };

    struct SplitRequest {
        uint32_t item_id = 0;
        int quantity = 0;
        Bag to_bag = Bag::None;  // None: Ctrl+Shift+click (bags <-> storage); else a drop on this slot
        uint32_t to_slot = 0;
    };

    // What a tile carries while it is dragged in the overview.
    struct DragItem {
        uint32_t item_id = 0;
        Bag bag = Bag::None;
        uint32_t slot = 0;
        uint16_t quantity = 0;
    };
    static constexpr const char* kDragPayload = "GWR_INV_ITEM";

    static bool InBags(Bag bag) { return bag >= Bag::Backpack && bag <= Bag::Equipment_Pack; }
    static bool InStorage(Bag bag) { return bag == Bag::Material_Storage || (bag >= Bag::Storage_1 && bag <= Bag::Storage_14); }

    // A tile dropped on a bag or storage slot (game thread): onto an empty slot it moves, onto
    // the same stackable item it fills that stack, onto another item they swap.
    void DropMove(uint32_t item_id, Bag to_bag, uint32_t to_slot, uint16_t quantity)
    {
        const GW::Item* item = GW::Items::GetItemById(item_id);
        if (!item) return;
        if ((InStorage(to_bag) || (item->bag && InStorage(item->bag->bag_id()))) && !CanMoveToFromStorage()) return;
        if (InStorage(to_bag) && IsInventoryItem(item) && IsStarred(item) && !StarApproved(item_id)) {
            AskStarMove(item, [item_id, to_bag, to_slot, quantity] {
                if (g_inventory) g_inventory->DropMove(item_id, to_bag, to_slot, quantity);
            });
            return;
        }
        GW::Bag* bag = GW::Items::GetBag(to_bag);
        if (!bag || !bag->items.valid()) return;
        if (!quantity || quantity > item->quantity) quantity = item->quantity;
        if (to_bag == Bag::Material_Storage) {
            const auto material = GW::Items::GetMaterialSlot(item);
            if (material == GW::Constants::MaterialSlot::Count) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Only materials go into the material storage"));
                return;
            }
            to_slot = static_cast<uint32_t>(material);  // each material has its own slot
        }
        if (to_slot >= bag->items.size()) return;
        const GW::Item* target = bag->items[to_slot];
        if (target == item) return;
        if (target && item->GetIsStackable() && IsSameItem(item, target)) {
            const int space = MaxSlotSize(bag) - target->quantity;
            if (space <= 0) {
                sdk::Toast(sdk::LogLevel::Warn, TR("That stack is full"));
                return;
            }
            GW::Items::MoveItem(item, target, std::min<uint32_t>(quantity, static_cast<uint32_t>(space)));
            return;
        }
        if (target && quantity < item->quantity) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Part of a stack goes onto an empty slot or the same item only"));
            return;
        }
        if (!GW::Items::MoveItem(item, bag, to_slot, quantity)) sdk::Toast(sdk::LogLevel::Warn, TR("The game refused the move"));
    }

    // --- Ctrl+click

    void OnItemClick(GW::HookStatus* status, GW::UI::UIPacket::kMouseAction* action, GW::Item* item)
    {
        if (!item || !action) return;
        if (ToolActive() && OnRepeatClick(status, action, item)) return;
        if (action->current_state != GW::UI::UIPacket::ActionState::MouseClick && action->current_state != GW::UI::UIPacket::ActionState::MouseUp) return;
        if (GetKeyState(VK_CONTROL) >= 0) return;
        // Some frames report both MouseUp and MouseClick for one click.
        const auto now = Clock::now();
        if (item->item_id == last_click_item_ && now - last_click_at_ < std::chrono::milliseconds(250)) return;
        last_click_item_ = item->item_id;
        last_click_at_ = now;

        if (settings_.salvage_all_on_ctrl_click && IsSalvageKit(item) && item->bag && item->bag->IsInventoryBag()) {
            OpenSalvageAll(item->item_id);
            return;
        }
        if (settings_.move_on_ctrl_click) CtrlClickMove(item, GetKeyState(VK_SHIFT) < 0);
    }

    // Melandru's Accord characters have no account storage (same flag GWToolbox checks).
    static bool IsMelandrusAccord()
    {
        const GW::Player* p = GW::PlayerMgr::GetPlayerByID();
        return p && (p->reforged_or_dhuums_flags & 0x2) != 0;
    }

    // The view actually shown: Melandru's Accord characters only get Bags. The saved choice is kept
    // so switching back to a normal character restores it.
    int OverviewViewIndex() const { return IsMelandrusAccord() ? static_cast<int>(OverviewView::Bags) : settings_.overview_view; }

    static bool CanMoveToFromStorage()
    {
        return GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost && GW::Items::CanAccessXunlaiChest();
    }

    void CtrlClickMove(const GW::Item* item, bool shift)
    {
        if (!item || !CanMoveToFromStorage()) return;
        if (IsInventoryItem(item) && IsStarred(item) && !StarApproved(item->item_id)) {
            const uint32_t id = item->item_id;
            AskStarMove(item, [id, shift] {
                if (g_inventory) g_inventory->CtrlClickMove(GW::Items::GetItemById(id), shift);
            });
            return;
        }
        if (item->model_file_id == 0x0002f301) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Ctrl+click cannot move birthday presents"));
            return;
        }
        if (shift && settings_.split_on_ctrl_shift_click && item->quantity > 1) {
            split_item_ = item->item_id;
            split_name_ = ItemName(item);
            split_max_ = item->quantity;
            split_quantity_ = item->quantity;
            split_to_bag_ = Bag::None;
            open_split_popup_ = true;
            return;
        }
        if (mover_.Move(item, item->quantity, settings_) == item->quantity) {
            sdk::Toast(sdk::LogLevel::Warn, IsInventoryItem(item) ? TR("No room in your storage") : TR("No room in your bags"));
        }
    }

    // --- starred items

    // Moving a starred item into storage asks first; once confirmed, the item may move for a while
    // (its follow-up moves, like choosing an amount, must not ask again).
    bool StarApproved(uint32_t item_id)
    {
        const auto now = Clock::now();
        std::erase_if(star_approved_, [now](const auto& e) { return now - e.second > std::chrono::seconds(60); });
        return star_approved_.contains(item_id);
    }

    void AskStarMove(const GW::Item* item, std::function<void()> action)
    {
        star_ask_item_ = item->item_id;
        star_ask_name_ = ItemName(item);
        star_ask_rarity_ = RarityOf(item);
        star_ask_action_ = std::move(action);
        open_star_popup_ = true;
    }

    void DrawStarMovePopup()
    {
        constexpr const char* kId = "###gwr_inv_star_move";
        if (open_star_popup_) {
            ImGui::OpenPopup(TR("Move starred item?###gwr_inv_star_move"));
            open_star_popup_ = false;
        }
        if (!ImGui::BeginPopupModal(kId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(star_ask_rarity_));
        ImGui::TextUnformatted(star_ask_name_.c_str());
        ImGui::PopStyleColor();
        ImGui::TextUnformatted(TR("This item is marked with a star. Move it into the chest anyway?"));
        if (ui::PrimaryButton(TR("Move"))) {
            star_approved_[star_ask_item_] = Clock::now();
            star_confirmed_ = std::move(star_ask_action_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            star_ask_action_ = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void ToggleStar(uint64_t key)
    {
        auto& set = StarSet();
        if (!set.erase(key)) set.insert(key);
        settings_.starred.assign(set.begin(), set.end());
        std::ranges::sort(settings_.starred);
        RequestSave();
    }

    void DrawSplitPopup()
    {
        if (open_split_popup_) {
            ImGui::OpenPopup(TR("Move how many?##gwr_inv"));
            open_split_popup_ = false;
        }
        if (!ImGui::BeginPopupModal(TR("Move how many?##gwr_inv"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted(split_name_.c_str());
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(160.0f * sdk::Scale());
        ImGui::InputInt("##qty", &split_quantity_);
        split_quantity_ = std::clamp(split_quantity_, 1, static_cast<int>(split_max_));
        const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (ui::PrimaryButton(TR("Move")) || enter) {
            split_request_ = {split_item_, split_quantity_, split_to_bag_, split_to_slot_};
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // --- Salvage all

    inv::SalvageOptions SalvageOptions() const
    {
        return {settings_.salvage_white, settings_.salvage_blue, settings_.salvage_purple, settings_.salvage_gold, settings_.salvage_rare_materials};
    }

    bool SalvageFromBag(Bag bag) const
    {
        switch (bag) {
        case Bag::Backpack: return settings_.salvage_from_backpack;
        case Bag::Belt_Pouch: return settings_.salvage_from_belt_pouch;
        case Bag::Bag_1: return settings_.salvage_from_bag_1;
        case Bag::Bag_2: return settings_.salvage_from_bag_2;
        default: return false;
        }
    }

    static const GW::Item* FindItem(bool (*pred)(const GW::Item*), uint32_t prefer_kind = 0)
    {
        const GW::Item* found = nullptr;
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Bag_2); ++id) {
            const GW::Bag* bag = GW::Items::GetBag(static_cast<Bag>(id));
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!item || !pred(item)) continue;
                if (!prefer_kind || KitKind(item) == prefer_kind) return item;
                if (!found) found = item;
            }
        }
        return found;
    }

    static bool HasFreeSlot()
    {
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Bag_2); ++id) {
            const GW::Bag* bag = GW::Items::GetBag(static_cast<Bag>(id));
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!item) return true;
            }
        }
        return false;
    }

    // kit_id 0 = the first salvage kit in your bags.
    // trophies_only: list just the trophies that salvage into materials, whatever the rarity filters say.
    void OpenSalvageAll(uint32_t kit_id, bool trophies_only = false)
    {
        if (salvage_running_) return;
        salvage_trophies_only_ = trophies_only;
        StopRepeat(sdk::LogLevel::Info, {});
        if (!kit_id) {
            const GW::Item* kit = FindItem(IsSalvageKit);
            if (!kit) {
                sdk::Toast(sdk::LogLevel::Warn, TR("No salvage kit in your bags"));
                return;
            }
            kit_id = kit->item_id;
        }
        kit_id_ = kit_id;
        salvage_finished_ = false;
        salvage_list_.clear();
        RefreshSalvageCandidates();
        open_salvage_popup_ = true;
    }

    void RefreshSalvageCandidates()
    {
        std::vector<SalvageCandidate> list;
        auto options = SalvageOptions();
        if (salvage_trophies_only_) options = {true, false, false, false, false};
        const GW::Item* kit = GW::Items::GetItemById(kit_id_);
        const bool lesser = kit && IsLesserKit(kit);
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Bag_2); ++id) {
            const auto bag_id = static_cast<Bag>(id);
            if (!SalvageFromBag(bag_id)) continue;
            const GW::Bag* bag = GW::Items::GetBag(bag_id);
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!item || IsStarred(item)) continue;
                if (salvage_trophies_only_ && item->type != ItemType::Trophy) continue;
                inv::SalvageFacts f;
                f.salvagable = IsSalvagable(item);
                f.has_value = item->value != 0;
                f.identified = IsIdentified(item);
                f.equipped = item->equipped != 0;
                f.armor = IsArmor(item);
                f.customized = item->customized != nullptr;
                f.rare_material = IsRareMaterial(item);
                f.rarity = RarityOf(item);
                if (!inv::ShouldSalvage(f, options)) continue;
                if (lesser && f.rarity == inv::Rarity::Blue && !f.identified) continue;
                // Keep the tick of items already listed.
                const auto old = std::ranges::find(salvage_list_, item->item_id, &SalvageCandidate::item_id);
                SalvageCandidate c{item->item_id, bag_id, item->slot, {}, f.rarity, old == salvage_list_.end() || old->proceed};
                const wchar_t* enc = item->complete_name_enc ? item->complete_name_enc : item->name_enc;
                if (enc) c.name_enc = enc;
                const wchar_t* wiki = item->GetIsStackable() && item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
                if (wiki) c.wiki_enc = wiki;
                c.model_id = item->model_id;
                c.ResolveNames();
                list.push_back(std::move(c));
            }
        }
        salvage_list_ = std::move(list);
    }

    void DrawSalvagePopup()
    {
        if (open_salvage_popup_) {
            ImGui::OpenPopup(TR("Salvage all?##gwr_inv"));
            open_salvage_popup_ = false;
        }
        if (!ImGui::BeginPopupModal(TR("Salvage all?##gwr_inv"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        if (salvage_running_) {
            ImGui::Text(TR("Salvaging items... %zu done"), salvaged_);
            if (ui::SecondaryButton(TR("Cancel"), {}, ImVec2(160.0f * sdk::Scale(), 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                cancel_salvage_ = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
            return;
        }
        if (salvage_finished_) {
            salvage_finished_ = false;
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        // Filters; changing one rebuilds the list on the game thread.
        bool c = false;
        c |= ImGui::Checkbox(TR("White"), &settings_.salvage_white);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Blue"), &settings_.salvage_blue);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Purple"), &settings_.salvage_purple);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Gold"), &settings_.salvage_gold);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Rare materials"), &settings_.salvage_rare_materials);
        if (c) {
            RequestSave();
            GW::GameThread::Enqueue([] {
                if (g_inventory) g_inventory->RefreshSalvageCandidates();
            });
        }
        ImGui::Text(TR("You're about to salvage %zu item%s:"), salvage_list_.size(), salvage_list_.size() == 1 ? "" : "s");
        ui::TextSecondary(TR("Untick an item to keep it."));
        bool any = false;
        const float list_h = std::min(360.0f, (ImGui::GetFrameHeightWithSpacing()) * static_cast<float>(salvage_list_.size() + 1)) * sdk::Scale();
        if (ImGui::BeginChild("##list", ImVec2(420.0f * sdk::Scale(), std::max(list_h, ImGui::GetFrameHeight())), ImGuiChildFlags_Borders)) {
            for (auto& it : salvage_list_) {
                it.ResolveNames();
                ImGui::PushID(static_cast<int>(it.item_id));
                ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(it.rarity));
                ImGui::Checkbox(it.name.c_str(), &it.proceed);
                ImGui::PopStyleColor();
                if (!it.wiki_name.empty()) {
                    ImGui::SameLine();
                    const float link_w = ImGui::CalcTextSize("GW Wiki").x + ImGui::GetStyle().FramePadding.x * 2;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - link_w));
                    if (ui::WikiButton()) wiki_cache::Open(it.wiki_name);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open %s on the Guild Wars Wiki"), it.wiki_name.c_str());
                }
                ImGui::PopID();
                any |= it.proceed;
            }
        }
        ImGui::EndChild();
        const float bw = 160.0f * sdk::Scale();
        if (ui::PrimaryButton(TR("Salvage"), "check", ImVec2(bw, 0), any) || (any && ImGui::IsKeyPressed(ImGuiKey_Enter))) {
            salvaged_ = 0;
            cancel_salvage_ = false;
            salvage_running_ = true;
            pending_item_ = 0;
            stale_cancelled_item_ = 0;
            traced_window_item_ = 0;
            session_wait_since_ = {};
            SalvageTrace("started, {} item(s) in the list", salvage_list_.size());
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel"), {}, ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            salvage_list_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    template <class... Args>
    void SalvageTrace(std::format_string<Args...> fmt, Args&&... args)
    {
        sdk::Log(sdk::LogLevel::Info, id_, "salvage all: {}", std::format(fmt, std::forward<Args>(args)...));
    }

    void StopSalvage(sdk::LogLevel level, const std::string& message)
    {
        SalvageTrace("stopped after {} item(s): {}", salvaged_, message);
        if (pending_item_) GW::Items::SalvageSessionCancel();
        salvage_running_ = false;
        salvage_finished_ = true;
        pending_item_ = 0;
        salvage_list_.clear();
        if (!message.empty()) sdk::Toast(level, message);
    }

    const GW::Item* CurrentKit()
    {
        const GW::Item* kit = GW::Items::GetItemById(kit_id_);
        if (kit && IsSalvageKit(kit) && kit->bag && kit->bag->IsInventoryBag()) return kit;
        if (!settings_.salvage_next_kit) return nullptr;
        kit = FindItem(IsSalvageKit, kit_kind_);
        if (kit) kit_id_ = kit->item_id;
        return kit;
    }

    // An item is only handed to the game while it sits in its bag slot: the game asserts
    // ("targetInventoryId") and crashes on a salvage target that has left its inventory.
    static bool InBagSlot(const GW::Item* item)
    {
        if (!item || !item->bag || !item->bag->IsInventoryBag()) return false;
        const auto& items = item->bag->items;
        return item->slot < items.size() && items[item->slot] == item;
    }

    // The item while it still sits in its bag slot. After the last of an item is salvaged, GetItemById
    // still returns it with the old quantity (seen in the log 2026-12-13: "session done", then 5 s of
    // waiting), so Salvage all never saw it go. Like GWToolbox, look at the bag slot instead.
    static const GW::Item* BagItem(uint32_t item_id)
    {
        const GW::Item* item = GW::Items::GetItemById(item_id);
        return InBagSlot(item) ? item : nullptr;
    }

    static bool StartSalvageChecked(const GW::Item* kit, const GW::Item* item)
    {
        if (!InBagSlot(kit) || !InBagSlot(item) || kit == item || item->equipped) return false;
        return GW::Items::SalvageStart(kit->item_id, item->item_id);
    }

    // True while a salvage window is open for an item other than keep_item (left over from the item
    // before). The window of a used-up item closes by itself: GWToolbox never cancels it, and cancelling
    // it (every 300 ms, as before) let a late "session cancelled" from the server close the next item's
    // session too, so Salvage all stopped after the first item. Only the window of an item that is still
    // in the bags is cancelled, and only once.
    bool StaleSalvageWindowOpen(uint32_t keep_item)
    {
        const auto* info = GW::Items::GetSalvageSessionInfo();
        if (!info || !info->item_id || info->item_id == keep_item) return false;
        if (InBagSlot(GW::Items::GetItemById(info->item_id)) && stale_cancelled_item_ != info->item_id) {
            SalvageTrace("closing the salvage window of item {}", info->item_id);
            GW::Items::SalvageSessionCancel();
            stale_cancelled_item_ = info->item_id;
        }
        return true;
    }

    // Writes the salvage window's item to the log when it changes.
    void TraceSalvageWindow()
    {
        const auto* info = GW::Items::GetSalvageSessionInfo();
        const uint32_t id = info ? info->item_id : 0;
        if (id == traced_window_item_) return;
        traced_window_item_ = id;
        if (id) SalvageTrace("salvage window open for item {}", id);
        else SalvageTrace("salvage window closed");
    }

    void ContinueSalvage()
    {
        if (cancel_salvage_) {
            StopSalvage(sdk::LogLevel::Info, TRF("Salvaged {} item(s)", salvaged_));
            return;
        }
        if (!IsMapReady()) {
            StopSalvage(sdk::LogLevel::Warn, TR("Salvage all stopped by the map change"));
            return;
        }
        TraceSalvageWindow();
        if (pending_item_) {
            const GW::Item* item = BagItem(pending_item_);
            if (item && item->quantity == pending_quantity_) {
                // Still on its way. As in GWToolbox, each unit gets exactly one SalvageStart: sending it
                // again while the game is still busy with the item trips its "targetInventoryId" assertion
                // (crash, 2026-12-11). No answer within 5 s ends Salvage all instead.
                const auto* info = GW::Items::GetSalvageSessionInfo();
                // A window still open for the previous (used-up) stack is not ours: wait for the new
                // item's own window instead of stopping (the 5 s timeout below still ends a dead start).
                const bool own_window = info && info->item_id == pending_item_;
                // Expert kits open the salvage window: take the materials. Like GWToolbox, ask again while
                // the window stays open; a choice sent before the window is ready is lost.
                if (own_window && Clock::now() - materials_at_ > std::chrono::milliseconds(250)) {
                    SalvageTrace("choosing materials for item {}", pending_item_);
                    if (!GW::Items::SalvageMaterials()) {
                        StopSalvage(sdk::LogLevel::Warn, TR("Could not choose materials in the salvage window"));
                        return;
                    }
                    pending_at_ = Clock::now();
                    materials_at_ = Clock::now();
                }
                // Lesser kit on an item with upgrades: confirm "you can only salvage materials with a lesser salvage kit".
                if (auto* prompt = GW::UI::GetMultilineTextFrameByEncodedString(L"\x7c82\x10a", true)) {
                    GW::UI::Frame* dialog = prompt;
                    for (int i = 0; i < 3 && dialog; ++i) dialog = GW::UI::GetParentFrame(dialog);
                    if (auto* ok = dialog ? GW::UI::GetChildFrame(dialog, 6) : nullptr) GW::UI::ButtonClick(ok);
                }
                if (Clock::now() - pending_at_ > std::chrono::seconds(5)) {
                    StopSalvage(sdk::LogLevel::Warn, TRF("Salvage all stopped: no answer from the game after {} items", salvaged_));
                }
                return;
            }
            ++salvaged_;
            SalvageTrace("item {} salvaged ({} left of it)", pending_item_, item ? item->quantity : 0);
            pending_item_ = 0;
            session_wait_since_ = Clock::now();
        }
        // The game takes one salvage at a time. A stack's next unit can use the same window; for another
        // item, give the last window half a second to close, then go on regardless, like Keep salvaging
        // (a window left over from a used-up item does not stop the game from starting the next one).
        if (!salvage_list_.empty() && StaleSalvageWindowOpen(salvage_list_.front().item_id) &&
            Clock::now() - session_wait_since_ < std::chrono::milliseconds(500)) {
            return;
        }
        // Next ticked item that is still where it was.
        while (!salvage_list_.empty()) {
            const auto next = salvage_list_.front();
            const GW::Item* item = GW::Items::GetItemById(next.item_id);
            if (!next.proceed || !item || IsStarred(item) || !InBagSlot(item)) {
                salvage_list_.erase(salvage_list_.begin());
                continue;
            }
            const GW::Item* kit = CurrentKit();
            if (!kit) {
                StopSalvage(sdk::LogLevel::Warn, TRF("Out of salvage kits after {} items", salvaged_));
                return;
            }
            kit_kind_ = KitKind(kit);
            if (!HasFreeSlot()) {
                StopSalvage(sdk::LogLevel::Warn, TRF("Your bags are full; salvaged {} items", salvaged_));
                return;
            }
            if (IsLesserKit(kit) && RarityOf(item) == inv::Rarity::Blue && !IsIdentified(item)) {
                salvage_list_.erase(salvage_list_.begin());
                continue;
            }
            pending_item_ = item->item_id;
            pending_quantity_ = item->quantity;
            pending_at_ = Clock::now();
            materials_at_ = {};
            if (item->quantity <= 1) salvage_list_.erase(salvage_list_.begin());  // stacks stay until used up
            SalvageTrace("starting item {} (quantity {}, model {}) with kit {}", item->item_id, item->quantity, item->model_id, kit->item_id);
            if (!StartSalvageChecked(kit, item)) {
                pending_item_ = 0;
                StopSalvage(sdk::LogLevel::Warn, TR("The game refused to start salvaging"));
            }
            return;
        }
        StopSalvage(sdk::LogLevel::Info, TRF("Salvaged {} item(s)", salvaged_));
    }

    // --- Sort

    struct SortSlot {
        GW::Bag* bag = nullptr;
        uint32_t slot = 0;
        const GW::Item* item = nullptr;
    };

    std::vector<SortSlot> SortSlots(SortTarget target) const
    {
        std::vector<Bag> bags;
        if (target == SortTarget::Bags) {
            if (settings_.sort_backpack) bags.push_back(Bag::Backpack);
            if (settings_.sort_belt_pouch) bags.push_back(Bag::Belt_Pouch);
            if (settings_.sort_bag_1) bags.push_back(Bag::Bag_1);
            if (settings_.sort_bag_2) bags.push_back(Bag::Bag_2);
        }
        else {
            for (auto id = static_cast<int>(Bag::Storage_1); id <= static_cast<int>(Bag::Storage_14); ++id) bags.push_back(static_cast<Bag>(id));
        }
        std::vector<SortSlot> out;
        for (const auto id : bags) {
            GW::Bag* bag = GW::Items::GetBag(id);
            if (!bag || !bag->items.valid()) continue;
            for (uint32_t slot = 0; slot < bag->items.size(); ++slot) out.push_back({bag, slot, bag->items[slot]});
        }
        return out;
    }

    static inv::SlotItem Describe(const GW::Item* item)
    {
        inv::SlotItem s;
        if (!item) return s;
        s.empty = false;
        s.group = GroupOf(item);
        if (s.group == inv::Group::Weapon && IsStarred(item)) s.group = inv::Group::Armor;  // starred weapons sort to the end, with the armor
        s.rarity = RarityOf(item);
        s.model_id = item->model_id;
        const uint32_t extra = (item->model_file_id << 8) ^ (item->type == ItemType::Dye ? DyeBits(item) : 0);
        s.identity = inv::Identity(item->name_enc ? std::wstring_view(item->name_enc) : std::wstring_view(), item->model_id, extra);
        s.stackable = item->GetIsStackable();
        s.quantity = item->quantity;
        return s;
    }

    static uint64_t Signature(const std::vector<SortSlot>& slots)
    {
        uint64_t h = 1469598103934665603ull;
        for (const auto& s : slots) {
            const uint64_t v = s.item ? (static_cast<uint64_t>(s.item->item_id) << 16 | s.item->quantity) : 0;
            h = (h ^ v) * 1099511628211ull;
        }
        return h;
    }

    void StartSort(SortTarget target)
    {
        if (sort_target_ != SortTarget::None || salvage_running_) return;
        if (!IsMapReady()) return;
        if (target == SortTarget::Storage && !CanMoveToFromStorage()) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Xunlai storage is only reachable in outposts"));
            return;
        }
        const auto slots = SortSlots(target);
        if (slots.empty()) return;
        sort_target_ = target;
        sort_steps_left_ = static_cast<int>(slots.size()) * 3 + 10;
        sort_moves_ = 0;
        sort_waiting_ = false;
    }

    void StopSort(const char* message, sdk::LogLevel level = sdk::LogLevel::Info)
    {
        if (sort_target_ == SortTarget::None) return;
        sort_target_ = SortTarget::None;
        sort_waiting_ = false;
        if (message) sdk::Toast(level, message);
    }

    void ContinueSort()
    {
        if (!IsMapReady()) {
            StopSort(TR("Sorting stopped by the map change"), sdk::LogLevel::Warn);
            return;
        }
        const auto slots = SortSlots(sort_target_);
        const auto now = Clock::now();
        if (sort_waiting_) {
            if (Signature(slots) == sort_signature_) {
                if (now - sort_moved_at_ > std::chrono::seconds(3)) StopSort(TR("Sorting stopped: the game did not confirm a move"), sdk::LogLevel::Warn);
                return;
            }
            sort_waiting_ = false;
        }
        if (now - sort_moved_at_ < std::chrono::milliseconds(60)) return;
        if (--sort_steps_left_ < 0) {
            StopSort(TR("Sorting stopped: too many moves"), sdk::LogLevel::Warn);
            return;
        }
        std::vector<inv::SlotItem> facts;
        facts.reserve(slots.size());
        for (const auto& s : slots) facts.push_back(Describe(s.item));

        std::optional<inv::Move> move;
        if (settings_.sort_merge_stacks) move = inv::NextStackMerge(facts);
        const bool merge = move.has_value();
        if (!move) move = inv::NextSortMove(facts, sort_target_ == SortTarget::Storage ? inv::SortOrder::Storage : inv::SortOrder::Bags);
        if (!move) {
            const bool chain = sort_target_ == SortTarget::Bags && std::exchange(sort_then_storage_, false);
            StopSort(sort_moves_ ? (sort_target_ == SortTarget::Bags ? TR("Bags sorted") : TR("Storage sorted")) : (chain ? nullptr : TR("Already sorted")));
            if (chain) StartSort(SortTarget::Storage);
            return;
        }
        const auto& from = slots[move->from];
        const auto& to = slots[move->to];
        bool sent = false;
        if (merge) sent = GW::Items::MoveItem(from.item, to.item, move->quantity);
        else sent = GW::Items::MoveItem(from.item, to.bag, to.slot, from.item->quantity);  // onto an item: they swap
        if (!sent) {
            StopSort(TR("Sorting stopped: the game refused a move"), sdk::LogLevel::Warn);
            return;
        }
        ++sort_moves_;
        sort_signature_ = Signature(slots);
        sort_moved_at_ = now;
        sort_waiting_ = true;
    }

    // --- Keep salvaging
    //
    // Armed when the game starts a salvage you began with a kit. From then on a click on an item
    // in your bags salvages it with the same kit (the game still shows its salvage window or
    // confirmation where it would), until right-click, Esc, a map change or no kit is left.

    static bool InSalvageBag(const GW::Item* item)
    {
        if (!item->bag) return false;
        const auto id = item->bag->bag_id();
        return id >= Bag::Backpack && id <= Bag::Bag_2;
    }

    void OnSalvageStarted(const uint32_t* packet)  // {item_id, kit_id}
    {
        if (!settings_.repeat_salvage || salvage_running_) return;
        const GW::Item* kit = GW::Items::GetItemById(packet[1]);
        if (!kit || !IsAnySalvageKit(kit)) return;
        if (!repeat_kit_) repeat_count_ = 0;
        StopIdentify(sdk::LogLevel::Info, {});
        repeat_kit_ = kit->item_id;
        repeat_kind_ = KitKind(kit);
        if (repeat_pending_item_ == packet[0]) return;  // our own salvage, already counted
        if (const GW::Item* item = GW::Items::GetItemById(packet[0])) {
            SetRepeatPending(item);
            ++repeat_count_;
        }
    }

    void OnIdentifyStarted(const GW::UI::UIPacket::kUseKitOnItem* packet)
    {
        if (!settings_.repeat_identify || salvage_running_ || ident_all_running_) return;
        const GW::Item* kit = GW::Items::GetItemById(packet->kit_id);
        if (!kit || !IsIdentificationKit(kit)) return;
        if (!ident_kit_) {
            StopRepeat(sdk::LogLevel::Info, {});
            ident_count_ = 0;
        }
        ident_kit_ = kit->item_id;
        if (ident_pending_item_ == packet->item_id) return;  // our own, already counted
        ident_pending_item_ = packet->item_id;
        ident_pending_at_ = Clock::now();
        ++ident_count_;
    }

    // Using another kit switches to it; using anything else ends Keep salvaging / identifying.
    void OnUseItem(GW::HookStatus* status, uint32_t item_id)
    {
        if (!ToolActive()) return;
        const GW::Item* item = GW::Items::GetItemById(item_id);
        if (item && (IsAnySalvageKit(item) || IsIdentificationKit(item))) {
            status->blocked = true;  // no kit cursor: the next click uses the kit already
            SwitchTool(item, false);
            return;
        }
        StopTool(sdk::LogLevel::Info, {});
    }

    bool ToolActive() const { return repeat_kit_ != 0 || ident_kit_ != 0; }
    uint32_t ToolKit() const { return ident_kit_ ? ident_kit_ : repeat_kit_; }

    void StopTool(sdk::LogLevel level, const std::string& message)
    {
        StopRepeat(level, message);
        StopIdentify(level, message);
    }

    // From the window procedure or ImGui: the game state is changed on the game thread.
    static void RequestStopTool()
    {
        GW::GameThread::Enqueue([] {
            if (!g_inventory) return;
            g_inventory->StopRepeat(sdk::LogLevel::Info, "Stopped salvaging");
            g_inventory->StopIdentify(sdk::LogLevel::Info, "Stopped identifying");
        });
    }

    // Over our own windows ImGui takes the right-click (and Esc) before the window procedure.
    void StopToolOnImGuiInput()
    {
        if (!ToolActive()) return;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            RequestStopTool();
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) swallow_right_release_ = true;  // opens no item menu
        }
    }

    // Starts (or switches to) Keep salvaging / identifying with this kit. `announce`: say how to use it.
    void SwitchTool(const GW::Item* kit, bool announce)
    {
        if (IsIdentificationKit(kit)) {
            StopRepeat(sdk::LogLevel::Info, {});
            if (!ident_kit_) ident_count_ = 0;
            if (ident_kit_ == kit->item_id && !announce) return;
            ident_kit_ = kit->item_id;
            sdk::Toast(sdk::LogLevel::Info, announce ? TR("Click items in your bags to identify them; right-click stops")
                                                     : TRF("Identifying with {}", DisplayName(kit)));
            return;
        }
        if (!IsAnySalvageKit(kit)) return;
        StopIdentify(sdk::LogLevel::Info, {});
        if (!repeat_kit_) {
            repeat_count_ = 0;
            repeat_kit_ = kit->item_id;
            repeat_kind_ = KitKind(kit);
            sdk::Toast(sdk::LogLevel::Info, TR("Click items in your bags to salvage them; right-click stops"));
            return;
        }
        SwitchRepeatKit(kit);
    }

    // The overview's double-click (or menu) on a kit in your bags.
    void StartTool(uint32_t kit_id)
    {
        const GW::Item* kit = GW::Items::GetItemById(kit_id);
        if (!kit || !kit->bag || !kit->bag->IsInventoryBag() || salvage_running_ || ident_all_running_ || !IsMapReady()) return;
        SwitchTool(kit, true);
    }

    // A click on an item while Keep salvaging / identifying is on (game bags or the overview).
    void ApplyTool(const GW::Item* item)
    {
        if (IsAnySalvageKit(item) || IsIdentificationKit(item)) {
            SwitchTool(item, false);
            return;
        }
        if (KitKind(item)) return;  // other kits: nothing to do
        if (ident_kit_) IdentifyClicked(item);
        else if (repeat_kit_) SalvageClicked(item);
    }

    void IdentifyClicked(const GW::Item* item)
    {
        if (IsIdentified(item) || RarityOf(item) == inv::Rarity::White) {
            sdk::Toast(sdk::LogLevel::Info, TR("Nothing to identify"));
            return;
        }
        if (item->item_id == ident_pending_item_ && Clock::now() - ident_pending_at_ < std::chrono::seconds(1)) return;
        const GW::Item* kit = IdentKit();
        if (!kit) {
            StopIdentify(sdk::LogLevel::Warn, "Out of identification kits");
            return;
        }
        ident_pending_item_ = item->item_id;
        ident_pending_at_ = Clock::now();
        ++ident_count_;
        if (!GW::Items::IdentifyItem(kit->item_id, item->item_id)) {
            ident_pending_item_ = 0;
            --ident_count_;
            sdk::Toast(sdk::LogLevel::Warn, TR("The game refused to identify this item"));
        }
    }

    // The kit in hand, or the next identification kit once it is used up.
    const GW::Item* IdentKit()
    {
        const GW::Item* kit = GW::Items::GetItemById(ident_kit_);
        if (kit && IsIdentificationKit(kit) && kit->bag && kit->bag->IsInventoryBag()) return kit;
        kit = FindItem(IsIdentificationKit);
        if (!kit) return nullptr;
        ident_kit_ = kit->item_id;
        return kit;
    }

    void CheckIdentKit()
    {
        if (salvage_running_ || !IsMapReady()) {
            StopIdentify(sdk::LogLevel::Info, {});
            return;
        }
        if (!IdentKit()) StopIdentify(sdk::LogLevel::Warn, "Out of identification kits");
    }

    void StopIdentify(sdk::LogLevel level, const std::string& message)
    {
        if (!ident_kit_) return;
        ident_kit_ = 0;
        ident_pending_item_ = 0;
        if (!message.empty()) sdk::Toast(level, TRF("{} ({} item{} identified)", message, ident_count_, ident_count_ == 1 ? "" : "s"));
    }

    // True when the click belongs to Keep salvaging / identifying.
    bool OnRepeatClick(GW::HookStatus* status, GW::UI::UIPacket::kMouseAction* action, GW::Item* item)
    {
        if (!InSalvageBag(item) || item->item_id == ToolKit()) return false;
        if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_MENU) < 0) return false;
        const auto state = action->current_state;
        // Pressing on an item that cannot be salvaged (runes, inscriptions, materials...) ends Keep
        // salvaging before the game picks it up: dragging such an item while it was on crashed the game.
        if (state == GW::UI::UIPacket::ActionState::MouseDown && repeat_kit_ && !ident_kit_ && !KitKind(item) && !IsSalvagable(item)) {
            StopRepeat(sdk::LogLevel::Info, TRF("{} cannot be salvaged: stopped salvaging", DisplayName(item)));
            return false;
        }
        if (state == GW::UI::UIPacket::ActionState::MouseDoubleClick) {
            status->blocked = true;  // a quick second click must not use or equip the item
            return true;
        }
        if (state != GW::UI::UIPacket::ActionState::MouseClick && state != GW::UI::UIPacket::ActionState::MouseUp) return false;
        const auto now = Clock::now();
        if (item->item_id == last_click_item_ && now - last_click_at_ < std::chrono::milliseconds(250)) return true;
        last_click_item_ = item->item_id;
        last_click_at_ = now;
        // A drag that ends on an item is not a click.
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (std::abs(mouse.x - left_down_at_.x) > 6.0f || std::abs(mouse.y - left_down_at_.y) > 6.0f) return false;
        ApplyTool(item);
        return true;
    }

    void SalvageClicked(const GW::Item* item)
    {
        if (IsStarred(item)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Starred items are not salvaged"));
            return;
        }
        if (item->customized || item->equipped) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Customized items and weapon sets are not salvaged"));
            return;
        }
        // Anything else that cannot be salvaged ends Keep salvaging, as if you had put the kit away.
        if (!IsSalvagable(item)) {
            StopRepeat(sdk::LogLevel::Info, TRF("{} cannot be salvaged: stopped salvaging", DisplayName(item)));
            return;
        }
        // The game takes one salvage at a time: while the last one is on its way (or its window is
        // open) the click waits in line and starts the moment the game is done, instead of being lost.
        if (RepeatPending() || !repeat_queue_.empty()) {
            const auto queued = std::ranges::count(repeat_queue_, item->item_id) + (item->item_id == repeat_pending_item_ ? 1 : 0);
            if (queued >= std::max<int>(item->quantity, 1) || repeat_queue_.size() >= 100) return;  // already in line
            repeat_queue_.push_back(item->item_id);
            repeat_waiting_ = repeat_queue_.size();
            return;
        }
        StartRepeatSalvage(item);
    }

    void StartRepeatSalvage(const GW::Item* item)
    {
        const GW::Item* kit = RepeatKit();
        if (!kit) {
            StopRepeat(sdk::LogLevel::Warn, TR("Out of salvage kits"));
            return;
        }
        SetRepeatPending(item);
        ++repeat_count_;
        if (!StartSalvageChecked(kit, item)) {
            repeat_pending_item_ = 0;
            --repeat_count_;
            sdk::Toast(sdk::LogLevel::Warn, TR("The game refused to salvage this item"));
        }
    }

    // Next item in line, once the last salvage is done. Game thread (Update).
    void ContinueRepeatQueue()
    {
        while (repeat_kit_ && !repeat_queue_.empty() && !RepeatPending()) {
            const uint32_t id = repeat_queue_.front();
            repeat_queue_.erase(repeat_queue_.begin());
            repeat_waiting_ = repeat_queue_.size();
            const GW::Item* item = GW::Items::GetItemById(id);
            if (!item || !InSalvageBag(item) || IsStarred(item) || item->customized || item->equipped || !IsSalvagable(item)) continue;
            StartRepeatSalvage(item);
        }
    }

    void SetRepeatPending(const GW::Item* item)
    {
        repeat_pending_item_ = item->item_id;
        repeat_pending_quantity_ = item->quantity;
        repeat_pending_at_ = Clock::now();
        repeat_done_at_ = {};
    }

    // Lesser kit on an item with upgrades: "you can only salvage materials with a lesser salvage kit".
    static bool LesserKitPromptOpen() { return GW::UI::GetMultilineTextFrameByEncodedString(L"\x7c82\x10a", true) != nullptr; }

    // The last salvage is still on its way, or its salvage window (or the lesser kit's question) is open.
    // No fixed wait: done as soon as the item is gone or its stack shrank.
    bool RepeatPending()
    {
        if (!repeat_pending_item_) return false;
        const auto now = Clock::now();
        const auto* info = GW::Items::GetSalvageSessionInfo();
        const bool window = info && info->item_id == repeat_pending_item_;
        const GW::Item* item = BagItem(repeat_pending_item_);
        if (!item || item->quantity != repeat_pending_quantity_) {
            // Salvaged. Give its salvage window a moment to close before the next one starts.
            if (repeat_done_at_ == Clock::time_point{}) repeat_done_at_ = now;
            if (window && now - repeat_done_at_ < std::chrono::milliseconds(500)) return true;
            repeat_pending_item_ = 0;
            return false;
        }
        const auto age = now - repeat_pending_at_;
        if (window || LesserKitPromptOpen()) return age < std::chrono::seconds(30);  // you choose in the game's window
        return age < std::chrono::seconds(5);                                         // no answer from the game yet (GWToolbox: 5 s)
    }

    // The kit in hand, or the next one of the same kind once it is used up.
    const GW::Item* RepeatKit()
    {
        const GW::Item* kit = GW::Items::GetItemById(repeat_kit_);
        if (kit && IsAnySalvageKit(kit) && kit->bag && kit->bag->IsInventoryBag()) return kit;
        if (!settings_.salvage_next_kit) return nullptr;
        kit = FindItem(IsAnySalvageKit, repeat_kind_);
        if (!kit || KitKind(kit) != repeat_kind_) return nullptr;
        repeat_kit_ = kit->item_id;
        return kit;
    }

    void SwitchRepeatKit(const GW::Item* kit)
    {
        if (kit->item_id == repeat_kit_) return;
        repeat_kit_ = kit->item_id;
        repeat_kind_ = KitKind(kit);
        sdk::Toast(sdk::LogLevel::Info, TRF("Salvaging with {}", DisplayName(kit)));
    }

    void CheckRepeatKit()
    {
        if (salvage_running_ || !IsMapReady()) {
            StopRepeat(sdk::LogLevel::Info, {});
            return;
        }
        if (!RepeatKit()) {
            StopRepeat(sdk::LogLevel::Warn, TR("Out of salvage kits"));
            return;
        }
        ContinueRepeatQueue();
    }

    void StopRepeat(sdk::LogLevel level, const std::string& message)
    {
        if (!repeat_kit_) return;
        repeat_kit_ = 0;
        repeat_kind_ = 0;
        repeat_pending_item_ = 0;
        repeat_queue_.clear();
        repeat_waiting_ = 0;
        if (!message.empty()) sdk::Toast(level, TRF("{} ({} item{} salvaged)", message, repeat_count_, repeat_count_ == 1 ? "" : "s"));
    }

    // A hint next to the cursor while Keep salvaging / identifying is on.
    void DrawRepeatBadge() const
    {
        if (!ToolActive()) return;
        const float s = sdk::Scale();
        const size_t waiting = repeat_waiting_;
        const std::string text = ident_kit_   ? std::format("Identifying ({}) - right-click to stop", ident_count_)
                                 : waiting ? TRF("Salvaging ({}, {} waiting) - right-click to stop", repeat_count_, waiting)
                                           : TRF("Salvaging ({}) - right-click to stop", repeat_count_);
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const ImVec2 p(mouse.x + 22.0f * s, mouse.y + 20.0f * s);
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        const ImVec2 a(p.x - 6.0f * s, p.y - 3.0f * s);
        const ImVec2 b(p.x + size.x + 6.0f * s, p.y + size.y + 3.0f * s);
        draw->AddRectFilled(a, b, ui::WithAlpha(ui::color::Background, 0.9f), 4.0f * s);
        draw->AddRect(a, b, ui::color::Accent, 4.0f * s);
        draw->AddText(p, ui::color::Text, text.c_str());
    }

    // Frames in the game's inventory slots: starred, consumable, unidentified or chosen rarities (GWToolbox Inventory Overlay).
    void DrawSlotOverlay() const
    {
        const auto& s = settings_;
        if (!s.overlay_enabled) return;
        const auto instance = GW::Map::GetInstanceType();
        if (!((instance == GW::Constants::InstanceType::Outpost && s.overlay_in_outpost) ||
              (instance == GW::Constants::InstanceType::Explorable && s.overlay_in_explorable))) return;
        std::vector<uint32_t> ids;
        {
            std::lock_guard lock(g_slot_mutex);
            ids = g_slot_frames;
        }
        if (ids.empty()) return;
        const GW::UI::Frame* root = GW::UI::GetRootFrame();
        if (!root) return;
        const ImVec2 origin = ImGui::GetMainViewport()->Pos;
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        const float scale = sdk::Scale();
        for (const uint32_t id : ids) {
            const GW::UI::Frame* frame = GW::UI::GetFrameById(id);
            if (!frame || !frame->IsVisible()) continue;
            const GW::Item* item = SlotItem(frame);
            if (!item) continue;
            ImU32 color = 0;
            const auto rarity = RarityOf(item);
            if (s.overlay_starred && IsStarred(item)) color = IM_COL32(255, 105, 180, 255);
            else if (s.overlay_usable && item->type == ItemType::Usable) color = IM_COL32(255, 204, 86, 255);
            else if (s.overlay_unidentified && !IsIdentified(item) && rarity != inv::Rarity::White) color = IM_COL32(190, 190, 190, 255);
            else if ((s.overlay_blue && rarity == inv::Rarity::Blue) || (s.overlay_purple && rarity == inv::Rarity::Purple) ||
                     (s.overlay_gold && rarity == inv::Rarity::Gold) || (s.overlay_green && rarity == inv::Rarity::Green)) color = RarityColor(rarity);
            if (!color) continue;
            const auto tl = frame->position.GetTopLeftOnScreen(root);
            const auto br = frame->position.GetBottomRightOnScreen(root);
            draw->AddRect(ImVec2(std::round(tl.x) + origin.x + 1.0f, std::round(tl.y) + origin.y + 1.0f),
                          ImVec2(std::round(br.x) + origin.x - 1.0f, std::round(br.y) + origin.y - 1.0f), color, 0.0f, 2.0f * scale);
        }
    }

    // --- Inventory overview

    struct Selection {
        Bag bag = Bag::None;
        uint32_t slot = 0;
        uint32_t item_id = 0;
    };

    static constexpr auto kPriceInterval = std::chrono::minutes(30);

    static uint32_t TraderUnit(const Tile& t) { return t.material && !t.rare_material ? 10 : 1; }  // common materials are traded by 10

    static uint64_t TraderWorth(const Tile& t) { return static_cast<uint64_t>(t.trader_price) * t.quantity / TraderUnit(t); }

    // What the stack is worth: the trader quote where there is one, else what a merchant pays.
    static uint64_t StackWorth(const Tile& t)
    {
        return t.trader_price ? TraderWorth(t) : static_cast<uint64_t>(t.value) * t.quantity;
    }

    static std::string Initials(const std::string& name)
    {
        std::string out;
        bool word = false;
        for (const char c : name) {
            const bool letter = std::isalnum(static_cast<unsigned char>(c)) != 0;
            if (letter && !word && out.size() < 2) out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            word = letter;
        }
        return out;
    }

    static void ShadowText(ImDrawList* draw, float size, ImVec2 p, ImU32 color, const char* text)
    {
        ImFont* font = ImGui::GetFont();
        draw->AddText(font, size, ImVec2(p.x + 1, p.y + 1), IM_COL32(0, 0, 0, 230), text);
        draw->AddText(font, size, p, color, text);
    }

    static std::vector<Bag> ViewBags(OverviewView view)
    {
        std::vector<Bag> bags;
        if (view == OverviewView::Bags || view == OverviewView::Everything) {
            for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Equipment_Pack); ++id) bags.push_back(static_cast<Bag>(id));
        }
        if (view == OverviewView::Storage || view == OverviewView::Everything) {
            for (auto id = static_cast<int>(Bag::Storage_1); id <= static_cast<int>(Bag::Storage_14); ++id) bags.push_back(static_cast<Bag>(id));
        }
        if (view == OverviewView::Materials || view == OverviewView::Everything) bags.push_back(Bag::Material_Storage);
        return bags;
    }

    void BuildPanes()
    {
        const bool storage_ok = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost && GW::Items::CanAccessXunlaiChest();
        panes_.clear();
        used_slots_ = total_slots_ = 0;
        merchant_total_ = trader_total_ = 0;
        any_stale_ = false;
        std::scoped_lock lock(price_mutex_);
        for (const Bag id : ViewBags(static_cast<OverviewView>(OverviewViewIndex()))) {
            const bool storage = id == Bag::Material_Storage || (id >= Bag::Storage_1 && id <= Bag::Storage_14);
            const GW::Bag* bag = !storage || storage_ok ? GW::Items::GetBag(id) : nullptr;
            Pane pane;
            if (bag && bag->items.valid()) {
                pane.bag = id;
                const char* title = BagTitle(id);
                pane.title = title ? title : TRF("Storage {}", static_cast<int>(id) - static_cast<int>(Bag::Storage_1) + 1);
                for (uint32_t slot = 0; slot < bag->items.size(); ++slot) pane.tiles.push_back(MakeTile(bag->items[slot], id, slot));
                if (storage) seen_storage_[static_cast<int>(id)] = pane;
            }
            else if (const auto seen = seen_storage_.find(static_cast<int>(id)); storage && seen != seen_storage_.end()) {
                pane = seen->second;
                pane.stale = true;
                any_stale_ = true;
            }
            else {
                continue;
            }
            for (auto& t : pane.tiles) {
                ++total_slots_;
                if (!t.item_id) continue;
                ++used_slots_;
                const auto quote = t.trader_id && settings_.overview_trader_prices ? prices_.find(t.trader_id) : prices_.end();
                t.trader_price = quote == prices_.end() ? 0 : quote->second;
                merchant_total_ += static_cast<uint64_t>(t.value) * t.quantity;
                trader_total_ += TraderWorth(t);
            }
            panes_.push_back(std::move(pane));
        }
        // The five bag slots (backpack, belt pouch, bags 1 and 2, equipment pack) for the column under the
        // character; a slot without a bag stays as an empty frame.
        bag_icons_.clear();
        GW::ItemArray* all_items = GW::Items::GetItemArray();
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Equipment_Pack); ++id) {
            const GW::Bag* bag = GW::Items::GetBag(static_cast<Bag>(id));
            BagIcon icon;
            icon.title = BagTitle(static_cast<Bag>(id));
            if (bag && bag->items.valid()) {
                // The bag item points back at the bag it opens (bag_equipped); container_item as fallback.
                const GW::Item* bag_item = nullptr;
                if (all_items && all_items->valid()) {
                    for (const GW::Item* item : *all_items) {
                        if (item && item->bag_equipped == bag) {
                            bag_item = item;
                            break;
                        }
                    }
                }
                if (!bag_item && bag->container_item) bag_item = GW::Items::GetItemById(bag->container_item);
                icon.tile = MakeTile(bag_item, static_cast<Bag>(id), 0);
                icon.present = true;
                icon.total = bag->items.size();
                for (uint32_t i = 0; i < bag->items.size(); ++i) icon.used += bag->items[i] ? 1u : 0u;
            }
            bag_icons_.push_back(std::move(icon));
        }
        BuildCharacter();
    }

    void BuildCharacter()
    {
        // Your heroes in the party, in party order.
        party_heroes_.clear();
        const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
        const GW::AgentLiving* me = GW::Agents::GetControlledCharacter();
        if (party && me && party->heroes.valid()) {
            for (const auto& h : party->heroes) {
                if (h.owner_player_id == me->login_number) party_heroes_.push_back({static_cast<uint32_t>(h.hero_id), h.agent_id});
            }
        }
        const auto chosen = std::ranges::find(party_heroes_, char_hero_, &PartyHero::hero_id);
        if (chosen == party_heroes_.end()) char_hero_ = 0;  // left the party
        char_agent_ = char_hero_ ? chosen->agent_id : 0;

        const GW::Inventory* hero_inv = char_hero_ ? GW::Items::GetHeroInventory(static_cast<GW::Constants::HeroID>(char_hero_)) : nullptr;
        const GW::Bag* worn = char_hero_ ? (hero_inv ? hero_inv->equipped_items : nullptr) : GW::Items::GetBag(Bag::Equipped_Items);
        for (uint32_t i = 0; i < kEquippedSlots; ++i) {
            const GW::Item* item = worn && worn->items.valid() && i < worn->items.size() ? worn->items[i] : nullptr;
            equipped_[i] = MakeTile(item, Bag::Equipped_Items, i);
        }

        // The cape is no item: it is your guild's, so only you wear one, and only in a guild.
        cape_guild_.clear();
        if (!char_hero_) {
            const GW::Guild* guild = GW::GuildMgr::GetPlayerGuild();
            if (guild && guild->name[0]) {
                cape_guild_ = text::Narrow(guild->name);
                if (guild->tag[0]) cape_guild_ += std::format(" [{}]", text::Narrow(guild->tag));
            }
        }
    }

    void RefreshPrices()
    {
        if (!settings_.overview_trader_prices || fetching_prices_) return;
        const auto now = Clock::now();
        if (prices_failed_.exchange(false)) prices_requested_ = now - kPriceInterval + std::chrono::minutes(1);  // retry in a minute
        if (prices_requested_.time_since_epoch().count() != 0 && now - prices_requested_ < kPriceInterval) return;
        if (price_thread_.joinable()) price_thread_.join();
        prices_requested_ = now;
        fetching_prices_ = true;
        price_thread_ = std::thread([this] {
            const auto response = http::Get(L"https://kamadan.gwtoolbox.com/trader_quotes", 10000);
            auto parsed = response.ok ? world_overlay::ParseTraderQuotes(response.body) : decltype(prices_){};
            const bool ok = !parsed.empty();
            {
                std::scoped_lock lock(price_mutex_);
                if (ok) {
                    prices_ = std::move(parsed);
                    price_error_.clear();
                }
                else {
                    price_error_ = response.ok ? "unexpected answer" : response.error;
                }
            }
            if (!ok) prices_failed_ = true;
            fetching_prices_ = false;
        });
    }

    std::string PriceStatus()
    {
        if (!settings_.overview_trader_prices) return {};
        if (fetching_prices_) return "   (loading trader prices...)";
        std::scoped_lock lock(price_mutex_);
        if (prices_.empty() && !price_error_.empty()) return TR("   (trader prices unavailable: ") + price_error_ + ")";
        return {};
    }

    static bool CanMoveTiles(const Tile& t, bool stale)
    {
        return !stale && t.item_id && CanMoveToFromStorage();
    }

    // A click on a tile while Keep salvaging / identifying is on.
    void RequestApplyTool(const Tile& t, bool stale)
    {
        if (stale || t.bag < Bag::Backpack || t.bag > Bag::Bag_2) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Only items in your bags can be identified or salvaged"));
            return;
        }
        const uint32_t id = t.item_id;
        GW::GameThread::Enqueue([id] {
            const GW::Item* item = GW::Items::GetItemById(id);
            if (!item || !g_inventory || !g_inventory->ToolActive() || item->item_id == g_inventory->ToolKit()) return;
            g_inventory->ApplyTool(item);
        });
    }

    // A tile from your bags dragged out of every ImGui window and let go: dropped on the ground,
    // as dragging it out of the game's own bags does (Shift: choose how many of a stack).
    void DropDraggedOutItem()
    {
        if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::GetFrameCount() - drag_frame_ > 2) return;
        const DragItem d = drag_last_;
        drag_frame_ = -100;
        if (!settings_.drop_on_drag_out || !d.item_id) return;
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenBlockedByPopup)) return;
        if (!InBags(d.bag)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Only items in your bags can be dropped"));
            return;
        }
        if (IsStarred(GW::Items::GetItemById(d.item_id))) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Starred items are not dropped"));
            return;
        }
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) {
            // The game cannot drop items in towns and outposts: offer to destroy it instead.
            const GW::Item* item = GW::Items::GetItemById(d.item_id);
            if (!item) return;
            dd_item_ = d.item_id;
            dd_name_ = ItemName(item);
            dd_rarity_ = RarityOf(item);
            dd_max_ = std::max<uint16_t>(d.quantity, 1);
            dd_quantity_ = dd_max_;
            dd_destroy_ = true;
            open_dd_popup_ = true;
            return;
        }
        if (ImGui::GetIO().KeyShift && d.quantity > 1) {
            const GW::Item* item = GW::Items::GetItemById(d.item_id);
            if (!item) return;
            dd_item_ = d.item_id;
            dd_name_ = ItemName(item);
            dd_rarity_ = RarityOf(item);
            dd_max_ = d.quantity;
            dd_quantity_ = d.quantity;
            dd_destroy_ = false;
            open_dd_popup_ = true;
            return;
        }
        RequestDrop(d.item_id, d.quantity ? d.quantity : 1);
        next_build_ = {};
    }

    void RequestMove(const Tile& t, bool choose_amount, bool stale)
    {
        if (!CanMoveTiles(t, stale)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Items move between your bags and Xunlai storage in outposts only"));
            return;
        }
        const uint32_t id = t.item_id;
        GW::GameThread::Enqueue([id, choose_amount] {
            if (g_inventory) g_inventory->CtrlClickMove(GW::Items::GetItemById(id), choose_amount);
        });
    }

    // Double click: like in the game's own bags, equips weapons and armor and uses the rest.
    // An identification or salvage kit stays in hand instead: each item clicked next is
    // identified or salvaged with it, until right-click.
    // Equips on you (agent 0) or a hero. Game thread only.
    void EquipOn(const GW::Item* item, uint32_t agent)
    {
        equip_agent_ = agent;
        bool ok;
        if (agent) {
            // Straight to the game's equip message, so a hero's gear does not depend on GWCA's wrapper.
            uint32_t packet[2] = {item->item_id, agent};
            ok = GW::UI::SendUIMessage(GW::UI::UIMessage::kEquipItem, packet);
        } else {
            ok = GW::Items::EquipItem(item, agent);
        }
        equip_agent_ = 0;
        if (!ok) sdk::Toast(sdk::LogLevel::Warn, TRF("The game refused to equip item {} (agent {})", item->item_id, agent));
    }

    void RequestUse(const Tile& t, bool stale)
    {
        // Equipment and upgrade parts may also be used straight from the Xunlai chest.
        const bool chest_ok = t.bag >= Bag::Storage_1 && t.bag <= Bag::Storage_14
                              && (EquipsOnUse(t.type) || NeedsTargetItem(t.type)) && GW::Items::CanAccessXunlaiChest();
        if (stale || (!chest_ok && (t.bag < Bag::Backpack || t.bag > Bag::Equipment_Pack))) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Only items in your bags can be used or equipped"));
            return;
        }
        // Runes, insignias, weapon upgrades and dyes put the game into its "apply to which item"
        // cursor, which belongs to the game's own inventory window: started without that window
        // it crashes the game. So the window is opened first, then the game picks the target.
        if (NeedsTargetItem(t.type)) {
            const uint32_t uid = t.item_id;
            GW::GameThread::Enqueue([this, uid] {
                const GW::Item* item = GW::Items::GetItemById(uid);
                if (!item || !NeedsTargetItem(item->type)) return;
                const GW::UI::WindowPosition* pos = GW::UI::GetWindowPosition(GW::UI::WindowID_InventoryBags);
                if (!pos) {
                    sdk::Toast(sdk::LogLevel::Warn, TR("The game's inventory window is not available"));
                    return;
                }
                if (!pos->visible()) {
                    // The window's frame is only created a few ticks after it is shown; using the
                    // item before that trips the game's "frameId" assertion (crash seen 2026-12-13).
                    GW::UI::SetWindowVisible(GW::UI::WindowID_InventoryBags, true);
                    apply_item_ = uid;
                    apply_at_ = Clock::now();
                    return;
                }
                GW::Items::UseItem(item);
                sdk::Toast(sdk::LogLevel::Info, TR("Now click the item in the game's inventory to apply it"));
            });
            return;
        }
        // Equipment goes to whoever the character column shows: you or one of your heroes.
        // Heroes wear their own armor, so only weapons and off-hands can be given to them.
        const uint32_t agent = char_hero_ ? char_agent_ : 0;
        if (char_hero_ && EquipsOnUse(t.type)) {
            if (!IsHeroEquippable(t.type)) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Heroes can only be given weapons, off-hands and shields"));
                return;
            }
            if (!agent) {
                sdk::Toast(sdk::LogLevel::Warn, TR("The hero is not in this instance"));
                return;
            }
        }
        const uint32_t id = t.item_id;
        GW::GameThread::Enqueue([this, id, agent] {
            const GW::Item* item = GW::Items::GetItemById(id);
            if (!item || NeedsTargetItem(item->type)) return;
            if (IsIdentificationKit(item) || IsAnySalvageKit(item)) {
                if (g_inventory) g_inventory->StartTool(id);
                return;
            }
            if (EquipsOnUse(item->type)) EquipOn(item, agent);
            else GW::Items::UseItem(item);
        });
        if (char_hero_ && EquipsOnUse(t.type)) next_build_ = {};
    }

    void DrawOverview(bool* visible)
    {
        RefreshPrices();
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(980.0f * s, 600.0f * s), ImGuiCond_FirstUseEver);
        {
            // Never so small that the grid shows fewer than 3 columns or the character
            // column cuts off its equipment and the hero choice below it.
            const ImGuiStyle& st = ImGui::GetStyle();
            const float tile = std::clamp(settings_.overview_tile, 28.0f, 96.0f) * s;
            const float grid_min = 3.0f * tile + 2.0f * 3.0f * s + st.ScrollbarSize;
            const float char_min = CharacterColumnWidth() + 2.0f * st.WindowPadding.x + st.ScrollbarSize;
            const float min_w = 2.0f * st.WindowPadding.x + grid_min + st.ItemSpacing.x + char_min;
            const float min_h = overview_header_h_ > 0.0f && char_content_h_ > 0.0f ? overview_header_h_ + char_content_h_ + st.WindowPadding.y : 0.0f;
            ImGui::SetNextWindowSizeConstraints(ImVec2(min_w, min_h), ImVec2(FLT_MAX, FLT_MAX));
        }
        std::string title = "Inventory Overview";
        if (const wchar_t* name = GW::PlayerMgr::GetPlayerName(); name && *name) title = text::Narrow(name);
        title += "###inventory_overview_gwr";
        if (ImGui::Begin(title.c_str(), visible)) {
            static constexpr const char* kViews[] = {"Bags", "Storage", "Materials", "Everything"};
            static constexpr const char* kShortViews[] = {"B", "S", "M", "E"};
            const int view_count = IsMelandrusAccord() ? 1 : static_cast<int>(std::size(kViews));

            // The top row narrows in steps: the search keeps room for 10 characters, then
            // "Everything" goes, then the remaining chips shrink to their initials.
            const ImGuiStyle& style = ImGui::GetStyle();
            const float gap = style.ItemSpacing.x;
            const float frame_h = ImGui::GetFrameHeight();
            const float row_right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            const float sort_w = frame_h * 2.0f + gap; // Account + gear, right-aligned
            const float search_min = ImGui::CalcTextSize("0000000000").x + frame_h * 2.1f;
            auto chips_width = [&](const char* const* labels, int count) {
                float w = 0.0f;
                for (int i = 0; i < count; ++i) w += ImGui::CalcTextSize(labels[i]).x + style.FramePadding.x * 2.4f + (i ? gap : 0.0f);
                return w;
            };
            const float fixed_w = gap + search_min + gap + sort_w;
            const float row_w = row_right - ImGui::GetCursorPosX();
            int shown = view_count;
            const char* const* labels = kViews;
            if (view_count > 3 && chips_width(kViews, view_count) + fixed_w > row_w) shown = 3;
            if (chips_width(kViews, shown) + fixed_w > row_w) labels = kShortViews;

            for (int i = 0; i < shown; ++i) {
                if (i) ImGui::SameLine();
                if (ui::Chip(labels[i], OverviewViewIndex() == i)) {
                    settings_.overview_view = i;
                    next_build_ = {};
                    RequestSave();
                }
                if (labels != kViews && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kViews[i]);
            }
            ImGui::SameLine();
            const float search_w = std::max(search_min, row_right - sort_w - gap - ImGui::GetCursorPosX());
            // The search is reached only through Ctrl+F; Tab must not jump into it.
            if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F)) ImGui::SetKeyboardFocusHere();
            ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
            ui::SearchBox("##inv_search", &filter_, TR("Search items..."), search_w);
            ImGui::PopItemFlag();
            DrawAccountButton();
            ImGui::SameLine();
            if (ui::IconButton("##inv_options", "gear", ImGui::GetFrameHeight(), TR("Grid options"))) ImGui::OpenPopup("##inv_options_popup");
            DrawOverviewOptions();

            if (const auto now = Clock::now(); now >= next_build_) {
                BuildPanes();
                next_build_ = now + std::chrono::milliseconds(300);
            }
            ui::TextSecondary("%s", (TRF("{} / {} slots used    Merchant {}    Trader {}{}{}", used_slots_, total_slots_, inv::FormatGold(merchant_total_),
                                                 trader_total_ ? inv::FormatGold(trader_total_) : std::string("-"), PriceStatus(),
                                                 any_stale_ ? TR("    Storage as last seen in an outpost") : "")
                                         + "    " + XunlaiGoldText())
                                        .c_str());
            DrawXunlaiBar();
            DrawActionsBar();

            const float spacing = ImGui::GetStyle().ItemSpacing.x;
            const float char_w = CharacterColumnWidth() + 2.0f * ImGui::GetStyle().WindowPadding.x;
            const float grid_w = std::max(160.0f * s, ImGui::GetContentRegionAvail().x - char_w - spacing);
            overview_header_h_ = ImGui::GetCursorPosY();
            if (ImGui::BeginChild("##grid", ImVec2(grid_w, 0))) DrawGrid();
            ImGui::EndChild();
            ImGui::SameLine();
            if (ImGui::BeginChild("##character", ImVec2(0, 0), ImGuiChildFlags_Borders)) DrawCharacter();
            ImGui::EndChild();
        }
        ImGui::End();
    }

    // --- Sort and salvage (what the old Inventory Manager window offered)

    void DrawAccountButton()
    {
        // Account overview, right-aligned together with the options gear that follows it.
        const float h = ImGui::GetFrameHeight();
        const float w = h * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine();
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - w));
        if (ui::IconButton("##inv_account", "users", h, TR("Account overview: items of all your characters and the storage"), account_visible_)) account_visible_ = !account_visible_;
    }

    // The labelled Sort button, next to Salvage in the actions bar. It sorts what the current view shows:
    // Bags -> bags, Storage -> Xunlai storage, Materials/Everything -> bags, then storage when reachable.
    void DrawSortButton(bool compact = false)
    {
        const bool idle = sort_target_ == SortTarget::None && !salvage_running_;
        const bool storage_ok = CanMoveToFromStorage();
        const int view = OverviewViewIndex();
        const bool storage_only = view == 1;
        const bool enabled = idle && (!storage_only || storage_ok);
        if (ui::SecondaryButton(compact ? "##inv_sort" : TR("Sort"), "list", ImVec2(0, 0), enabled)) {
            sort_request_ = storage_only ? SortTarget::Storage : SortTarget::Bags;
            sort_then_storage_ = view >= 2 && storage_ok;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (storage_only) {
                ImGui::SetTooltip(storage_ok ? TR("Merge partial stacks and order the Xunlai storage (/sort storage)") : TR("In an outpost with Xunlai storage only"));
            } else if (view >= 2) {
                ImGui::SetTooltip(storage_ok ? TR("Merge partial stacks and order your bags, then the Xunlai storage")
                                             : TR("Merge partial stacks and order your bags (storage in an outpost only)"));
            } else {
                ImGui::SetTooltip(TR("Merge partial stacks and order your bags by kind, rarity and item (/sort)"));
            }
        }
    }

    void DrawActionsBar()
    {
        const bool idle = sort_target_ == SortTarget::None && !salvage_running_;
        if (!idle) {
            ImGui::AlignTextToFramePadding();
            ui::TextSecondary("%s", salvage_running_ ? TRF("Salvaging... {} done", salvaged_).c_str() : TR("Sorting..."));
            ImGui::SameLine();
            if (ui::SecondaryButton(TR("Stop"), "stop")) {
                cancel_salvage_ = true;
                sort_then_storage_ = false;
                StopSort(TR("Sorting stopped"));
            }
        }
        bool line = !idle;  // something is already on this row
        if (ident_all_running_) {
            if (line) ImGui::SameLine();
            line = true;
            ImGui::AlignTextToFramePadding();
            ui::TextSecondary("%s", TRF("Identifying... {} done", ident_all_done_).c_str());
            ImGui::SameLine();
            if (ui::SecondaryButton(TR("Stop identifying"), "stop")) cancel_ident_all_ = true;
        }
        if (repeat_kit_) {
            if (line) ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            line = true;
            ui::TextSecondary("%s", TRF("Keep salvaging: {} item{}", repeat_count_, repeat_count_ == 1 ? "" : "s").c_str());
            ImGui::SameLine();
            if (ui::SecondaryButton(TR("Stop salvaging"), "stop")) {
                GW::GameThread::Enqueue([] {
                    if (g_inventory) g_inventory->StopRepeat(sdk::LogLevel::Info, "Stopped salvaging");
                });
            }
        }
        if (ident_kit_) {
            if (line) ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ui::TextSecondary("%s", TRF("Keep identifying: {} item{}", ident_count_, ident_count_ == 1 ? "" : "s").c_str());
            ImGui::SameLine();
            if (ui::SecondaryButton(TR("Stop identifying"), "stop")) {
                GW::GameThread::Enqueue([] {
                    if (g_inventory) g_inventory->StopIdentify(sdk::LogLevel::Info, "Stopped identifying");
                });
            }
        }
    }

    // --- Xunlai gold and materials (the storage window's buttons)

    static constexpr uint32_t kMaxGoldOnCharacter = 100'000;
    static constexpr uint32_t kMaxGoldInStorage = 1'000'000;

    // Whether text of width text_w plus these labelled icon buttons (in the current font, sized as
    // ui::SecondaryButton sizes them) fit on one line of the window.
    static bool BarFits(float text_w, std::initializer_list<const char*> labels)
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float h = ImGui::GetFrameHeight();
        float w = text_w;
        for (const char* label : labels) {
            w += style.ItemSpacing.x + ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 1.4f * 2
                 + h * 0.55f + style.ItemInnerSpacing.x;
        }
        return w <= ImGui::GetContentRegionAvail().x;
    }

    // Gold on you / in the chest, shown in the info line above the buttons.
    static std::string XunlaiGoldText()
    {
        const uint32_t on_char = GW::Items::GetGoldAmountOnCharacter();
        // Melandru's Accord characters have no Xunlai storage: only the gold they carry.
        if (IsMelandrusAccord()) return TRF("Gold  {} on you", inv::FormatGold(on_char));
        return TRF("Gold {} / {}", inv::FormatGold(on_char), inv::FormatGold(GW::Items::GetGoldAmountInStorage()));
    }

    void DrawXunlaiBar()
    {
        const uint32_t on_char = GW::Items::GetGoldAmountOnCharacter();
        if (IsMelandrusAccord()) {
            ImGui::PushFont(nullptr, ui::kFontSizeSmall);
            const bool compact = !BarFits(0.f, {TR("Identify"), TR("Salvage"), TR("Sort")});
            ImGui::PopFont();
            ImGui::PushFont(nullptr, ui::kFontSizeSmall);
            DrawIdentifyAllButton(compact);
            ImGui::SameLine();
            DrawSalvageAllButton(compact);
            ImGui::SameLine();
            DrawSortButton(compact);
            ImGui::PopFont();
            return;
        }
        const float s = sdk::Scale();
        const bool usable = CanMoveToFromStorage();
        const uint32_t in_storage = GW::Items::GetGoldAmountInStorage();
        const uint32_t can_deposit = std::min(on_char, kMaxGoldInStorage - std::min(in_storage, kMaxGoldInStorage));
        const uint32_t can_withdraw = std::min(in_storage, kMaxGoldOnCharacter - std::min(on_char, kMaxGoldOnCharacter));

        ImGui::PushFont(nullptr, ui::kFontSizeSmall);
        // Too narrow for the labels: show only the icons (the tooltips still say what they do).
        const bool compact = !BarFits(0.f, {TR("Deposit"), TR("Withdraw"), TR("Store mats"), TR("Identify"), TR("Salvage"), TR("Sort")});
        ImGui::PopFont();

        ImGui::PushFont(nullptr, ui::kFontSizeSmall);
        if (ui::SecondaryButton(compact ? "##xunlai_deposit" : TR("Deposit"), "arrow-down", ImVec2(0, 0), usable && can_deposit)) OpenGoldPopup(true, can_deposit);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(usable ? TR("Deposit gold") : TR("In an outpost with Xunlai storage only"));
        ImGui::SameLine();
        if (ui::SecondaryButton(compact ? "##xunlai_withdraw" : TR("Withdraw"), "arrow-up", ImVec2(0, 0), usable && can_withdraw)) OpenGoldPopup(false, can_withdraw);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(usable ? TR("Withdraw gold") : TR("In an outpost with Xunlai storage only"));
        ImGui::SameLine();
        if (ui::SecondaryButton(compact ? "##xunlai_store_mats" : TR("Store mats"), "box", ImVec2(0, 0), usable)) {
            GW::GameThread::Enqueue([] {
                if (!g_inventory || !CanMoveToFromStorage()) return;
                const auto [moved, full] = g_inventory->mover_.StoreAllMaterials();
                if (full) sdk::Toast(sdk::LogLevel::Warn, TRF("{} material stack(s) did not fit in the material storage", full));
                else if (!moved) sdk::Toast(sdk::LogLevel::Info, TR("No materials in your bags"));
            });
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(usable ? TR("Move every material in your bags into the material storage") : TR("In an outpost with Xunlai storage only"));
        }
        ImGui::SameLine();
        DrawIdentifyAllButton(compact);
        ImGui::SameLine();
        DrawSalvageAllButton(compact);
        ImGui::SameLine();
        DrawSortButton(compact);
        ImGui::PopFont();
        DrawGoldPopup(s);
    }

    // --- Identify all: every unidentified item in your bags, one after another, with your kits.

    void DrawIdentifyAllButton(bool compact = false)
    {
        const bool enabled = !ident_all_running_ && !salvage_running_ && sort_target_ == SortTarget::None;
        if (ui::SecondaryButton(compact ? "##identify_all" : TR("Identify"), "exclamation", ImVec2(0, 0), enabled)) {
            GW::GameThread::Enqueue([] {
                if (g_inventory) g_inventory->StartIdentifyAll();
            });
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(TR("Identify every unidentified item in your bags with your identification kits"));
        }
    }

    // --- Salvage all button: a menu picks the highest rarity; it and everything below is listed
    // (starred items never are), then the usual confirmation list opens.

    void DrawSalvageAllButton(bool compact = false)
    {
        const bool enabled = !ident_all_running_ && !salvage_running_ && sort_target_ == SortTarget::None;
        if (ui::SecondaryButton(compact ? "##salvage_all" : TR("Salvage"), "refresh", ImVec2(0, 0), enabled)) {
            ImGui::OpenPopup("##inv_salvage_menu");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(TR("Salvage every item of the chosen rarity or lower in your bags (starred items are kept)"));
        }
        if (!ImGui::BeginPopup("##inv_salvage_menu")) return;
        ImGui::TextDisabled("%s", TR("Salvage up to rarity:"));
        struct Entry { const char* label; inv::Rarity rarity; };
        const Entry entries[] = {{TR("White"), inv::Rarity::White}, {TR("Blue and lower"), inv::Rarity::Blue},
                                 {TR("Purple and lower"), inv::Rarity::Purple}, {TR("Gold and lower"), inv::Rarity::Gold}};
        for (const auto& e : entries) {
            ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(e.rarity));
            const bool picked = ImGui::MenuItem(e.label);
            ImGui::PopStyleColor();
            if (!picked) continue;
            settings_.salvage_white = true;
            settings_.salvage_blue = e.rarity >= inv::Rarity::Blue;
            settings_.salvage_purple = e.rarity >= inv::Rarity::Purple;
            settings_.salvage_gold = e.rarity >= inv::Rarity::Gold;
            RequestSave();
            open_salvage_request_ = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem(TR("All trophies"))) {
            salvage_trophies_request_ = true;
            open_salvage_request_ = true;
        }
        ImGui::EndPopup();
    }

    static bool NeedsIdentify(const GW::Item* item)
    {
        return !IsIdentified(item) && RarityOf(item) != inv::Rarity::White && !KitKind(item);
    }

    void StartIdentifyAll()
    {
        if (ident_all_running_ || salvage_running_ || sort_target_ != SortTarget::None || !IsMapReady()) return;
        StopTool(sdk::LogLevel::Info, {});
        ident_all_running_ = true;
        cancel_ident_all_ = false;
        ident_all_done_ = 0;
        ident_all_item_ = 0;
        ident_all_skip_.clear();
        ContinueIdentifyAll();
    }

    void ContinueIdentifyAll()
    {
        if (cancel_ident_all_) {
            StopIdentifyAll(sdk::LogLevel::Info, TR("Identifying stopped"));
            return;
        }
        if (!IsMapReady()) {
            StopIdentifyAll(sdk::LogLevel::Warn);
            return;
        }
        // Wait for the item in flight: identified, or given up on after a few seconds.
        if (ident_all_item_) {
            const GW::Item* item = GW::Items::GetItemById(ident_all_item_);
            if (item && !IsIdentified(item)) {
                if (Clock::now() - ident_all_at_ < std::chrono::seconds(3)) return;
                ident_all_skip_.insert(ident_all_item_);
            } else {
                ++ident_all_done_;
            }
            ident_all_item_ = 0;
        }
        const GW::Item* next = nullptr;
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Equipment_Pack) && !next; ++id) {
            const GW::Bag* bag = GW::Items::GetBag(static_cast<Bag>(id));
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (item && NeedsIdentify(item) && !ident_all_skip_.contains(item->item_id)) {
                    next = item;
                    break;
                }
            }
        }
        if (!next) {
            StopIdentifyAll(sdk::LogLevel::Info);
            return;
        }
        const GW::Item* kit = FindItem(IsIdentificationKit);
        if (!kit) {
            StopIdentifyAll(sdk::LogLevel::Warn, TR("Out of identification kits"));
            return;
        }
        ident_all_item_ = next->item_id;
        ident_all_at_ = Clock::now();
        if (!GW::Items::IdentifyItem(kit->item_id, next->item_id)) {
            ident_all_skip_.insert(next->item_id);
            ident_all_item_ = 0;
        }
    }

    // `reason`: why it ended early (shown with the count); none when every item is done.
    void StopIdentifyAll(sdk::LogLevel level, const char* reason = nullptr)
    {
        if (!ident_all_running_) return;
        ident_all_running_ = false;
        ident_all_item_ = 0;
        const char* plural = ident_all_done_ == 1 ? "" : "s";
        if (reason) sdk::Toast(level, TRF("{} ({} item{} identified)", reason, ident_all_done_, plural));
        else if (ident_all_done_) sdk::Toast(level, TRF("{} item{} identified", ident_all_done_, plural));
        else if (ident_all_skip_.empty()) sdk::Toast(level, TR("Nothing to identify"));
    }

    void OpenGoldPopup(bool deposit, uint32_t max)
    {
        gold_deposit_ = deposit;
        gold_amount_ = static_cast<int>(max);
        ImGui::OpenPopup("##inv_gold_popup");
    }

    void DrawGoldPopup(float s)
    {
        if (!ImGui::BeginPopup("##inv_gold_popup")) return;
        const uint32_t on_char = GW::Items::GetGoldAmountOnCharacter();
        const uint32_t in_storage = GW::Items::GetGoldAmountInStorage();
        const uint32_t max = gold_deposit_ ? std::min(on_char, kMaxGoldInStorage - std::min(in_storage, kMaxGoldInStorage))
                                           : std::min(in_storage, kMaxGoldOnCharacter - std::min(on_char, kMaxGoldOnCharacter));
        ImGui::TextUnformatted(gold_deposit_ ? TR("Deposit how much gold?") : TR("Withdraw how much gold?"));
        // Platinum and gold are edited separately (1 platinum = 1000 gold); the total is what moves.
        // Stepping gold past 999 or below 0 carries into platinum.
        int plat = gold_amount_ / 1000;
        int gold = gold_amount_ % 1000;
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(120.0f * s);
        const bool plat_changed = ImGui::InputInt("##plat", &plat, 1, 10);
        ImGui::SameLine(0, 4.0f * s);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("plat");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f * s);
        const bool gold_changed = ImGui::InputInt("##gold", &gold, 100, 1000);
        ImGui::SameLine(0, 4.0f * s);
        ImGui::TextUnformatted("gold");
        if (plat_changed || gold_changed) gold_amount_ = std::max(plat, 0) * 1000 + gold;
        gold_amount_ = std::clamp(gold_amount_, 0, static_cast<int>(max));
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Max"))) gold_amount_ = static_cast<int>(max);
        const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (ui::PrimaryButton(gold_deposit_ ? TR("Deposit") : TR("Withdraw"), {}, ImVec2(0, 0), gold_amount_ > 0) || (enter && gold_amount_ > 0)) {
            const auto amount = static_cast<uint32_t>(gold_amount_);
            const bool deposit = gold_deposit_;
            GW::GameThread::Enqueue([amount, deposit] {
                if (!CanMoveToFromStorage()) return;
                if (deposit) GW::Items::DepositGold(amount);
                else GW::Items::WithdrawGold(amount);
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void DrawOverviewOptions()
    {
        if (!ImGui::BeginPopup("##inv_options_popup")) return;
        const float s = sdk::Scale();
        bool c = false;
        ImGui::SetNextItemWidth(160.0f * s);
        c |= ImGui::SliderInt(TR("Columns"), &settings_.overview_columns, 0, 40, settings_.overview_columns == 0 ? TR("fit the window") : "%d");
        ImGui::SetNextItemWidth(160.0f * s);
        c |= ImGui::SliderFloat(TR("Tile size"), &settings_.overview_tile, 28.0f, 96.0f, "%.0f");
        c |= ImGui::Checkbox(TR("Each bag / storage pane on its own rows"), &settings_.overview_pane_rows);
        c |= ImGui::Checkbox(TR("Show values on the tiles"), &settings_.overview_tile_values);
        c |= ImGui::Checkbox(TR("Load trader prices (kamadan.gwtoolbox.com)"), &settings_.overview_trader_prices);
        if (c) {
            next_build_ = {};
            RequestSave();
        }
        ImGui::EndPopup();
    }

    void DrawGrid()
    {
        if (panes_.empty()) {
            ui::TextSecondary(OverviewViewIndex() == static_cast<int>(OverviewView::Bags)
                                  ? TR("Nothing to show yet.")
                                  : TR("Xunlai storage is read in outposts. Visit one and this view fills in."));
            return;
        }
        const float s = sdk::Scale();
        const float tile = std::clamp(settings_.overview_tile, 28.0f, 96.0f) * s;
        const float gap = 3.0f * s;
        const int columns = settings_.overview_columns > 0 ? settings_.overview_columns
                                                           : std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (tile + gap)));
        const std::string filter = text::ToLowerAscii(filter_);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        int col = 0;
        for (const auto& pane : panes_) {
            if (settings_.overview_pane_rows) {
                col = 0;
                const auto used = std::ranges::count_if(pane.tiles, [](const Tile& t) { return t.item_id != 0; });
                ImGui::Dummy(ImVec2(0, 2.0f * s));
                ui::TextSecondary("%s", std::format("{}   {}/{}{}", pane.title, used, pane.tiles.size(), pane.stale ? TR("   (last seen)") : "").c_str());
            }
            for (const auto& t : pane.tiles) {
                if (col) ImGui::SameLine();
                DrawTile(t, tile, filter, pane.stale);
                if (++col == columns) col = 0;
            }
        }
        ImGui::PopStyleVar();
    }

    // --- Character column: what the character wears, like the game's inventory window
    // (the equipment pack is left out; it is one of the bags in the grid).

    float CharacterTile() const { return std::clamp(settings_.overview_tile, 28.0f, 96.0f) * sdk::Scale(); }

    // Two tile columns, each with room for a visibility toggle on its inner side.
    float CharacterColumnWidth() const
    {
        const float s = sdk::Scale();
        return 2.0f * (CharacterTile() + ImGui::GetFrameHeight() + 3.0f * s) + 12.0f * s;
    }

    // An empty slot shows what goes there.
    static void SlotLabel(const char* label, float size)
    {
        const ImVec2 a = ImGui::GetItemRectMin();
        const float font_size = std::max(9.0f * sdk::Scale(), size * 0.2f);
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f, label);
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), font_size, ImVec2(a.x + (size - ts.x) / 2, a.y + (size - ts.y) / 2),
                                            ui::WithAlpha(ui::color::TextSecondary, 0.7f), label);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("%s: nothing equipped"), label);
    }

    void DrawSlot(const Tile& t, const char* label, float size)
    {
        DrawTile(t, size, text::ToLowerAscii(filter_), false, true);
        if (!t.item_id) SlotLabel(label, size);
    }

    // The guild cape has no item icon: draw its outline, and name the guild on hover.
    void DrawCape(ImVec2 a, float size) const
    {
        static constexpr ImVec2 kShape[] = {{0.40f, 0.16f}, {0.60f, 0.16f}, {0.70f, 0.28f}, {0.80f, 0.84f}, {0.65f, 0.79f},
                                            {0.50f, 0.85f}, {0.35f, 0.79f}, {0.20f, 0.84f}, {0.30f, 0.28f}};
        ImVec2 pts[std::size(kShape)];
        for (size_t i = 0; i < std::size(kShape); ++i) pts[i] = ImVec2(a.x + kShape[i].x * size, a.y + kShape[i].y * size);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddConcavePolyFilled(pts, static_cast<int>(std::size(pts)), ui::WithAlpha(ui::color::TextSecondary, 0.35f));
        dl->AddPolyline(pts, static_cast<int>(std::size(pts)), ui::WithAlpha(ui::color::Text, 0.8f), 1.5f * sdk::Scale(), ImDrawFlags_Closed);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Guild cape: %s"), cape_guild_.c_str());
    }

    // Eye button for the parts the game can hide (helm, cape, costume).
    void DrawVisibility(GW::EquipmentType type, const char* what)
    {
        static constexpr const char* kStates[] = {"Always hide", "Hide in towns and outposts", "Hide in combat areas", "Always show"};
        const auto status = static_cast<uint32_t>(GW::Items::GetEquipmentVisibility(type));
        const bool known = status < std::size(kStates);
        const bool shown = known && status != static_cast<uint32_t>(GW::EquipmentStatus::AlwaysHide);
        ImGui::PushID(static_cast<int>(type));
        const std::string tip = std::format("{}: {}", what, known ? TR(kStates[status]) : TR("unknown"));
        if (ui::IconButton("##vis", shown ? "eye" : "eye-off", ImGui::GetFrameHeight(), tip.c_str(), false,
                           shown ? ui::color::Text : ui::color::TextSecondary)) {
            ImGui::OpenPopup("##vis_menu");
        }
        if (ImGui::BeginPopup("##vis_menu")) {
            ImGui::TextDisabled("%s", what);
            for (uint32_t i = 0; i < std::size(kStates); ++i) {
                if (ImGui::MenuItem(TR(kStates[i]), nullptr, known && status == i)) {
                    GW::GameThread::Enqueue([type, i] { GW::Items::SetEquipmentVisibility(type, static_cast<GW::EquipmentStatus>(i)); });
                }
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    // Whose equipment is shown: you or one of your heroes in the party.
    void DrawCharacterChoice()
    {
        std::string me = "You";
        if (const wchar_t* name = GW::PlayerMgr::GetPlayerName(); name && *name) me = text::Narrow(name);
        const char* current = char_hero_ ? build_loader::HeroName(char_hero_) : me.c_str();
        ImGui::Spacing();
        ImGui::SetNextItemWidth(-FLT_MIN);
        // Class colour of you / a hero (0 = unknown).
        const auto class_of = [](uint32_t hero_id) -> uint32_t {
            if (hero_id == 0) {
                const GW::AgentLiving* self = GW::Agents::GetControlledCharacter();
                return self ? static_cast<uint32_t>(self->primary) : 0;
            }
            const auto* world = GW::GetWorldContext();
            if (!world || !world->hero_info.valid()) return 0;
            for (const auto& i : world->hero_info) {
                if (static_cast<uint32_t>(i.hero_id) == hero_id) return static_cast<uint32_t>(i.primary);
            }
            return 0;
        };
        const uint32_t cur_prof = class_of(char_hero_);
        if (cur_prof) ImGui::PushStyleColor(ImGuiCol_Text, party_window::ProfessionColor(cur_prof));
        const bool open = ImGui::BeginCombo("##char_choice", current);
        if (cur_prof) ImGui::PopStyleColor();
        if (open) {
            const auto colored = [&](const char* label, bool sel, uint32_t prof) {
                if (prof) ImGui::PushStyleColor(ImGuiCol_Text, party_window::ProfessionColor(prof));
                const bool picked = ImGui::Selectable(label, sel);
                if (prof) ImGui::PopStyleColor();
                return picked;
            };
            if (colored(me.c_str(), char_hero_ == 0, class_of(0))) SetCharacterChoice(0);
            for (const auto& h : party_heroes_) {
                ImGui::PushID(static_cast<int>(h.hero_id));
                if (colored(build_loader::HeroName(h.hero_id), char_hero_ == h.hero_id, class_of(h.hero_id))) SetCharacterChoice(h.hero_id);
                ImGui::PopID();
            }
            if (party_heroes_.empty()) ImGui::TextDisabled(TR("No heroes in your party"));
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Show and change the equipment of you or one of your heroes in the party"));
    }

    // The bags you carry, under the character choice: icon, used/total slots, name on hover.
    void DrawBagIcons()
    {
        if (bag_icons_.empty()) return;
        const float s = sdk::Scale();
        const float gap = 3.0f * s;
        const float width = CharacterColumnWidth();
        const float size = std::min(CharacterTile(), (width - gap * static_cast<float>(bag_icons_.size() - 1)) / static_cast<float>(bag_icons_.size()));
        ImGui::Spacing();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        for (size_t i = 0; i < bag_icons_.size(); ++i) {
            const BagIcon& b = bag_icons_[i];
            if (i) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            ImGui::InvisibleButton("##bag", ImVec2(size, size));
            const bool hovered = ImGui::IsItemHovered();
            const ImVec2 p0 = ImGui::GetItemRectMin();
            const ImVec2 p1 = ImGui::GetItemRectMax();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float rounding = 4.0f * s;
            if (!b.present) {
                // No bag in this slot: an empty frame, like the game's bag bar.
                draw->AddRect(p0, p1, ui::WithAlpha(ui::color::Hairline, hovered ? 0.8f : 0.4f), rounding);
                if (hovered) ImGui::SetTooltip("%s\n%s", b.title.c_str(), TR("No bag equipped"));
                ImGui::PopID();
                continue;
            }
            draw->AddRectFilled(p0, p1, hovered ? ui::color::SurfaceHover : ui::color::SurfaceRaised, rounding);
            const float pad = 3.0f * s;
            if (const ImTextureID icon = b.tile.item_id ? gw_dat::ItemIcon(b.tile.icon_file) : ImTextureID{}) {
                draw->AddImage(ImTextureRef(icon), ImVec2(p0.x + pad, p0.y + pad), ImVec2(p1.x - pad, p1.y - pad));
            }
            else {
                draw->AddRect(p0, p1, ui::WithAlpha(ui::color::Hairline, 0.6f), rounding);
            }
            const std::string fill = std::to_string(b.used) + "/" + std::to_string(b.total);
            const float label_size = std::max(9.0f * s, size * 0.24f);
            const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(label_size, FLT_MAX, 0.0f, fill.c_str());
            ShadowText(draw, label_size, ImVec2(p1.x - ts.x - 2.0f * s, p1.y - ts.y - 1.0f * s), b.used >= b.total ? ui::color::Accent : ui::color::Text, fill.c_str());
            if (hovered) {
                const std::string& name = b.tile.name.empty() ? b.title : b.tile.name;
                ImGui::SetTooltip("%s\n%s", name.c_str(), fill.c_str());
            }
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
    }

    void SetCharacterChoice(uint32_t hero_id)
    {
        char_hero_ = hero_id;
        next_build_ = {};
        BuildCharacter();
    }

    void DrawCharacter()
    {
        const float s = sdk::Scale();
        const float tile = CharacterTile();
        const float eye = ImGui::GetFrameHeight();
        const float gap = 3.0f * s;
        const float right_x = ImGui::GetCursorPosX() + CharacterColumnWidth() - tile;
        const float eye_y = (tile - eye) / 2;

        struct Side {
            uint32_t slot;  // kEquippedSlots: no item (the cape)
            const char* label;
            GW::EquipmentType visibility;
        };
        static constexpr GW::EquipmentType kNone = GW::EquipmentType::Unknown;
        static constexpr Side kLeft[] = {{kEqWeapon, "Weapon", kNone},
                                         {kEqOffhand, "Offhand", kNone},
                                         {kEquippedSlots, "Cape", GW::EquipmentType::Cape},
                                         {kEqCostumeHead, "Costume headpiece", GW::EquipmentType::CostumeHeadpiece},
                                         {kEqCostume, "Costume", GW::EquipmentType::CostumeBody}};
        static constexpr Side kRight[] = {{kEqHead, "Head", GW::EquipmentType::Helm},
                                          {kEqChest, "Chest", kNone},
                                          {kEqHands, "Hands", kNone},
                                          {kEqLegs, "Legs", kNone},
                                          {kEqFeet, "Feet", kNone}};
        static constexpr const char* kShort[] = {"Weapon", "Offhand", "Chest", "Legs", "Head", "Feet", "Hands", "Costume", "Mask"};

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        for (size_t row = 0; row < std::size(kLeft); ++row) {
            const float y = ImGui::GetCursorPosY();
            // left: tile, then its eye
            const Side& l = kLeft[row];
            if (l.slot < kEquippedSlots) {
                DrawSlot(equipped_[l.slot], kShort[l.slot], tile);
            }
            else {
                ImGui::PushID("cape");
                ImGui::Dummy(ImVec2(tile, tile));
                const ImVec2 a = ImGui::GetItemRectMin();
                ImGui::GetWindowDrawList()->AddRect(a, ImGui::GetItemRectMax(), ui::WithAlpha(ui::color::Hairline, 0.6f), 4.0f * s);
                if (cape_guild_.empty()) SlotLabel(l.label, tile);
                else DrawCape(a, tile);
                ImGui::PopID();
            }
            // The visibility toggles are the player's own; heroes have none.
            const bool own = char_hero_ == 0;
            if (own && l.visibility != kNone) {
                ImGui::SameLine();
                ImGui::SetCursorPosY(y + eye_y);
                DrawVisibility(l.visibility, l.label);
            }
            // right: its eye, then the tile
            const Side& r = kRight[row];
            if (own && r.visibility != kNone) {
                ImGui::SameLine(right_x - eye - gap);
                ImGui::SetCursorPosY(y + eye_y);
                DrawVisibility(r.visibility, r.label);
            }
            ImGui::SameLine(right_x);
            ImGui::SetCursorPosY(y);
            DrawSlot(equipped_[r.slot], kShort[r.slot], tile);
        }
        ImGui::PopStyleVar();

        DrawCharacterChoice();
        DrawBagIcons();
        // Equipment and the combo must fit: DrawOverview keeps the window at least this tall.
        char_content_h_ = ImGui::GetCursorPosY() + ImGui::GetStyle().WindowPadding.y;
    }

    // --- Moving items by hand: drag a tile onto another slot, like in the game's bags.

    void DragSource(const Tile& t, bool stale, float size)
    {
        if (!t.item_id || stale) return;
        if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) return;
        const DragItem d{t.item_id, t.bag, t.slot, t.quantity};
        ImGui::SetDragDropPayload(kDragPayload, &d, sizeof(d));
        drag_last_ = d;  // remembered: the payload may be gone by the frame the button is released
        drag_frame_ = ImGui::GetFrameCount();
        if (const ImTextureID icon = gw_dat::ItemIcon(t.icon_file)) {
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImGui::Image(ImTextureRef(icon), ImVec2(size, size));
            DrawDyeLiquid(ImGui::GetWindowDrawList(), p0, ImVec2(p0.x + size, p0.y + size), t.dye_color);
        }
        else ImGui::TextUnformatted(t.name.c_str());
        if (t.quantity > 1) {
            ImGui::SameLine();
            ImGui::TextDisabled(ImGui::GetIO().KeyShift ? TR("x%u (choose how many)") : "x%u", static_cast<unsigned>(t.quantity));
        }
        ImGui::EndDragDropSource();
    }

    void DropTarget(const Tile& t, bool stale, bool character)
    {
        if (!ImGui::BeginDragDropTarget()) return;
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kDragPayload)) {
            DragItem d;
            memcpy(&d, payload->Data, sizeof(d));
            OnDrop(d, t, stale, character);
        }
        ImGui::EndDragDropTarget();
    }

    void OnDrop(const DragItem& d, const Tile& t, bool stale, bool character)
    {
        if (character) {
            // Onto the character: equip it, as a double click would.
            if (!InBags(d.bag)) {
                if (d.bag != Bag::Equipped_Items) sdk::Toast(sdk::LogLevel::Warn, TR("Only items in your bags can be equipped"));
                return;
            }
            // Equipped on whoever the column shows (you or a hero).
            const GW::Item* dragged = char_hero_ ? GW::Items::GetItemById(d.item_id) : nullptr;
            if (char_hero_ && (!dragged || !IsHeroEquippable(dragged->type))) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Heroes can only be given weapons, off-hands and shields"));
                return;
            }
            const uint32_t id = d.item_id;
            const uint32_t agent = char_agent_;
            GW::GameThread::Enqueue([this, id, agent] {
                if (const GW::Item* item = GW::Items::GetItemById(id)) EquipOn(item, agent);
            });
            next_build_ = {};
            return;
        }
        if (d.bag == t.bag && d.slot == t.slot) return;
        if (stale || (!InBags(t.bag) && !InStorage(t.bag))) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Xunlai storage can be changed in outposts only"));
            return;
        }
        if ((InStorage(t.bag) || InStorage(d.bag)) && !CanMoveToFromStorage()) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Items move between your bags and Xunlai storage in outposts only"));
            return;
        }
        if (ImGui::GetIO().KeyShift && d.quantity > 1) {
            const GW::Item* item = GW::Items::GetItemById(d.item_id);
            split_item_ = d.item_id;
            split_name_ = item ? ItemName(item) : std::string();
            split_max_ = d.quantity;
            split_quantity_ = d.quantity;
            split_to_bag_ = t.bag;
            split_to_slot_ = t.slot;
            open_split_popup_ = true;
            return;
        }
        const uint32_t id = d.item_id;
        const Bag bag = t.bag;
        const uint32_t slot = t.slot;
        GW::GameThread::Enqueue([id, bag, slot] {
            if (g_inventory) g_inventory->DropMove(id, bag, slot, 0);
        });
        next_build_ = {};
    }

    void DrawTile(const Tile& t, float size, const std::string& filter, bool stale, bool character = false)
    {
        const float s = sdk::Scale();
        ImGui::PushID(static_cast<int>(static_cast<uint32_t>(t.bag) << 16 | t.slot));
        ImGui::InvisibleButton("##tile", ImVec2(size, size));
        DragSource(t, stale, size);
        DropTarget(t, stale, character);
        const bool dragging = ImGui::GetDragDropPayload() != nullptr;
        const bool hovered = ImGui::IsItemHovered() && !dragging;
        const ImVec2 a = ImGui::GetItemRectMin();
        const ImVec2 b = ImGui::GetItemRectMax();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float rounding = 4.0f * s;
        const bool empty = t.item_id == 0;
        const bool match = filter.empty() || (!empty && t.search.find(filter) != std::string::npos);

        draw->AddRectFilled(a, b, empty ? ui::color::Surface : hovered ? ui::color::SurfaceHover : ui::color::SurfaceRaised, rounding);
        if (empty) {
            draw->AddRect(a, b, ui::WithAlpha(ui::color::Hairline, 0.6f), rounding);
        }
        else {
            const float pad = 3.0f * s;
            if (const ImTextureID icon = gw_dat::ItemIcon(t.icon_file)) {
                draw->AddImage(ImTextureRef(icon), ImVec2(a.x + pad, a.y + pad), ImVec2(b.x - pad, b.y - pad));
                DrawDyeLiquid(draw, ImVec2(a.x + pad, a.y + pad), ImVec2(b.x - pad, b.y - pad), t.dye_color);
            }
            else {
                const std::string initials = Initials(t.name);
                const float font_size = size * 0.36f;
                const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f, initials.c_str());
                draw->AddText(ImGui::GetFont(), font_size, ImVec2((a.x + b.x - ts.x) / 2, (a.y + b.y - ts.y) / 2), ui::color::TextSecondary, initials.c_str());
            }
            const float label_size = std::max(10.0f * s, size * 0.27f);
            if (settings_.overview_tile_values) {
                if (const uint64_t worth = StackWorth(t)) {
                    ShadowText(draw, label_size, ImVec2(a.x + 2.0f * s, a.y + 1.0f * s), t.trader_price ? ui::color::Accent : IM_COL32(0xE8, 0xD9, 0xA8, 0xFF),
                               inv::FormatGoldShort(worth).c_str());
                }
            }
            if (t.quantity > 1) {
                const std::string qty = std::to_string(t.quantity);
                const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(label_size, FLT_MAX, 0.0f, qty.c_str());
                ShadowText(draw, label_size, ImVec2(b.x - ts.x - 3.0f * s, b.y - ts.y - 1.0f * s), ui::color::Text, qty.c_str());
            }
            if (t.rarity != inv::Rarity::White) draw->AddRect(a, b, RarityColor(t.rarity), rounding, 1.5f * s);
            if (t.starred) DrawStar(draw, ImVec2(b.x - 7.0f * s, a.y + 7.0f * s), 5.5f * s, IM_COL32(0xFF, 0xD2, 0x3C, 0xFF));
        }
        if (!match) draw->AddRectFilled(a, b, ui::WithAlpha(ui::color::Background, 0.78f), rounding);
        else if (stale) draw->AddRectFilled(a, b, ui::WithAlpha(ui::color::Background, 0.3f), rounding);

        if (!empty) {
            if (hovered) {
                NoteHover(t);
                DrawTileTooltip(t);
            }
            const bool tool = ToolActive();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                if (ImGui::GetIO().KeyCtrl) RequestMove(t, ImGui::GetIO().KeyShift, stale);
                else if (tool) RequestApplyTool(t, stale);
                else selected_ = {t.bag, t.slot, t.item_id};
            }
            // With a kit in hand a second quick click must not use or equip the item.
            if (hovered && !tool && !ImGui::GetIO().KeyCtrl && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) RequestUse(t, stale);
            if (!t.wiki_name.empty() && ImGui::IsItemClicked(ImGuiMouseButton_Middle)) wiki_cache::Open(t.wiki_name);
            ImGui::SetNextWindowSize(ImVec2(kInfoMenuWidth * s, 0.0f), ImGuiCond_Always);
            if (!tool && !swallow_right_release_ && ImGui::BeginPopupContextItem("##tile_menu")) {
                selected_ = {t.bag, t.slot, t.item_id};
                DrawItemInfo(&t);
                DrawMoveItems(t, stale);
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }

    // Hovering a tile a moment looks the item up on the wiki, for its collectors.
    void NoteHover(const Tile& t)
    {
        const auto now = Clock::now();
        if (hover_item_ != t.item_id) {
            hover_item_ = t.item_id;
            hover_since_ = now;
            return;
        }
        if (!t.wiki_name.empty() && MayHaveCollectors(t) && now - hover_since_ > std::chrono::milliseconds(400)) wiki_.Get(t.wiki_name);
    }

    static std::string SalvageList(const Tile& t, bool rare)
    {
        std::string out;
        for (const auto m : t.salvage) {
            if (inv::IsRareMaterialSlot(m) != rare) continue;
            if (!out.empty()) out += ", ";
            out += inv::MaterialName(m);
        }
        return out;
    }

    static std::string NicholasText(const NicholasVisit& visit)
    {
        const auto& map = visit.map == GW::Constants::MapID::None ? std::string() : game_text::MapName(static_cast<uint32_t>(visit.map));
        const std::string where = map.empty() ? std::string() : " in " + map;
        if (visit.weeks == 0) return std::format("Nicholas the Traveler takes {}{} this week!", visit.quantity, where);
        const std::time_t start = daily::NextRotation(std::time(nullptr), daily::kNicholasEpoch, daily::kWeek) +
                                  static_cast<std::time_t>(visit.weeks - 1) * daily::kWeek;
        std::tm tm{};
        localtime_s(&tm, &start);
        return std::format("Nicholas the Traveler takes {}{} in {} week{} ({:02}.{:02}.{})", visit.quantity, where, visit.weeks, visit.weeks == 1 ? "" : "s",
                           tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);
    }

    // Merchant and trader value; `detailed` adds the stack totals and the trader's wiki link.
    void ValueLines(const Tile& t, bool detailed)
    {
        const bool stack = t.quantity > 1;
        if (t.value) {
            ImGui::TextUnformatted(TRF("Merchant pays {} each{}", inv::FormatGold(t.value),
                                               stack ? TRF("  ({} for {})", inv::FormatGold(static_cast<uint64_t>(t.value) * t.quantity), t.quantity) : "")
                                       .c_str());
        }
        else {
            ImGui::TextDisabled(TR("Merchants don't buy this"));
        }
        if (t.trader_price) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Accent);
            ImGui::TextUnformatted(TRF("Trader price {} {}{}", inv::FormatGold(t.trader_price), TraderUnit(t) == 10 ? TR("per 10") : "each",
                                               stack ? TRF("  (~{} for {})", inv::FormatGold(TraderWorth(t)), t.quantity) : "")
                                       .c_str());
            ImGui::PopStyleColor();
            if (detailed && ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Current Kamadan trader quote (what the trader charges).\nSelling to the trader pays somewhat less."));
        }
        else if (t.trader_id && settings_.overview_trader_prices) {
            ImGui::TextDisabled(fetching_prices_ ? TR("Trader price: loading...") : TR("Trader price: no quote"));
        }
        if (detailed) {
            if (const char* trader = TraderPage(t)) {
                ImGui::TextDisabled(TR("Traded at:"));
                ImGui::SameLine();
                ImGui::TextUnformatted(trader);
                ImGui::SameLine();
                if (ui::WikiButton(trader)) wiki_cache::Open(trader);
            }
        }
    }

    // Colour of a <c=...> tag in the game's item descriptions.
    static ImU32 MarkupColor(std::string_view tag)
    {
        if (tag.starts_with("#") && tag.size() >= 7) {
            const auto hex = [&](size_t i) { return static_cast<int>(std::strtol(std::string(tag.substr(i, 2)).c_str(), nullptr, 16)); };
            return IM_COL32(hex(1), hex(3), hex(5), 255);
        }
        if (tag == "@ItemEnhance") return IM_COL32(255, 204, 86, 255);
        if (tag == "@ItemDull" || tag == "@ItemBasicDull") return ui::color::TextMuted;
        if (tag == "@ItemUncommon") return RarityColor(inv::Rarity::Purple);
        if (tag == "@ItemRare") return RarityColor(inv::Rarity::Gold);
        if (tag == "@ItemUnique") return RarityColor(inv::Rarity::Green);
        if (tag == "@ItemCommon" || tag == "@ItemMagic") return RarityColor(inv::Rarity::Blue);
        if (tag == "@ItemRestrict" || tag == "@ItemRestricted") return ui::color::Error;
        return ui::color::Text;
    }

    // The item description as the game's own tooltip shows it (damage, mods, requirements),
    // decoded in the game's language with its colours. False while decoding or without one.
    static bool DrawItemDescription(const Tile& t)
    {
        if (t.info_enc.empty()) return false;
        const std::string& markup = game_text::DecodeMarkup(t.info_enc);
        if (markup.empty() || markup == " ") return false;

        struct Run {
            std::string text;
            ImU32 color;
        };
        std::vector<std::vector<Run>> lines(1);
        std::vector<ImU32> colors{ui::color::Text};
        std::string run;
        const auto flush = [&] {
            if (!run.empty()) lines.back().push_back({std::move(run), colors.back()});
            run.clear();
        };
        for (size_t i = 0; i < markup.size();) {
            const char c = markup[i];
            if (c == '\n') {
                flush();
                lines.emplace_back();
                ++i;
                continue;
            }
            if (c == '<') {
                const size_t end = markup.find('>', i);
                if (end != std::string::npos) {
                    const std::string_view tag(markup.data() + i + 1, end - i - 1);
                    if (tag.starts_with("c=")) {
                        flush();
                        colors.push_back(MarkupColor(tag.substr(2)));
                    }
                    else if (tag == "/c") {
                        flush();
                        if (colors.size() > 1) colors.pop_back();
                    }
                    else if (tag.starts_with("br")) {
                        flush();
                        lines.emplace_back();
                    }
                    i = end + 1;
                    continue;
                }
            }
            if (c != '\r') run += c;
            ++i;
        }
        flush();

        // Trim leading/trailing empty lines.
        while (!lines.empty() && lines.back().empty()) lines.pop_back();
        size_t first = 0;
        while (first < lines.size() && lines[first].empty()) ++first;
        if (first == lines.size()) return false;

        for (size_t l = first; l < lines.size(); ++l) {
            if (lines[l].empty()) {
                ImGui::Spacing();
                continue;
            }
            for (size_t r = 0; r < lines[l].size(); ++r) {
                if (r) ImGui::SameLine(0.0f, 0.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, lines[l][r].color);
                ImGui::TextUnformatted(lines[l][r].text.c_str());
                ImGui::PopStyleColor();
            }
        }
        return true;
    }

    void DrawTileTooltip(const Tile& t)
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(t.rarity));
        ImGui::TextUnformatted(t.name.c_str());
        ImGui::PopStyleColor();
        if (t.quantity > 1) {
            ImGui::SameLine();
            ImGui::TextDisabled("x%u", static_cast<unsigned>(t.quantity));
        }
        const bool described = DrawItemDescription(t);
        if (!t.identified && !described) ImGui::TextDisabled(TR("Unidentified"));
        if (described) ImGui::Separator();
        ValueLines(t, false);
        if (!t.salvage.empty()) {
            const auto common = SalvageList(t, false);
            const auto rare = SalvageList(t, true);
            ImGui::TextUnformatted(TRF("Salvages into: {}{}{}", common, !common.empty() && !rare.empty() ? ", " : "", rare).c_str());
        }
        if (t.nicholas) ImGui::TextColored(ui::ToVec4(RarityColor(inv::Rarity::Green)), "%s", NicholasText(*t.nicholas).c_str());
        if (const auto* info = t.wiki_name.empty() ? nullptr : wiki_.Find(t.wiki_name)) {
            if (info->state == wiki_cache::State::Loading) {
                ImGui::TextDisabled(TR("Looking up collectors..."));
            }
            else if (info->state == wiki_cache::State::Done && !info->page.collectors.empty()) {
                std::string names;
                const size_t shown = std::min<size_t>(info->page.collectors.size(), 4);
                for (size_t i = 0; i < shown; ++i) names += (i ? ", " : "") + info->page.collectors[i].name;
                if (info->page.collectors.size() > shown) names += TRF(" (+{} more)", info->page.collectors.size() - shown);
                ImGui::TextUnformatted((TR("Collectors: ") + names).c_str());
            }
        }
        ImGui::Separator();
        ImGui::TextDisabled(TR("Drag: move to a slot   Shift+drag: part of a stack   Double-click: use or equip\n"
                            "Ctrl+click: bags <-> storage   Middle-click: wiki   Right-click: info and menu"));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    static constexpr float kInfoMenuWidth = 440.0f;  // wide enough for a collector's reward table

    // Move entries below the item info in a right-click menu.
    void DrawMoveItems(const Tile& t, bool stale)
    {
        const bool in_bags = t.bag >= Bag::Backpack && t.bag <= Bag::Equipment_Pack;
        const bool in_storage = t.bag == Bag::Material_Storage || (t.bag >= Bag::Storage_1 && t.bag <= Bag::Storage_14);
        if (!in_bags && !in_storage) {  // equipped items: starring only
            if (t.item_id) {
                ImGui::Separator();
                if (ImGui::MenuItem(t.starred ? TR("Remove star") : TR("Mark with star"))) ToggleStar(t.star_key);
            }
            return;
        }
        const bool movable = CanMoveTiles(t, stale);
        ImGui::Separator();
        if (ImGui::MenuItem(t.starred ? TR("Remove star") : TR("Mark with star"))) ToggleStar(t.star_key);
        if (ImGui::MenuItem(in_bags ? TR("Move to storage") : TR("Move to bags"), TR("Ctrl+click"), false, movable)) RequestMove(t, false, stale);
        if (t.quantity > 1 && ImGui::MenuItem(TR("Move how many..."), TR("Ctrl+Shift+click"), false, movable)) RequestMove(t, true, stale);
        DrawKitItems(t);
        DrawDrinkItems(t, stale);
        DrawDropDestroyItems(t, stale, in_bags);
    }

    // --- Drink all: uses every alcohol of the clicked kind from the bags, one per tick.
    static bool IsAlcohol(uint32_t model)
    {
        namespace I = GW::Constants::ItemID;
        switch (model) {
        case I::Eggnog: case I::DwarvenAle: case I::HuntersAle: case I::Absinthe: case I::WitchsBrew: case I::Ricewine:
        case I::ShamrockAle: case I::Cider: case I::BottleOfJuniberryGin: case I::BottleOfVabbianWine: case I::ZehtukasJug:
        case I::Grog: case I::SpikedEggnog: case I::AgedDwarvenAle: case I::AgedHuntersAle: case I::FlaskOfFirewater:
        case I::KrytanBrandy: case I::Keg: return true;
        default: return false;
        }
    }

    void DrawDrinkItems(const Tile& t, bool stale)
    {
        if (t.bag < Bag::Backpack || t.bag > Bag::Bag_2) return;
        const GW::Item* item = GW::Items::GetItemById(t.item_id);
        if (!item || !IsAlcohol(item->model_id)) return;
        if (drink_model_) {
            if (ImGui::MenuItem(TR("Stop drinking"))) drink_model_ = 0;
            return;
        }
        if (ImGui::MenuItem(TR("Drink all"), nullptr, false, !stale && IsMapReady())) {
            drink_model_ = item->model_id;
            drink_next_ = Clock::now();
            drink_count_ = 0;
        }
    }

    // Update (game thread) while "Drink all" runs.
    void ContinueDrink()
    {
        if (!IsMapReady()) {
            drink_model_ = 0;
            return;
        }
        if (Clock::now() < drink_next_) return;
        for (Bag b = Bag::Backpack; b <= Bag::Bag_2; b = static_cast<Bag>(static_cast<int>(b) + 1)) {
            const GW::Bag* bag = GW::Items::GetBag(b);
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!item || item->model_id != drink_model_) continue;
                GW::Items::UseItem(item);
                ++drink_count_;
                drink_next_ = Clock::now() + std::chrono::milliseconds(750);
                return;
            }
        }
        sdk::Toast(sdk::LogLevel::Info, TRF("Drank {} items", drink_count_));
        drink_model_ = 0;
    }

    // Drop puts the item on the ground (explorable areas only, like dragging it out of the bags
    // there); Destroy deletes it for good after a confirmation.
    void DrawDropDestroyItems(const Tile& t, bool stale, bool in_bags)
    {
        ImGui::Separator();
        const bool explorable = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
        const bool can_drop = !stale && t.item_id && in_bags && explorable && !t.starred;
        if (ImGui::MenuItem(t.quantity > 1 ? TR("Drop...") : TR("Drop"), nullptr, false, can_drop)) OpenDropDestroy(t, false);
        if (!can_drop && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", t.starred ? TR("Starred items are not dropped") : !in_bags ? TR("Only items in your bags can be dropped") : TR("Items can be dropped in explorable areas only"));
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ToVec4(ui::color::Error));
        const bool destroy = ImGui::MenuItem(TR("Destroy..."), nullptr, false, !stale && t.item_id && !t.starred);
        ImGui::PopStyleColor();
        if (destroy) OpenDropDestroy(t, true);
    }

    void OpenDropDestroy(const Tile& t, bool destroy)
    {
        // A single item drops right away: it can be picked up again.
        if (!destroy && t.quantity <= 1) {
            RequestDrop(t.item_id, 1);
            return;
        }
        dd_item_ = t.item_id;
        dd_name_ = t.name;
        dd_rarity_ = t.rarity;
        dd_max_ = std::max<uint16_t>(t.quantity, 1);
        dd_quantity_ = dd_max_;
        dd_destroy_ = destroy;
        open_dd_popup_ = true;
    }

    static void RequestDrop(uint32_t id, uint32_t quantity)
    {
        GW::GameThread::Enqueue([id, quantity] {
            if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Items can be dropped in explorable areas only"));
                return;
            }
            const GW::Item* item = GW::Items::GetItemById(id);
            if (item && g_inventory) g_inventory->StartDrop(item, quantity);
        });
    }

    // The game's world view (frame "Game", child 6) drops an item when its control 0x79 reports a
    // mouse-up with {item id, quantity}: Gw.exe (GmView.cpp) then checks the item and that the map
    // is explorable before it tells the server. Control 0x78 next to it drops gold, which is how
    // GW::Items::DropGold works. GW::Items::DropItem is not used: it fakes letting go of a dragged
    // item over the world instead, which the game ignores (seen in game on 2026-12-10).
    static bool SendDrop(uint32_t item_id, uint32_t quantity)
    {
        GW::UI::Frame* game = GW::UI::GetFrameByLabel(L"Game");
        GW::UI::Frame* world = game ? GW::UI::GetChildFrame(game, 6) : nullptr;
        if (!world) return false;
        uint32_t drop[2] = {item_id, quantity};
        GW::UI::UIPacket::kMouseAction action{world->frame_id, 0x79, GW::UI::UIPacket::ActionState::MouseUp, drop, nullptr};
        return GW::UI::SendFrameUIMessage(world, GW::UI::UIMessage::kMouseClick2, &action);
    }

    // Game thread.
    void StartDrop(const GW::Item* item, uint32_t quantity)
    {
        if (IsStarred(item)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Starred items are not dropped"));
            return;
        }
        const uint32_t amount = std::clamp<uint32_t>(quantity, 1, std::max<uint16_t>(item->quantity, 1));
        if (!SendDrop(item->item_id, amount)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("The game refused to drop the item"));
            return;
        }
        drop_.item_id = item->item_id;
        drop_.had = item->quantity;
        drop_.at = Clock::now();
    }

    // Update (game thread) while a drop is under way: says so when the item is still in the bags.
    void ContinueDrop()
    {
        if (!IsMapReady()) {
            drop_ = {};
            return;
        }
        const GW::Item* item = GW::Items::GetItemById(drop_.item_id);
        // Out of the bags, or the stack got smaller: dropped.
        if (!item || !item->bag || item->quantity < drop_.had) {
            drop_ = {};
            return;
        }
        if (Clock::now() - drop_.at > std::chrono::seconds(2)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("The game did not drop the item"));
            drop_ = {};
        }
    }

    static void RequestDestroy(uint32_t id)
    {
        GW::GameThread::Enqueue([id] {
            if (!GW::Items::GetItemById(id)) return;
            if (!GW::Items::DestroyItem(id)) sdk::Toast(sdk::LogLevel::Warn, TR("The game refused to destroy the item"));
        });
    }

    void DrawDropDestroyPopup()
    {
        if (open_dd_popup_) {
            ImGui::OpenPopup(dd_destroy_ ? TR("Destroy item?###gwr_inv_drop_destroy") : TR("Drop how many?###gwr_inv_drop_destroy"));
            open_dd_popup_ = false;
        }
        if (!ImGui::BeginPopupModal("###gwr_inv_drop_destroy", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        // The item is gone already (used, moved away, picked up by someone else's action).
        if (!GW::Items::GetItemById(dd_item_)) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(dd_rarity_));
        ImGui::TextUnformatted(dd_name_.c_str());
        ImGui::PopStyleColor();
        if (dd_destroy_) {
            if (dd_max_ > 1) ImGui::TextDisabled(TR("The whole stack of %u"), static_cast<unsigned>(dd_max_));
            ImGui::TextColored(ui::ToVec4(ui::color::Error), TR("This deletes the item for good. It cannot be undone."));
        }
        else {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(160.0f * sdk::Scale());
            ImGui::InputInt("##qty", &dd_quantity_);
            dd_quantity_ = std::clamp(dd_quantity_, 1, static_cast<int>(dd_max_));
        }
        // Enter confirms a drop only: destroying needs the button.
        const bool enter = !dd_destroy_ && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
        if (ui::PrimaryButton(dd_destroy_ ? TR("Destroy") : TR("Drop")) || enter) {
            if (dd_destroy_) RequestDestroy(dd_item_);
            else RequestDrop(dd_item_, static_cast<uint32_t>(dd_quantity_));
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Identification and salvage kits in your bags offer their use in the right-click menu.
    void DrawKitItems(const Tile& t)
    {
        if (!t.kit || t.bag < Bag::Backpack || t.bag > Bag::Bag_2) return;
        const GW::Item* item = GW::Items::GetItemById(t.item_id);
        if (!item) return;
        const bool idle = sort_target_ == SortTarget::None && !salvage_running_;
        if (IsIdentificationKit(item) || IsAnySalvageKit(item)) {
            const bool ident = IsIdentificationKit(item);
            if (ImGui::MenuItem(ident ? TR("Identify items") : TR("Salvage items"), TR("Double-click"), false, idle)) {
                const uint32_t id = t.item_id;
                GW::GameThread::Enqueue([id] {
                    if (g_inventory) g_inventory->StartTool(id);
                });
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(ident ? TR("Every item you click in your bags next is identified with this kit, until right-click")
                                                                : TR("Every item you click in your bags next is salvaged with this kit, until right-click"));
        }
    }

    // Right-click on an item in the game's own bags / storage windows (see WndProc).
    void DrawItemInfoMenu()
    {
        if (info_request_.item_id) {
            const auto req = std::exchange(info_request_, {});
            const GW::Bag* bag = GW::Items::GetBag(req.bag);
            const GW::Item* item = bag && bag->items.valid() && req.slot < bag->items.size() ? bag->items[req.slot] : nullptr;
            if (!item || item->item_id != req.item_id) item = GW::Items::GetItemById(req.item_id);
            if (item) {
                info_tile_ = MakeTile(item, req.bag, req.slot);
                if (info_tile_.trader_id && settings_.overview_trader_prices) {
                    RefreshPrices();
                    std::scoped_lock lock(price_mutex_);
                    const auto quote = prices_.find(info_tile_.trader_id);
                    info_tile_.trader_price = quote == prices_.end() ? 0 : quote->second;
                }
                ImGui::OpenPopup("##gwr_item_info");
            }
        }
        ImGui::SetNextWindowSize(ImVec2(kInfoMenuWidth * sdk::Scale(), 0.0f), ImGuiCond_Always);
        if (!ImGui::BeginPopup("##gwr_item_info")) return;
        // The item left the bags (sold, salvaged, used up): nothing left to describe.
        if (!GW::Items::GetItemById(info_tile_.item_id)) {
            ImGui::CloseCurrentPopup();
        }
        else {
            DrawItemInfo(&info_tile_);
            DrawMoveItems(info_tile_, false);
        }
        ImGui::EndPopup();
    }

    // One collector as the item's wiki page shows it: the NPC as a heading, "Location:" and
    // "Collecting:", then the table of what they give (Item | Stats | Requirement | Value ...).
    static void DrawCollector(const wiki::Collector& c)
    {
        ImGui::Spacing();
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSize);
        ImGui::TextUnformatted(c.name.c_str());
        ImGui::PopFont();
        ImGui::SameLine();
        if (ui::WikiButton(c.name.c_str())) wiki_cache::Open(c.name);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open %s on the wiki"), c.name.c_str());
        const auto labelled = [](const char* label, const std::string& value) {
            if (value.empty()) return;
            ImGui::PushFont(sdk::Host().font_bold, 0.0f);
            ImGui::TextUnformatted(TR(label));
            ImGui::PopFont();
            ImGui::SameLine();
            ui::TextSecondary("%s", value.c_str());
        };
        labelled("Location:", c.location);
        labelled("Collecting:", c.collecting);

        const auto& table = c.rewards;
        const int columns = static_cast<int>(table.columns.size());
        if (table.Empty() || columns == 0 || columns > 63) return;
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(5.0f * sdk::Scale(), 3.0f * sdk::Scale()));
        ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, ui::color::Hairline);
        ImGui::PushStyleColor(ImGuiCol_TableBorderLight, ui::color::Hairline);
        if (ImGui::BeginTable("##rewards", columns, kFlags)) {
            // Wider columns for longer text, but no single column takes over the table.
            const float cap = ImGui::GetFontSize() * 9.0f;
            for (int col = 0; col < columns; ++col) {
                float widest = ImGui::CalcTextSize(TR(table.columns[col])).x;
                for (const auto& row : table.rows) widest = std::max(widest, ImGui::CalcTextSize(row[col].text.c_str()).x);
                ImGui::TableSetupColumn(TR(table.columns[col]), ImGuiTableColumnFlags_WidthStretch, std::clamp(widest, ImGui::GetFontSize() * 2.0f, cap));
            }
            for (int col = 0; col < columns; ++col) {
                ImGui::TableNextColumn();
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ui::color::SurfaceRaised);
                ImGui::PushFont(sdk::Host().font_bold, 0.0f);
                ImGui::TextWrapped("%s", TR(table.columns[col]));
                ImGui::PopFont();
            }
            const size_t item_column = table.ItemColumn();
            for (size_t r = 0; r < table.rows.size(); ++r) {
                for (size_t col = 0; col < table.rows[r].size(); ++col) {
                    const auto& cell = table.rows[r][col];
                    ImGui::TableNextColumn();
                    if (col == item_column && !cell.link.empty() && !cell.text.empty()) {
                        ImGui::PushID(static_cast<int>(r));
                        ImGui::TextUnformatted(cell.text.c_str());
                        ImGui::SameLine();
                        if (ui::WikiButton()) wiki_cache::Open(cell.link);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open %s on the wiki"), cell.link.c_str());
                        ImGui::PopID();
                    }
                    else {
                        ImGui::TextWrapped("%s", cell.text.c_str());
                    }
                }
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
    }

    // Icon, name, value, salvage, collectors and traders of one item, with wiki links: the
    // overview's details pane and the right-click menus.
    void DrawItemInfo(const Tile* t)
    {
        const float s = sdk::Scale();
        ImGui::PushTextWrapPos(0.0f);
        const float icon_size = 44.0f * s;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(icon_size, icon_size));
        if (const ImTextureID icon = gw_dat::ItemIcon(t->icon_file)) {
            ImGui::GetWindowDrawList()->AddImage(ImTextureRef(icon), p, ImVec2(p.x + icon_size, p.y + icon_size));
            DrawDyeLiquid(ImGui::GetWindowDrawList(), p, ImVec2(p.x + icon_size, p.y + icon_size), t->dye_color);
        }
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::PushFont(sdk::Host().font_bold, ui::kFontSize);
        ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(t->rarity));
        ImGui::TextUnformatted(t->name.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        // The name opens the item's own wiki page too.
        if (!t->wiki_name.empty() && ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip(TR("Open %s on the wiki"), t->wiki_name.c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) wiki_cache::Open(t->wiki_name);
        }
        std::string sub = t->quantity > 1 ? std::format("x{}", t->quantity) : std::string();
        if (!t->identified) sub += sub.empty() ? "Unidentified" : ", unidentified";
        if (!sub.empty()) ImGui::TextDisabled("%s", sub.c_str());
        if (!t->wiki_name.empty()) {
            ImGui::TextDisabled("%s", t->wiki_name.c_str());
            ImGui::SameLine();
            if (ui::WikiButton()) wiki_cache::Open(t->wiki_name);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Open %s on the Guild Wars Wiki"), t->wiki_name.c_str());
        }
        ImGui::EndGroup();

        ImGui::SeparatorText(TR("Value"));
        ValueLines(*t, true);

        const wiki_cache::Lookup* info = t->wiki_name.empty() ? nullptr : &wiki_.Get(t->wiki_name);
        const wiki::Page* page = info && info->state == wiki_cache::State::Done ? &info->page : nullptr;

        ImGui::SeparatorText(TR("Salvage"));
        if (!t->salvage.empty()) {
            for (const bool rare : {false, true}) {
                bool first = true;
                for (const auto m : t->salvage) {
                    if (inv::IsRareMaterialSlot(m) != rare) continue;
                    if (first) ImGui::TextDisabled(rare ? TR("Rare:") : TR("Common:"));
                    else ImGui::TextDisabled(",");
                    first = false;
                    ImGui::SameLine();
                    ImGui::PushID(static_cast<int>(m));
                    ImGui::TextUnformatted(inv::MaterialName(m));
                    ImGui::SameLine();
                    if (ui::WikiButton()) wiki_cache::Open(inv::MaterialName(m));
                    ImGui::PopID();
                    ImGui::SameLine(0.0f, 0.0f);
                }
                if (!first) ImGui::NewLine();
            }
        }
        else {
            bool from_wiki = false;
            if (page) {
                for (const auto& [key, value] : page->infobox) {
                    if (key.find("salvage") == std::string::npos) continue;
                    ImGui::TextUnformatted(std::format("{}: {}", key, value).c_str());
                    from_wiki = true;
                }
            }
            if (!from_wiki) ImGui::TextDisabled(t->kit || t->material ? "-" : TR("Nothing to salvage (or not identified yet)"));
        }

        ImGui::SeparatorText(TR("Collectors and traders"));
        bool any = false;
        if (t->nicholas) {
            any = true;
            ImGui::TextColored(ui::ToVec4(RarityColor(inv::Rarity::Green)), "%s", NicholasText(*t->nicholas).c_str());
            if (ui::WikiButton()) wiki_cache::Open("Nicholas the Traveler");
        }
        if (!info) {
            ImGui::TextDisabled(TR("No English name to look up yet."));
        }
        else if (info->state == wiki_cache::State::Loading) {
            ImGui::TextDisabled(TR("Loading the wiki page..."));
        }
        else if (info->state == wiki_cache::State::Failed) {
            ImGui::TextColored(ui::ToVec4(ui::color::Error), TR("Could not load the wiki: %s"), info->error.c_str());
        }
        else {
            for (const auto& c : page->collectors) {
                if (c.name == "Nicholas the Traveler" && t->nicholas) continue;
                any = true;
                ImGui::PushID(&c);
                DrawCollector(c);
                ImGui::PopID();
            }
            if (!any) ImGui::TextDisabled(TR("No collector takes this item."));
        }
        ImGui::Spacing();
        if (!t->wiki_name.empty() && ui::SecondaryButton("GW Wiki", "globe", ImVec2(-1.0f, 0))) wiki_cache::Open(t->wiki_name);
        ImGui::PopTextWrapPos();
    }

    // --- chat commands

    static void __cdecl OnChatCommand(GW::HookStatus*, const wchar_t* cmd, int argc, const LPWSTR* argv)
    {
        if (!g_inventory) return;
        const std::wstring_view c = argc > 0 && argv[0] ? argv[0] : (cmd ? cmd : L"");
        if (c == L"salvage") {
            g_inventory->open_salvage_request_ = true;
            return;
        }
        if (c == L"inventory") {
            g_inventory->toggle_overview_request_ = true;
            return;
        }
        const bool storage = argc > 1 && argv[1] && (std::wstring_view(argv[1]) == L"storage" || std::wstring_view(argv[1]) == L"chest");
        g_inventory->sort_request_ = storage ? SortTarget::Storage : SortTarget::Bags;
        g_inventory->sort_then_storage_ = false;
    }

    GW::HookEntry click_entry_;
    GW::HookEntry chat_entry_;
    GW::HookEntry ui_entry_;
    uint32_t equip_agent_ = 0;  // hero being equipped right now (game thread)
    Mover mover_;
    DragItem drag_last_{};
    int drag_frame_ = -100;
    uint32_t apply_item_ = 0;          // rune/insignia/upgrade waiting for the game's inventory window to exist
    Clock::time_point apply_at_{};

    uint32_t last_click_item_ = 0;
    Clock::time_point last_click_at_{};
    ImVec2 left_down_at_{};

    uint32_t repeat_kit_ = 0;  // Keep salvaging is on while this is set
    uint32_t repeat_kind_ = 0;
    size_t repeat_count_ = 0;
    uint32_t repeat_pending_item_ = 0;
    uint16_t repeat_pending_quantity_ = 0;
    Clock::time_point repeat_pending_at_{};
    Clock::time_point repeat_done_at_{};       // when the pending item was seen salvaged
    std::vector<uint32_t> repeat_queue_;       // clicked while the last salvage was still running
    size_t repeat_waiting_ = 0;                // repeat_queue_.size(), for the badge (drawn on another thread)

    uint32_t ident_kit_ = 0;  // Keep identifying is on while this is set
    size_t ident_count_ = 0;
    uint32_t ident_pending_item_ = 0;
    Clock::time_point ident_pending_at_{};
    bool ident_all_running_ = false;  // Identify all
    bool cancel_ident_all_ = false;
    size_t ident_all_done_ = 0;
    uint32_t ident_all_item_ = 0;  // the item being identified right now
    Clock::time_point ident_all_at_{};
    std::set<uint32_t> ident_all_skip_;  // items the game would not identify
    bool swallow_right_release_ = false;  // the right-click that ended a kit mode opens no item menu

    std::vector<Pane> panes_;
    // Character column: what is worn (by equipped-bag index).
    std::array<Tile, kEquippedSlots> equipped_{};
    std::string cape_guild_;  // your guild, whose cape you wear; empty: none
    // Whose equipment the character column shows: 0 = the player, else one of your heroes in the party.
    struct PartyHero {
        uint32_t hero_id;
        uint32_t agent_id;
    };
    std::vector<PartyHero> party_heroes_;
    struct BagIcon {
        Tile tile;  // the bag item itself
        std::string title;
        bool present = false;  // false: no bag in this slot
        uint32_t used = 0;
        uint32_t total = 0;
    };
    std::vector<BagIcon> bag_icons_;
    uint32_t char_hero_ = 0;
    float overview_header_h_ = 0.0f; // window y where the grid and character column start (last frame)
    float char_content_h_ = 0.0f;    // character column height down to the hero combo (last frame)
    uint32_t char_agent_ = 0;  // agent the items are equipped on (0 = the player)
    std::map<int, Pane> seen_storage_;  // storage panes as last read, shown where Xunlai is out of reach
    bool any_stale_ = false;
    Clock::time_point next_build_{};
    std::string filter_;
    Selection selected_;
    Selection info_request_;  // item right-clicked in the game's windows, picked up in Draw
    bool eat_right_up_ = false;
    Tile info_tile_;
    uint32_t hover_item_ = 0;
    Clock::time_point hover_since_{};
    uint32_t used_slots_ = 0;
    uint32_t total_slots_ = 0;
    uint64_t merchant_total_ = 0;
    uint64_t trader_total_ = 0;
    wiki_cache::Cache wiki_;

    std::mutex price_mutex_;
    std::map<std::string, uint32_t, std::less<>> prices_;  // trader quote id -> gold
    std::string price_error_;
    std::thread price_thread_;
    std::atomic<bool> fetching_prices_{false};
    std::atomic<bool> prices_failed_{false};
    Clock::time_point prices_requested_{};

    bool open_star_popup_ = false;
    uint32_t star_ask_item_ = 0;
    std::string star_ask_name_;
    inv::Rarity star_ask_rarity_{};
    std::function<void()> star_ask_action_;
    std::function<void()> star_confirmed_;
    std::unordered_map<uint32_t, Clock::time_point> star_approved_;

    bool open_split_popup_ = false;
    uint32_t split_item_ = 0;
    std::string split_name_;
    uint16_t split_max_ = 1;
    int split_quantity_ = 1;
    bool open_dd_popup_ = false;
    bool dd_destroy_ = false;
    uint32_t dd_item_ = 0;
    std::string dd_name_;
    inv::Rarity dd_rarity_{};
    uint16_t dd_max_ = 1;
    int dd_quantity_ = 1;
    // The last drop sent to the game, watched until the item leaves the bags (game thread).
    struct PendingDrop {
        uint32_t item_id = 0;
        uint16_t had = 0;  // stack size before
        Clock::time_point at{};
    };
    PendingDrop drop_;
    uint32_t drink_model_ = 0;  // Drink all: model id being drunk, 0 = idle
    int drink_count_ = 0;
    Clock::time_point drink_next_{};

    Bag split_to_bag_ = Bag::None;
    uint32_t split_to_slot_ = 0;
    bool gold_deposit_ = true;
    int gold_amount_ = 0;
    SplitRequest split_request_;

    bool open_salvage_request_ = false;
    bool salvage_trophies_request_ = false;  // the request is for trophies only
    bool salvage_trophies_only_ = false;     // the open list shows only trophies
    bool toggle_overview_request_ = false;
    bool open_salvage_popup_ = false;
    bool salvage_running_ = false;
    bool salvage_finished_ = false;
    bool cancel_salvage_ = false;
    uint32_t kit_id_ = 0;
    uint32_t kit_kind_ = 0;
    std::vector<SalvageCandidate> salvage_list_;
    size_t salvaged_ = 0;
    uint32_t pending_item_ = 0;
    uint16_t pending_quantity_ = 0;
    Clock::time_point materials_at_{};
    Clock::time_point pending_at_{};
    Clock::time_point session_wait_since_{};
    uint32_t stale_cancelled_item_ = 0;  // a leftover salvage window is closed once, never again
    uint32_t traced_window_item_ = 0;    // last salvage window item written to the log
    GW::HookEntry salvage_packet_entry_;

    SortTarget sort_request_ = SortTarget::None;
    SortTarget sort_target_ = SortTarget::None;
    bool sort_then_storage_ = false;  // the Sort button in Materials/Everything: storage after the bags
    bool sort_waiting_ = false;
    uint64_t sort_signature_ = 0;
    Clock::time_point sort_moved_at_{};
    int sort_steps_left_ = 0;
    int sort_moves_ = 0;
};

}

sdk::IModule* CreateInventoryManager()
{
    return new InventoryManager();
}

}
