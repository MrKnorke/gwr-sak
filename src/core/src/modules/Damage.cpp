// Port of GWToolbox++ PartyDamage (MIT): damage and healing per party member, read from
// the game's damage packets and drawn as bars next to the party window. /dmg posts it.
// Extended: companions (pets, spirits, minions, summons) are tracked and credited to their owner,
// plus total healing and condition/hex removals (counted per successful cast of a removal skill
// on an ally who showed a condition/hex at cast time; GW does not report the exact removal count).
// Health degeneration on foes counts as damage and regeneration on allies as healing: GW sends no damage
// packets for pips, so when a party member's skill with a duration lands, the drop (degen) or rise (regen)
// of the target's pips is attributed to them and credited live until the effect ends -- after its
// duration at the caster's attribute rank, when it is overwritten by the same skill, when the target dies,
// or when the target's pips no longer show it (removed). One pip is 2 HP per second.
// Prevented damage: protection a party member puts on allies (Protective Spirit, Shielding Hands, armor shouts,
// Union, ...) is tracked like the pips, and every hit a protected ally takes is reconstructed backwards
// (PreventionLogic) to credit the caster with what the protection kept off. Blocks are not counted.
// Posts (/dmg, Ctrl+click, the Post button on the module tile) split damage into direct and degeneration and healing
// into direct and regeneration; the bars show totals only. Not ported: Toolbox's party-wide condition DPS line.
#include "BuiltinModules.h"
#include "DamageLineLogic.h"
#include "PreventionLogic.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/PartyWindow.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/GameEntities/Title.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Packets/StoC.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace damage_impl {

using Clock = std::chrono::steady_clock;
namespace V = GW::Packet::StoC::GenericValueID;


// A companion spawned within this window after a party member's skill, and this close to them, is theirs.
constexpr auto kSpawnWindow = std::chrono::milliseconds(2500);
constexpr float kSpawnRange = 1500.0f;

// After a skill lands, its effect on the target's pips is measured for this long.
constexpr auto kPipSettle = std::chrono::milliseconds(1000);
// Slack on top of the computed effect duration (packet latency).
constexpr auto kPipSlack = std::chrono::milliseconds(500);
constexpr uint32_t kMaintained = 0x20000; // Skill::duration0 of maintained effects: no fixed duration
// Attribute rank assumed when a caster's attributes are unknown (other players, companions).
constexpr float kUnknownRank = 20.0f;
// The same for the strength of a protection: rather too little than too much.
constexpr float kUnknownValueRank = 12.0f;
// After a protection lands, its effect may take a moment to show on the target.
constexpr auto kGuardSettle = std::chrono::milliseconds(1500);
// Interrupts: a party member's skill that landed on a foe this long before the foe was interrupted gets the credit
// (arrows are released well before they hit).
constexpr auto kInterruptWindow = std::chrono::milliseconds(1500);
// GW sends "interrupted" right after "<action> stopped"; the stopped action is remembered this long.
constexpr auto kStoppedWindow = std::chrono::milliseconds(500);
// Damage a foe deals within this time after one of its skills lands counts for that skill (learned skill damage).
constexpr auto kFoeCastWindow = std::chrono::milliseconds(1000);
// A block shown over an ally counts against the foe that started an attack on them at most this long before.
constexpr auto kAttackWindow = std::chrono::milliseconds(3000);
// Pet damage fallback: a foe's health loss counts for a pet that attacked it this recently, once no damage packet
// has explained it within kPetPacketDelay. Without an attack packet, the pet's foe is the nearest one this close.
constexpr auto kPetHitWindow = std::chrono::milliseconds(1500);
constexpr auto kPetPacketDelay = std::chrono::milliseconds(400);
constexpr float kPetMeleeRange = 250.0f;
// Text floating over an ally is dropped if the game has not decoded it by then.
constexpr auto kOverheadDecodeWait = std::chrono::milliseconds(2000);
// Highest title rank a title skill scales with (Sunspear).
constexpr float kTitleMax = 10.0f;
// Burning degenerates by 7 pips.
constexpr float kBurningPips = 7.0f;

namespace P = gwr::prevention;

enum GuardFlag : uint32_t {
    kEnchantment = 1 << 0,      // ends when the target is no longer enchanted
    kWeaponSpell = 1 << 1,      // ends when the target no longer has a weapon spell
    kPartyShout = 1 << 2,       // all party members within earshot of the caster (shouts, chants, party enchantments)
    kNotSelf = 1 << 3,          // other ally only
    kStill = 1 << 4,            // only while the target is not moving
    kAfflicted = 1 << 5,        // only while the target is hexed or has a condition
    kAttacksOnly = 1 << 6,      // only against attacks (not spells, not armor-ignoring damage)
    kCasterAbove50 = 1 << 7,    // ends when the caster is below 50% Health as the target takes damage
    kStacking = 1 << 8,         // the reduction grows by its value with every hit
    kSpiritArea = 1 << 9,       // binding ritual: non-spirit allies within spirit range of the spirit
    kOnSelf = 1 << 10,            // always on the caster (stances, self enchantments, item spells)
    kAndCaster = 1 << 11,       // on the target ally and the caster
    kWard = 1 << 12,            // ward: allies in the area where it was cast
    kNearCaster = 1 << 13,      // allies adjacent to the caster (the effect sits on the caster)
    kTitleRank = 1 << 14,       // strength scales with a title rank (0..10) instead of an attribute
    kPhysical = 1 << 15,        // only against physical damage (attacks other than wands and staves)
    kElemental = 1 << 16,       // only against elemental damage (spells, wand and staff attacks)
    kProjectile = 1 << 17,      // only against projectile attacks
    kSpellsOnly = 1 << 18,      // only against spells
    kFromBurning = 1 << 19,     // only damage from burning foes
    kFromConditioned = 1 << 20, // only damage from foes with a condition
    kFromWeaker = 1 << 21,      // only damage from foes with less Health than the target
    kConditioned = 1 << 22,     // only while the target has a condition
    kStrengthFlat = 1 << 23,    // Shield Stance: 2 per Strength rank, at most 15
    kNoEffectCheck = 1 << 24,   // forms: the effect list shows another id, trust the duration
};

struct GuardSpec {
    GW::Constants::SkillID skill;
    P::Kind kind;
    float v0, v15;        // strength at attribute rank 0 and 15 (GW scales linearly); title rank 0 and 10 with kTitleRank
    uint32_t flags;
    uint8_t max_hits = 0; // ends after this many hits or blocks (0: no limit)
};

// PvE versions, values from the Guild Wars wiki. A skill may have several entries (armor plus block, ...).
// Mark of Protection, Spirit Bond, Life Sheath and Reversal of Fortune turn damage into healing, so they already count
// as healing. Blocks are credited when GW shows "Block" over the ally, with the attacker's usual hit.
// Left out: element-specific mantras and Mist Form (the damage's element is unknown), Angelic Bond, Spell Breaker and
// "Can't Touch This!" (no damage is known for what they stop). Interrupts are counted separately.
namespace GC = GW::Constants;
constexpr GuardSpec kGuards[] = {
    // Damage caps
    {GC::SkillID::Protective_Spirit, P::Kind::Cap, 0.10f, 0.10f, kEnchantment},
    {GC::SkillID::Protective_Bond, P::Kind::Cap, 0.05f, 0.05f, kEnchantment},
    {GC::SkillID::Xinraes_Weapon, P::Kind::Cap, 0.05f, 0.05f, kWeaponSpell, 1},
    {GC::SkillID::Shelter, P::Kind::Cap, 0.10f, 0.10f, kSpiritArea | kAttacksOnly},
    {GC::SkillID::Defiant_Was_Xinrae, P::Kind::Cap, 0.20f, 0.20f, kOnSelf},
    // Fixed reductions
    {GC::SkillID::Shielding_Hands, P::Kind::Flat, 3, 18, kEnchantment},
    {GC::SkillID::Shield_of_Absorption, P::Kind::Flat, 5, 5, kEnchantment | kStacking},
    {GC::SkillID::Union, P::Kind::Flat, 15, 15, kSpiritArea},
    {GC::SkillID::Reversal_of_Damage, P::Kind::Flat, 5, 75, kEnchantment, 1},
    {GC::SkillID::Reverse_Hex, P::Kind::Flat, 5, 50, kEnchantment, 1},
    {GC::SkillID::Stoneflesh_Aura, P::Kind::Flat, 1, 31, kEnchantment | kOnSelf},
    {GC::SkillID::Armor_of_Sanctity, P::Kind::Flat, 5, 20, kEnchantment | kOnSelf | kFromConditioned},
    {GC::SkillID::Intimidating_Aura, P::Kind::Flat, 1, 10, kEnchantment | kOnSelf | kFromWeaker},
    {GC::SkillID::Shield_Stance, P::Kind::Flat, 0, 0, kOnSelf | kStrengthFlat},
    {GC::SkillID::Defy_Pain, P::Kind::Flat, 1, 10, kOnSelf},
    // Percentage reductions
    {GC::SkillID::Life_Barrier, P::Kind::Percent, 0.20f, 0.50f, kEnchantment | kNotSelf | kCasterAbove50},
    {GC::SkillID::Theres_Nothing_to_Fear, P::Kind::Percent, 0.20f, 0.35f, kPartyShout | kTitleRank},
    {GC::SkillID::Theyre_on_Fire, P::Kind::Percent, 0.05f, 0.35f, kPartyShout | kFromBurning},
    {GC::SkillID::Aura_of_Faith, P::Kind::Percent, 0.05f, 0.50f, kEnchantment},
    {GC::SkillID::Dark_Escape, P::Kind::Percent, 0.50f, 0.50f, kOnSelf},
    {GC::SkillID::Smoke_Powder_Defense, P::Kind::Percent, 0.50f, 0.50f, kOnSelf | kAttacksOnly, 1},
    {GC::SkillID::Ether_Prism, P::Kind::Percent, 0.75f, 0.75f, kOnSelf},
    {GC::SkillID::Veil_of_Thorns, P::Kind::Percent, 0.05f, 0.35f, kEnchantment | kOnSelf | kSpellsOnly},
    // Redirection
    {GC::SkillID::Life_Bond, P::Kind::Redirect, 3, 30, kEnchantment | kNotSelf | kAttacksOnly},
    // Armor
    {GC::SkillID::Shield_of_Deflection, P::Kind::Armor, 15, 30, kEnchantment},
    {GC::SkillID::Watch_Yourself, P::Kind::Armor, 5, 25, kPartyShout, 10},
    {GC::SkillID::Stand_Your_Ground, P::Kind::Armor, 24, 24, kPartyShout | kStill},
    {GC::SkillID::Shields_Up, P::Kind::Armor, 60, 60, kPartyShout | kProjectile},
    {GC::SkillID::Save_Yourselves_kurzick, P::Kind::Armor, 100, 100, kPartyShout | kNotSelf},
    {GC::SkillID::Save_Yourselves_luxon, P::Kind::Armor, 100, 100, kPartyShout | kNotSelf},
    {GC::SkillID::I_Am_Unstoppable, P::Kind::Armor, 24, 24, kOnSelf},
    {GC::SkillID::Resilient_Weapon, P::Kind::Armor, 24, 24, kWeaponSpell | kAfflicted},
    {GC::SkillID::Armor_of_Earth, P::Kind::Armor, 24, 60, kEnchantment | kOnSelf},
    {GC::SkillID::Armor_of_Frost, P::Kind::Armor, 40, 40, kEnchantment | kOnSelf | kPhysical},
    {GC::SkillID::Armor_of_Mist, P::Kind::Armor, 10, 40, kEnchantment | kOnSelf},
    {GC::SkillID::Avatar_of_Balthazar, P::Kind::Armor, 20, 20, kOnSelf | kPhysical | kNoEffectCheck},
    {GC::SkillID::Avatar_of_Melandru, P::Kind::Armor, 30, 30, kOnSelf | kElemental | kNoEffectCheck},
    {GC::SkillID::Conviction, P::Kind::Armor, 10, 10, kEnchantment | kOnSelf | kConditioned},
    {GC::SkillID::Critical_Agility, P::Kind::Armor, 15, 25, kEnchantment | kOnSelf | kTitleRank},
    {GC::SkillID::Defy_Pain, P::Kind::Armor, 20, 20, kOnSelf},
    {GC::SkillID::Disciplined_Stance, P::Kind::Armor, 10, 10, kOnSelf},
    {GC::SkillID::Dolyak_Signet, P::Kind::Armor, 10, 40, kOnSelf},
    {GC::SkillID::Dryders_Defenses, P::Kind::Armor, 34, 60, kOnSelf | kElemental},
    {GC::SkillID::Dwarven_Battle_Stance, P::Kind::Armor, 40, 40, kOnSelf},
    {GC::SkillID::Elemental_Resistance, P::Kind::Armor, 40, 40, kOnSelf | kElemental},
    {GC::SkillID::Physical_Resistance, P::Kind::Armor, 40, 40, kOnSelf | kPhysical},
    {GC::SkillID::Feigned_Neutrality, P::Kind::Armor, 80, 80, kEnchantment | kOnSelf},
    {GC::SkillID::Frigid_Armor, P::Kind::Armor, 10, 40, kEnchantment | kOnSelf | kPhysical},
    {GC::SkillID::Great_Dwarf_Armor, P::Kind::Armor, 24, 24, kEnchantment},
    {GC::SkillID::Iron_Mist, P::Kind::Armor, 15, 15, kEnchantment | kOnSelf},
    {GC::SkillID::Kinetic_Armor, P::Kind::Armor, 20, 80, kEnchantment | kOnSelf},
    {GC::SkillID::Mighty_Was_Vorizun, P::Kind::Armor, 15, 15, kOnSelf},
    {GC::SkillID::Obsidian_Flesh, P::Kind::Armor, 20, 20, kEnchantment | kOnSelf},
    {GC::SkillID::Protective_Was_Kaolai, P::Kind::Armor, 20, 20, kOnSelf},
    {GC::SkillID::Shadow_Sanctuary_kurzick, P::Kind::Armor, 40, 40, kEnchantment | kOnSelf},
    {GC::SkillID::Shadow_Sanctuary_luxon, P::Kind::Armor, 40, 40, kEnchantment | kOnSelf},
    {GC::SkillID::Shield_of_Regeneration, P::Kind::Armor, 20, 45, kEnchantment},
    {GC::SkillID::Stone_Sheath, P::Kind::Armor, 1, 30, kEnchantment | kAndCaster},
    {GC::SkillID::Tranquil_Was_Tanasen, P::Kind::Armor, 10, 25, kOnSelf},
    {GC::SkillID::Vow_of_Piety, P::Kind::Armor, 24, 24, kEnchantment | kOnSelf},
    {GC::SkillID::Ward_Against_Elements, P::Kind::Armor, 24, 24, kWard | kElemental},
    {GC::SkillID::Ward_Against_Harm, P::Kind::Armor, 12, 24, kWard},
    {GC::SkillID::Ward_Against_Harm, P::Kind::Armor, 12, 24, kWard | kElemental},
    {GC::SkillID::Ebon_Battle_Standard_of_Courage, P::Kind::Armor, 24, 24, kWard},
    // Blocks: on yourself
    {GC::SkillID::Auspicious_Parry, P::Kind::Block, 0, 0, kOnSelf, 1},
    {GC::SkillID::Bonettis_Defense, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Deadly_Riposte, P::Kind::Block, 0, 0, kOnSelf, 1},
    {GC::SkillID::Defensive_Stance, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Deflect_Arrows, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Disciplined_Stance, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Dryders_Defenses, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Frenzied_Defense, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Gladiators_Defense, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Riposte, P::Kind::Block, 0, 0, kOnSelf, 1},
    {GC::SkillID::Shield_Bash, P::Kind::Block, 0, 0, kOnSelf, 1},
    {GC::SkillID::Shield_Stance, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Soldiers_Defense, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Soldiers_Stance, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Wary_Stance, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Dodge, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Escape, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Lightning_Reflexes, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Natural_Stride, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Whirling_Defense, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Zojuns_Haste, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Distortion, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Magnetic_Aura, P::Kind::Block, 0, 0, kEnchantment | kOnSelf, 1},
    {GC::SkillID::Sliver_Armor, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Swirling_Aura, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Critical_Defenses, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Flashing_Blades, P::Kind::Block, 0, 0, kOnSelf},
    {GC::SkillID::Shroud_of_Distress, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Burning_Shield, P::Kind::Block, 0, 0, kOnSelf, 1},
    {GC::SkillID::Attackers_Insight, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Mirage_Cloak, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Shield_of_Force, P::Kind::Block, 0, 0, kEnchantment | kOnSelf, 1},
    {GC::SkillID::Mental_Block, P::Kind::Block, 0, 0, kEnchantment | kOnSelf},
    {GC::SkillID::Riot_Shield, P::Kind::Block, 0, 0, kOnSelf},
    // Blocks: on an ally, the party, or an area
    {GC::SkillID::Guardian, P::Kind::Block, 0, 0, kEnchantment},
    {GC::SkillID::Pensive_Guardian, P::Kind::Block, 0, 0, kEnchantment},
    {GC::SkillID::Shield_of_Deflection, P::Kind::Block, 0, 0, kEnchantment},
    {GC::SkillID::Weapon_of_Warding, P::Kind::Block, 0, 0, kWeaponSpell},
    {GC::SkillID::Bladeturn_Refrain, P::Kind::Block, 0, 0, 0},
    {GC::SkillID::Aegis, P::Kind::Block, 0, 0, kEnchantment | kPartyShout},
    {GC::SkillID::Shield_Guardian, P::Kind::Block, 0, 0, kEnchantment | kPartyShout, 1},
    {GC::SkillID::Defensive_Anthem, P::Kind::Block, 0, 0, kPartyShout},
    {GC::SkillID::Protectors_Defense, P::Kind::Block, 0, 0, kPartyShout | kNearCaster},
    {GC::SkillID::Displacement, P::Kind::Block, 0, 0, kSpiritArea},
    {GC::SkillID::Ward_Against_Melee, P::Kind::Block, 0, 0, kWard},
};

