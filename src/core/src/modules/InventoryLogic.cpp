#include "InventoryLogic.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <tuple>

namespace gwr::inventory {

namespace {

// Green first, white last.
int RarityRank(Rarity r)
{
    switch (r) {
    case Rarity::Green: return 0;
    case Rarity::Gold: return 1;
    case Rarity::Purple: return 2;
    case Rarity::Blue: return 3;
    case Rarity::White: return 4;
    }
    return 5;
}

// Rank of each group (indexed by Group) and the rank where the back groups start, so the
// empty slots sit between the front and the back.
struct OrderTable {
    int rank[kGroupCount];
    int first_back;
};

constexpr OrderTable kBagOrder = {
    {
        /* Quest */ 0, /* Weapon */ 1, /* Salvage */ 2, /* Armor */ 13, /* Trophy */ 6, /* Dye */ 4, /* Other */ 5,
        /* Material */ 7, /* RareMaterial */ 8, /* Upgrade */ 9, /* Consumable */ 10, /* Kit */ 11, /* WeaponSet */ 12,
        /* Rune */ 9, /* Currency */ 7, /* Miniature */ 5,
    },
    6,
};

constexpr OrderTable kStorageOrder = {
    {
        /* Quest */ 3, /* Weapon */ 10, /* Salvage */ 7, /* Armor */ 8, /* Trophy */ 1, /* Dye */ 2, /* Other */ 9,
        /* Material */ 5, /* RareMaterial */ 6, /* Upgrade */ 11, /* Consumable */ 13, /* Kit */ 4, /* WeaponSet */ 10,
        /* Rune */ 12, /* Currency */ 0, /* Miniature */ 14,
    },
    10,
};

const OrderTable& Table(SortOrder order)
{
    return order == SortOrder::Storage ? kStorageOrder : kBagOrder;
}

// Front groups, then the empty slots, then the back groups.
int SlotRank(const SlotItem& s, const OrderTable& t)
{
    if (s.empty) return t.first_back * 2 - 1;
    const auto g = static_cast<size_t>(s.group);
    return (g < static_cast<size_t>(kGroupCount) ? t.rank[g] : t.first_back - 1) * 2;
}

bool Before(const SlotItem& a, const SlotItem& b, const OrderTable& t)
{
    if (a.empty || b.empty) return SlotRank(a, t) < SlotRank(b, t);
    return std::tuple(SlotRank(a, t), RarityRank(a.rarity), a.model_id, a.identity) <
           std::tuple(SlotRank(b, t), RarityRank(b.rarity), b.model_id, b.identity);
}

bool SameKey(const SlotItem& a, const SlotItem& b, const OrderTable& t)
{
    if (a.empty || b.empty) return a.empty == b.empty;
    return !Before(a, b, t) && !Before(b, a, t);
}

}

uint64_t Identity(std::wstring_view name_enc, uint32_t model_id, uint32_t extra)
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            h ^= (v >> (i * 8)) & 0xFF;
            h *= 1099511628211ull;
        }
    };
    for (const wchar_t c : name_enc) mix(static_cast<uint32_t>(c));
    mix(model_id);
    mix(extra);
    return h;
}

bool SortsBefore(const SlotItem& a, const SlotItem& b)
{
    return Before(a, b, kBagOrder);
}

bool StorageSortsBefore(const SlotItem& a, const SlotItem& b)
{
    return Before(a, b, kStorageOrder);
}

std::optional<Move> NextStackMerge(const std::vector<SlotItem>& slots, uint16_t max_stack)
{
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& to = slots[i];
        if (to.empty || !to.stackable || to.quantity >= max_stack) continue;
        for (size_t j = i + 1; j < slots.size(); ++j) {
            const auto& from = slots[j];
            if (from.empty || !from.stackable || from.identity != to.identity || from.quantity == 0 || from.quantity >= max_stack) continue;
            return Move{j, i, std::min<uint16_t>(from.quantity, static_cast<uint16_t>(max_stack - to.quantity))};
        }
    }
    return std::nullopt;
}

