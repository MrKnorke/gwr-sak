// Rules of the Randomize module's build roller.
#include <RandomizeLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <tuple>
#include <vector>

using namespace gwr::randomize;

namespace {

// GW::Constants: professions and the attributes used here
constexpr int kWarrior = 1, kRanger = 2, kMonk = 3, kElementalist = 6;
constexpr int kStrength = 17, kAxe = 18, kSwords = 20, kTactics = 21, kMarksmanship = 25, kBeastMastery = 22;
constexpr int kHealing = 13, kProtection = 15, kDivineFavor = 16, kFire = 10, kEnergyStorage = 12;

Input WarriorInput()
{
    Input in;
    in.primary = kWarrior;
    in.unlocked_professions = (1u << kRanger) | (1u << kMonk) | (1u << kElementalist);
    uint32_t id = 1;
    for (const int a : {kTactics, kTactics, kStrength, kAxe, kSwords, kNone, kNone}) in.skills.push_back({id++, kWarrior, a, id == 2});
    for (const int a : {kHealing, kProtection, kDivineFavor, kNone}) in.skills.push_back({id++, kMonk, a, false});
    for (const int a : {kMarksmanship, kBeastMastery, kNone}) in.skills.push_back({id++, kRanger, a, false});
    for (const int a : {kFire, kEnergyStorage}) in.skills.push_back({id++, kElementalist, a, false});
    return in;
}

const Skill* Find(const Input& in, uint32_t id)
{
    for (const auto& s : in.skills) {
        if (s.skill_id == id) return &s;
    }
    return nullptr;
}

void CheckRules(const Input& in, const Build& b)
{
    REQUIRE(b.ok);
    CHECK(b.primary == in.primary);
    int points = 0;
    int elites = 0;
    int pve = 0;
    for (const auto& [attribute, rank] : b.attributes) {
        points += RankCost(rank);
        const int prof = AttributeProfession(attribute);
        CHECK((prof == b.primary || prof == b.secondary));
        if (IsMainAttribute(attribute)) CHECK(prof == b.primary);
        const bool exempt = IsWeaponAttribute(attribute) || IsMainAttribute(attribute);
        if (!exempt) {
            CHECK(std::any_of(b.skills.begin(), b.skills.end(), [&](uint32_t id) {
                const auto* s = Find(in, id);
                return s && s->attribute == attribute;
            }));
        }
    }
    CHECK(points <= AttributePoints(in.level));
    for (size_t i = 0; i < b.attributes.size(); ++i) {
        for (size_t j = i + 1; j < b.attributes.size(); ++j) CHECK(b.attributes[i].first != b.attributes[j].first);
    }
    if (b.secondary) {
        CHECK(std::any_of(b.attributes.begin(), b.attributes.end(), [&](const auto& a) { return AttributeProfession(a.first) == b.secondary; }));
    }
    CHECK(std::count_if(b.attributes.begin(), b.attributes.end(), [](const auto& a) { return IsWeaponAttribute(a.first); }) <= 1);
    for (const uint32_t id : b.skills) {
        if (!id) continue;
        const auto* s = Find(in, id);
        REQUIRE(s);
        CHECK(((s->pve && s->profession == 0) || s->profession == b.primary || s->profession == b.secondary));
        elites += s->elite ? 1 : 0;
        pve += s->pve ? 1 : 0;
    }
    CHECK(elites <= 1);
    CHECK(pve <= kMaxPveSkills);
    if (LowEnergy(b.primary)) {
        CHECK(std::count_if(b.skills.begin(), b.skills.end(), [&](uint32_t id) {
            const auto* s = id ? Find(in, id) : nullptr;
            return s && s->adrenaline;
        }) <= kMaxAdrenalineSkills);
    }
    // Slot 1 is an elite whenever the character knows one.
    if (std::any_of(in.skills.begin(), in.skills.end(), [](const Skill& s) { return s.elite; })) {
        const auto* first = Find(in, b.skills[0]);
        REQUIRE(first);
        CHECK(first->elite);
    }
}

}