// Every entry for a skill, in table order.
template <class Fn>
void ForEachGuard(uint32_t skill, Fn&& fn)
{
    for (const auto& g : kGuards) {
        if (static_cast<uint32_t>(g.skill) == skill) fn(g);
    }
}

const GuardSpec* FindSpiritGuard(uint32_t skill)
{
    for (const auto& g : kGuards) {
        if (static_cast<uint32_t>(g.skill) == skill && (g.flags & kSpiritArea)) return &g;
    }
    return nullptr;
}

constexpr uint32_t kCondiMask = 0x0001 | 0x0002 | 0x0008 | 0x0020 | 0x0040; // bleeding, conditioned, crippled, deep wound, poisoned
constexpr uint32_t kHexMask = 0x0400 | 0x0800;                               // degen hexed, hexed

enum Removal : uint8_t { kCondi = 1, kHex = 2, kSelf = 4 };

uint8_t RemovalKind(uint32_t skill)
{
    using S = GW::Constants::SkillID;
    switch (static_cast<S>(skill)) {
    case S::Mend_Condition:
    case S::Restore_Condition:
    case S::Mend_Ailment:
    case S::Purge_Conditions:
    case S::Draw_Conditions:
    case S::Dismiss_Condition:
    case S::Smite_Condition:
    case S::Mending_Touch:
    case S::Mend_Body_and_Soul:
    case S::Weapon_of_Remedy:
    case S::Its_Just_a_Flesh_Wound:
    case S::Foul_Feast:
    case S::Antidote_Signet:
    case S::Extinguish: return kCondi;
    case S::Plague_Signet:
    case S::Plague_Sending:
    case S::Plague_Touch: return kCondi | kSelf;
    case S::Remove_Hex:
    case S::Smite_Hex:
    case S::Convert_Hexes:
    case S::Divert_Hexes:
    case S::Holy_Veil:
    case S::Cure_Hex:
    case S::Withdraw_Hexes:
    case S::Expel_Hexes:
    case S::Inspired_Hex:
    case S::Revealed_Hex:
    case S::Shatter_Hex:
    case S::Hex_Eater_Signet:
    case S::Hex_Eater_Vortex: return kHex;
    case S::Blessed_Light:
    case S::Peace_and_Harmony:
    case S::Purge_Signet:
    case S::Signet_of_Removal: return kCondi | kHex;
    case S::Contemplation_of_Purity: return kCondi | kHex | kSelf;
    default: return 0;
    }
}

struct DamageSettings {
    uint32_t color_background = IM_COL32(0, 0, 0, 76);
    uint32_t color_damage = IM_COL32(102, 153, 230, 120);
    uint32_t color_recent = IM_COL32(102, 153, 230, 205);
    uint32_t color_healing = IM_COL32(102, 230, 102, 205);
    uint32_t color_healing_total = IM_COL32(102, 230, 102, 120);
    float width = 100.0f;
    bool bars_left = true;
    int recent_ms = 7000;
    bool hide_in_outpost = false;
    bool overlay_party_window = false;
    bool show_healing = false;    // recent healing bar
    bool show_healing_bar = true; // healing total as a green bar below the damage bar
    bool show_damage = true;
    bool show_dps = false;
    bool show_percent = true;
    bool show_healing_total = false;
    bool show_condi_removal = false;
    bool show_hex_removal = false;
    bool combine_companions = true;
    bool track_pips = true; // count degeneration as damage and regeneration as healing
    bool track_prevention = true;      // credit damage kept off allies by protection skills
    bool show_prevented = false;       // shown as P<value>
    bool prevented_as_healing = false; // add prevented damage to the healing total
    bool track_interrupts = true;      // interrupting a foe counts as prevented damage (the interrupted skill's damage)
    bool post_split = true; // posts show damage as direct / degen and healing as direct / regen
    bool post_button = true; // post button in the party window's title bar, next to the eye
    int user_offset = 0;
};

struct Entry {
    uint64_t damage = 0;
    uint64_t healing = 0;
    uint64_t degen = 0; // part of damage dealt through health degeneration
    uint64_t regen = 0; // part of healing done through health regeneration
    std::map<uint32_t, uint64_t> degen_by; // skill -> part of `degen`
    std::map<uint32_t, uint64_t> regen_by; // skill -> part of `regen`
    double prevented = 0; // damage kept off allies (estimated)
    std::map<uint32_t, double> prevented_by; // skill -> part of `prevented`
    uint32_t condi_removed = 0;
    uint32_t hex_removed = 0;
    uint32_t interrupts = 0;
    uint32_t recent_damage = 0;
    uint32_t recent_healing = 0;
    Clock::time_point last_damage{};
    Clock::time_point last_healing{};
    uint8_t primary = 0;
    uint8_t secondary = 0;

    void Add(const Entry& o)
    {
        damage += o.damage;
        healing += o.healing;
        degen += o.degen;
        regen += o.regen;
        AddPips(o);
        AddPrevented(o);
        condi_removed += o.condi_removed;
        hex_removed += o.hex_removed;
        interrupts += o.interrupts;
        recent_damage += o.recent_damage;
        recent_healing += o.recent_healing;
    }

    void AddPips(const Entry& o)
    {
        for (const auto& [skill, v] : o.degen_by) degen_by[skill] += v;
        for (const auto& [skill, v] : o.regen_by) regen_by[skill] += v;
    }

    void AddPrevented(const Entry& o)
    {
        prevented += o.prevented;
        for (const auto& [skill, v] : o.prevented_by) prevented_by[skill] += v;
    }
};

// What one party window bar shows.
struct Stats {
    Entry total;          // own values, plus companions as configured
    uint64_t extra = 0;   // companion damage shown separately ("+N") when not combined
    std::vector<std::pair<uint32_t, Entry>> companions;
};

// Degeneration (on a foe) or regeneration (on an ally) a tracked caster put on a target.
struct PipEffect {
    uint32_t caster = 0;
    uint32_t skill = 0;
    float rate = 0;      // attributed health change, fractions of max health per second (> 0)
    float inherited = 0; // rate taken over from the same skill it overwrote
    float baseline = 0;  // target's pip rate when the skill landed
    Clock::time_point settle_until{};
    Clock::time_point end{};
    float carry = 0;     // HP not credited yet (below one point)
};

struct PipTarget {
    bool regen = false;
    std::vector<PipEffect> effects;
};

// A protection a tracked caster put on an ally.
struct Guard {
    uint32_t caster = 0;
    const GuardSpec* spec = nullptr;
    float value = 0; // strength at the caster's rank
    Clock::time_point start{};
    Clock::time_point end{};
    uint8_t hits = 0;
};

// A protective spirit (Union, Shelter, Displacement) and the party member who made it.
struct SpiritGuard {
    uint32_t owner = 0;
    const GuardSpec* spec = nullptr;
};

// A ward a tracked caster put down: protects allies in the area around where it was cast.
struct WardGuard {
    uint32_t caster = 0;
    const GuardSpec* spec = nullptr;
    float value = 0;
    float x = 0, y = 0;
    Clock::time_point end{};
};

// What is known about a hit on an ally, for skills that only work against some damage.
struct HitInfo {
    const GW::AgentLiving* foe = nullptr;
    bool armor_ignoring = false;
    bool spell = false;         // the foe's spell just landed: the damage is the spell's
    bool caster_weapon = false; // wand or staff: elemental attacks
    bool ranged = false;        // bow, spear, wand or staff: projectile attacks
};

