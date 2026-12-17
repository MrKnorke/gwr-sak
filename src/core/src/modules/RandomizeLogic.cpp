#include "RandomizeLogic.h"

#include <algorithm>

namespace gwr::randomize {

namespace {

// GW::Constants::Profession
constexpr int kWarrior = 1, kRanger = 2, kMonk = 3, kNecromancer = 4, kMesmer = 5, kElementalist = 6, kAssassin = 7,
              kRitualist = 8, kParagon = 9, kDervish = 10;

// GW::Constants::Attribute
enum : int {
    FastCasting, IllusionMagic, DominationMagic, InspirationMagic,
    BloodMagic, DeathMagic, SoulReaping, Curses,
    AirMagic, EarthMagic, FireMagic, WaterMagic, EnergyStorage,
    HealingPrayers, SmitingPrayers, ProtectionPrayers, DivineFavor,
    Strength, AxeMastery, HammerMastery, Swordsmanship, Tactics,
    BeastMastery, Expertise, WildernessSurvival, Marksmanship,
    DaggerMastery = 29, DeadlyArts, ShadowArts,
    Communing, RestorationMagic, ChannelingMagic,
    CriticalStrikes, SpawningPower,
    SpearMastery, Command, Motivation, Leadership,
    ScytheMastery, WindPrayers, EarthPrayers, Mysticism,
    kAttributeEnd
};

constexpr int kAttemptsPerWeapon = 12;
constexpr int kRollSecondary = -1;  // Roller::Try: roll the secondary for this attempt

bool Unlocked(uint32_t mask, int profession)
{
    return profession > 0 && profession < 32 && (mask & (1u << profession)) != 0;
}

template <class T>
const T& Pick(const std::vector<T>& v, std::mt19937& rng)
{
    return v[std::uniform_int_distribution<size_t>(0, v.size() - 1)(rng)];
}

int RandomInt(int lo, int hi, std::mt19937& rng)
{
    return std::uniform_int_distribution<int>(lo, hi)(rng);
}

// Rank sets (highest first) that spend the points as fully as possible.
// 200 points: the table from the wiki's "Attribute point" article.
std::vector<std::vector<int>> Distributions(int count, int budget)
{
    if (budget >= kMaxPoints) {
        switch (count) {
        case 1: return {{12}};
        case 2: return {{12, 12}};
        case 3: return {{12, 12, 3}, {12, 11, 6}, {12, 10, 8}, {12, 9, 9}, {11, 11, 8}, {11, 10, 10}};
        case 4:
            return {{12, 10, 6, 6}, {12, 9, 8, 5}, {12, 8, 8, 7}, {11, 10, 8, 6}, {11, 10, 7, 7}, {11, 9, 9, 6},
                    {11, 9, 8, 8},  {10, 10, 10, 5}, {10, 10, 9, 7}, {10, 10, 8, 8}, {10, 9, 9, 8}, {9, 9, 9, 9}};
        default: return {};
        }
    }
    // Fewer points (below level 20): every set where no rank can be raised any more.
    const int min_rank = count > 1 ? 3 : 1;
    std::vector<std::vector<int>> out;
    std::vector<int> ranks;
    auto rec = [&](auto&& self, int max_rank, int cost) -> void {
        if (static_cast<int>(ranks.size()) == count) {
            const int left = budget - cost;
            for (const int r : ranks) {
                if (r < kMaxRank && RankCost(r + 1) - RankCost(r) <= left) return;
            }
            out.push_back(ranks);
            return;
        }
        for (int r = max_rank; r >= min_rank; --r) {
            if (cost + RankCost(r) > budget) continue;
            ranks.push_back(r);
            self(self, r, cost + RankCost(r));
            ranks.pop_back();
        }
    };
    rec(rec, kMaxRank, 0);
    return out;
}

class Roller {
public:
    Roller(const Input& in, std::mt19937& rng) : in_(in), rng_(rng)
    {
        // Slot 1 is always an elite when the character knows one it can bring.
        for (const auto& s : in_.skills) {
            if (!s.elite || !Allowed(s)) continue;
            if (s.profession == in_.primary) primary_has_elite_ = true;
            if (s.profession == in_.primary || Unlocked(in_.unlocked_professions, s.profession)) has_elites_ = true;
        }
    }