TEST_CASE("attribute costs and points")
{
    CHECK(RankCost(12) == 97);
    CHECK(RankCost(9) == 48);
    CHECK(AttributePoints(20) == 200);
    CHECK(AttributePoints(1) == 0);
    CHECK(AttributeProfession(kAxe) == kWarrior);
    CHECK(AttributeProfession(35) == 7);  // Critical Strikes: assassin
    CHECK(IsWeaponAttribute(kMarksmanship));
    CHECK_FALSE(IsWeaponAttribute(kTactics));
    CHECK(IsMainAttribute(kEnergyStorage));
    const auto secondary = ProfessionAttributes(kElementalist, false);
    CHECK(std::find(secondary.begin(), secondary.end(), kEnergyStorage) == secondary.end());
}

// Rows of the wiki table for 200 attribute points, highest rank first.
static bool IsTableRow(std::vector<int> ranks)
{
    static const std::vector<std::vector<int>> kRows = {
        {12, 12},
        {12, 12, 3}, {12, 11, 6}, {12, 10, 8}, {12, 9, 9}, {11, 11, 8}, {11, 10, 10},
        {12, 10, 6, 6}, {12, 9, 8, 5}, {12, 8, 8, 7}, {11, 10, 8, 6}, {11, 10, 7, 7}, {11, 9, 9, 6},
        {11, 9, 8, 8}, {10, 10, 10, 5}, {10, 10, 9, 7}, {10, 10, 8, 8}, {10, 9, 9, 8}, {9, 9, 9, 9}};
    std::sort(ranks.rbegin(), ranks.rend());
    return std::find(kRows.begin(), kRows.end(), ranks) != kRows.end();
}

TEST_CASE("2-4 attributes share all points like the wiki table, the weapon attribute meets the requirement")
{
    auto in = WarriorInput();
    in.weapons.push_back({100, kAxe, 9, true});
    std::mt19937 rng(1);
    std::vector<size_t> counts;
    for (int i = 0; i < 300; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.weapon_item_id == 100);
        REQUIRE(b.attributes.size() >= 2);
        CHECK(b.attributes.size() <= 4);
        CHECK(b.attributes[0].first == kAxe);
        CHECK(b.attributes[0].second >= 9);
        std::vector<int> ranks;
        for (const auto& a : b.attributes) ranks.push_back(a.second);
        CHECK(IsTableRow(ranks));
        counts.push_back(b.attributes.size());
    }
    for (const size_t n : {2u, 3u, 4u}) CHECK(std::count(counts.begin(), counts.end(), n) > 0);
}

TEST_CASE("below level 20 no rank can be raised any more")
{
    auto in = WarriorInput();
    in.level = 12;
    std::mt19937 rng(5);
    for (int i = 0; i < 100; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        int spent = 0;
        for (const auto& a : b.attributes) spent += RankCost(a.second);
        const int left = AttributePoints(in.level) - spent;
        for (const auto& a : b.attributes) {
            if (a.second < kMaxRank) CHECK(RankCost(a.second + 1) - RankCost(a.second) > left);
        }
    }
}

TEST_CASE("bar order: the elite, then attacks, defense, buffs and resurrection")
{
    auto in = WarriorInput();
    const int roles[] = {kRoleSupport, kRoleDefense, kRoleAttack};
    for (size_t i = 0; i < in.skills.size(); ++i) in.skills[i].role = roles[i % 3];
    std::mt19937 rng(6);
    for (int i = 0; i < 100; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(Find(in, b.skills[0])->elite);  // a support skill, still first
        int last = kRoleAttack;
        for (size_t slot = 1; slot < b.skills.size(); ++slot) {
            const uint32_t id = b.skills[slot];
            if (!id) continue;
            const int role = Find(in, id)->role;
            CHECK(role >= last);
            last = role;
        }
    }
}

TEST_CASE("an elite known only for another profession makes it the secondary")
{
    auto in = WarriorInput();
    for (auto& s : in.skills) s.elite = s.profession == kMonk && s.attribute == kProtection;
    std::mt19937 rng(8);
    for (int i = 0; i < 100; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.secondary == kMonk);
        CHECK(std::any_of(b.attributes.begin(), b.attributes.end(), [](const auto& a) { return a.first == kProtection; }));
    }
}

