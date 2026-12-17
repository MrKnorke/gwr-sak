#pragma once

// Game-independent part of the Randomize module: rolls a random build for the player or
// a hero. Attribute and profession numbers are GW::Constants::Attribute / Profession,
// item types GW::Constants::ItemType; the module feeds in what the character can use
// (unlocked professions, known skills, weapons in the bags).
//
// Rules:
// - If possible a weapon from the bags is used: max damage weapons first (green and gold
//   ones before the others), then the rest by rarity (gold, purple, blue, white). Its
//   attribute decides the secondary profession when it is not one of the primary's.
// - Otherwise the secondary is rolled: 10% no secondary (Build::secondary 0: no skills or
//   attributes of one), 90% shared equally by the unlocked professions. Locked professions
//   and ones without a skill for any of their attributes are left out of the roll. A build
//   with a secondary always invests in at least one of its attributes. It is rolled once per build, before the
//   rules below, so they do not skew it (a W/R or a Warrior without secondary may get no
//   energy skill); only when nothing fits with it, the other attempts roll anew.
// - 2-4 attributes (the weapon's included) share all attribute points of the character's
//   level; at level 20 the ranks are one row of the wiki table (12/12, 12/10/8, 11/9/8/8,
//   ...). The weapon attribute gets a rank of that row that meets the weapon's requirement.
// - At most one weapon attribute per build (never Axe and Hammer together); with a weapon
//   it is the weapon's.
// - Every invested attribute needs at least one skill on the bar, except the primary's
//   main attribute (Strength, Energy Storage, ...) and weapon attributes (Axe, Hammer,
//   Swordsmanship, Marksmanship, Dagger, Spear, Scythe).
// - Slot 1 is always an elite of the two professions when the character knows one; its
//   attribute is invested. Without an elite of the primary the secondary is one that has
//   one. Only characters without any usable elite get a bar without one.
// - The other bar slots get skills of the two professions that use an invested attribute
//   or none; no second elite.
// - Unlocked PvE-only skills (Sunspear, Lightbringer, Kurzick/Luxon, Eye of the North) fill
//   slots too, at most kMaxPveSkills (3) per build; never both versions of a Kurzick/Luxon
//   skill. Sunspear and Kurzick/Luxon skills keep their profession (Skill::profession) and
//   are only used when it is the build's primary or secondary.
// - Beast Mastery skills only together with the pet skill (Comfort Animal, the module never
//   offers Charm Animal); without it no Beast Mastery skill is used.
// - Warrior and Paragon primaries (little energy): if possible one energy skill (Energy
//   Tap, attunements, Leader's Zeal, ...; its attribute is invested like the elite's) and
//   1-4 adrenaline skills, never more than 4. Weapon preference comes first: a green or
//   gold weapon is used even when no energy skill fits with it.
// - Skills that need a weapon type (spear attacks, melee attacks, ...) only with a weapon of
//   that type; never with a staff or wand. Without a weapon from the bags all of them must
//   share one weapon type.
// - Bar order: the elite, then attacks, defense in the middle, buffs and resurrection last.

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace gwr::randomize {

inline constexpr int kNone = 0xff;      // no attribute
inline constexpr int kMaxRank = 12;
inline constexpr int kMaxPoints = 200;

int AttributeProfession(int attribute);  // 0 when unknown
bool IsMainAttribute(int attribute);     // primary-only attribute (Strength, Energy Storage, ...)
bool IsWeaponAttribute(int attribute);   // Axe, Hammer, Swordsmanship, Marksmanship, Dagger, Spear, Scythe
// Attributes a profession has as primary (with its main attribute) or as secondary.
std::vector<int> ProfessionAttributes(int profession, bool primary);
// Total attribute points a rank costs (rank 12 = 97).
int RankCost(int rank);
// Attribute points at a level (200 at level 20).
int AttributePoints(int level);
// Highest possible max damage of a weapon type, 0 for item types that are no weapon.
int BaseMaxDamage(int item_type);

// GW::Skill::weapon_req bits: the weapon types a skill can be used with (0 = no weapon needed).
inline constexpr uint32_t kReqAxe = 1, kReqBow = 2, kReqDaggers = 8, kReqHammer = 16, kReqScythe = 32, kReqSpear = 64,
                          kReqSword = 128;
inline constexpr uint32_t kAnyWeaponType = 0xffffffff;
// The weapon_req bit of an item type; 0 for staffs, wands and items that are no weapon.
uint32_t WeaponTypeBit(int item_type);

// Weapon tiers, best first: max damage weapons, then the others by rarity.
inline constexpr int kWeaponTierMaxDamage = 0, kWeaponTierGold = 1, kWeaponTierPurple = 2, kWeaponTierBlue = 3,
                     kWeaponTierWhite = 4;

struct Weapon {
    uint32_t item_id = 0;
    int attribute = kNone;
    int requirement = 0;
    bool preferred = false;              // green or gold max damage weapon: first within its tier
    uint32_t type_bit = kAnyWeaponType;  // WeaponTypeBit of its item type
    int tier = kWeaponTierMaxDamage;
};

// Where a skill goes on the bar.
enum Role : int { kRoleAttack, kRoleDefense, kRoleSupport };

struct Skill {
    uint32_t skill_id = 0;
    int profession = 0;
    int attribute = kNone;
    bool elite = false;
    int role = kRoleAttack;
    bool pve = false;    // PvE-only title skill: no attribute; profession only for Sunspear and Kurzick/Luxon (else 0)
    uint32_t group = 0;  // skills of one group (Kurzick/Luxon versions) exclude each other; 0 = none
    bool adrenaline = false;  // costs adrenaline instead of energy
    bool energy = false;      // gains energy or lowers energy costs (Energy Tap, attunements, Leader's Zeal, ...)
    uint32_t weapon_req = 0;  // GW::Skill::weapon_req: weapon types it needs, 0 = none
};

inline constexpr int kMaxPveSkills = 3;
inline constexpr int kMaxAdrenalineSkills = 4;  // Warrior and Paragon primaries: 1-4

// Warrior and Paragon: 20 energy and little regeneration, so their bars use adrenaline.
bool LowEnergy(int profession);

struct Input {
    int primary = 0;
    int current_secondary = 0;
    uint32_t unlocked_professions = 0;  // bit per profession
    int level = 20;
    std::vector<Weapon> weapons;  // weapons in the bags (Weapon::tier orders them)
    std::vector<Skill> skills;    // skills the character may use
    uint32_t pet_skill = 0;       // Comfort Animal: goes on the bar with every Beast Mastery skill
};

struct Build {
    bool ok = false;
    int primary = 0;
    int secondary = 0;
    uint32_t weapon_item_id = 0;  // 0 = no weapon found
    std::vector<std::pair<int, int>> attributes;  // attribute, rank; weapon attribute first
    std::array<uint32_t, 8> skills{};
};

Build Roll(const Input& input, std::mt19937& rng);

// The build's skill template code as the game writes it: type 14, version 0, the fewest bits
// per field, attributes sorted by id, no padding beyond the last character. (GWCA's encoder
// pads short builds with extra 'A's, which the game refuses.)
std::string TemplateCode(const Build& build);

}
