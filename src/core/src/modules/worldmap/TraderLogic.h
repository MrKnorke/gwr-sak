#pragma once

#include "TraderPricesData.h"

#include <cstdint>
#include <string_view>
#include <vector>

// Traders on the world map: which kind of trader an NPC is (from its English name, as the game
// shows it: "Rune Trader", "Xunlai Agent", ...) and which Kamadan trader quotes belong to it.
// Pure and unit tested.
namespace gwr::traders {

enum class Kind : uint32_t {
    None,
    Merchant,
    MaterialTrader,
    RareMaterialTrader,
    RuneTrader,
    DyeTrader,
    ScrollTrader,
    XunlaiAgent,
    Weaponsmith,
    Armorer,
    SkillTrainer,
    Count,
};

// The kind of trader an NPC's English name says it is; None for other NPCs.
Kind Classify(std::string_view english_name);

// "Rare Material Trader"; also the trader's Guild Wars Wiki page.
const char* KindName(Kind kind);
// One or two letters for the marker on the map.
const char* KindShort(Kind kind);
// Marker colour, packed like ImGui's IM_COL32 (0xAABBGGRR).
uint32_t KindColor(Kind kind);
// What the trader deals in, one sentence.
const char* KindDescription(Kind kind);

// The Kamadan trader quotes this kind of trader deals in (materials, rare materials, runes and
// insignias, dyes), in the order of the price table; empty for the others.
std::vector<const trader_prices::PriceEntry*> QuotedItems(Kind kind);

// Common materials are traded (and quoted) in stacks of 10.
bool QuotedPerTen(const trader_prices::PriceEntry& entry);

}