TEST_CASE("unlocked PvE skills fill slots, at most 3, never both Kurzick and Luxon version")
{
    auto in = WarriorInput();
    // Plenty of PvE skills so that the cap matters; 500/501 are one Kurzick/Luxon pair.
    for (uint32_t id = 500; id < 512; ++id) {
        Skill s{id, 0, kNone, false, kRoleSupport, true, id <= 501 ? 500u : 0u};
        in.skills.push_back(s);
    }
    std::mt19937 rng(9);
    int max_pve = 0;
    for (int i = 0; i < 300; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        int pve = 0;
        for (const uint32_t id : b.skills) pve += id >= 500 && id < 512 ? 1 : 0;
        max_pve = std::max(max_pve, pve);
        const bool kurzick = std::find(b.skills.begin(), b.skills.end(), 500u) != b.skills.end();
        const bool luxon = std::find(b.skills.begin(), b.skills.end(), 501u) != b.skills.end();
        CHECK_FALSE((kurzick && luxon));
    }
    CHECK(max_pve == kMaxPveSkills);
}

TEST_CASE("Sunspear and Kurzick/Luxon skills only of the primary or secondary profession")
{
    auto in = WarriorInput();
    // 600-603: Warrior, Monk, Ranger, Elementalist title skills; 604: one without profession.
    uint32_t id = 600;
    for (const int p : {kWarrior, kMonk, kRanger, kElementalist, 0}) in.skills.push_back({id++, p, kNone, false, kRoleSupport, true});
    std::mt19937 rng(12);
    std::array<int, 5> used{};
    for (int i = 0; i < 400; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);  // checks the profession of every skill on the bar
        for (const uint32_t s : b.skills) {
            if (s >= 600 && s <= 604) ++used[s - 600];
        }
    }
    for (const int n : used) CHECK(n > 0);
}

TEST_CASE("a weapon of another profession sets the secondary profession")
{
    auto in = WarriorInput();
    in.weapons.push_back({7, kMarksmanship, 9, false});
    std::mt19937 rng(2);
    for (int i = 0; i < 100; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.secondary == kRanger);
        CHECK(b.weapon_item_id == 7);
    }
}

TEST_CASE("the secondary is rolled 10% per profession, the primary's roll means none")
{
    auto in = WarriorInput();
    in.unlocked_professions = 0x7fe;  // all ten
    uint32_t id = 900;
    for (int p = 1; p <= 10; ++p) {
        in.skills.push_back({id++, p, kNone, false});
        for (const int a : ProfessionAttributes(p, false)) {
            if (a == kBeastMastery) continue;
            in.skills.push_back({id++, p, a, false});
            break;
        }
    }
    std::mt19937 rng(11);
    std::array<int, 11> counts{};
    constexpr int kRolls = 2000;
    for (int i = 0; i < kRolls; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        REQUIRE(b.secondary >= 0);
        REQUIRE(b.secondary <= 10);
        ++counts[b.secondary];
        if (b.secondary == 0) {
            for (const uint32_t s : b.skills) CHECK((!s || Find(in, s)->profession == kWarrior));
        }
    }
    CHECK(counts[kWarrior] == 0);
    for (int p = 0; p <= 10; ++p) {
        if (p == kWarrior) continue;
        CHECK(counts[p] > kRolls / 10 * 7 / 10);   // about 200 each
        CHECK(counts[p] < kRolls / 10 * 13 / 10);
    }
}

TEST_CASE("no secondary stays at 10% with few unlocked professions, a secondary always gets an attribute")
{
    const auto in = WarriorInput();  // Ranger, Monk and Elementalist unlocked
    std::mt19937 rng(5);
    std::array<int, 11> counts{};
    constexpr int kRolls = 2000;
    for (int i = 0; i < kRolls; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);  // also checks the secondary attribute
        ++counts[b.secondary];
    }
    CHECK(counts[0] > kRolls / 10 * 7 / 10);
    CHECK(counts[0] < kRolls / 10 * 13 / 10);
    for (const int p : {kRanger, kMonk, kElementalist}) CHECK(counts[p] > kRolls * 3 / 10 * 7 / 10);  // about 600 each
}