    // strict: Warrior and Paragon builds must get an energy skill and an adrenaline skill;
    // otherwise they only get them when they fit.
    // secondary: the rolled secondary (0 = none), kRollSecondary = roll a new one.
    Build Try(const Weapon* weapon, bool strict, int secondary)
    {
        Build b;
        b.primary = in_.primary;
        const int budget = std::min(AttributePoints(in_.level), kMaxPoints);

        // Secondary profession: the weapon's when it is not the primary's, else the rolled one.
        int weapon_rank = 0;
        b.secondary = kRollSecondary;
        if (weapon) {
            const int prof = AttributeProfession(weapon->attribute);
            if (prof == 0) return {};
            if (prof != in_.primary) {
                if (IsMainAttribute(weapon->attribute) || !Unlocked(in_.unlocked_professions, prof)) return {};
                b.secondary = prof;
            }
            weapon_rank = std::clamp(weapon->requirement, 0, kMaxRank);
        }
        if (b.secondary == kRollSecondary) b.secondary = secondary == kRollSecondary ? RandomSecondary() : secondary;
        if (weapon) {
            if (RankCost(weapon_rank) > budget) return {};
            if (NeedsSkill(weapon->attribute, b) && !HasSkill(weapon->attribute, b)) return {};
            b.weapon_item_id = weapon->item_id;
        }

        // The elite for slot 1, chosen first so that its attribute gets points.
        const Skill* elite_skill = nullptr;
        {
            std::vector<const Skill*> elites;
            for (const auto& s : in_.skills) {
                if (EliteFits(s, b, weapon)) elites.push_back(&s);
            }
            if (!elites.empty()) {
                elite_skill = Pick(elites, rng_);
            } else if (has_elites_) {
                return {};  // another weapon or secondary may allow one
            }
        }

        // Warrior and Paragon: an energy skill, chosen before the attributes like the elite.
        const bool low_energy = LowEnergy(b.primary);
        const Skill* energy_skill = nullptr;
        if (low_energy && !(elite_skill && elite_skill->energy)) {
            std::vector<const Skill*> options;
            for (const auto& s : in_.skills) {
                if (s.energy && !s.elite && Fits(s, b, weapon)) options.push_back(&s);
            }
            if (!options.empty()) {
                energy_skill = Pick(options, rng_);
            } else if (strict) {
                return {};
            }
        }

        // 2-4 attributes (the weapon's included) that share all attribute points.
        std::vector<int> candidates;
        auto consider = [&](int attribute) {
            if (weapon && IsWeaponAttribute(attribute)) return;  // at most one weapon attribute
            if (weapon && attribute == weapon->attribute) return;  // already set from the weapon (e.g. Energy Storage on a staff)
            if (NeedsSkill(attribute, b) && !HasSkill(attribute, b)) return;
            if (attribute == BeastMastery && !PetSkill()) return;
            candidates.push_back(attribute);
        };
        for (const int a : ProfessionAttributes(b.primary, true)) consider(a);
        if (b.secondary) {
            for (const int a : ProfessionAttributes(b.secondary, false)) consider(a);
        }
        std::shuffle(candidates.begin(), candidates.end(), rng_);
        for (const Skill* s : {energy_skill, elite_skill}) {  // the elite's attribute first, then the energy skill's
            if (!s) continue;
            const auto it = std::find(candidates.begin(), candidates.end(), s->attribute);
            if (it != candidates.end()) std::rotate(candidates.begin(), it, it + 1);
        }
        if (!weapon) {
            // At most one weapon attribute: keep the first (the elite's, if it has one).
            bool kept = false;
            std::vector<int> filtered;
            for (const int a : candidates) {
                if (IsWeaponAttribute(a)) {
                    if (kept) continue;
                    kept = true;
                }
                filtered.push_back(a);
            }
            candidates = std::move(filtered);
        }
        const int available = static_cast<int>(candidates.size()) + (weapon ? 1 : 0);
        if (available == 0) return {};
        const int count = std::min(RandomInt(2, 4, rng_), available);
        std::vector<int> ranks;
        for (int n = count; n > 0 && ranks.empty(); --n) {
            const auto options = Distributions(n, budget);
            std::vector<const std::vector<int>*> fitting;
            for (const auto& o : options) {
                if (!weapon || o.front() >= weapon_rank) fitting.push_back(&o);
            }
            if (!fitting.empty()) ranks = *Pick(fitting, rng_);
        }
        if (ranks.empty()) return {};
        // A secondary always gets at least one of its attributes (the weapon's may be one).
        if (b.secondary && !(weapon && AttributeProfession(weapon->attribute) == b.secondary)) {
            const auto of_secondary = [&](int a) { return AttributeProfession(a) == b.secondary; };
            const size_t used = ranks.size() - (weapon ? 1 : 0);
            if (used == 0) return {};
            if (std::none_of(candidates.begin(), candidates.begin() + used, of_secondary)) {
                // Swap one in for the last attribute, unless the elite or the energy skill needs that one.
                const auto it = std::find_if(candidates.begin() + used, candidates.end(), of_secondary);
                if (it == candidates.end()) return {};
                const int last = candidates[used - 1];
                for (const Skill* s : {elite_skill, energy_skill}) {
                    if (s && s->attribute == last) return {};
                }
                std::iter_swap(candidates.begin() + (used - 1), it);
            }
        }
        std::shuffle(ranks.begin(), ranks.end(), rng_);
        if (weapon) {
            // The weapon attribute gets one of the ranks that meets the requirement.
            std::vector<size_t> ok;
            for (size_t i = 0; i < ranks.size(); ++i) {
                if (ranks[i] >= weapon_rank) ok.push_back(i);
            }
            std::swap(ranks[0], ranks[Pick(ok, rng_)]);
            b.attributes.emplace_back(weapon->attribute, ranks[0]);
        }
        for (size_t i = weapon ? 1 : 0, c = 0; i < ranks.size(); ++i, ++c) b.attributes.emplace_back(candidates[c], ranks[i]);
        int spent = 0;
        for (const auto& a : b.attributes) spent += RankCost(a.second);
        if (spent > budget) return {};
        const auto invested = [&](int attribute) {
            return std::any_of(b.attributes.begin(), b.attributes.end(), [&](const auto& a) { return a.first == attribute; });
        };
        if (elite_skill && elite_skill->attribute != kNone && !invested(elite_skill->attribute)) return {};
        if (energy_skill && energy_skill->attribute != kNone && !invested(energy_skill->attribute)) {
            if (strict) return {};
            energy_skill = nullptr;
        }

        // The elite, the energy skill, one skill per attribute that needs one, adrenaline
        // skills, then fill the bar.
        std::vector<uint32_t> bar;
        bool elite = false;
        int pve = 0;                   // PvE-only skills on the bar
        int adrenaline = 0;            // adrenaline skills on the bar
        const int max_adrenaline = low_energy ? RandomInt(1, kMaxAdrenalineSkills, rng_) : static_cast<int>(b.skills.size());
        std::vector<uint32_t> groups;  // Kurzick/Luxon groups on the bar
        std::vector<int> covered;      // attributes with a skill on the bar
        // Weapon types every weapon skill on the bar works with: the weapon's, or without
        // one, what the skills taken so far share.
        uint32_t weapon_types = weapon ? weapon->type_bit : kAnyWeaponType;
        const Skill* pet = PetSkill();
        auto has_pet = [&] { return pet && std::find(bar.begin(), bar.end(), pet->skill_id) != bar.end(); };
        auto take = [&](const Skill& s) {
            if (NeedsPet(s) && !has_pet()) bar.push_back(pet->skill_id);
            bar.push_back(s.skill_id);
            elite |= s.elite;
            if (s.pve) ++pve;
            if (s.adrenaline) ++adrenaline;
            if (s.group) groups.push_back(s.group);
            if (s.weapon_req) weapon_types &= s.weapon_req;
            covered.push_back(s.attribute);
        };
        auto usable = [&](const Skill& s) {
            if (!Allowed(s)) return false;
            if (s.weapon_req && (s.weapon_req & weapon_types) == 0) return false;
            if (s.adrenaline && adrenaline >= max_adrenaline) return false;
            if (s.pve) {
                if (pve >= kMaxPveSkills) return false;
                if (s.group && std::find(groups.begin(), groups.end(), s.group) != groups.end()) return false;
                // Sunspear and Kurzick/Luxon skills carry their profession.
                if (s.profession && s.profession != b.primary && s.profession != b.secondary) return false;
            }
            else if (s.profession != b.primary && s.profession != b.secondary) {
                return false;
            }
            if (s.elite && elite) return false;
            return std::find(bar.begin(), bar.end(), s.skill_id) == bar.end();
        };
        if (elite_skill) take(*elite_skill);
        if (energy_skill) {
            if (usable(*energy_skill)) {
                take(*energy_skill);
            } else if (strict) {
                return {};
            }
        }
        for (const auto& [attribute, rank] : b.attributes) {
            if (!NeedsSkill(attribute, b)) continue;
            if (std::find(covered.begin(), covered.end(), attribute) != covered.end()) continue;  // the elite or energy skill covers it
            std::vector<const Skill*> options;
            for (const auto& s : in_.skills) {
                if (s.attribute == attribute && usable(s)) options.push_back(&s);
            }
            if (options.empty()) return {};
            take(*Pick(options, rng_));
        }
        auto fits_bar = [&](const Skill& s) {
            if (!usable(s)) return false;
            const size_t slots = NeedsPet(s) && !has_pet() ? 2 : 1;
            return bar.size() + slots <= b.skills.size();
        };
        std::vector<const Skill*> fill;
        for (const auto& s : in_.skills) {
            if (!usable(s)) continue;
            if (s.attribute == kNone || invested(s.attribute)) fill.push_back(&s);
        }
        std::shuffle(fill.begin(), fill.end(), rng_);
        if (low_energy) {
            // Adrenaline skills first, up to the rolled count (1-4).
            for (const Skill* s : fill) {
                if (adrenaline >= max_adrenaline) break;
                if (s->adrenaline && fits_bar(*s)) take(*s);
            }
            if (strict && adrenaline == 0) return {};
        }
        for (const Skill* s : fill) {
            if (bar.size() >= b.skills.size()) break;
            if (fits_bar(*s)) take(*s);
        }
        // The elite in slot 1, then attacks, defense, buffs and resurrection.
        auto order = [&](uint32_t id) {
            if (elite_skill && id == elite_skill->skill_id) return -1;
            const auto it = std::find_if(in_.skills.begin(), in_.skills.end(), [&](const Skill& s) { return s.skill_id == id; });
            return it == in_.skills.end() ? kRoleSupport + 1 : it->role;
        };
        std::stable_sort(bar.begin(), bar.end(), [&](uint32_t a, uint32_t b2) { return order(a) < order(b2); });
        if (bar.size() > b.skills.size()) return {};
        std::copy(bar.begin(), bar.end(), b.skills.begin());
        b.ok = true;
        return b;
    }