// One protection that applies to a hit: its layer, and who gets the credit.
struct Source {
    P::Layer layer;
    uint32_t caster = 0;
    uint32_t skill = 0;
    Guard* guard = nullptr; // counts the hit (max_hits, stacking)
};

class Damage final : public sdk::ModuleBase<DamageSettings> {
public:
    Damage() : ModuleBase("damage") {}

    void __cdecl Initialize() override
    {
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericModifier>(
            &modifier_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericModifier* p) { OnModifier(*p); }, 0x8000);
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValue>(
            &value_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericValue* p) { OnValue(p->value_id, p->agent_id, p->agent_id, p->value); }, 0x8000);
        // For skill activations GW fills this packet the other way round: `target` is the caster, `caster` the victim.
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValueTarget>(
            &value_target_entry_,
            [this](GW::HookStatus*, GW::Packet::StoC::GenericValueTarget* p) {
                uint32_t caster = p->target, victim = p->caster;
                // Cross-check with the agents' current skill in case the order differs for some packet.
                const auto* a = Living(caster);
                const auto* b = Living(victim);
                if (a && b && a->skill != p->value && b->skill == p->value) std::swap(caster, victim);
                OnValue(p->Value_id, caster, victim, p->value);
            },
            0x8000);
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::MapLoaded>(&map_entry_, [this](GW::HookStatus*, GW::Packet::StoC::MapLoaded*) { Reset(); }, 0x8000);
        GW::UI::RegisterUIMessageCallback(&overhead_entry_, GW::UI::UIMessage::kAgentOverheadText,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) { OnOverheadText(wparam); }, 0x8000);
        for (const auto* cmd : {L"dmg", L"damage"}) {
            GW::Chat::CreateCommand(&chat_entry_, cmd, [](GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv) {
                if (s_instance) s_instance->OnCommand(argc, argv);
            });
        }
        s_instance = this;
    }

    void __cdecl Terminate() override
    {
        GW::StoC::RemoveCallbacks(&modifier_entry_);
        GW::StoC::RemoveCallbacks(&value_entry_);
        GW::StoC::RemoveCallbacks(&value_target_entry_);
        GW::StoC::RemoveCallbacks(&map_entry_);
        GW::UI::RemoveUIMessageCallback(&overhead_entry_);
        GW::Chat::DeleteCommand(&chat_entry_);
        s_instance = nullptr;
    }

    void __cdecl Update(float) override
    {
        auto party = game_util::PartyAgentIds(true);
        auto core = game_util::PartyAgentIds(false);
        std::scoped_lock lock(mutex_);
        party_ = std::move(party);
        core_ = std::move(core);
        const auto now = Clock::now();
        const auto recent = std::chrono::milliseconds(settings_.recent_ms);
        for (auto& [id, e] : entries_) {
            if (now - e.last_damage > recent) e.recent_damage = 0;
            if (now - e.last_healing > recent) e.recent_healing = 0;
        }
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Loading) {
            ScanCompanions(now);
            UpdatePetDamage(now);
            UpdatePips(now);
            UpdateGuards(now);
            ExpireFoeCasts(now);
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        const auto type = GW::Map::GetInstanceType();
        if (!*visible || type == GW::Constants::InstanceType::Loading) return;
        if (settings_.hide_in_outpost && type == GW::Constants::InstanceType::Outpost) return;
        const auto& layout = party_window::Get();
        if (!layout) return;

        std::scoped_lock lock(mutex_);
        std::set<uint32_t> bar_ids;
        for (const auto& bar : layout->bars) bar_ids.insert(bar.agent_id);
        bar_ids_ = bar_ids;
        std::vector<Stats> stats;
        stats.reserve(layout->bars.size());
        uint64_t max = 0, max_recent = 0, max_heal = 0, max_heal_total = 0;
        for (const auto& bar : layout->bars) {
            stats.push_back(Collect(bar.agent_id, bar_ids));
            const auto& t = stats.back().total;
            max = std::max(max, t.damage + stats.back().extra);
            max_recent = std::max<uint64_t>(max_recent, t.recent_damage);
            max_heal = std::max<uint64_t>(max_heal, t.recent_healing);
            max_heal_total = std::max(max_heal_total, Healing(t));
        }
        // Split each row into damage (top) and healing (bottom) once anyone has healed.
        const bool split = settings_.show_healing_bar && max_heal_total > 0;

        // Widen the meter when a bar's text no longer fits. It only grows (no flicker as numbers change) and
        // returns to the configured width on map change, reset or a settings change.
        const float combat_s = CombatSeconds();
        std::vector<std::vector<TextPart>> texts;
        texts.reserve(stats.size());
        float text_w = 0;
        for (const auto& s : stats) {
            texts.push_back(BarText(s, combat_s));
            text_w = std::max(text_w, TextWidth(texts.back()));
        }
        fit_width_ = std::max(fit_width_, std::ceil(text_w + 8.0f));
        const float width = std::max(settings_.width * sdk::Scale(), fit_width_);
        const float offset = static_cast<float>(std::abs(settings_.user_offset));
        float x;
        if (settings_.overlay_party_window) {
            x = settings_.user_offset < 0 ? layout->area_max.x - offset - width : layout->area_min.x + offset;
        }
        else {
            x = layout->area_min.x - offset - width;
            if (x < 0 || settings_.user_offset < 0) x = layout->area_max.x + offset;
        }

        ImGui::SetNextWindowPos(ImVec2(x, layout->area_min.y));
        ImGui::SetNextWindowSize(ImVec2(width, layout->area_max.y - layout->area_min.y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(4, 4));
        // Click-through unless Ctrl is held (Ctrl+click posts a bar, Ctrl+hover shows details): with "overlay
        // party window" the meter covers GW's health bars, which must stay clickable for targeting.
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        ImGui::Begin("##gwr_damage", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | (ctrl ? 0 : ImGuiWindowFlags_NoInputs));
        ImGui::PopStyleVar(3);
        auto* draw = ImGui::GetWindowDrawList();
        auto frac = [](uint64_t v, uint64_t m) { return m ? static_cast<float>(v) / static_cast<float>(m) : 0.0f; };
        for (size_t i = 0; i < layout->bars.size(); ++i) {
            const auto& bar = layout->bars[i];
            const auto& s = stats[i];
            const auto& e = s.total;
            const ImVec2 a(x, bar.min.y), b(x + width, bar.max.y);
            draw->AddRectFilled(a, b, settings_.color_background);
            if (!entries_.contains(bar.agent_id) && s.companions.empty() && !s.extra) continue;
            if (split) {
                const float mid = std::round((a.y + b.y) / 2);
                const float strip = std::max(1.0f, std::round((mid - a.y) / 3));
                Bar(draw, a, ImVec2(b.x, mid), frac(e.damage + s.extra, max), settings_.color_damage);
                if (e.recent_damage) Bar(draw, ImVec2(a.x, mid - strip), ImVec2(b.x, mid), frac(e.recent_damage, max_recent), settings_.color_recent);
                Bar(draw, ImVec2(a.x, mid), b, frac(Healing(e), max_heal_total), settings_.color_healing_total);
                if (settings_.show_healing && e.recent_healing) Bar(draw, ImVec2(a.x, b.y - strip), b, frac(e.recent_healing, max_heal), settings_.color_healing);
            }
            else {
                Bar(draw, a, b, frac(e.damage + s.extra, max), settings_.color_damage);
                if (e.recent_damage) Bar(draw, ImVec2(a.x, b.y - 6), b, frac(e.recent_damage, max_recent), settings_.color_recent);
                if (settings_.show_healing && e.recent_healing) Bar(draw, a, ImVec2(b.x, a.y + 6), frac(e.recent_healing, max_heal), settings_.color_healing);
            }
            const auto& parts = texts[i];
            if (!parts.empty()) {
                const float tw = TextWidth(parts);
                const float ty = (a.y + b.y - ImGui::GetTextLineHeight()) / 2;
                float tx = settings_.bars_left ? b.x - tw - 3 : a.x + 3;
                const float space = ImGui::CalcTextSize(" ").x;
                for (const auto& p : parts) {
                    draw->AddText(ImVec2(tx + 1, ty + 1), IM_COL32(0, 0, 0, 200), p.text.c_str());
                    draw->AddText(ImVec2(tx, ty), p.color, p.text.c_str());
                    tx += ImGui::CalcTextSize(p.text.c_str()).x + space;
                }
            }
            if (ctrl && ImGui::IsMouseHoveringRect(a, b)) {
                Tooltip(bar.agent_id, s, combat_s);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) post_request_ = bar.agent_id;
            }
        }
        ImGui::End();
        if (post_request_) {
            const uint32_t id = std::exchange(post_request_, 0);
            PostOneLocked(id);
        }
        if (settings_.post_button && DrawPostButton(*layout)) PostPartyLocked();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        ImGui::SeparatorText(TR("Shown values"));
        c |= ImGui::Checkbox(TR("Damage total"), &s.show_damage);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("DPS"), &s.show_dps);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Damage %"), &s.show_percent);
        c |= ui::CheckboxHelp(TR("Healing total"), &s.show_healing_total, TR("Shown as H<value>."));
        ImGui::SameLine();
        c |= ui::CheckboxHelp(TR("Condition removals"), &s.show_condi_removal, TR("Shown as C<count>. Counts successful casts of condition removal skills on a conditioned ally."));
        ImGui::SameLine();
        c |= ui::CheckboxHelp(TR("Hex removals"), &s.show_hex_removal, TR("Shown as X<count>. Counts successful casts of hex removal skills on a hexed ally."));
        c |= ui::CheckboxHelp(TR("Add companions to their owner"), &s.combine_companions,
                              TR("Pets, spirits, minions and summons count for the party member who brought them.\n"
                              "On: the owner's bar shows owner + companions (damage, DPS, healing, removals).\n"
                              "Off: the owner's bar shows only their own damage; companions without their own bar appear as (+N).\n"
                              "Companions with their own party window bar (e.g. pets) always show their own values there."));
        c |= ui::CheckboxHelp(TR("Count degeneration and regeneration"), &s.track_pips,
                              TR("Health degeneration a party member puts on a foe counts as their damage, regeneration on an ally as their healing.\n"
                              "Measured from the target's pips when the skill lands and credited until the effect ends: after its duration\n"
                              "(at the caster's attribute rank), when the same skill overwrites it, when the target dies or when it is removed.\n"
                              "One pip is 2 HP per second."));
        c |= ui::CheckboxHelp(TR("Count prevented damage"), &s.track_prevention,
                              TR("Damage a party member's protection keeps off allies counts for them: skills that add armor, reduce\n"
                              "damage (fixed or in percent), cap it, redirect it or block attacks, e.g. Protective Spirit, Shielding Hands,\n"
                              "Life Barrier, \"There's Nothing to Fear!\", \"They're on Fire!\", \"Watch Yourself!\", Armor of Earth, Aegis,\n"
                              "Guardian, Defensive Anthem, stances, wards, Union, Shelter and Displacement.\n"
                              "GW reports only the damage left after the reduction, so the prevented part is reconstructed: exactly for\n"
                              "fixed reductions, from the armor formula for armor (skill armor stacks up to +25), and from the attacker's\n"
                              "usual hits when a cap limited the hit. A block (\"Block\" over the ally) counts as the attacker's usual hit.\n"
                              "Estimated, not exact."));
        ImGui::SameLine();
        c |= ui::CheckboxHelp(TR("Show as P<value>"), &s.show_prevented, TR("Prevented damage on the bar and in /dmg."));
        ImGui::SameLine();
        c |= ui::CheckboxHelp(TR("Add to healing"), &s.prevented_as_healing, TR("The healing total (H, tooltip, /dmg) includes prevented damage."));
        ImGui::Indent();
        c |= ui::CheckboxHelp(TR("Count interrupts"), &s.track_interrupts,
                              TR("Interrupting a foe's skill or attack counts as prevented damage for the interrupter: the damage that skill\n"
                              "usually does, learned from the foes' completed casts of it (hits on allies up to 1 s after the skill lands).\n"
                              "An interrupted attack counts as the attacker's usual hit. A skill never seen landing yet is credited as soon\n"
                              "as its damage is known. The credit goes to the party member whose skill last landed on the foe (within 1.5 s).\n"
                              "Damage through degeneration is not learned. Estimated, not exact."));
        ImGui::Unindent();
        c |= ui::CheckboxHelp(TR("Split degen/regen when posting"), &s.post_split,
                              TR("Posts show damage as (direct / degen) and healing as (direct / regen),\n"
                              "e.g. 12345 (direct 10000 / degen 2345). Degen is damage through health degeneration\n"
                              "(conditions and degen hexes), regen healing through health regeneration.\n"
                              "The bars next to the party window always show the totals."));
        c |= ui::CheckboxHelp(TR("Post button in the party window"), &s.post_button,
                              TR("A button left of the eye in the party window's title bar posts the team statistics\n"
                              "to party chat, like /dmg."));
        ImGui::SeparatorText(TR("Layout"));
        c |= ImGui::Checkbox(TR("Hide in outposts"), &s.hide_in_outpost);
        c |= ui::CheckboxHelp(TR("On top of the health bars"), &s.overlay_party_window, TR("Off: next to the party window. On: over the health bars."));
        c |= ImGui::DragInt(TR("Offset from party window"), &s.user_offset);
        c |= ImGui::SliderFloat(TR("Width"), &s.width, 40.0f, 300.0f, TR("%.0f px"));
        c |= ImGui::Checkbox(TR("Bars grow to the left"), &s.bars_left);
        c |= ui::CheckboxHelp(TR("Healing bar"), &s.show_healing_bar,
                              TR("Healing total as a green bar: each row shows damage in its upper half and healing in its lower half\n"
                              "(scaled to the party's best healer). Includes prevented damage with \"Add to healing\"."));
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Show recent healing bar"), &s.show_healing);
        c |= ImGui::SliderInt(TR("Recent bar timeout (ms)"), &s.recent_ms, 1000, 10000);
        c |= ui::ColorEdit(TR("Background"), &s.color_background);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Damage"), &s.color_damage);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Recent"), &s.color_recent);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Healing"), &s.color_healing_total);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Recent healing"), &s.color_healing);
        if (ImGui::Button(TR("Reset now"))) Reset();
        ImGui::TextDisabled(TR("/dmg or the post button in the party window posts the party ranking, /dmg me yours,\n/dmg reset clears it. "
                            "Ctrl+hover a bar shows details, Ctrl+click posts that member."));
        if (c) {
            fit_width_ = 0;
            RequestSave();
        }
    }