TEST_CASE("green and gold weapons are preferred, locked professions are skipped")
{
    auto in = WarriorInput();
    in.weapons.push_back({1, kSwords, 9, false});
    in.weapons.push_back({2, kAxe, 9, true});
    in.weapons.push_back({3, 41, 9, true});  // scythe: dervish is not unlocked
    std::mt19937 rng(3);
    for (int i = 0; i < 100; ++i) CHECK(Roll(in, rng).weapon_item_id == 2);
}

TEST_CASE("max damage weapons first, then gold, purple, blue, white")
{
    auto in = WarriorInput();
    Weapon white{1, kSwords, 9, false}, blue{2, kSwords, 9, false}, purple{3, kSwords, 9, false}, gold{4, kSwords, 9, false},
        max{5, kAxe, 9, false};
    white.tier = kWeaponTierWhite;
    blue.tier = kWeaponTierBlue;
    purple.tier = kWeaponTierPurple;
    gold.tier = kWeaponTierGold;
    std::mt19937 rng(21);
    in.weapons = {white, blue, purple, gold, max};
    for (int i = 0; i < 50; ++i) CHECK(Roll(in, rng).weapon_item_id == 5);
    in.weapons = {white, blue, purple, gold};
    for (int i = 0; i < 50; ++i) CHECK(Roll(in, rng).weapon_item_id == 4);
    in.weapons = {white, blue, purple};
    for (int i = 0; i < 50; ++i) CHECK(Roll(in, rng).weapon_item_id == 3);
    in.weapons = {white, blue};
    for (int i = 0; i < 50; ++i) CHECK(Roll(in, rng).weapon_item_id == 2);
    in.weapons = {white};
    for (int i = 0; i < 50; ++i) CHECK(Roll(in, rng).weapon_item_id == 1);
}

TEST_CASE("an attribute without known skills is not picked; no weapon still gives a build")
{
    auto in = WarriorInput();
    in.skills.erase(std::remove_if(in.skills.begin(), in.skills.end(), [](const Skill& s) { return s.attribute == kTactics; }), in.skills.end());
    std::mt19937 rng(4);
    for (int i = 0; i < 200; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.weapon_item_id == 0);
        for (const auto& a : b.attributes) CHECK(a.first != kTactics);
    }
}

TEST_CASE("at most one weapon attribute, also with a weapon elite or without a weapon")
{
    auto in = WarriorInput();
    for (auto& s : in.skills) s.elite = s.attribute == kAxe;  // only an Axe elite
    std::mt19937 rng(10);
    // No weapon: Axe (the elite's) is the only weapon attribute, never Swordsmanship next to it.
    for (int i = 0; i < 200; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        for (const auto& a : b.attributes) CHECK(a.first != kSwords);
    }
    // A preferred sword does not fit the Axe elite, so the axe is used.
    in.weapons.push_back({1, kSwords, 9, true});
    in.weapons.push_back({2, kAxe, 9, false});
    for (int i = 0; i < 100; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.weapon_item_id == 2);  // only the axe allows the elite
    }
}

TEST_CASE("weapon skills only with a weapon of their type, never with a staff")
{
    auto in = WarriorInput();
    // Monk skills with weapon requirements: a spear attack, a melee attack and a bow attack.
    for (const auto& [id, req] : {std::tuple{500u, kReqSpear}, std::tuple{501u, kReqAxe | kReqHammer | kReqSword},
                                  std::tuple{502u, kReqBow}}) {
        Skill s{id, kMonk, kNone, false};
        s.weapon_req = req;
        in.skills.push_back(s);
    }
    const auto weapon_reqs = [&](const Build& b) {
        std::vector<uint32_t> out;
        for (const uint32_t id : b.skills) {
            const auto* s = id ? Find(in, id) : nullptr;
            if (s && s->weapon_req) out.push_back(s->weapon_req);
        }
        return out;
    };
    std::mt19937 rng(12);
    // An axe: only the melee attack fits.
    in.weapons.push_back({1, kAxe, 9, true, WeaponTypeBit(2)});
    for (int i = 0; i < 200; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        for (const uint32_t req : weapon_reqs(b)) CHECK((req & kReqAxe) != 0);
    }
    // A Fire Magic staff: none of them.
    in.weapons = {{2, kFire, 9, true, WeaponTypeBit(26)}};
    for (int i = 0; i < 200; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.weapon_item_id == 2);
        CHECK(weapon_reqs(b).empty());
    }
    // No weapon: never two that need different weapon types.
    in.weapons.clear();
    for (int i = 0; i < 300; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        uint32_t shared = kAnyWeaponType;
        for (const uint32_t req : weapon_reqs(b)) shared &= req;
        CHECK(shared != 0);
    }
}

