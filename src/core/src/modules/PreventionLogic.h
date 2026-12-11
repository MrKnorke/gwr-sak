#pragma once

#include <optional>
#include <span>
#include <vector>

// Damage prevented by protection effects (Protective Spirit, Shielding Hands, armor shouts, ...).
// GW only reports the damage that is left after all reductions, so the damage that would have been
// dealt is reconstructed backwards from the observed hit and the active effects. Pure, unit tested.
namespace gwr::prevention {

enum class Kind {
    Cap,      // a single hit takes at most `value` (fraction of max Health)
    Flat,     // damage reduced by `value` Health
    Percent,  // damage reduced by `value` (0..1)
    Armor,    // +`value` armor: damage x 2^(-value/40); not for armor-ignoring damage
    Redirect, // half the damage goes to the caster, who takes `value` less (Life Bond); the party is spared min(half, value)
    Block,    // stops a whole attack; no damage packet follows, so it is credited when GW shows "Block", never here
};

// Armor from several skills adds up to at most this; a single bigger bonus still applies in full.
inline constexpr float kArmorStackCap = 25.0f;

struct Layer {
    Kind kind;
    float value;
};

struct Result {
    float raw = 0;                 // damage before all layers (estimated when a cap hid it)
    std::vector<float> prevented;  // per layer, same order as the input
    bool capped = false;           // a cap layer limited the hit
    bool estimated = false;        // the capped part came from `estimate`
};

// Damage after all layers, applied in GW's order: armor, percent, redirect, flat, cap.
float Mitigate(float raw, float max_hp, bool armor_applies, std::span<const Layer> layers);

// Reverses Mitigate for an observed hit. When a cap limited the hit the original damage is unknown;
// `estimate` (typical raw damage of the attacker) then stands in for it, without one the cap credits nothing.
Result Unmitigate(float observed, float max_hp, bool armor_applies, std::span<const Layer> layers, std::optional<float> estimate);

}
