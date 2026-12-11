// Inventory Manager (port of GWToolbox++ InventoryManager): sort plan, stack merging, salvage rules.
#include <InventoryLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>

using namespace gwr::inventory;

namespace {

SlotItem Item(Group group, uint32_t model, Rarity rarity = Rarity::White, uint16_t qty = 1, bool stackable = false)
{
    SlotItem s;
    s.empty = false;
    s.group = group;
    s.rarity = rarity;
    s.model_id = model;
    s.identity = Identity(L"\x1234", model);
    s.stackable = stackable;
    s.quantity = qty;
    return s;
}

SlotItem Empty()
{
    return {};
}

// Carries out a move the way the game does: onto an empty slot it moves, onto an item
// they swap, with a quantity it merges into the target stack.
void Apply(std::vector<SlotItem>& slots, const Move& m)
{
    if (m.quantity) {
        slots[m.to].quantity += m.quantity;
        slots[m.from].quantity -= m.quantity;
        if (slots[m.from].quantity == 0) slots[m.from] = Empty();
        return;
    }
    std::swap(slots[m.from], slots[m.to]);
}

bool IsSorted(const std::vector<SlotItem>& slots)
{
    return std::ranges::is_sorted(slots, SortsBefore);
}

}

TEST_CASE("inventory: sorted order is group, rarity (rarest first), model; empty slots between front and back groups")
{
    CHECK(SortsBefore(Item(Group::Quest, 9), Item(Group::Weapon, 1)));
    CHECK(SortsBefore(Item(Group::Weapon, 9), Item(Group::Salvage, 1)));
    CHECK(SortsBefore(Item(Group::Weapon, 5, Rarity::Gold), Item(Group::Weapon, 1, Rarity::Blue)));
    CHECK(SortsBefore(Item(Group::Weapon, 5, Rarity::Green), Item(Group::Weapon, 1, Rarity::Gold)));
    CHECK(SortsBefore(Item(Group::Material, 1), Item(Group::Material, 2)));
    CHECK(SortsBefore(Item(Group::Quest, 1), Empty()));
    CHECK(SortsBefore(Item(Group::Other, 1), Empty()));
    CHECK(SortsBefore(Empty(), Item(Group::Material, 1)));
    CHECK(SortsBefore(Empty(), Item(Group::Kit, 1)));
    CHECK(SortsBefore(Item(Group::Material, 1), Item(Group::Upgrade, 1)));
    CHECK(SortsBefore(Item(Group::Upgrade, 1), Item(Group::Consumable, 1)));
    CHECK(SortsBefore(Item(Group::Consumable, 1), Item(Group::Kit, 1)));
    CHECK(SortsBefore(Item(Group::Kit, 1), Item(Group::WeaponSet, 1)));
    CHECK_FALSE(SortsBefore(Item(Group::Kit, 1), Empty()));
    CHECK_FALSE(SortsBefore(Empty(), Empty()));
    CHECK_FALSE(SortsBefore(Item(Group::Dye, 3), Item(Group::Dye, 3)));
}

TEST_CASE("inventory: identity tells items with the same model apart")
{
    CHECK(Identity(L"\x100\x200", 10) == Identity(L"\x100\x200", 10));
    CHECK(Identity(L"\x100\x200", 10) != Identity(L"\x100\x201", 10));
    CHECK(Identity(L"\x100", 10, 1) != Identity(L"\x100", 10, 2));
}

TEST_CASE("inventory: an already sorted bag needs no move")
{
    const std::vector<SlotItem> slots = {Item(Group::Quest, 1), Item(Group::Weapon, 2), Empty(), Empty(), Item(Group::Kit, 1)};
    CHECK_FALSE(NextSortMove(slots).has_value());
    CHECK_FALSE(NextSortMove({}).has_value());
}

TEST_CASE("inventory: sort moves are applied until the bag is sorted, one move per slot at most")
{
    std::vector<SlotItem> slots = {Empty(), Item(Group::Trophy, 7), Item(Group::Kit, 1), Empty(), Item(Group::Weapon, 3, Rarity::Purple),
                                   Item(Group::Weapon, 3, Rarity::Gold), Item(Group::Material, 4, Rarity::White, 250, true), Empty()};
    int moves = 0;
    while (const auto m = NextSortMove(slots)) {
        REQUIRE(m->from != m->to);
        REQUIRE(m->quantity == 0);
        Apply(slots, *m);
        REQUIRE(++moves <= static_cast<int>(slots.size()));
    }
    CHECK(IsSorted(slots));
    CHECK(slots[0].rarity == Rarity::Gold);
    CHECK(slots[1].rarity == Rarity::Purple);
    CHECK(slots[2].empty);
    CHECK(slots[4].empty);
    CHECK(slots[5].group == Group::Trophy);
    CHECK(slots[6].group == Group::Material);
    CHECK(slots[7].group == Group::Kit);
}