TEST_CASE("Warrior and Paragon bars get an energy skill and 1-4 adrenaline skills")
{
    auto in = WarriorInput();
    // Many adrenaline skills so that the cap matters, two energy skills of the secondaries.
    for (auto& s : in.skills) s.adrenaline = s.profession == kWarrior && !s.elite;
    for (uint32_t id = 300; id < 310; ++id) {
        Skill s{id, kWarrior, id % 2 ? kTactics : kNone, false};
        s.adrenaline = true;
        in.skills.push_back(s);
    }
    for (const auto& [id, prof, attribute] : {std::tuple{200u, kElementalist, kFire}, std::tuple{201u, kMonk, kNone}}) {
        Skill s{id, prof, attribute, false};
        s.energy = true;
        in.skills.push_back(s);
    }
    in.weapons.push_back({100, kAxe, 9, true});
    std::mt19937 rng(11);
    std::vector<int> counts;
    for (int i = 0; i < 300; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(b.weapon_item_id == 100);
        // The secondary is rolled first: an energy skill whenever the rolled one has one.
        if (b.secondary == kElementalist || b.secondary == kMonk) {
            CHECK(std::any_of(b.skills.begin(), b.skills.end(), [](uint32_t id) { return id == 200 || id == 201; }));
        }
        counts.push_back(static_cast<int>(std::count_if(b.skills.begin(), b.skills.end(), [&](uint32_t id) {
            const auto* s = id ? Find(in, id) : nullptr;
            return s && s->adrenaline;
        })));
    }
    CHECK(*std::min_element(counts.begin(), counts.end()) >= 1);
    for (const int n : {1, 2, 3, 4}) CHECK(std::count(counts.begin(), counts.end(), n) > 0);

    // Other primaries: no adrenaline cap, no energy skill needed.
    in.primary = kMonk;
    in.unlocked_professions |= 1u << kWarrior;
    for (int i = 0; i < 50; ++i) CheckRules(in, Roll(in, rng));
}

namespace {

// Reads a template code back (format of the game's template codes).
struct DecodedTemplate {
    int type = 0, version = 0, primary = 0, secondary = 0;
    std::vector<std::pair<int, int>> attributes;
    std::array<uint32_t, 8> skills{};
    size_t bits_left = 0;  // after the end bit
};

DecodedTemplate DecodeTemplate(const std::string& code)
{
    static const std::string kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<int> bits;
    for (const char c : code) {
        const auto v = kBase64.find(c);
        REQUIRE(v != std::string::npos);
        for (int b = 0; b < 6; ++b) bits.push_back(static_cast<int>(v >> b) & 1);
    }
    size_t pos = 0;
    auto read = [&](int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            REQUIRE(pos < bits.size());
            v |= static_cast<uint32_t>(bits[pos++]) << i;
        }
        return v;
    };
    DecodedTemplate t;
    t.type = static_cast<int>(read(4));
    t.version = static_cast<int>(read(4));
    const int prof_bits = static_cast<int>(read(2)) * 2 + 4;
    t.primary = static_cast<int>(read(prof_bits));
    t.secondary = static_cast<int>(read(prof_bits));
    const int count = static_cast<int>(read(4));
    const int attr_bits = static_cast<int>(read(4)) + 4;
    for (int i = 0; i < count; ++i) {
        const int id = static_cast<int>(read(attr_bits));
        t.attributes.emplace_back(id, static_cast<int>(read(4)));
    }
    const int skill_bits = static_cast<int>(read(4)) + 8;
    for (auto& s : t.skills) s = read(skill_bits);
    CHECK(read(1) == 0);  // end bit
    t.bits_left = bits.size() - pos;
    return t;
}

}