    // 10% no secondary (0), otherwise one of the unlocked professions, all equally likely.
    // Only professions with a skill for one of their attributes take part, because a
    // secondary always gets at least one of its attributes.
    int RandomSecondary()
    {
        // Only the secondary can bring the elite (no secondary can't).
        const bool elite_from_secondary = has_elites_ && !primary_has_elite_;
        std::vector<int> options;
        for (int p = kWarrior; p <= kDervish; ++p) {
            if (p == in_.primary || !Unlocked(in_.unlocked_professions, p) || !SecondaryAttribute(p)) continue;
            if (elite_from_secondary && std::none_of(in_.skills.begin(), in_.skills.end(), [&](const Skill& s) {
                    return s.elite && Allowed(s) && s.profession == p;
                })) {
                continue;
            }
            options.push_back(p);
        }
        if (!elite_from_secondary && (options.empty() || RandomInt(1, 10, rng_) == 1)) return 0;
        if (options.empty()) return in_.current_secondary != in_.primary ? in_.current_secondary : 0;
        return Pick(options, rng_);
    }

private:

    // An elite of the build's professions whose attribute the build can invest in.
    bool EliteFits(const Skill& s, const Build& b, const Weapon* weapon) const { return s.elite && Fits(s, b, weapon); }

    // A skill of the build's professions (or a PvE skill) whose attribute the build can invest in.
    bool Fits(const Skill& s, const Build& b, const Weapon* weapon) const
    {
        if (!Allowed(s)) return false;
        if ((!s.pve || s.profession) && s.profession != b.primary && s.profession != b.secondary) return false;
        // Spear attacks need a spear, melee attacks a melee weapon, ...
        if (weapon && s.weapon_req && (s.weapon_req & weapon->type_bit) == 0) return false;
        // No second weapon attribute next to the weapon's (e.g. an Axe elite with a hammer).
        if (weapon && IsWeaponAttribute(s.attribute) && s.attribute != weapon->attribute) return false;
        if (s.attribute == kNone || (weapon && s.attribute == weapon->attribute)) return true;
        const int prof = AttributeProfession(s.attribute);
        if (prof != b.primary && prof != b.secondary) return false;
        return !(IsMainAttribute(s.attribute) && prof != b.primary);
    }