TEST_CASE("inventory: bag order puts trophies first among the back groups, before materials and currency")
{
    CHECK(SortsBefore(Item(Group::Other, 9), Empty()));
    CHECK(SortsBefore(Item(Group::Miniature, 9), Empty()));
    CHECK(SortsBefore(Empty(), Item(Group::Trophy, 1)));
    CHECK(SortsBefore(Item(Group::Trophy, 9), Item(Group::Material, 1)));
    CHECK(SortsBefore(Item(Group::Trophy, 9), Item(Group::Currency, 1)));
    CHECK(SortsBefore(Item(Group::Currency, 9), Item(Group::RareMaterial, 1)));
    CHECK(SortsBefore(Item(Group::Kit, 9), Item(Group::WeaponSet, 1)));
}

TEST_CASE("inventory: bag order puts armor in the very last slots, behind everything else")
{
    CHECK(SortsBefore(Empty(), Item(Group::Armor, 1)));
    CHECK(SortsBefore(Item(Group::Kit, 9), Item(Group::Armor, 1)));
    CHECK(SortsBefore(Item(Group::WeaponSet, 9), Item(Group::Armor, 1)));
    CHECK(SortsBefore(Item(Group::Armor, 5, Rarity::Gold), Item(Group::Armor, 1, Rarity::White)));
}

TEST_CASE("inventory: identical items are never swapped with each other")
{
    // Two full stacks of the same material and one of another: swapping the equal ones would
    // make the game merge them instead.
    const auto a = Item(Group::Material, 4, Rarity::White, 250, true);
    const auto b = Item(Group::Material, 5, Rarity::White, 250, true);
    std::vector<SlotItem> slots = {b, a, a};
    int moves = 0;
    while (const auto m = NextSortMove(slots)) {
        CHECK(slots[m->from].identity != slots[m->to].identity);
        Apply(slots, *m);
        REQUIRE(++moves <= 2);
    }
    CHECK(IsSorted(slots));
    CHECK(slots[2].model_id == 5);
}

TEST_CASE("inventory: random bags always end up sorted")
{
    std::mt19937 rng(1234);
    for (int run = 0; run < 200; ++run) {
        std::vector<SlotItem> slots;
        const int n = 1 + static_cast<int>(rng() % 40);
        for (int i = 0; i < n; ++i) {
            if (rng() % 3 == 0) slots.push_back(Empty());
            else slots.push_back(Item(static_cast<Group>(rng() % kGroupCount), rng() % 5, static_cast<Rarity>(rng() % 5)));
        }
        int moves = 0;
        while (const auto m = NextSortMove(slots)) {
            Apply(slots, *m);
            REQUIRE(++moves <= n);
        }
        REQUIRE(IsSorted(slots));
    }
}

TEST_CASE("inventory: storage order is currency, trophies, dyes, quest items, tools from the front; minis last")
{
    CHECK(StorageSortsBefore(Item(Group::Currency, 9), Item(Group::Trophy, 1)));
    CHECK(StorageSortsBefore(Item(Group::Trophy, 9), Item(Group::Dye, 1)));
    CHECK(StorageSortsBefore(Item(Group::Dye, 9), Item(Group::Quest, 1)));
    CHECK(StorageSortsBefore(Item(Group::Quest, 9), Item(Group::Kit, 1)));
    CHECK(StorageSortsBefore(Item(Group::Kit, 9), Item(Group::Material, 1)));
    CHECK(StorageSortsBefore(Item(Group::Other, 9), Empty()));
    CHECK(StorageSortsBefore(Empty(), Item(Group::Weapon, 1)));
    CHECK(StorageSortsBefore(Item(Group::Weapon, 9), Item(Group::Upgrade, 1)));
    CHECK(StorageSortsBefore(Item(Group::Upgrade, 9), Item(Group::Rune, 1)));
    CHECK(StorageSortsBefore(Item(Group::Rune, 9), Item(Group::Consumable, 1)));
    CHECK(StorageSortsBefore(Item(Group::Consumable, 9), Item(Group::Miniature, 1)));
}

TEST_CASE("inventory: random storage always ends up sorted")
{
    std::mt19937 rng(4321);
    for (int run = 0; run < 200; ++run) {
        std::vector<SlotItem> slots;
        const int n = 1 + static_cast<int>(rng() % 60);
        for (int i = 0; i < n; ++i) {
            if (rng() % 3 == 0) slots.push_back(Empty());
            else slots.push_back(Item(static_cast<Group>(rng() % kGroupCount), rng() % 5, static_cast<Rarity>(rng() % 5)));
        }
        int moves = 0;
        while (const auto m = NextSortMove(slots, SortOrder::Storage)) {
            Apply(slots, *m);
            REQUIRE(++moves <= n);
        }
        REQUIRE(std::ranges::is_sorted(slots, StorageSortsBefore));
    }
}

