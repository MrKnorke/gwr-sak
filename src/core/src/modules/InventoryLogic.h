#pragma once

// Game-independent parts of the Inventory Manager (port of GWToolbox++ InventoryManager):
// which items "Salvage all" picks and the step-by-step plan that sorts bags. The module
// feeds them a snapshot of the bags and carries out one move at a time, waiting for the
// game to confirm each, so the plan is always recomputed from the real bag contents.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gwr::inventory {

enum class Rarity : uint8_t { White, Blue, Purple, Gold, Green };

// What kind of item a slot holds. Bags and storage order the groups differently (see
// SortOrder): some groups fill the slots from the front, then come the empty slots, and
// the back groups fill the slots from the end.
//
// Bags, front: Quest, Weapon, Salvage, Dye, Other (and Miniature)
//       back:  Trophy, Material (and Currency), RareMaterial, Rune/Upgrade, Consumable, Kit, WeaponSet, Armor (last slots)
// Storage, front: Currency, Trophy, Dye, Quest, Kit, then Material, RareMaterial, Salvage, Armor, Other
//          back:  Weapon (and WeaponSet), Upgrade, Rune, Consumable, Miniature (last slot)
enum class Group : uint8_t {
    Quest,
    Weapon,   // weapons and offhands that are not part of a weapon set
    Salvage,  // salvage items, crystalline shards
    Armor,
    Trophy,   // trophies: what collectors and traders take in exchange
    Dye,
    Other,
    Material,
    RareMaterial,
    Upgrade,     // weapon upgrades and other upgrade items
    Consumable,  // consumables, scrolls, summoning stones and other spawn items
    Kit,         // salvage kits, identification kits
    WeaponSet,   // any item that is part of a weapon set
    Rune,        // runes and insignias
    Currency,    // Zaishen coins, other non-material coins, commendations
    Miniature,
};
inline constexpr int kGroupCount = static_cast<int>(Group::Miniature) + 1;

enum class SortOrder : uint8_t { Bags, Storage };

struct SlotItem {
    bool empty = true;
    Group group = Group::Other;
    Rarity rarity = Rarity::White;
    uint32_t model_id = 0;
    // Items with the same identity are the same item: their stacks merge and their order
    // among each other does not matter.
    uint64_t identity = 0;
    bool stackable = false;
    uint16_t quantity = 0;
};

struct Move {
    size_t from = 0;
    size_t to = 0;
    uint16_t quantity = 0;  // 0 = the whole stack (swapped with whatever is at `to`)
};

// FNV-1a over an encoded name and a few extra numbers, for SlotItem::identity.
uint64_t Identity(std::wstring_view name_enc, uint32_t model_id, uint32_t extra = 0);

// True when a goes before b in sorted bags.
bool SortsBefore(const SlotItem& a, const SlotItem& b);
// True when a goes before b in sorted storage.
bool StorageSortsBefore(const SlotItem& a, const SlotItem& b);

// The next move that fills a partial stack with a later stack of the same item, if any.
std::optional<Move> NextStackMerge(const std::vector<SlotItem>& slots, uint16_t max_stack = 250);

// The next move of a selection sort over the slots: items in group/rarity/model order,
// empty slots between the front and the back groups. nullopt when the slots are sorted.
// At most one move per slot.
std::optional<Move> NextSortMove(const std::vector<SlotItem>& slots, SortOrder order = SortOrder::Bags);

struct SalvageFacts {
    bool salvagable = false;  // the game's salvage rules (type, flags, bag)
    bool has_value = false;   // merchant value 0 usually means nothing to salvage
    bool identified = false;
    bool equipped = false;    // part of a weapon set
    bool armor = false;
    bool customized = false;
    bool rare_material = false;
    Rarity rarity = Rarity::White;
};

struct SalvageOptions {
    bool white = true;
    bool blue = true;
    bool purple = true;
    bool gold = false;
    bool rare_materials = false;
};

// Whether "Salvage all" offers the item. Unidentified blue/purple/gold items are left
// alone (their upgrades would be lost; a lesser kit cannot salvage unidentified blues
// at all), like GWToolbox.
bool ShouldSalvage(const SalvageFacts& item, const SalvageOptions& options);

// --- item details of the inventory overview

// English (wiki) name of a material storage slot (GW::Constants::MaterialSlot), nullptr if unknown.
const char* MaterialName(uint32_t material_slot);
// Rare crafting materials come after Feather in the material storage.
bool IsRareMaterialSlot(uint32_t material_slot);

// "0g", "750g", "12,345g".
std::string FormatGold(uint64_t gold);
// Short form for item tiles: "750", "1.2k", "12k", "1.5M".
std::string FormatGoldShort(uint64_t gold);

// Weeks until a weekly rotation reaches `entry` when it is at `current` now (0 = this week).
size_t WeeksUntil(size_t entry, size_t current, size_t count);

}