private:
    static inline Damage* s_instance = nullptr;

    static void Bar(ImDrawList* d, ImVec2 a, ImVec2 b, float fraction, ImU32 color)
    {
        const float w = (b.x - a.x) * std::clamp(fraction, 0.0f, 1.0f);
        if (w <= 0) return;
        if (s_instance && s_instance->settings_.bars_left) d->AddRectFilled(ImVec2(b.x - w, a.y), b, color);
        else d->AddRectFilled(a, ImVec2(a.x + w, b.y), color);
    }

    // Round button left of the eye in the party window's title bar. Returns true when clicked.
    static bool DrawPostButton(const party_window::Layout& layout)
    {
        const float title_h = layout.area_min.y - layout.frame_min.y;
        if (title_h < 12.0f) return false;
        ImVec2 a, b;
        if (layout.header_button_min) {
            const ImVec2 eye_min = *layout.header_button_min;
            const float size = layout.header_button_max.y - eye_min.y;
            const float gap = std::max(3.0f, std::round(size * 0.2f));
            a = ImVec2(eye_min.x - gap - size, eye_min.y);
            b = ImVec2(eye_min.x - gap, layout.header_button_max.y);
        }
        else {
            // Eye not found: where it sits on a default party window, relative to the title bar height.
            const float size = std::round(title_h * 0.7f);
            const ImVec2 c(std::round(layout.frame_max.x - title_h * 3.35f), std::round(layout.frame_min.y + title_h * 0.6f));
            a = ImVec2(c.x - size / 2, c.y - size / 2);
            b = ImVec2(a.x + size, a.y + size);
        }
        const ImVec2 size(b.x - a.x, b.y - a.y);
        ImGui::SetNextWindowPos(a);
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(4, 4));
        ImGui::Begin("##gwr_damage_post", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::PopStyleVar(3);
        const bool clicked = ImGui::InvisibleButton("##post", size);
        const bool hovered = ImGui::IsItemHovered();
        auto* d = ImGui::GetWindowDrawList();
        const ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
        const float r = std::min(size.x, size.y) / 2;
        // Gold ring like the game's own title bar buttons.
        const ImU32 gold = hovered ? IM_COL32(255, 225, 130, 255) : IM_COL32(205, 170, 75, 255);
        d->AddCircleFilled(c, r, IM_COL32(25, 20, 12, hovered ? 235 : 190));
        d->AddCircle(c, r - 1.0f, gold, 0, 1.5f);
        ui::DrawIcon(d, "chat", c, r * 1.1f, gold);
        if (hovered) ImGui::SetTooltip(TR("Post team statistics to party chat (/dmg)"));
        ImGui::End();
        return clicked;
    }

    static std::string Short(uint64_t v)
    {
        if (v >= 10'000) return std::format("{:.1f}k", v / 1000.0);
        return std::to_string(v);
    }

    static const GW::AgentLiving* Living(uint32_t id)
    {
        const auto* a = GW::Agents::GetAgentByID(id);
        return a ? a->GetAsAgentLiving() : nullptr;
    }

    // --- companions ---------------------------------------------------------------------------

    // Party members, companions, and anything with its own party window bar (pets whose owner GW does not report).
    bool Tracked(uint32_t id) const
    {
        return std::ranges::find(party_, id) != party_.end() || owner_.contains(id) || bar_ids_.contains(id);
    }

    // A pet, spirit or minion that dealt damage without an owner yet (it was there before the scan, or its spawn was missed):
    // the owner is taken to be the nearest party member.
    bool AdoptCompanion(const GW::AgentLiving& l)
    {
        using A = GW::Constants::Allegiance;
        if (l.allegiance != A::Spirit_Pet && l.allegiance != A::Minion) return false;
        uint32_t best = 0;
        float best_dist = 1e30f;
        for (const auto id : core_) {
            const auto* o = Living(id);
            if (!o) continue;
            const float d = std::hypot(o->pos.x - l.pos.x, o->pos.y - l.pos.y);
            if (d < best_dist) {
                best = id;
                best_dist = d;
            }
        }
        if (!best) return false;
        owner_[l.agent_id] = best;
        seen_.insert(l.agent_id);
        return true;
    }

    void ScanCompanions(Clock::time_point now)
    {
        if (const auto* world = GW::GetWorldContext(); world && world->pets.valid()) {
            for (const auto& pet : world->pets) {
                if (pet.agent_id && std::ranges::find(core_, pet.owner_agent_id) != core_.end()) owner_[pet.agent_id] = pet.owner_agent_id;
            }
        }
        const auto* agents = GW::Agents::GetAgentArray();
        if (!agents) return;
        std::set<uint32_t> present;
        for (const GW::Agent* a : *agents) {
            const auto* l = a ? a->GetAsAgentLiving() : nullptr;
            if (!l || l->IsPlayer()) continue;
            using A = GW::Constants::Allegiance;
            const bool other = std::ranges::find(party_, l->agent_id) != party_.end() && std::ranges::find(core_, l->agent_id) == core_.end();
            if (l->allegiance != A::Spirit_Pet && l->allegiance != A::Minion && !other) continue;
            present.insert(l->agent_id);
            if (!seen_.insert(l->agent_id).second || initial_scan_) continue;
            if (owner_.contains(l->agent_id)) continue;
            // New companion: credit the party member who just used a skill next to it.
            uint32_t best = 0;
            Clock::time_point best_time{};
            for (const auto id : core_) {
                const auto it = last_cast_.find(id);
                if (it == last_cast_.end() || now - it->second > kSpawnWindow || it->second <= best_time) continue;
                const auto* o = Living(id);
                if (!o || std::hypot(o->pos.x - l->pos.x, o->pos.y - l->pos.y) > kSpawnRange) continue;
                best = id;
                best_time = it->second;
            }
            if (!best) continue;
            owner_[l->agent_id] = best;
            // A protective spirit: Union, Shelter or Displacement, if that is what its owner just cast (or is finishing).
            if (l->allegiance == A::Spirit_Pet) {
                uint32_t skill = 0;
                if (const auto ls = last_skill_.find(best); ls != last_skill_.end() && now - ls->second.second <= kSpawnWindow) skill = ls->second.first;
                if (!FindSpiritGuard(skill)) {
                    if (const auto c = casting_.find(best); c != casting_.end()) skill = c->second.first;
                }
                if (const auto* spec = FindSpiritGuard(skill)) spirit_guards_[l->agent_id] = {best, spec};
            }
        }
        initial_scan_ = false;
        // Companions that vanished (died and decayed): keep their numbers with the owner, free the id for reuse.
        for (auto it = seen_.begin(); it != seen_.end();) {
            if (present.contains(*it)) {
                ++it;
                continue;
            }
            if (const auto o = owner_.find(*it); o != owner_.end()) {
                if (const auto e = entries_.find(*it); e != entries_.end()) {
                    retired_[o->second].Add(e->second);
                    entries_.erase(e);
                }
                owner_.erase(o);
            }
            it = seen_.erase(it);
        }
    }

    Stats Collect(uint32_t agent_id, const std::set<uint32_t>& bar_ids) const
    {
        Stats s;
        if (const auto it = entries_.find(agent_id); it != entries_.end()) s.total = it->second;
        auto add = [&](const Entry& e, bool own_bar) {
            if (settings_.combine_companions) {
                s.total.Add(e);
                return;
            }
            if (own_bar) return;
            s.extra += e.damage;
            s.total.healing += e.healing;
            s.total.regen += e.regen;
            s.total.AddPips(e);
            s.total.AddPrevented(e);
            s.total.condi_removed += e.condi_removed;
            s.total.hex_removed += e.hex_removed;
        };
        for (const auto& [id, owner] : owner_) {
            if (owner != agent_id) continue;
            const auto it = entries_.find(id);
            if (it == entries_.end()) continue;
            s.companions.emplace_back(id, it->second);
            add(it->second, bar_ids.contains(id));
        }
        if (const auto it = retired_.find(agent_id); it != retired_.end()) {
            s.companions.emplace_back(0, it->second);
            add(it->second, false);
        }
        return s;
    }

    // --- text -----------------------------------------------------------------------------------

    // One value on a bar, drawn in its category's color: damage red, healing green, prevented damage blue,
    // condition/hex removals yellow.
    struct TextPart {
        std::string text;
        ImU32 color;
    };
    static constexpr ImU32 kTextDamage = IM_COL32(255, 105, 105, 255);
    static constexpr ImU32 kTextHealing = IM_COL32(115, 235, 115, 255);
    static constexpr ImU32 kTextPrevented = IM_COL32(110, 170, 255, 255);
    static constexpr ImU32 kTextRemoval = IM_COL32(255, 220, 80, 255);

    std::vector<TextPart> BarText(const Stats& s, float combat_s) const
    {
        const auto& e = s.total;
        std::vector<TextPart> t;
        if (settings_.show_damage) t.push_back({s.extra ? std::format("{}(+{})", Short(e.damage), Short(s.extra)) : Short(e.damage), kTextDamage});
        if (settings_.show_dps && combat_s > 0) t.push_back({std::format("{:.0f}/s", e.damage / combat_s), kTextDamage});
        if (settings_.show_percent && total_) t.push_back({std::format("{:.0f}%", 100.0 * e.damage / total_), kTextDamage});
        if (settings_.show_healing_total && Healing(e)) t.push_back({"H" + Short(Healing(e)), kTextHealing});
        if (settings_.show_prevented && Prevented(e)) t.push_back({"P" + Short(Prevented(e)), kTextPrevented});
        if (settings_.show_condi_removal && e.condi_removed) t.push_back({std::format("C{}", e.condi_removed), kTextRemoval});
        if (settings_.show_hex_removal && e.hex_removed) t.push_back({std::format("X{}", e.hex_removed), kTextRemoval});
        return t;
    }

    static float TextWidth(const std::vector<TextPart>& parts)
    {
        if (parts.empty()) return 0;
        float w = ImGui::CalcTextSize(" ").x * static_cast<float>(parts.size() - 1);
        for (const auto& p : parts) w += ImGui::CalcTextSize(p.text.c_str()).x;
        return w;
    }

    static uint64_t Prevented(const Entry& e) { return static_cast<uint64_t>(std::llround(e.prevented)); }

    // Healing as shown: with "add to healing", prevented damage counts too.
    uint64_t Healing(const Entry& e) const { return e.healing + (settings_.prevented_as_healing ? Prevented(e) : 0); }

    static std::string NameOf(uint32_t id)
    {
        if (!id) return "Departed companions";
        const auto& n = game_text::AgentName(id);
        return n.empty() ? std::to_string(id) : n;
    }

    // Skills behind a degeneration/regeneration total, biggest first, with their share of it.
    static void PipBreakdown(const char* title, uint64_t total, const std::map<uint32_t, uint64_t>& by)
    {
        if (!total || by.empty()) return;
        std::vector<std::pair<uint32_t, uint64_t>> list(by.begin(), by.end());
        std::ranges::sort(list, [](const auto& a, const auto& b) { return a.second > b.second; });
        ImGui::TextUnformatted(title);
        for (const auto& [skill, v] : list) {
            const auto& name = game_text::SkillName(skill);
            ImGui::Text("   %s: %llu (%.0f%%)", name.empty() ? std::to_string(skill).c_str() : name.c_str(), static_cast<unsigned long long>(v),
                        100.0 * static_cast<double>(v) / static_cast<double>(total));
        }
    }

    void Tooltip(uint32_t agent_id, const Stats& s, float combat_s) const
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(NameOf(agent_id).c_str());
        ImGui::Separator();
        const auto& e = s.total;
        const float dps = combat_s > 0 ? e.damage / combat_s : 0.0f;
        ImGui::Text(TR("Damage: %llu (%.0f/s)%s"), static_cast<unsigned long long>(e.damage), dps, settings_.combine_companions && !s.companions.empty() ? TR(" incl. companions") : "");
        if (s.extra) ImGui::Text(TR("Companion damage: %llu (%.0f/s)"), static_cast<unsigned long long>(s.extra), combat_s > 0 ? s.extra / combat_s : 0.0f);
        ImGui::Text(TR("Healing: %llu%s"), static_cast<unsigned long long>(Healing(e)), settings_.prevented_as_healing && Prevented(e) ? TR(" incl. prevented") : "");
        if (e.degen || e.regen) {
            ImGui::Text(TR("Through degeneration: %llu dmg   regeneration: %llu heal"), static_cast<unsigned long long>(e.degen), static_cast<unsigned long long>(e.regen));
            if (e.degen && combat_s > 0) ImGui::Text(TR("Condition/degen DPS: %.0f/s"), e.degen / combat_s);
            PipBreakdown(TR("Degeneration by skill:"), e.degen, e.degen_by);
            PipBreakdown(TR("Regeneration by skill:"), e.regen, e.regen_by);
        }
        if (Prevented(e)) {
            ImGui::Text(TR("Prevented damage (estimated): %llu"), static_cast<unsigned long long>(Prevented(e)));
            std::vector<std::pair<uint32_t, double>> by(e.prevented_by.begin(), e.prevented_by.end());
            std::ranges::sort(by, [](const auto& a, const auto& b) { return a.second > b.second; });
            for (const auto& [skill, v] : by) {
                if (v < 0.5) continue;
                const auto& name = game_text::SkillName(skill);
                ImGui::Text("   %s: %lld", name.empty() ? std::to_string(skill).c_str() : name.c_str(), std::llround(v));
            }
        }
        ImGui::Text(TR("Condition removals: %u   Hex removals: %u"), e.condi_removed, e.hex_removed);
        if (e.interrupts) ImGui::Text(TR("Interrupts: %u"), e.interrupts);
        ImGui::Text(TR("Combat time: %.0f s"), combat_s);
        if (!s.companions.empty()) {
            ImGui::Separator();
            for (const auto& [id, c] : s.companions) {
                ImGui::Text(TR("%s: %llu dmg, %llu heal"), NameOf(id).c_str(), static_cast<unsigned long long>(c.damage), static_cast<unsigned long long>(c.healing));
            }
        }
        ImGui::EndTooltip();
    }

    // --- packets --------------------------------------------------------------------------------

    void OnModifier(const GW::Packet::StoC::GenericModifier& p)
    {
        if (p.type != V::damage && p.type != V::critical && p.type != V::armorignoring) return;
        if (p.value == 0) return;
        const bool heal = p.value > 0;
        const auto* cause = Living(p.cause_id);
        if (!cause) return;
        if (cause->allegiance == GW::Constants::Allegiance::Enemy) {
            if (const auto* target = heal ? nullptr : Living(p.target_id)) {
                std::scoped_lock lock(mutex_);
                LearnFoeDamage(p.cause_id, *target, std::fabs(p.value));
                OnAllyHit(p, *target);
            }
            return;
        }
        const auto* target = Living(p.target_id);
        if (!target) return;
        const auto al = target->allegiance;
        const bool friendly = al == GW::Constants::Allegiance::Ally_NonAttackable || al == GW::Constants::Allegiance::Spirit_Pet ||
                              al == GW::Constants::Allegiance::Minion;
        if (!heal && (target->login_number != 0 || friendly)) return;
        if (heal && !friendly) return;

        std::scoped_lock lock(mutex_);
        const float magnitude = std::min(heal ? 1.0f - target->hp : target->hp, std::fabs(p.value));
        const long amount = std::lround(magnitude * MaxHp(*target));
        const auto now = Clock::now();
        if (!heal) {
            // Explains this much of the foe's health loss, so the pet fallback does not count it again.
            if (const auto w = pet_watch_.find(p.target_id); w != pet_watch_.end()) {
                w->second.explained += std::fabs(p.value) * MaxHp(*target);
                w->second.explained_at = now;
            }
            if (pets_.contains(p.cause_id)) pet_packets_.insert(p.cause_id);
        }
        if (!Tracked(p.cause_id) && !AdoptCompanion(*cause)) return;

        auto& e = Touch(p.cause_id, cause);
        const auto value = static_cast<uint32_t>(std::max(0L, amount));
        if (heal) CreditHealing(e, value, now);
        else CreditDamage(e, value, now);
    }

    // Max health of an agent: exact for the own character, else the last seen value for its kind or an estimate from its level.
    float MaxHp(const GW::AgentLiving& t)
    {
        auto& hp_map = GW::PartyMgr::GetIsPartyInHardMode() ? hp_hm_ : hp_nm_;
        if (t.max_hp > 0 && t.max_hp < 100000) {
            hp_map[t.player_number] = t.max_hp;
            return static_cast<float>(t.max_hp);
        }
        if (const auto it = hp_map.find(t.player_number); it != hp_map.end()) return static_cast<float>(it->second);
        return static_cast<float>(t.level * 20 + 100);
    }

    void CreditHealing(Entry& e, uint32_t value, Clock::time_point now)
    {
        e.healing += value;
        e.recent_healing += value;
        e.last_healing = now;
    }

    void CreditDamage(Entry& e, uint32_t value, Clock::time_point now)
    {
        e.damage += value;
        e.recent_damage += value;
        e.last_damage = now;
        total_ += value;
        if (!fight_start_) {
            fight_start_ = now;
        }
        else if (now - last_hit_ > std::chrono::seconds(5)) {
            combat_ += last_hit_ - *fight_start_;
            fight_start_ = now;
        }
        last_hit_ = now;
    }

    // --- degeneration / regeneration --------------------------------------------------------------

    // Net health regeneration of an agent in fractions of max health per second (negative: degeneration).
    static float PipRate(const GW::AgentLiving& v, float max_hp)
    {
        // hp_pips holds that fraction; values beyond any real fraction would be whole pips (2 HP/s each).
        return std::fabs(v.hp_pips) > 1.0f ? v.hp_pips * 2.0f / max_hp : v.hp_pips;
    }

    // The caster's rank in the skill's attribute, when known.
    static std::optional<float> KnownRank(uint32_t caster, const GW::Skill& data)
    {
        const auto attribute = static_cast<size_t>(data.attribute);
        if (const auto* attrs = GW::PartyMgr::GetAgentAttributes(caster); attrs && attribute < 54) return static_cast<float>(attrs[attribute].level);
        return std::nullopt;
    }

    // When an effect of `data` cast now by `caster` runs out (never for maintained enchantments).
    static Clock::time_point EffectEnd(uint32_t caster, const GW::Skill& data, Clock::time_point now)
    {
        if (data.duration0 == kMaintained) return Clock::time_point::max();
        const float rank = KnownRank(caster, data).value_or(kUnknownRank);
        const float d0 = static_cast<float>(data.duration0), d15 = static_cast<float>(data.duration15);
        const float seconds = std::max(0.0f, d0 + (d15 - d0) * rank / 15.0f);
        return now + std::chrono::milliseconds(std::lround(seconds * 1000.0f)) + kPipSlack;
    }

    // A skill of `caster` landed on `victim` (instant skill, or a cast that finished).
    void Land(uint32_t caster, uint32_t skill, uint32_t victim, Clock::time_point now)
    {
        last_skill_[caster] = {skill, now};
        if (Tracked(caster) && victim != caster) {
            if (const auto* v = Living(victim); v && v->allegiance == GW::Constants::Allegiance::Enemy) last_hit_on_[victim] = {caster, skill, now};
        }
        if (const auto* c = Living(caster); c && c->allegiance == GW::Constants::Allegiance::Enemy) {
            CloseFoeCast(caster);
            foe_cast_[caster] = {skill, now, 0.0};
        }
        LandPips(caster, skill, victim, now);
        LandGuard(caster, skill, victim, now);
    }

    // A skill of `caster` landed on `victim`: if it has a duration, start measuring what it does to the victim's pips.
    void LandPips(uint32_t caster, uint32_t skill, uint32_t victim, Clock::time_point now)
    {
        if (!settings_.track_pips || !skill || !Tracked(caster)) return;
        const auto* data = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(skill));
        if (!data || (data->duration0 == 0 && data->duration15 == 0)) return;
        const auto* v = Living(victim);
        if (!v || v->GetIsDead()) return;
        using A = GW::Constants::Allegiance;
        const bool regen = victim == caster || v->allegiance == A::Ally_NonAttackable || v->allegiance == A::Spirit_Pet || v->allegiance == A::Minion;
        if (!regen && (v->allegiance != A::Enemy || v->login_number != 0)) return;

        const auto end = EffectEnd(caster, *data, now);

        auto& target = pip_targets_[victim];
        if (target.effects.empty()) target.regen = regen;
        if (target.regen != regen) return;
        // The same skill again replaces the running one: that one stops here (credited so far), the new one
        // takes over its pips plus whatever more it brings.
        float inherited = 0;
        std::erase_if(target.effects, [&](const PipEffect& e) {
            if (e.skill != skill) return false;
            inherited = e.rate;
            return true;
        });
        PipEffect e;
        e.caster = caster;
        e.skill = skill;
        e.rate = e.inherited = inherited;
        e.baseline = PipRate(*v, MaxHp(*v));
        e.settle_until = now + kPipSettle;
        e.end = end;
        target.effects.push_back(e);
    }

    void UpdatePips(Clock::time_point now)
    {
        const float dt = last_pip_update_ == Clock::time_point{} ? 0.0f : std::min(0.5f, std::chrono::duration<float>(now - last_pip_update_).count());
        last_pip_update_ = now;
        if (!settings_.track_pips) {
            pip_targets_.clear();
            return;
        }
        for (auto it = pip_targets_.begin(); it != pip_targets_.end();) {
            const auto* v = Living(it->first);
            if (!v || v->GetIsDead() || v->hp <= 0.0f) it->second.effects.clear();
            else UpdatePipTarget(*v, it->second, now, dt);
            it = it->second.effects.empty() ? pip_targets_.erase(it) : std::next(it);
        }
    }

    void UpdatePipTarget(const GW::AgentLiving& v, PipTarget& target, Clock::time_point now, float dt)
    {
        const float max_hp = MaxHp(v);
        const float pip = 2.0f / max_hp; // one pip in fractions of max health per second
        const float rate = PipRate(v, max_hp);
        const float actual = std::max(0.0f, target.regen ? rate : -rate);
        auto& effects = target.effects;
        std::erase_if(effects, [&](PipEffect& e) {
            if (!Tracked(e.caster) || now >= e.end) return true;
            if (now < e.settle_until) {
                e.rate = std::max(e.rate, e.inherited + (target.regen ? rate - e.baseline : e.baseline - rate));
                return false;
            }
            return e.rate < pip / 2; // the skill changed nothing on the pips
        });

        float attributed = 0;
        for (const auto& e : effects) attributed += e.rate;
        // The target shows less than is attributed: an effect was removed. Drop the one matching the gap.
        if (const float excess = attributed - actual; excess > pip / 2) {
            auto best = effects.end();
            float best_diff = pip / 2;
            for (auto e = effects.begin(); e != effects.end(); ++e) {
                if (now < e->settle_until) continue;
                if (const float diff = std::fabs(e->rate - excess); diff <= best_diff) {
                    best = e;
                    best_diff = diff;
                }
            }
            if (best != effects.end()) {
                attributed -= best->rate;
                effects.erase(best);
            }
        }

        if (dt <= 0.0f || attributed <= 0.0f || (target.regen && v.hp >= 0.999f)) return;
        // Never credit more than the target actually loses (or gains), e.g. when its own regeneration offsets the degen.
        const float scale = std::min(1.0f, actual / attributed);
        for (auto& e : effects) {
            e.carry += e.rate * scale * dt * max_hp;
            const auto whole = static_cast<uint32_t>(e.carry);
            if (!whole) continue;
            e.carry -= static_cast<float>(whole);
            auto& entry = Touch(e.caster, Living(e.caster));
            if (target.regen) {
                entry.regen += whole;
                entry.regen_by[e.skill] += whole;
                CreditHealing(entry, whole, now);
            }
            else {
                entry.degen += whole;
                entry.degen_by[e.skill] += whole;
                CreditDamage(entry, whole, now);
            }
        }
    }

    // --- prevented damage --------------------------------------------------------------------------

    static float Distance(const GW::AgentLiving& a, const GW::AgentLiving& b) { return std::hypot(a.pos.x - b.pos.x, a.pos.y - b.pos.y); }

    bool InParty(uint32_t id) const { return std::ranges::find(party_, id) != party_.end(); }

    // The player's rank in a skill's title track (Sunspear for "There's Nothing to Fear!"): heroes use the player's ranks.
    static float TitleRank(uint32_t caster, const GW::Skill& data)
    {
        const auto* c = Living(caster);
        if (!c || (c->login_number != 0 && caster != GW::Agents::GetControlledCharacterId())) return 0; // other players: unknown
        const auto* title = GW::PlayerMgr::GetTitleTrack(static_cast<GW::Constants::TitleID>(data.title));
        const auto* world = GW::GetWorldContext();
        if (!title || !world || title->current_title_tier_index >= world->title_tiers.size()) return 0;
        return std::min(static_cast<float>(world->title_tiers[title->current_title_tier_index].tier_number), kTitleMax);
    }

    // Strength of a protection cast by `caster`.
    static float GuardValue(const GuardSpec& spec, uint32_t caster, const GW::Skill& data)
    {
        if (spec.flags & kStrengthFlat) {
            const auto* attrs = GW::PartyMgr::GetAgentAttributes(caster);
            const auto strength = static_cast<size_t>(GW::Constants::Attribute::Strength);
            return attrs ? std::min(15.0f, 2.0f * static_cast<float>(attrs[strength].level)) : 0.0f;
        }
        if (spec.flags & kTitleRank) return spec.v0 + (spec.v15 - spec.v0) * TitleRank(caster, data) / kTitleMax;
        const float rank = KnownRank(caster, data).value_or(kUnknownValueRank);
        return spec.v0 + (spec.v15 - spec.v0) * rank / 15.0f;
    }

    // A tracked caster's protection skill landed: put it on the ally (or, for a shout, the party in earshot).
    void LandGuard(uint32_t caster, uint32_t skill, uint32_t victim, Clock::time_point now)
    {
        if (!settings_.track_prevention || !Tracked(caster)) return;
        ForEachGuard(skill, [&](const GuardSpec& spec) { LandGuard(spec, caster, victim, now); });
    }

    void LandGuard(const GuardSpec& spec, uint32_t caster, uint32_t victim, Clock::time_point now)
    {
        const auto f = spec.flags;
        if (f & kSpiritArea) return; // spirits: ScanCompanions picks them up when they appear
        const auto* data = GW::SkillbarMgr::GetSkillConstantData(spec.skill);
        if (!data) return;
        Guard g;
        g.caster = caster;
        g.spec = &spec;
        g.value = GuardValue(spec, caster, *data);
        g.start = now;
        g.end = EffectEnd(caster, *data, now);
        if (f & kWard) {
            if (const auto* c = Living(caster)) wards_.push_back({caster, &spec, g.value, c->pos.x, c->pos.y, g.end});
            return;
        }
        // One instance per target: a recast (by anyone) replaces the running one.
        auto put = [&](uint32_t target) {
            if (!InParty(target)) return;
            auto& list = guards_[target];
            std::erase_if(list, [&](const Guard& o) { return o.spec == &spec; });
            list.push_back(g);
        };
        if (f & kPartyShout) {
            const auto* c = Living(caster);
            if (!c) return;
            for (const auto id : party_) {
                if ((f & kNotSelf) && id == caster) continue;
                const auto* t = Living(id);
                if (t && t->GetIsAlive() && Distance(*c, *t) <= GW::Constants::Range::Earshot) put(id);
            }
            return;
        }
        if (f & kOnSelf) {
            put(caster);
            return;
        }
        if ((f & kNotSelf) && victim == caster) return;
        put(victim);
        if ((f & kAndCaster) && victim != caster) put(caster);
    }

    // Whether a protection is still on its target.
    bool StillActive(const Guard& g, const GW::AgentLiving& t, Clock::time_point now) const
    {
        if (now >= g.end || !Tracked(g.caster)) return false;
        if (now - g.start < kGuardSettle) return true;
        const auto f = g.spec->flags;
        // Protector's Defense sits on the caster, everything else on the protected ally.
        const GW::AgentLiving* holder = (f & kNearCaster) ? Living(g.caster) : &t;
        if (!holder || !holder->GetIsAlive()) return false;
        if ((f & kEnchantment) && !holder->GetIsEnchanted()) return false;
        if ((f & kWeaponSpell) && !holder->GetIsWeaponSpelled()) return false;
        if (f & kNoEffectCheck) return true;
        // Own character and heroes: their effect list says exactly whether it is still there.
        if (const auto* effects = GW::Effects::GetAgentEffects(holder->agent_id); effects && effects->valid()) {
            return std::ranges::any_of(*effects, [&](const GW::Effect& e) { return e.skill_id == g.spec->skill; });
        }
        return true;
    }

    void UpdateGuards(Clock::time_point now)
    {
        if (!settings_.track_prevention) {
            guards_.clear();
            spirit_guards_.clear();
            wards_.clear();
            overhead_.clear();
            return;
        }
        for (auto it = guards_.begin(); it != guards_.end();) {
            const auto* t = Living(it->first);
            if (!t || !t->GetIsAlive()) it->second.clear();
            else std::erase_if(it->second, [&](const Guard& g) { return !StillActive(g, *t, now); });
            it = it->second.empty() ? guards_.erase(it) : std::next(it);
        }
        std::erase_if(spirit_guards_, [&](const auto& kv) {
            const auto* s = Living(kv.first);
            return !s || !s->GetIsAlive() || !Tracked(kv.second.owner);
        });
        std::erase_if(wards_, [&](const WardGuard& w) { return now >= w.end || !Tracked(w.caster); });
        UpdateOverhead(now);
    }

    // What kind of hit `foe` just dealt: its spell, or an attack with its weapon.
    HitInfo ClassifyHit(uint32_t foe, bool armor_ignoring, Clock::time_point now) const
    {
        HitInfo h;
        h.foe = Living(foe);
        h.armor_ignoring = armor_ignoring;
        if (const auto it = foe_cast_.find(foe); it != foe_cast_.end() && now - it->second.at <= kFoeCastWindow) {
            const auto* data = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(it->second.skill));
            h.spell = !data || data->type != GW::Constants::SkillType::Attack;
        }
        if (h.foe) {
            const auto w = h.foe->weapon_type;
            h.caster_weapon = w == 10 || w == 12 || w == 14;
            h.ranged = h.caster_weapon || w == 1 || w == 6;
        }
        return h;
    }

    // A foe with a condition whose Health drops at least as fast as Burning alone makes it: most likely burning.
    bool LikelyBurning(const GW::AgentLiving& foe)
    {
        if (!foe.GetIsConditioned()) return false;
        const float max_hp = MaxHp(foe);
        return PipRate(foe, max_hp) * max_hp / 2.0f <= -kBurningPips + 0.5f;
    }

    // Whether a protection works against this hit on `target`.
    bool Applies(const GuardSpec& spec, uint32_t caster, const GW::AgentLiving& target, const HitInfo& hit)
    {
        const auto f = spec.flags;
        const bool attack = !hit.armor_ignoring && !hit.spell;
        if (hit.armor_ignoring && (spec.kind == P::Kind::Armor || (f & (kPhysical | kElemental | kProjectile)))) return false;
        if ((f & kAttacksOnly) && !attack) return false;
        if ((f & kSpellsOnly) && !hit.spell) return false;
        if ((f & kPhysical) && (!attack || hit.caster_weapon)) return false;
        if ((f & kElemental) && !(hit.spell || hit.caster_weapon)) return false;
        if ((f & kProjectile) && !(attack && hit.ranged)) return false;
        if ((f & kStill) && target.GetIsMoving()) return false;
        if ((f & kAfflicted) && !(target.effects & (kCondiMask | kHexMask))) return false;
        if ((f & kConditioned) && !(target.effects & kCondiMask)) return false;
        if (f & (kFromBurning | kFromConditioned | kFromWeaker)) {
            if (!hit.foe) return false;
            if ((f & kFromBurning) && !LikelyBurning(*hit.foe)) return false;
            if ((f & kFromConditioned) && !hit.foe->GetIsConditioned()) return false;
            if ((f & kFromWeaker) && hit.foe->hp * MaxHp(*hit.foe) >= target.hp * MaxHp(target)) return false;
        }
        if (f & kNearCaster) {
            const auto* c = Living(caster);
            if (!c || Distance(*c, target) > GW::Constants::Range::Adjacent) return false;
        }
        return true;
    }

    // The protections of tracked casters that work against this hit on a party member. Blocks are listed only
    // with `blocks` (they never shape a hit that came through), everything else only without.
    std::vector<Source> Sources(uint32_t target_id, const GW::AgentLiving& target, const HitInfo& hit, bool blocks, Clock::time_point now)
    {
        std::vector<Source> out;
        auto wanted = [&](const GuardSpec& spec) { return (spec.kind == P::Kind::Block) == blocks; };
        if (const auto guards = guards_.find(target_id); guards != guards_.end()) {
            auto& list = guards->second;
            std::erase_if(list, [&](const Guard& g) {
                if (!(g.spec->flags & kCasterAbove50)) return false;
                const auto* c = Living(g.caster);
                return !c || c->hp < 0.5f;
            });
            for (auto& g : list) {
                if (now >= g.end || !wanted(*g.spec) || !Applies(*g.spec, g.caster, target, hit)) continue;
                const float value = (g.spec->flags & kStacking) ? g.value * static_cast<float>(g.hits + 1) : g.value;
                out.push_back({{g.spec->kind, value}, g.caster, static_cast<uint32_t>(g.spec->skill), &g});
            }
        }
        for (const auto& [spirit, sg] : spirit_guards_) {
            if (!wanted(*sg.spec) || !Applies(*sg.spec, sg.owner, target, hit)) continue;
            const auto* s = Living(spirit);
            if (!s || !s->GetIsAlive() || Distance(*s, target) > GW::Constants::Range::Spirit) continue;
            out.push_back({{sg.spec->kind, sg.spec->v0}, sg.owner, static_cast<uint32_t>(sg.spec->skill), nullptr});
        }
        for (const auto& w : wards_) {
            if (now >= w.end || !wanted(*w.spec) || !Applies(*w.spec, w.caster, target, hit)) continue;
            if (std::hypot(target.pos.x - w.x, target.pos.y - w.y) > GW::Constants::Range::Area) continue;
            out.push_back({{w.spec->kind, w.value}, w.caster, static_cast<uint32_t>(w.spec->skill), nullptr});
        }
        return out;
    }

    void CreditPrevented(uint32_t caster, uint32_t skill, double amount)
    {
        if (amount <= 0) return;
        auto& e = Touch(caster, Living(caster));
        e.prevented += amount;
        e.prevented_by[skill] += amount;
    }

    // Count a hit (or block) on the guards that took part; those with a hit limit may end.
    void CountHits(uint32_t target_id, const std::vector<Source>& sources)
    {
        const auto guards = guards_.find(target_id);
        if (guards == guards_.end()) return;
        for (const auto& s : sources) {
            if (s.guard) ++s.guard->hits;
        }
        std::erase_if(guards->second, [](const Guard& g) { return g.spec->max_hits && g.hits >= g.spec->max_hits; });
    }

    // A foe hit a party member: credit what the protections on them kept off.
    void OnAllyHit(const GW::Packet::StoC::GenericModifier& p, const GW::AgentLiving& target)
    {
        if (!settings_.track_prevention || !InParty(p.target_id) || !target.GetIsAlive()) return;
        const auto now = Clock::now();
        const bool armor_ignoring = p.type == V::armorignoring;
        const auto hit = ClassifyHit(p.cause_id, armor_ignoring, now);
        const auto sources = Sources(p.target_id, target, hit, false, now);
        std::vector<P::Layer> layers;
        layers.reserve(sources.size());
        for (const auto& s : sources) layers.push_back(s.layer);

        const float max_hp = MaxHp(target);
        const float observed = std::fabs(p.value) * max_hp;
        // The attacker's usual damage, kept apart for armor-ignoring hits: stands in for hits a cap hid or a block stopped.
        const uint64_t key = (static_cast<uint64_t>(p.cause_id) << 1) | (armor_ignoring ? 1 : 0);
        std::optional<float> estimate;
        if (const auto it = raw_estimate_.find(key); it != raw_estimate_.end()) estimate = it->second;
        const auto r = P::Unmitigate(observed, max_hp, !armor_ignoring, layers, estimate);
        if (!r.capped) {
            auto& e = raw_estimate_[key];
            e = e > 0 ? e * 0.7f + r.raw * 0.3f : r.raw;
            // Attacks alone, for blocks: what an attack of this foe would have done.
            if (!armor_ignoring && !hit.spell) {
                auto& a = attack_estimate_[p.cause_id];
                a = a > 0 ? a * 0.7f + r.raw * 0.3f : r.raw;
            }
        }
        for (size_t i = 0; i < sources.size(); ++i) CreditPrevented(sources[i].caster, sources[i].skill, r.prevented[i]);
        CountHits(p.target_id, sources);
    }

    // --- blocks ------------------------------------------------------------------------------------

    // GW floats a text over an agent ("Block", "Miss", ...). Only the encoded string comes along: it is decoded
    // (in English, whatever the game language) in UpdateOverhead and checked there.
    void OnOverheadText(const void* wparam)
    {
        const auto* packet = static_cast<const GW::UI::UIPacket::kAgentOverheadNumber*>(wparam);
        if (!packet || !packet->encoded_str || !*packet->encoded_str) return;
        std::scoped_lock lock(mutex_);
        if (!settings_.track_prevention || !InParty(packet->agent_id)) return;
        overhead_.push_back({packet->agent_id, packet->encoded_str, Clock::now()});
    }

    void UpdateOverhead(Clock::time_point now)
    {
        std::erase_if(overhead_, [&](const OverheadText& o) {
            const auto& text = game_text::Decode(o.encoded, game_text::kEnglish);
            if (text.empty()) return now - o.at > kOverheadDecodeWait; // decoding: try again next frame
            std::string lower(text);
            std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.find("block") != std::string::npos) OnBlocked(o.agent_id, o.at);
            return true;
        });
    }

    // A party member blocked an attack: the protections that block share what the attack would have done.
    void OnBlocked(uint32_t target_id, Clock::time_point at)
    {
        const auto* target = Living(target_id);
        if (!target || !target->GetIsAlive()) return;
        // The attacker: the foe that most recently started an attack on this ally.
        uint32_t foe = 0;
        Clock::time_point latest{};
        for (const auto& [id, a] : attacking_) {
            if (a.victim != target_id || at - a.at > kAttackWindow || a.at <= latest) continue;
            foe = id;
            latest = a.at;
        }
        if (!foe) return;
        const auto est = attack_estimate_.find(foe);
        if (est == attack_estimate_.end()) return; // its attacks are not known yet
        HitInfo hit = ClassifyHit(foe, false, at);
        hit.spell = false; // only attacks can be blocked
        const auto blocks = Sources(target_id, *target, hit, true, at);
        if (blocks.empty()) return;
        // What would have come through: the usual hit, after the other protections on the ally.
        std::vector<P::Layer> layers;
        for (const auto& s : Sources(target_id, *target, hit, false, at)) layers.push_back(s.layer);
        const float amount = P::Mitigate(est->second, MaxHp(*target), true, layers);
        for (const auto& b : blocks) CreditPrevented(b.caster, b.skill, amount / static_cast<double>(blocks.size()));
        CountHits(target_id, blocks);
    }

    Entry& Touch(uint32_t id, const GW::AgentLiving* l)
    {
        auto& e = entries_[id];
        if (l) {
            e.primary = static_cast<uint8_t>(l->primary);
            e.secondary = static_cast<uint8_t>(l->secondary);
        }
        return e;
    }

    void OnValue(uint32_t value_id, uint32_t caster, uint32_t victim, uint32_t value)
    {
        switch (value_id) {
        case V::skill_activated:
        case V::instant_skill_activated:
        case V::attack_skill_activated:
        case V::skill_finished:
        case V::attack_skill_finished:
        case V::skill_stopped:
        case V::attack_skill_stopped:
        case V::attack_started:
        case V::attack_stopped:
        case V::interrupted: break;
        default: return;
        }
        std::scoped_lock lock(mutex_);
        const auto now = Clock::now();
        switch (value_id) {
        case V::skill_activated:
        case V::instant_skill_activated:
        case V::attack_skill_activated: {
            last_cast_[caster] = now;
            if (value_id == V::attack_skill_activated) {
                NoteAttack(caster, victim, now);
                NotePetAttack(caster, victim, now);
            }
            if (value_id == V::instant_skill_activated) Land(caster, value, victim, now);
            else casting_[caster] = {value, victim};
            const uint8_t kind = RemovalKind(value);
            if (!kind) pending_.erase(caster);
            if (!kind || !Tracked(caster)) return;
            const auto* who = Living((kind & kSelf) ? caster : victim);
            if (!who) return;
            uint8_t flags = 0;
            if ((kind & kCondi) && (who->effects & kCondiMask)) flags |= kCondi;
            if ((kind & kHex) && (who->effects & kHexMask)) flags |= kHex;
            if (!flags) return;
            if (value_id == V::instant_skill_activated) Credit(caster, flags);
            else pending_[caster] = flags;
            return;
        }
        case V::skill_finished:
        case V::attack_skill_finished:
            last_cast_[caster] = now;
            if (const auto it = casting_.find(caster); it != casting_.end()) {
                Land(caster, it->second.first, it->second.second, now);
                casting_.erase(it);
            }
            if (const auto it = pending_.find(caster); it != pending_.end()) {
                Credit(caster, it->second);
                pending_.erase(it);
            }
            return;
        case V::attack_started:
            CloseFoeCast(caster); // its next hits are the attack's, not the last skill's
            NoteAttack(caster, victim, now);
            NotePetAttack(caster, victim, now);
            return;
        case V::attack_stopped:
            stopped_[caster] = {0, now};
            return;
        case V::skill_stopped:
        case V::attack_skill_stopped:
            if (const auto it = casting_.find(caster); it != casting_.end()) stopped_[caster] = {it->second.first, now};
            pending_.erase(caster);
            casting_.erase(caster);
            return;
        default: // interrupted
            OnInterrupted(caster, now);
            pending_.erase(caster);
            casting_.erase(caster);
            return;
        }
    }

    // A foe started an attack (or attack skill) on a party member: the attacker if that ally blocks.
    void NoteAttack(uint32_t foe, uint32_t victim, Clock::time_point now)
    {
        if (foe == victim || !InParty(victim)) return;
        const auto* f = Living(foe);
        if (!f || f->allegiance != GW::Constants::Allegiance::Enemy) return;
        attacking_[foe] = {victim, now};
    }

    // --- pet damage without damage packets -------------------------------------------------------------

    void NotePetAttack(uint32_t pet, uint32_t victim, Clock::time_point now)
    {
        if (pet == victim || !pets_.contains(pet)) return;
        const auto* v = Living(victim);
        if (!v || v->allegiance != GW::Constants::Allegiance::Enemy) return;
        pet_attacks_[pet] = {victim, now};
    }

    // The foe a pet is fighting: the one it last started an attack on, else the nearest foe in melee range while it attacks.
    uint32_t PetVictim(uint32_t pet_id, const GW::AgentLiving& pet, Clock::time_point now) const
    {
        if (const auto it = pet_attacks_.find(pet_id); it != pet_attacks_.end() && now - it->second.second <= kAttackWindow) {
            if (const auto* v = Living(it->second.first); v && v->GetIsAlive()) return it->second.first;
        }
        if (!pet.GetIsAttacking()) return 0;
        const auto* agents = GW::Agents::GetAgentArray();
        if (!agents) return 0;
        uint32_t best = 0;
        float best_dist = kPetMeleeRange;
        for (const GW::Agent* a : *agents) {
            const auto* l = a ? a->GetAsAgentLiving() : nullptr;
            if (!l || l->allegiance != GW::Constants::Allegiance::Enemy || !l->GetIsAlive()) continue;
            const float d = std::hypot(l->pos.x - pet.pos.x, l->pos.y - pet.pos.y);
            if (d < best_dist) {
                best = l->agent_id;
                best_dist = d;
            }
        }
        return best;
    }

    void UpdatePetDamage(Clock::time_point now)
    {
        pets_.clear();
        if (const auto* world = GW::GetWorldContext(); world && world->pets.valid()) {
            for (const auto& pet : world->pets) {
                if (pet.agent_id) pets_.insert(pet.agent_id);
            }
        }
        // Which foe each pet without damage packets is hitting.
        std::map<uint32_t, uint32_t> fighting; // foe -> pet
        for (const auto id : pets_) {
            if (pet_packets_.contains(id)) continue;
            const auto* pet = Living(id);
            if (!pet || !pet->GetIsAlive()) continue;
            if (const auto foe = PetVictim(id, *pet, now)) fighting[foe] = id;
        }
        for (const auto& [foe, pet] : fighting) {
            auto& w = pet_watch_[foe];
            w.last_attack = now;
            w.pet = pet;
        }

        for (auto it = pet_watch_.begin(); it != pet_watch_.end();) {
            auto& w = it->second;
            const auto* v = Living(it->first);
            if (v) {
                const float hp = std::max(0.0f, v->hp);
                const float max_hp = MaxHp(*v);
                if (w.last_hp >= 0 && hp < w.last_hp) {
                    float lost = (w.last_hp - hp) * max_hp;
                    // Health degeneration is not a hit.
                    const float dt = std::chrono::duration<float>(now - w.drops_check).count();
                    if (v->hp_pips < 0 && dt > 0 && dt < 1.0f) lost -= std::fabs(PipRate(*v, max_hp)) * max_hp * dt;
                    // The killing blow: the foe is dead before the pet's attack shows on it again.
                    if (lost > 0.5f && w.pet && now - w.last_attack <= kPetHitWindow) w.drops.push_back({w.pet, lost, now});
                }
                w.last_hp = hp;
            }
            w.drops_check = now;
            // Damage packets explain the oldest drops first; what they leave over may still match a later drop.
            for (auto& d : w.drops) {
                const float take = std::min(d.hp, w.explained);
                d.hp -= take;
                w.explained -= take;
            }
            if (now - w.explained_at > kPetPacketDelay * 2) w.explained = 0;
            std::erase_if(w.drops, [&](const PetDrop& d) {
                if (d.hp <= 0.5f) return true;
                if (now - d.at < kPetPacketDelay) return false;
                if (const auto* pet = Living(d.pet)) {
                    CreditDamage(Touch(d.pet, pet), static_cast<uint32_t>(std::lround(d.hp)), now);
                }
                return true;
            });
            const bool gone = !v || !v->GetIsAlive();
            if ((gone || now - w.last_attack > kAttackWindow) && w.drops.empty()) it = pet_watch_.erase(it);
            else ++it;
        }
        std::erase_if(pet_attacks_, [&](const auto& kv) { return now - kv.second.second > kAttackWindow; });
    }

    // --- interrupts ---------------------------------------------------------------------------------

    // Learned damage key: the same skill hits harder in hard mode.
    static uint32_t SkillKey(uint32_t skill) { return skill | (GW::PartyMgr::GetIsPartyInHardMode() ? 0x80000000u : 0u); }

    // A foe hit an ally: while one of its skills just landed, the damage counts for that skill.
    void LearnFoeDamage(uint32_t foe, const GW::AgentLiving& target, float fraction)
    {
        const auto it = foe_cast_.find(foe);
        if (it == foe_cast_.end()) return;
        if (Clock::now() - it->second.at > kFoeCastWindow) {
            CloseFoeCast(foe);
            return;
        }
        if (target.allegiance == GW::Constants::Allegiance::Enemy) return;
        it->second.damage += fraction * MaxHp(target);
    }

    // The damage window of a foe's skill is over: add it to what that skill does, and credit interrupts that waited for it.
    void CloseFoeCast(uint32_t foe)
    {
        const auto it = foe_cast_.find(foe);
        if (it == foe_cast_.end()) return;
        const uint32_t key = SkillKey(it->second.skill);
        auto& [sum, casts] = skill_damage_[key];
        sum += it->second.damage;
        ++casts;
        foe_cast_.erase(it);
        if (const auto w = waiting_interrupts_.find(key); w != waiting_interrupts_.end()) {
            const double avg = sum / casts;
            for (const auto& [caster, skill] : w->second) CreditInterrupt(caster, skill, avg);
            waiting_interrupts_.erase(w);
        }
    }

    void ExpireFoeCasts(Clock::time_point now)
    {
        std::vector<uint32_t> done;
        for (const auto& [foe, c] : foe_cast_) {
            if (now - c.at > kFoeCastWindow) done.push_back(foe);
        }
        for (const auto foe : done) CloseFoeCast(foe);
        std::erase_if(stopped_, [&](const auto& kv) { return now - kv.second.second > kStoppedWindow; });
        std::erase_if(last_hit_on_, [&](const auto& kv) { return now - kv.second.at > kInterruptWindow; });
        std::erase_if(attacking_, [&](const auto& kv) { return now - kv.second.at > kAttackWindow; });
    }

    // A foe was interrupted: credit the party member who did it with the damage the interrupted action would have done.
    void OnInterrupted(uint32_t foe, Clock::time_point now)
    {
        if (!settings_.track_prevention || !settings_.track_interrupts) return;
        const auto* f = Living(foe);
        if (!f || f->allegiance != GW::Constants::Allegiance::Enemy) return;
        const auto st = stopped_.find(foe);
        if (st == stopped_.end() || now - st->second.second > kStoppedWindow) return;
        const uint32_t action = st->second.first; // 0: an attack
        stopped_.erase(st);
        const auto hit = last_hit_on_.find(foe);
        if (hit == last_hit_on_.end() || now - hit->second.at > kInterruptWindow || !Tracked(hit->second.caster)) return;
        const uint32_t caster = hit->second.caster, skill = hit->second.skill;
        ++Touch(caster, Living(caster)).interrupts;
        if (!action) {
            if (const auto it = raw_estimate_.find(static_cast<uint64_t>(foe) << 1); it != raw_estimate_.end()) CreditInterrupt(caster, skill, it->second);
            return;
        }
        const uint32_t key = SkillKey(action);
        if (const auto it = skill_damage_.find(key); it != skill_damage_.end() && it->second.second) {
            CreditInterrupt(caster, skill, it->second.first / it->second.second);
        }
        else {
            waiting_interrupts_[key].emplace_back(caster, skill);
        }
    }

    void CreditInterrupt(uint32_t caster, uint32_t skill, double amount)
    {
        if (amount <= 0) return;
        auto& e = Touch(caster, Living(caster));
        e.prevented += amount;
        e.prevented_by[skill] += amount;
    }

    void Credit(uint32_t caster, uint8_t flags)
    {
        auto& e = Touch(caster, Living(caster));
        if (flags & kCondi) ++e.condi_removed;
        if (flags & kHex) ++e.hex_removed;
    }

    float CombatSeconds() const
    {
        auto t = combat_;
        if (fight_start_) t += last_hit_ - *fight_start_;
        return std::chrono::duration<float>(t).count();
    }

    void Reset()
    {
        std::scoped_lock lock(mutex_);
        entries_.clear();
        retired_.clear();
        owner_.clear();
        bar_ids_.clear();
        seen_.clear();
        pets_.clear();
        pet_packets_.clear();
        pet_attacks_.clear();
        pet_watch_.clear();
        pending_.clear();
        casting_.clear();
        pip_targets_.clear();
        last_pip_update_ = {};
        guards_.clear();
        spirit_guards_.clear();
        wards_.clear();
        overhead_.clear();
        attacking_.clear();
        raw_estimate_.clear();
        attack_estimate_.clear();
        last_skill_.clear();
        last_cast_.clear();
        foe_cast_.clear();
        stopped_.clear();
        last_hit_on_.clear();
        waiting_interrupts_.clear();
        initial_scan_ = true;
        total_ = 0;
        fit_width_ = 0;
        combat_ = {};
        fight_start_.reset();
    }

    // --- chat -----------------------------------------------------------------------------------

    damage_line::Options PostOptions() const
    {
        damage_line::Options o;
        o.dps = settings_.show_dps;
        o.prevented = settings_.show_prevented;
        o.prevented_in_healing = settings_.prevented_as_healing;
        o.condi = settings_.show_condi_removal;
        o.hex = settings_.show_hex_removal;
        o.split = settings_.post_split;
        return o;
    }

    static damage_line::Values PostValues(const Entry& e, uint64_t extra)
    {
        damage_line::Values v;
        v.damage = e.damage;
        v.degen = e.degen;
        v.extra = extra;
        v.healing = e.healing;
        v.regen = e.regen;
        v.prevented = Prevented(e);
        v.condi_removed = e.condi_removed;
        v.hex_removed = e.hex_removed;
        return v;
    }

    // Chat lines for one member (usually one, two when it does not fit into a chat message).
    std::vector<std::wstring> Lines(uint32_t agent_id, const Stats& s, int rank, float combat_s) const
    {
        const auto& e = s.total;
        const double pct = total_ ? 100.0 * e.damage / total_ : 0.0;
        uint8_t prim = e.primary, sec = e.secondary;
        if (const auto it = entries_.find(agent_id); it != entries_.end()) {
            prim = it->second.primary;
            sec = it->second.secondary;
        }
        const auto prof = std::format("{}/{}", gwr::i18n::ProfessionShort(prim), gwr::i18n::ProfessionShort(sec));
        std::vector<std::wstring> out;
        for (const auto& line : damage_line::Member(rank, pct, prof, NameOf(agent_id), PostValues(e, s.extra), combat_s, PostOptions())) {
            out.push_back(text::Widen(line));
        }
        return out;
    }

    // Whether a member has anything to post: damage, healing, or a value shown on the bars.
    bool Postable(const Stats& s) const
    {
        const auto& e = s.total;
        return e.damage || s.extra || Healing(e) || (settings_.show_prevented && Prevented(e)) || (settings_.show_condi_removal && e.condi_removed) ||
               (settings_.show_hex_removal && e.hex_removed);
    }

    void Post(const std::vector<std::wstring>& lines)
    {
        for (const auto& line : lines) game_util::QueueChat('#', line);
    }

    // Members ranked in /dmg: the party plus, when companions are not added to their owner, companions with an own entry.
    std::vector<std::pair<uint32_t, Stats>> Ranking() const
    {
        std::set<uint32_t> ids(party_.begin(), party_.end());
        for (const auto& [id, e] : entries_) {
            if (!owner_.contains(id) || !settings_.combine_companions) ids.insert(id);
        }
        if (settings_.combine_companions) {
            for (const auto& [id, owner] : owner_) ids.erase(id);
        }
        std::set<uint32_t> own_entry;
        for (const auto& [id, e] : entries_) own_entry.insert(id);
        std::vector<std::pair<uint32_t, Stats>> out;
        for (const auto id : ids) {
            auto s = Collect(id, own_entry);
            if (s.total.damage || s.extra || s.total.healing || Prevented(s.total) || s.total.condi_removed || s.total.hex_removed) out.emplace_back(id, std::move(s));
        }
        // By damage; members without damage (healers) by healing.
        std::ranges::sort(out, [this](const auto& a, const auto& b) {
            const auto& x = a.second.total;
            const auto& y = b.second.total;
            if (x.damage != y.damage) return x.damage > y.damage;
            return Healing(x) > Healing(y);
        });
        return out;
    }

    void PostOneLocked(uint32_t agent_id)
    {
        const auto ranking = Ranking();
        const auto it = std::ranges::find(ranking, agent_id, &std::pair<uint32_t, Stats>::first);
        if (it == ranking.end()) return;
        Post(Lines(agent_id, it->second, static_cast<int>(it - ranking.begin()) + 1, CombatSeconds()));
    }

    // The party as a whole: everything credited, companions and departed companions included.
    damage_line::Values PartyValues() const
    {
        Entry sum;
        for (const auto& [id, e] : entries_) sum.Add(e);
        for (const auto& [id, e] : retired_) sum.Add(e);
        auto v = PostValues(sum, 0);
        v.damage = total_;
        return v;
    }

    void OnCommand(int argc, const LPWSTR* argv)
    {
        const std::wstring arg = argc > 1 ? argv[1] : L"";
        if (arg == L"reset") {
            Reset();
            sdk::Toast(sdk::LogLevel::Info, TR("Damage reset"));
            return;
        }
        std::scoped_lock lock(mutex_);
        if (arg == L"me" || arg == L"self") {
            PostOneLocked(GW::Agents::GetControlledCharacterId());
            return;
        }
        PostPartyLocked();
    }

    // The ranking plus the party total (/dmg, the post button).
    void PostPartyLocked()
    {
        const float combat_s = CombatSeconds();
        int rank = 0;
        for (const auto& [id, s] : Ranking()) {
            if (!Postable(s)) continue;
            Post(Lines(id, s, ++rank, combat_s));
        }
        if (!rank) {
            sdk::Toast(sdk::LogLevel::Info, TR("Damage: nothing recorded yet"));
            return;
        }
        for (const auto& line : damage_line::Total(PartyValues(), combat_s, PostOptions())) game_util::QueueChat('#', text::Widen(line));
    }

    GW::HookEntry modifier_entry_;
    GW::HookEntry value_entry_;
    GW::HookEntry value_target_entry_;
    GW::HookEntry map_entry_;
    GW::HookEntry chat_entry_;
    GW::HookEntry overhead_entry_;
    std::recursive_mutex mutex_;
    std::map<uint32_t, Entry> entries_;
    std::map<uint32_t, Entry> retired_;           // owner -> totals of companions that are gone
    std::map<uint32_t, uint32_t> owner_;          // companion -> owning party member
    std::set<uint32_t> seen_;                     // companion candidates already looked at
    // Pet damage: GW sends no damage packet for some pets' hits, so a foe's health loss that no packet explains
    // while a pet attacks it is credited to the pet.
    struct PetDrop {
        uint32_t pet = 0;
        float hp = 0;               // HP lost
        Clock::time_point at{};
    };
    struct PetWatch {
        float last_hp = -1;         // health fraction at the last update
        float explained = 0;        // HP lost through damage packets, not yet matched to a drop
        Clock::time_point explained_at{};
        std::vector<PetDrop> drops; // unexplained drops waiting for a late packet
        Clock::time_point drops_check{};
        Clock::time_point last_attack{};
        uint32_t pet = 0;           // the pet that last attacked this foe
    };
    std::set<uint32_t> pets_;                         // agent ids of pets (world context)
    std::set<uint32_t> pet_packets_;                  // pets whose hits arrive as damage packets: no fallback needed
    std::map<uint32_t, std::pair<uint32_t, Clock::time_point>> pet_attacks_; // pet -> {foe it last attacked, when}
    std::map<uint32_t, PetWatch> pet_watch_;          // foe -> health watch
    std::map<uint32_t, Clock::time_point> last_cast_;
    std::map<uint32_t, uint8_t> pending_;         // caster -> removal flags of the skill being cast
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> casting_; // caster -> {skill, target} being cast
    std::map<uint32_t, PipTarget> pip_targets_;   // target -> degen/regen effects of tracked casters on it
    Clock::time_point last_pip_update_{};
    std::map<uint32_t, std::vector<Guard>> guards_;  // ally -> protections of tracked casters on them
    std::map<uint32_t, SpiritGuard> spirit_guards_;  // protective spirit -> owner
    std::vector<WardGuard> wards_;                   // wards of tracked casters
    std::map<uint32_t, float> attack_estimate_;      // attacker -> usual damage of its attacks before mitigation (blocks)
    struct Attack {
        uint32_t victim = 0;
        Clock::time_point at{};
    };
    std::map<uint32_t, Attack> attacking_;           // foe -> party member it last started an attack on
    struct OverheadText {
        uint32_t agent_id = 0;
        std::wstring encoded;
        Clock::time_point at{};
    };
    std::vector<OverheadText> overhead_;             // texts over party members still being decoded
    std::map<uint64_t, float> raw_estimate_;         // attacker (<< 1 | armor-ignoring) -> usual damage before mitigation
    std::map<uint32_t, std::pair<uint32_t, Clock::time_point>> last_skill_; // caster -> last skill that landed
    struct FoeCast {
        uint32_t skill = 0;
        Clock::time_point at{};
        double damage = 0;
    };
    struct HitOnFoe {
        uint32_t caster = 0;
        uint32_t skill = 0;
        Clock::time_point at{};
    };
    std::map<uint32_t, FoeCast> foe_cast_;                                 // foe -> its skill that just landed, damage so far
    std::map<uint32_t, std::pair<double, uint32_t>> skill_damage_;         // SkillKey -> {damage sum, casts}; kept across maps
    std::map<uint32_t, std::pair<uint32_t, Clock::time_point>> stopped_;   // foe -> action just stopped (skill, 0: attack)
    std::map<uint32_t, HitOnFoe> last_hit_on_;                             // foe -> last tracked skill that landed on it
    std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> waiting_interrupts_; // SkillKey -> {interrupter, skill} until its damage is known
    bool initial_scan_ = true;
    std::map<uint32_t, uint32_t> hp_nm_, hp_hm_;
    std::vector<uint32_t> party_;
    std::vector<uint32_t> core_;
    std::set<uint32_t> bar_ids_;  // agents with a party window bar, from the last Draw
    uint32_t post_request_ = 0;
    float fit_width_ = 0; // width the bar texts needed so far (pixels)
    uint64_t total_ = 0;
    Clock::duration combat_{};
    std::optional<Clock::time_point> fight_start_;
    Clock::time_point last_hit_{};
};

}

sdk::IModule* CreateDamage()
{
    return new Damage();
}

}