TEST_CASE("inventory: partial stacks of the same item merge into the first one")
{
    std::vector<SlotItem> slots = {Item(Group::Material, 4, Rarity::White, 200, true), Item(Group::Kit, 1),
                                   Item(Group::Material, 4, Rarity::White, 120, true), Item(Group::Material, 4, Rarity::White, 30, true)};
    auto m = NextStackMerge(slots);
    REQUIRE(m.has_value());
    CHECK(m->from == 2);
    CHECK(m->to == 0);
    CHECK(m->quantity == 50);
    Apply(slots, *m);
    CHECK(slots[0].quantity == 250);
    CHECK(slots[2].quantity == 70);

    m = NextStackMerge(slots);
    REQUIRE(m.has_value());
    CHECK(m->from == 3);
    CHECK(m->to == 2);
    CHECK(m->quantity == 30);
    Apply(slots, *m);
    CHECK(slots[2].quantity == 100);
    CHECK(slots[3].empty);
    CHECK_FALSE(NextStackMerge(slots).has_value());
}

TEST_CASE("inventory: non-stackable and different items never merge")
{
    const std::vector<SlotItem> slots = {Item(Group::Weapon, 3), Item(Group::Weapon, 3), Item(Group::Material, 4, Rarity::White, 10, true),
                                         Item(Group::Material, 5, Rarity::White, 10, true)};
    CHECK_FALSE(NextStackMerge(slots).has_value());
}

TEST_CASE("inventory: salvage all picks identified items of the chosen rarities")
{
    SalvageFacts f;
    f.salvagable = true;
    f.has_value = true;
    f.identified = true;
    const SalvageOptions opts;  // white, blue, purple; no gold, no rare materials

    f.rarity = Rarity::White;
    CHECK(ShouldSalvage(f, opts));
    f.rarity = Rarity::Blue;
    CHECK(ShouldSalvage(f, opts));
    f.rarity = Rarity::Purple;
    CHECK(ShouldSalvage(f, opts));
    f.rarity = Rarity::Gold;
    CHECK_FALSE(ShouldSalvage(f, opts));
    SalvageOptions with_gold = opts;
    with_gold.gold = true;
    CHECK(ShouldSalvage(f, with_gold));
    f.rarity = Rarity::Green;
    CHECK_FALSE(ShouldSalvage(f, with_gold));

    f.rarity = Rarity::Purple;
    f.identified = false;
    CHECK_FALSE(ShouldSalvage(f, opts));  // unidentified: upgrades would be lost
    f.rarity = Rarity::White;
    CHECK(ShouldSalvage(f, opts));  // whites need no identification
}

TEST_CASE("inventory: salvage all leaves armor, weapon sets, customized and valueless items alone")
{
    SalvageFacts f;
    f.salvagable = true;
    f.has_value = true;
    f.identified = true;
    const SalvageOptions opts;
    CHECK(ShouldSalvage(f, opts));

    auto g = f;
    g.armor = true;
    CHECK_FALSE(ShouldSalvage(g, opts));
    g = f;
    g.equipped = true;
    CHECK_FALSE(ShouldSalvage(g, opts));
    g = f;
    g.customized = true;
    CHECK_FALSE(ShouldSalvage(g, opts));
    g = f;
    g.has_value = false;
    CHECK_FALSE(ShouldSalvage(g, opts));
    g = f;
    g.salvagable = false;
    CHECK_FALSE(ShouldSalvage(g, opts));
    g = f;
    g.rare_material = true;
    CHECK_FALSE(ShouldSalvage(g, opts));
    SalvageOptions rare = opts;
    rare.rare_materials = true;
    CHECK(ShouldSalvage(g, rare));
}

TEST_CASE("inventory overview: material names follow the material storage slots")
{
    CHECK(std::string(MaterialName(0)) == "Bone");
    CHECK(std::string(MaterialName(6)) == "Wood Plank");
    CHECK(MaterialName(7) == nullptr);
    CHECK(std::string(MaterialName(8)) == "Granite Slab");
    CHECK(std::string(MaterialName(11)) == "Feather");
    CHECK(std::string(MaterialName(16)) == "Glob of Ectoplasm");
    CHECK(std::string(MaterialName(29)) == "Tempered Glass Vial");
    CHECK(std::string(MaterialName(37)) == "Jadeite Shard");
    CHECK(MaterialName(38) == nullptr);
    CHECK_FALSE(IsRareMaterialSlot(11));
    CHECK(IsRareMaterialSlot(12));
}

TEST_CASE("inventory overview: gold amounts")
{
    CHECK(FormatGold(0) == "0g");
    CHECK(FormatGold(750) == "750g");
    CHECK(FormatGold(1000) == "1,000g");
    CHECK(FormatGold(1234567) == "1,234,567g");
    CHECK(FormatGoldShort(750) == "750");
    CHECK(FormatGoldShort(1250) == "1.2k");
    CHECK(FormatGoldShort(2000) == "2k");
    CHECK(FormatGoldShort(12999) == "12k");
    CHECK(FormatGoldShort(1500000) == "1.5M");
}

TEST_CASE("inventory overview: weeks until a weekly rotation entry")
{
    CHECK(WeeksUntil(5, 5, 137) == 0);
    CHECK(WeeksUntil(6, 5, 137) == 1);
    CHECK(WeeksUntil(4, 5, 137) == 136);
    CHECK(WeeksUntil(0, 136, 137) == 1);
}