    static bool NeedsSkill(int attribute, const Build& b)
    {
        if (IsWeaponAttribute(attribute)) return false;
        return !(IsMainAttribute(attribute) && AttributeProfession(attribute) == b.primary);
    }

    // The pet skill when the character knows it.
    const Skill* PetSkill() const
    {
        if (!in_.pet_skill) return nullptr;
        const auto it = std::find_if(in_.skills.begin(), in_.skills.end(), [&](const Skill& s) { return s.skill_id == in_.pet_skill; });
        return it == in_.skills.end() ? nullptr : &*it;
    }

    // Beast Mastery skills need the pet skill on the bar.
    bool NeedsPet(const Skill& s) const { return s.attribute == BeastMastery && s.skill_id != in_.pet_skill; }
    bool Allowed(const Skill& s) const { return !NeedsPet(s) || PetSkill(); }

    // Whether a build with this secondary can invest in one of its attributes: they all need
    // a skill of that profession on the bar.
    bool SecondaryAttribute(int profession) const
    {
        for (const int a : ProfessionAttributes(profession, false)) {
            if (a == BeastMastery && !PetSkill()) continue;
            if (std::any_of(in_.skills.begin(), in_.skills.end(), [&](const Skill& s) {
                    return Allowed(s) && s.attribute == a && s.profession == profession;
                })) {
                return true;
            }
        }
        return false;
    }

