#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Game-independent rules behind the in-world overlays (Danger Rings, Skill Range Rings, Loot
// Beacons), ported from GWToolbox++ (MIT). Pure, unit tested.
namespace gwr::world_overlay {

// --- Skill Range Rings -------------------------------------------------------------------

enum class RingKind : uint8_t { Aoe, Earshot, Effect };

struct RingSpec {
    float radius = 0;
    RingKind kind = RingKind::Aoe;
    bool at_target = false;  // centred on the current target instead of the player
};

// What a skill's constant data says about its area. Filled from GW::Skill by the module.
struct SkillArea {
    bool shout_like = false;     // shout, chant, echo/refrain: earshot around you
    bool ritual = false;         // binding ritual: spirit range
    bool spell_like = false;     // spell, hex, enchantment, well, signet, item/weapon spell
    bool targets_other = false;  // the skill takes a target
    bool stale_aoe = false;      // aoe_range is wrong in the game data, const_effect holds the radius
    float aoe_range = 0;
    float const_effect = 0;
};

inline constexpr float kEarshot = 1012.f;
inline constexpr float kSpiritRange = 2500.f;
inline constexpr float kMaxRingRadius = 5200.f;

// Rings for one skill, near-duplicates (< 15 gwinches apart) merged, the first one kept.
std::vector<RingSpec> SkillRings(const SkillArea& skill);

// --- Danger Rings ------------------------------------------------------------------------

// Opacity multiplier of a danger ring: fades in over 200 ms, out over the last 400 ms and pulses
// between 80 and 100 % at pulse_hz (0 = steady).
float DangerEnvelope(float elapsed_ms, float duration_ms, float t_seconds, float pulse_hz);

// --- Loot Beacons ------------------------------------------------------------------------

enum class Rarity : uint8_t { White, Blue, Purple, Gold, Green, Unknown };

// Item name rule: plain text matches case-insensitively anywhere in the name; /regex/flags is a
// regular expression (ECMAScript, case-insensitive unless the flags contain 'I').
class NamePattern {
public:
    explicit NamePattern(std::string_view text);
    [[nodiscard]] bool Valid() const { return valid_; }
    [[nodiscard]] bool Matches(std::string_view name) const;

private:
    std::string needle_;  // lower case, for plain text
    std::optional<std::regex> regex_;
    bool valid_ = false;
};

// Trader price id ("08038225300423") for an item: materials by type/model, upgrades by their
// unique mod. nullptr when the item has no trader quote.
const char* TraderPriceId(uint32_t item_type, uint32_t model_id, std::span<const uint32_t> mods);

// Parses kamadan.gwtoolbox.com/trader_quotes: {"sell": {"<id>": {"p": <gold>}, ...}, ...}.
std::map<std::string, uint32_t, std::less<>> ParseTraderQuotes(std::string_view json);

// Both sides of the trader quotes: what a trader charges you ("buy") and pays you ("sell").
struct TraderQuoteTable {
    std::map<std::string, uint32_t, std::less<>> buy;
    std::map<std::string, uint32_t, std::less<>> sell;
};
TraderQuoteTable ParseTraderQuoteTable(std::string_view json);

}