TEST_CASE("template codes: game format, attributes sorted, no padding beyond the last character")
{
    Build b;
    b.ok = true;
    b.primary = kWarrior;
    b.secondary = kMonk;
    b.attributes = {{kAxe, 12}, {kTactics, 10}, {kHealing, 8}};  // weapon attribute first, as the roller writes them
    b.skills = {1, 312, 2, 3, 280, 281, 0, 0};
    const std::string code = TemplateCode(b);
    const auto t = DecodeTemplate(code);
    CHECK(t.type == 14);
    CHECK(t.version == 0);
    CHECK(t.primary == kWarrior);
    CHECK(t.secondary == kMonk);
    CHECK(t.attributes == std::vector<std::pair<int, int>>{{kHealing, 8}, {kAxe, 12}, {kTactics, 10}});
    CHECK(t.skills == b.skills);
    CHECK(t.bits_left < 6);
    CHECK(code.size() == 22);  // GWCA's encoder wrote 27 characters for this build

    // Paragon/Dervish with a high skill id: wider fields.
    b.primary = 9;
    b.secondary = 10;
    b.attributes = {{37, 12}, {43, 8}, {40, 10}};
    b.skills[6] = 3000;
    const auto t2 = DecodeTemplate(TemplateCode(b));
    CHECK(t2.primary == 9);
    CHECK(t2.secondary == 10);
    CHECK(t2.attributes == std::vector<std::pair<int, int>>{{37, 12}, {40, 10}, {43, 8}});
    CHECK(t2.skills == b.skills);
    CHECK(t2.bits_left < 6);

    // Every rolled build round-trips.
    auto in = WarriorInput();
    in.weapons.push_back({100, kAxe, 9, true});
    std::mt19937 rng(12);
    for (int i = 0; i < 50; ++i) {
        const auto r = Roll(in, rng);
        REQUIRE(r.ok);
        const auto d = DecodeTemplate(TemplateCode(r));
        auto sorted = r.attributes;
        std::sort(sorted.begin(), sorted.end());
        CHECK(d.attributes == sorted);
        CHECK(d.skills == r.skills);
        CHECK(d.bits_left < 6);
    }
}

TEST_CASE("Beast Mastery skills only with the pet skill, never without it")
{
    auto in = WarriorInput();
    in.weapons.push_back({7, kMarksmanship, 9, false});  // ranger secondary
    const uint32_t pet = 900;
    for (const int a : {kBeastMastery, kBeastMastery, kBeastMastery}) in.skills.push_back({static_cast<uint32_t>(in.skills.size() + 1), kRanger, a, false});
    std::mt19937 rng(7);
    auto count_bm = [&](const Build& b, uint32_t pet_id) {
        int n = 0;
        for (const uint32_t id : b.skills) {
            const auto* s = id ? Find(in, id) : nullptr;
            if (s && s->attribute == kBeastMastery && id != pet_id) ++n;
        }
        return n;
    };
    // Pet skill unknown: no Beast Mastery at all.
    for (int i = 0; i < 100; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        CHECK(count_bm(b, 0) == 0);
        for (const auto& a : b.attributes) CHECK(a.first != kBeastMastery);
    }
    // Pet skill known: on the bar whenever another Beast Mastery skill is.
    in.skills.push_back({pet, kRanger, kBeastMastery, false});
    in.pet_skill = pet;
    int with_bm = 0;
    for (int i = 0; i < 300; ++i) {
        const auto b = Roll(in, rng);
        CheckRules(in, b);
        if (count_bm(b, pet) > 0) {
            ++with_bm;
            CHECK(std::find(b.skills.begin(), b.skills.end(), pet) != b.skills.end());
        }
    }
    CHECK(with_bm > 0);
}
