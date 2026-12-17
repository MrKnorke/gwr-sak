#include "TraderLogic.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace gwr::traders {

namespace {

std::string Lower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Model ids of the common crafting materials (GW::Constants::ItemID).
constexpr std::array<uint32_t, 11> kCommonMaterials = {921, 925, 929, 933, 934, 940, 946, 948, 953, 954, 955};

bool IsMaterial(const trader_prices::PriceEntry& e)
{
    return std::string_view(e.id).starts_with("0b");
}

}

Kind Classify(std::string_view english_name)
{
    const std::string name = Lower(english_name);
    const auto has = [&](std::string_view word) { return name.find(word) != std::string::npos; };
    // Most specific first: "rare material trader" also contains "material trader".
    if (has("rare material trader")) return Kind::RareMaterialTrader;
    if (has("material trader")) return Kind::MaterialTrader;
    if (has("rune trader")) return Kind::RuneTrader;
    if (has("dye trader")) return Kind::DyeTrader;
    if (has("scroll trader")) return Kind::ScrollTrader;
    if (has("xunlai agent")) return Kind::XunlaiAgent;
    if (has("weaponsmith")) return Kind::Weaponsmith;
    if (has("armorer")) return Kind::Armorer;
    // The game names them "Zytka [Skills]" (German "[Fertigkeitstrainer]"), not "Skill Trainer".
    if (has("skill trainer") || has("[skills]")) return Kind::SkillTrainer;
    if (has("merchant")) return Kind::Merchant;
    return Kind::None;
}

const char* KindName(Kind kind)
{
    switch (kind) {
    case Kind::Merchant: return "Merchant";
    case Kind::MaterialTrader: return "Material Trader";
    case Kind::RareMaterialTrader: return "Rare Material Trader";
    case Kind::RuneTrader: return "Rune Trader";
    case Kind::DyeTrader: return "Dye Trader";
    case Kind::ScrollTrader: return "Scroll Trader";
    case Kind::XunlaiAgent: return "Xunlai Agent";
    case Kind::Weaponsmith: return "Weaponsmith";
    case Kind::Armorer: return "Armorer";
    case Kind::SkillTrainer: return "Skill Trainer";
    default: return "";
    }
}

const char* KindShort(Kind kind)
{
    switch (kind) {
    case Kind::Merchant: return "M";
    case Kind::MaterialTrader: return "Mt";
    case Kind::RareMaterialTrader: return "R";
    case Kind::RuneTrader: return "Ru";
    case Kind::DyeTrader: return "D";
    case Kind::ScrollTrader: return "S";
    case Kind::XunlaiAgent: return "X";
    case Kind::Weaponsmith: return "W";
    case Kind::Armorer: return "A";
    case Kind::SkillTrainer: return "Sk";
    default: return "";
    }
}

uint32_t KindColor(Kind kind)
{
    constexpr auto rgb = [](uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | (b << 16) | (g << 8) | r; };
    switch (kind) {
    case Kind::Merchant: return rgb(235, 190, 70);
    case Kind::MaterialTrader: return rgb(170, 130, 85);
    case Kind::RareMaterialTrader: return rgb(110, 200, 230);
    case Kind::RuneTrader: return rgb(190, 120, 235);
    case Kind::DyeTrader: return rgb(240, 110, 160);
    case Kind::ScrollTrader: return rgb(235, 225, 160);
    case Kind::XunlaiAgent: return rgb(90, 170, 120);
    case Kind::Weaponsmith: return rgb(200, 95, 70);
    case Kind::Armorer: return rgb(150, 160, 180);
    case Kind::SkillTrainer: return rgb(120, 150, 240);
    default: return rgb(200, 200, 200);
    }
}

const char* KindDescription(Kind kind)
{
    switch (kind) {
    case Kind::Merchant: return "Buys almost any item for its merchant value; sells salvage and identification kits and other basic supplies.";
    case Kind::MaterialTrader: return "Buys and sells common crafting materials in stacks of 10; prices follow supply and demand.";
    case Kind::RareMaterialTrader: return "Buys and sells rare crafting materials one at a time; prices follow supply and demand.";
    case Kind::RuneTrader: return "Buys and sells runes and insignias; prices follow supply and demand.";
    case Kind::DyeTrader: return "Buys and sells vials of dye; prices follow supply and demand.";
    case Kind::ScrollTrader: return "Buys and sells scrolls (experience and passage scrolls).";
    case Kind::XunlaiAgent: return "Xunlai storage, guild and alliance services.";
    case Kind::Weaponsmith: return "Crafts and customizes weapons.";
    case Kind::Armorer: return "Crafts armor from materials and gold.";
    case Kind::SkillTrainer: return "Sells skills for gold and skill points.";
    default: return "";
    }
}

bool QuotedPerTen(const trader_prices::PriceEntry& e)
{
    return IsMaterial(e) && std::ranges::find(kCommonMaterials, e.mod & 0xFFFF) != kCommonMaterials.end();
}

std::vector<const trader_prices::PriceEntry*> QuotedItems(Kind kind)
{
    std::vector<const trader_prices::PriceEntry*> out;
    for (const auto& e : trader_prices::kPriceEntries) {
        const std::string_view id(e.id);
        bool take = false;
        switch (kind) {
        case Kind::MaterialTrader: take = QuotedPerTen(e); break;
        case Kind::RareMaterialTrader: take = IsMaterial(e) && !QuotedPerTen(e); break;
        case Kind::RuneTrader: take = id.starts_with("08"); break;
        case Kind::DyeTrader: take = id.starts_with("0a"); break;
        default: break;
        }
        if (take) out.push_back(&e);
    }
    return out;
}

}
