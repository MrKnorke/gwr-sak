#pragma once

#include <cstdint>

namespace GW::Constants {
enum class SkillID : uint32_t;
}

// Synthetic effects on the player, shown by the game's own effect monitor like real
// ones (port of GW::Effects::AddCustomEffect from GWToolbox++ ToolboxUtils, MIT; our
// GWCA does not export it). Game thread only.
namespace gwr::core::custom_effects {

// Effect id of the custom effect for a skill: 0x0f000000 | skill id, one per skill.
constexpr uint32_t EffectId(GW::Constants::SkillID skill_id)
{
    return 0x0f000000u | static_cast<uint32_t>(skill_id);
}

// Adds (or restarts) the effect for skill_id with the given duration; returns its id, 0 on failure.
uint32_t Add(GW::Constants::SkillID skill_id, float duration_seconds);

// Removes a custom effect by id; false if it is not a custom effect id or not present.
bool Remove(uint32_t effect_id);

}