    bool HasSkill(int attribute, const Build& b) const
    {
        return std::any_of(in_.skills.begin(), in_.skills.end(), [&](const Skill& s) {
            return Allowed(s) && s.attribute == attribute && (s.profession == b.primary || s.profession == b.secondary);
        });
    }

    const Input& in_;
    std::mt19937& rng_;
    bool has_elites_ = false;
    bool primary_has_elite_ = false;
};

}

bool LowEnergy(int profession)
{
    return profession == kWarrior || profession == kParagon;
}

int AttributeProfession(int a)
{
    if (a >= FastCasting && a <= InspirationMagic) return kMesmer;
    if (a >= BloodMagic && a <= Curses) return kNecromancer;
    if (a >= AirMagic && a <= EnergyStorage) return kElementalist;
    if (a >= HealingPrayers && a <= DivineFavor) return kMonk;
    if (a >= Strength && a <= Tactics) return kWarrior;
    if (a >= BeastMastery && a <= Marksmanship) return kRanger;
    if ((a >= DaggerMastery && a <= ShadowArts) || a == CriticalStrikes) return kAssassin;
    if ((a >= Communing && a <= ChannelingMagic) || a == SpawningPower) return kRitualist;
    if (a >= SpearMastery && a <= Leadership) return kParagon;
    if (a >= ScytheMastery && a <= Mysticism) return kDervish;
    return 0;
}

bool IsMainAttribute(int a)
{
    switch (a) {
    case FastCasting: case SoulReaping: case EnergyStorage: case DivineFavor: case Strength:
    case Expertise: case CriticalStrikes: case SpawningPower: case Leadership: case Mysticism: return true;
    default: return false;
    }
}

bool IsWeaponAttribute(int a)
{
    switch (a) {
    case AxeMastery: case HammerMastery: case Swordsmanship: case Marksmanship:
    case DaggerMastery: case SpearMastery: case ScytheMastery: return true;
    default: return false;
    }
}

std::vector<int> ProfessionAttributes(int profession, bool primary)
{
    std::vector<int> out;
    for (int a = 0; a < kAttributeEnd; ++a) {
        if (AttributeProfession(a) != profession) continue;
        if (IsMainAttribute(a) && !primary) continue;
        out.push_back(a);
    }
    return out;
}

int RankCost(int rank)
{
    static constexpr int kCost[] = {0, 1, 3, 6, 10, 15, 21, 28, 37, 48, 61, 77, 97};
    return kCost[std::clamp(rank, 0, kMaxRank)];
}

int AttributePoints(int level)
{
    int points = 0;
    for (int l = 2; l <= std::min(level, 20); ++l) points += l <= 10 ? 5 : l <= 15 ? 10 : 15;
    if (level >= 20) points += 30;  // attribute quests; heroes get them automatically
    return std::min(points, kMaxPoints);
}

int BaseMaxDamage(int item_type)
{
    switch (item_type) {
    case 2: return 28;   // axe
    case 5: return 28;   // bow
    case 15: return 35;  // hammer
    case 22: return 22;  // wand
    case 26: return 22;  // staff
    case 27: return 22;  // sword
    case 32: return 17;  // daggers
    case 35: return 41;  // scythe
    case 36: return 27;  // spear
    default: return 0;
    }
}

uint32_t WeaponTypeBit(int item_type)
{
    switch (item_type) {
    case 2: return kReqAxe;
    case 5: return kReqBow;
    case 15: return kReqHammer;
    case 27: return kReqSword;
    case 32: return kReqDaggers;
    case 35: return kReqScythe;
    case 36: return kReqSpear;
    default: return 0;  // staff, wand, no weapon
    }
}

std::string TemplateCode(const Build& build)
{
    std::vector<bool> bits;
    auto write = [&](uint32_t value, int count) {
        for (int i = 0; i < count; ++i) bits.push_back(((value >> i) & 1) != 0);
    };
    auto width = [](uint32_t v) {
        int n = 0;
        for (; v; v >>= 1) ++n;
        return n;
    };
    auto attributes = build.attributes;
    std::sort(attributes.begin(), attributes.end());

    write(14, 4);  // skill template
    write(0, 4);   // version
    const int prof_bits = std::max(4, width(static_cast<uint32_t>(std::max(build.primary, build.secondary))));
    const int prof_code = (prof_bits - 4 + 1) / 2;
    write(static_cast<uint32_t>(prof_code), 2);
    write(static_cast<uint32_t>(build.primary), 4 + 2 * prof_code);
    write(static_cast<uint32_t>(build.secondary), 4 + 2 * prof_code);

    int attr_bits = 4;
    for (const auto& a : attributes) attr_bits = std::max(attr_bits, width(static_cast<uint32_t>(a.first)));
    write(static_cast<uint32_t>(attributes.size()), 4);
    write(static_cast<uint32_t>(attr_bits - 4), 4);
    for (const auto& [attribute, rank] : attributes) {
        write(static_cast<uint32_t>(attribute), attr_bits);
        write(static_cast<uint32_t>(rank), 4);
    }

    int skill_bits = 8;
    for (const uint32_t id : build.skills) skill_bits = std::max(skill_bits, width(id));
    write(static_cast<uint32_t>(skill_bits - 8), 4);
    for (const uint32_t id : build.skills) write(id, skill_bits);
    write(0, 1);  // end

    static constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < bits.size(); i += 6) {
        int v = 0;
        for (size_t b = 0; b < 6 && i + b < bits.size(); ++b) v |= bits[i + b] ? 1 << b : 0;
        out += kBase64[v];
    }
    return out;
}