std::optional<Move> NextSortMove(const std::vector<SlotItem>& slots, SortOrder order)
{
    const OrderTable& t = Table(order);
    const auto same = [&t](const SlotItem& a, const SlotItem& b) { return SameKey(a, b, t); };
    std::vector<SlotItem> wanted = slots;
    std::ranges::stable_sort(wanted, [&t](const SlotItem& a, const SlotItem& b) { return Before(a, b, t); });
    for (size_t i = 0; i < slots.size(); ++i) {
        if (same(slots[i], wanted[i])) continue;
        if (wanted[i].empty) {
            // A free slot belongs here: move the item to a later slot that wants it and does
            // not hold it yet (empty or not), so that slot is done.
            for (size_t j = i + 1; j < slots.size(); ++j) {
                if (same(slots[i], wanted[j]) && !same(slots[j], wanted[j])) return Move{i, j, 0};
            }
            return std::nullopt;  // cannot happen with a consistent snapshot
        }
        // Everything before i is in place, so the item wanted here sits further back.
        for (size_t j = i + 1; j < slots.size(); ++j) {
            if (!slots[j].empty && same(slots[j], wanted[i])) return Move{j, i, 0};
        }
        return std::nullopt;  // cannot happen with a consistent snapshot
    }
    return std::nullopt;
}

bool ShouldSalvage(const SalvageFacts& item, const SalvageOptions& options)
{
    if (!item.salvagable || !item.has_value || item.equipped) return false;
    if (item.rare_material && !options.rare_materials) return false;
    if (item.armor || item.customized) return false;
    switch (item.rarity) {
    case Rarity::White: return options.white;
    case Rarity::Blue: return options.blue && item.identified;
    case Rarity::Purple: return options.purple && item.identified;
    case Rarity::Gold: return options.gold && item.identified;
    case Rarity::Green: return false;
    }
    return false;
}

const char* MaterialName(uint32_t slot)
{
    // Indexed by GW::Constants::MaterialSlot; 7 and 28 are unused.
    static constexpr const char* kNames[] = {
        "Bone",          "Iron Ingot",     "Tanned Hide Square", "Scale",          "Chitin Fragment",      "Bolt of Cloth",
        "Wood Plank",    nullptr,          "Granite Slab",       "Pile of Glittering Dust", "Plant Fiber", "Feather",
        "Fur Square",    "Bolt of Linen",  "Bolt of Damask",     "Bolt of Silk",   "Glob of Ectoplasm",    "Steel Ingot",
        "Deldrimor Steel Ingot", "Monstrous Claw", "Monstrous Eye", "Monstrous Fang", "Ruby",              "Sapphire",
        "Diamond",       "Onyx Gemstone",  "Lump of Charcoal",   "Obsidian Shard", nullptr,                "Tempered Glass Vial",
        "Leather Square", "Elonian Leather Square", "Vial of Ink", "Roll of Parchment", "Roll of Vellum",  "Spiritwood Plank",
        "Amber Chunk",   "Jadeite Shard",
    };
    return slot < std::size(kNames) ? kNames[slot] : nullptr;
}

bool IsRareMaterialSlot(uint32_t slot)
{
    return slot > 11;  // after Feather
}

std::string FormatGold(uint64_t gold)
{
    std::string digits = std::to_string(gold);
    for (auto at = static_cast<std::ptrdiff_t>(digits.size()) - 3; at > 0; at -= 3) digits.insert(static_cast<size_t>(at), ",");
    return digits + "g";
}

std::string FormatGoldShort(uint64_t gold)
{
    char buffer[32];
    if (gold < 1000) std::snprintf(buffer, sizeof(buffer), "%llu", static_cast<unsigned long long>(gold));
    else if (gold < 10000) std::snprintf(buffer, sizeof(buffer), "%.1fk", static_cast<double>(gold / 100) / 10.0);
    else if (gold < 1000000) std::snprintf(buffer, sizeof(buffer), "%lluk", static_cast<unsigned long long>(gold / 1000));
    else std::snprintf(buffer, sizeof(buffer), "%.1fM", static_cast<double>(gold / 100000) / 10.0);
    std::string out = buffer;
    if (const auto dot = out.find(".0"); dot != std::string::npos) out.erase(dot, 2);  // "2.0k" -> "2k"
    return out;
}

size_t WeeksUntil(size_t entry, size_t current, size_t count)
{
    return count ? (entry % count + count - current % count) % count : 0;
}

}