Build Roll(const Input& input, std::mt19937& rng)
{
    Roller roller(input, rng);
    // One group per tier (max damage, then gold, purple, blue, white); within a tier the
    // preferred ones (green and gold max damage weapons) first.
    int last_tier = 0;
    for (const auto& w : input.weapons) last_tier = std::max(last_tier, std::clamp(w.tier, 0, kWeaponTierWhite));
    std::vector<std::vector<const Weapon*>> groups;
    for (int tier = 0; tier <= last_tier; ++tier) {
        for (const bool pref : {true, false}) {
            std::vector<const Weapon*> group;
            for (const auto& w : input.weapons) {
                if (std::clamp(w.tier, 0, kWeaponTierWhite) == tier && w.preferred == pref) group.push_back(&w);
            }
            std::shuffle(group.begin(), group.end(), rng);
            if (!group.empty()) groups.push_back(std::move(group));
        }
    }
    // The secondary is rolled once, so that the other rules (energy skills, weapons, ...) do
    // not skew the 10% per profession; a weapon of another profession still sets its own.
    // Only when nothing fits with it, every attempt rolls a new one. Weapon preference comes
    // first: a better weapon group with a newly rolled secondary beats a worse one with the
    // first roll.
    const int rolled = roller.RandomSecondary();
    // Best group first; within a group, builds with an energy and an adrenaline skill
    // (Warrior, Paragon) first.
    for (const auto& group : groups) {
        for (const int secondary : {rolled, kRollSecondary}) {
            for (const bool strict : {true, false}) {
                for (const Weapon* w : group) {
                    for (int i = 0; i < kAttemptsPerWeapon; ++i) {
                        if (auto b = roller.Try(w, strict, secondary); b.ok) return b;
                    }
                }
            }
        }
    }
    for (const int secondary : {rolled, kRollSecondary}) {
        for (const bool strict : {true, false}) {
            for (int i = 0; i < kAttemptsPerWeapon; ++i) {
                if (auto b = roller.Try(nullptr, strict, secondary); b.ok) return b;
            }
        }
    }
    return {};
}

}
