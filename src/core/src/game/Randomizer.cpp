// Randomizer: rolls a random build for you or one of your heroes (rules in RandomizeLogic.h),
// picks a weapon from your bags (max damage first, then gold, purple, blue, white), equips it
// when "Equip weapon" is on and loads the template.
#include "Randomizer.h"
#include "../modules/RandomizeLogic.h"
#include "BuildLoader.h"
#include "GameText.h"

#include <gwr/I18n.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace randomize_impl {

namespace rnd = gwr::randomize;
using Clock = std::chrono::steady_clock;
using GW::Constants::SkillID;

constexpr uint32_t kLastSkillId = static_cast<uint32_t>(SkillID::Dhuums_Covenant_Broken);

constexpr const char* kProfessions[] = {"None", "Warrior", "Ranger", "Monk", "Necromancer", "Mesmer",
                                        "Elementalist", "Assassin", "Ritualist", "Paragon", "Dervish"};

const char* ProfessionName(int p)
{
    return p >= 0 && p <= 10 ? TR(kProfessions[p]) : "?";
}

std::string AttributeName(int attribute)
{
    const auto* info = GW::SkillbarMgr::GetAttributeConstantData(static_cast<GW::Constants::Attribute>(attribute));
    if (info) {
        const auto& name = game_text::DecodeId(info->name_id);
        if (!name.empty()) return name;
    }
    return std::format("#{}", attribute);
}

const GW::ProfessionState* ProfessionStateOf(uint32_t agent_id)
{
    const auto* world = GW::GetWorldContext();
    if (!world || !world->party_profession_states.valid()) return nullptr;
    for (const auto& s : world->party_profession_states) {
        if (s.agent_id == agent_id) return &s;
    }
    return nullptr;
}

struct Target {
    uint32_t agent_id = 0;
    uint32_t hero_id = 0;  // 0 = you
};

struct TargetState {
    int primary = 0;
    int secondary = 0;
    int level = 0;
    uint32_t unlocked_professions = 0;
};

// Professions and level of you or a hero. In an outpost heroes are no agents in the world
// (GetAgentByID gives nothing), so their data comes from the party and profession lists.
std::optional<TargetState> StateOf(const Target& t)
{
    TargetState s;
    const auto* agent = GW::Agents::GetAgentByID(t.agent_id);
    const auto* living = agent ? agent->GetAsAgentLiving() : nullptr;
    const auto* prof = ProfessionStateOf(t.agent_id);
    if (living) {
        s.primary = static_cast<int>(living->primary);
        s.secondary = static_cast<int>(living->secondary);
        s.level = living->level;
    }
    else if (prof) {
        s.primary = static_cast<int>(prof->primary);
        s.secondary = static_cast<int>(prof->secondary);
    }
    if (prof) s.unlocked_professions = prof->unlocked_professions;
    if (t.hero_id) {
        const auto* world = GW::GetWorldContext();
        const GW::HeroInfo* info = nullptr;
        if (world && world->hero_info.valid()) {
            for (const auto& h : world->hero_info) {
                if (static_cast<uint32_t>(h.hero_id) == t.hero_id) info = &h;
            }
        }
        if (!s.level) {
            const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
            if (party && party->heroes.valid()) {
                for (const auto& h : party->heroes) {
                    if (h.agent_id == t.agent_id) s.level = static_cast<int>(h.level);
                }
            }
        }
        if (info) {
            if (!s.primary) s.primary = static_cast<int>(info->primary);
            if (!living && !prof) s.secondary = static_cast<int>(info->secondary);
            if (!s.level) s.level = static_cast<int>(info->level);
        }
        // Heroes can take any profession as secondary.
        for (uint32_t p = 1; p <= 10; ++p) s.unlocked_professions |= 1u << p;
    }
    if (s.primary <= 0 || s.primary > 10) return std::nullopt;
    if (!s.level) s.level = 20;
    return s;
}

bool IsPreferred(const GW::Item* item)
{
    const bool green = (item->interaction & 0x10) != 0;
    const bool purple = (item->interaction & 0x400000) != 0;
    const bool gold = (item->interaction & 0x20000) != 0;
    return green || (gold && !purple);
}

const GW::ItemModifier* Modifier(const GW::Item* item, uint32_t identifier)
{
    for (size_t i = 0; item->mod_struct && i < item->mod_struct_size; ++i) {
        if (item->mod_struct[i].identifier() == identifier) return &item->mod_struct[i];
    }
    return nullptr;
}

// Backpack, belt pouch, bags and equipment pack: no storage, nothing equipped.
bool IsInventoryBag(const GW::Bag* bag)
{
    if (!bag) return false;
    const auto id = bag->bag_id();
    return id >= GW::Constants::Bag::Backpack && id <= GW::Constants::Bag::Equipment_Pack;
}

// Tier of a weapon that is no max damage weapon: by rarity (green counts as gold).
int RarityTier(const GW::Item* item)
{
    if ((item->interaction & 0x10) != 0) return rnd::kWeaponTierGold;      // green
    if ((item->interaction & 0x400000) != 0) return rnd::kWeaponTierPurple;
    if ((item->interaction & 0x20000) != 0) return rnd::kWeaponTierGold;
    if (item->single_item_name && item->single_item_name[0] == 0xA3F) return rnd::kWeaponTierBlue;
    return rnd::kWeaponTierWhite;
}

// Attribute of a martial weapon type, for weapons without a requirement mod.
int TypeAttribute(int item_type)
{
    using A = GW::Constants::Attribute;
    switch (item_type) {
    case 2: return static_cast<int>(A::AxeMastery);
    case 5: return static_cast<int>(A::Marksmanship);
    case 15: return static_cast<int>(A::HammerMastery);
    case 27: return static_cast<int>(A::Swordsmanship);
    case 32: return static_cast<int>(A::DaggerMastery);
    case 35: return static_cast<int>(A::ScytheMastery);
    case 36: return static_cast<int>(A::SpearMastery);
    default: return rnd::kNone;  // staffs and wands: the attribute comes from the mod only
    }
}

// A weapon whose attribute is known, with its tier (max damage first, then by rarity), or nullopt.
std::optional<rnd::Weapon> AsWeapon(const GW::Item* item)
{
    if (!item) return std::nullopt;
    const int type = static_cast<int>(item->type);
    const int base = rnd::BaseMaxDamage(type);
    if (base == 0) return std::nullopt;
    const GW::ItemModifier* damage = Modifier(item, 0xA7A8);  // arg1 max, arg2 min damage
    const GW::ItemModifier* req = Modifier(item, 0x2798);     // arg1 attribute, arg2 requirement
    const int attribute = req ? static_cast<int>(req->arg1()) : TypeAttribute(type);
    const int requirement = req ? static_cast<int>(req->arg2() & 0xF) : 0;
    if (rnd::AttributeProfession(attribute) == 0) return std::nullopt;
    const bool max_damage = damage && req && static_cast<int>(damage->arg1()) >= base;
    rnd::Weapon w{item->item_id, attribute, requirement, max_damage && IsPreferred(item), rnd::WeaponTypeBit(type)};
    w.tier = max_damage ? rnd::kWeaponTierMaxDamage : RarityTier(item);
    return w;
}

struct Pending {
    Target target;
    int secondary = 0;
    uint32_t weapon_item_id = 0;
    GW::SkillbarMgr::SkillTemplate tmpl{};
    std::string code;
    int stage = 0;  // 0 secondary, 1 wait for secondary, 2 weapon, 3 template, 4 check attributes
    int loads = 0;
    Clock::time_point since{};
};

constexpr int kTemplateLoads = 3;

// Whether the agent has the template's skills and attribute ranks (base ranks, no runes).
bool TemplateApplied(uint32_t agent_id, const GW::SkillbarMgr::SkillTemplate& tmpl)
{
    const GW::Skillbar* bar = GW::SkillbarMgr::GetSkillbar(agent_id);
    if (!bar) return false;
    for (size_t i = 0; i < 8; ++i) {
        if (bar->skills[i].skill_id != tmpl.skills[i]) return false;
    }
    const auto* world = GW::GetWorldContext();
    if (!world || !world->attributes.valid()) return false;
    for (const auto& party : world->attributes) {
        if (party.agent_id != agent_id) continue;
        for (uint32_t i = 0; i < tmpl.attributes_count; ++i) {
            const auto id = static_cast<uint32_t>(tmpl.attribute_ids[i]);
            if (id >= std::size(party.attribute) || party.attribute[id].level_base != tmpl.attribute_values[i]) return false;
        }
        return true;
    }
    return false;
}

bool IsCharmAnimal(SkillID id)
{
    return id == SkillID::Charm_Animal || id == SkillID::Charm_Animal_Codex || id == SkillID::Charm_Animal1 || id == SkillID::Charm_Animal2;
}

bool IsResurrection(SkillID id)
{
    switch (id) {
    case SkillID::Resurrection_Signet: case SkillID::Unyielding_Aura: case SkillID::Light_of_Dwayna: case SkillID::Resurrect:
    case SkillID::Rebirth: case SkillID::Restore_Life: case SkillID::Vengeance: case SkillID::Resurrect_Party:
    case SkillID::Flesh_of_My_Flesh: case SkillID::Restoration: case SkillID::Resurrection_Chant: case SkillID::Lively_Was_Naomei:
    case SkillID::Renew_Life: case SkillID::Death_Pact_Signet: case SkillID::We_Shall_Return: case SkillID::Signet_of_Return:
    case SkillID::Sunspear_Rebirth_Signet: case SkillID::Eternal_Aura: return true;
    default: return false;
    }
}

// Skills that give the caster energy or lower its energy costs. The skill data has no flag
// for it, so this is a list; the roller only puts them on Warrior and Paragon bars when
// their attribute is invested (or they have none).
bool IsEnergySkill(SkillID id)
{
    switch (id) {
    // Mesmer
    case SkillID::Energy_Tap: case SkillID::Energy_Drain: case SkillID::Power_Drain: case SkillID::Power_Leech:
    case SkillID::Drain_Enchantment: case SkillID::Inspired_Enchantment: case SkillID::Inspired_Hex:
    case SkillID::Revealed_Enchantment: case SkillID::Revealed_Hex: case SkillID::Mantra_of_Recall:
    case SkillID::Ether_Signet: case SkillID::Channeling: case SkillID::Waste_Not_Want_Not: case SkillID::Ether_Lord:
    case SkillID::Ether_Prodigy:
    // Necromancer
    case SkillID::Offering_of_Blood: case SkillID::Signet_of_Lost_Souls:
    // Elementalist
    case SkillID::Fire_Attunement: case SkillID::Water_Attunement: case SkillID::Air_Attunement:
    case SkillID::Earth_Attunement: case SkillID::Elemental_Attunement: case SkillID::Ether_Renewal:
    case SkillID::Glyph_of_Energy: case SkillID::Glyph_of_Lesser_Energy: case SkillID::Energy_Boon: case SkillID::Ether_Prism:
    // Monk
    case SkillID::Blessed_Signet: case SkillID::Zealots_Fire: case SkillID::Zealous_Benediction:
    // Ranger, Assassin
    case SkillID::Storm_Chaser: case SkillID::Energizing_Wind: case SkillID::Critical_Eye:
    // Ritualist
    case SkillID::Spirit_Siphon: case SkillID::Boon_of_Creation: case SkillID::Offering_of_Spirit:
    case SkillID::Spirit_Channeling: case SkillID::Energetic_Was_Lee_Sa:
    // Dervish
    case SkillID::Zealous_Renewal: case SkillID::Zealous_Vow:
    // Paragon
    case SkillID::Leaders_Zeal: case SkillID::Energizing_Chorus: case SkillID::Energizing_Finale: case SkillID::Zealous_Anthem:
    // PvE
    case SkillID::Ebon_Battle_Standard_of_Wisdom: return true;
    default: return false;
    }
}

// PvE-only skills of the Sunspear, Lightbringer, Kurzick/Luxon and Eye of the North titles.
bool IsTitleSkill(const GW::Skill& s)
{
    using GW::Constants::TitleID;
    if (!s.IsPvE()) return false;
    switch (static_cast<TitleID>(s.title)) {
    case TitleID::Sunspear: case TitleID::Lightbringer: case TitleID::Kurzick: case TitleID::Luxon:
    case TitleID::Asuran: case TitleID::Deldrimor: case TitleID::Vanguard: case TitleID::Norn: return true;
    default: return false;
    }
}

// Sunspear and Kurzick/Luxon skills keep their profession: the roller only uses them when it
// is the build's primary or secondary.
bool IsProfessionBoundTitleSkill(const GW::Skill& s)
{
    using GW::Constants::TitleID;
    switch (static_cast<TitleID>(s.title)) {
    case TitleID::Sunspear: case TitleID::Kurzick: case TitleID::Luxon: return true;
    default: return false;
    }
}

// Kurzick and Luxon version of the same skill share a group: never both on one bar.
uint32_t AllegianceGroup(SkillID id)
{
    static constexpr std::pair<SkillID, SkillID> kPairs[] = {
        {SkillID::Shadow_Sanctuary_kurzick, SkillID::Shadow_Sanctuary_luxon},
        {SkillID::Ether_Nightmare_kurzick, SkillID::Ether_Nightmare_luxon},
        {SkillID::Signet_of_Corruption_kurzick, SkillID::Signet_of_Corruption_luxon},
        {SkillID::Elemental_Lord_kurzick, SkillID::Elemental_Lord_luxon},
        {SkillID::Selfless_Spirit_kurzick, SkillID::Selfless_Spirit_luxon},
        {SkillID::Triple_Shot_kurzick, SkillID::Triple_Shot_luxon},
        {SkillID::Save_Yourselves_kurzick, SkillID::Save_Yourselves_luxon},
        {SkillID::Aura_of_Holy_Might_kurzick, SkillID::Aura_of_Holy_Might_luxon},
        {SkillID::Spear_of_Fury_kurzick, SkillID::Spear_of_Fury_luxon},
        {SkillID::Summon_Spirits_kurzick, SkillID::Summon_Spirits_luxon},
    };
    for (const auto& [kurzick, luxon] : kPairs) {
        if (id == kurzick || id == luxon) return static_cast<uint32_t>(kurzick);
    }
    return 0;
}

// The skill data's target byte, learned from the data: hexes always hit a foe, stances
// always the caster.
struct TargetCodes {
    int foe = -1;
    int self = -1;
};

TargetCodes LearnTargetCodes()
{
    std::array<int, 256> hex{}, stance{};
    for (uint32_t id = 1; id <= kLastSkillId; ++id) {
        const GW::Skill* s = GW::SkillbarMgr::GetSkillConstantData(static_cast<SkillID>(id));
        if (!s || static_cast<uint32_t>(s->skill_id) != id || !s->IsPlayable()) continue;
        if (s->type == GW::Constants::SkillType::Hex) ++hex[s->target];
        if (s->type == GW::Constants::SkillType::Stance) ++stance[s->target];
    }
    const auto mode = [](const std::array<int, 256>& counts) {
        const auto it = std::max_element(counts.begin(), counts.end());
        return *it > 0 ? static_cast<int>(it - counts.begin()) : -1;
    };
    return {mode(hex), mode(stance)};
}

// Front of the bar: attacks and everything aimed at a foe; middle: heals, protection,
// stances and wards; back: buffs (enchantments on yourself, shouts, chants, spirits, ...)
// and resurrection.
int SkillRole(const GW::Skill& s, const TargetCodes& codes)
{
    using T = GW::Constants::SkillType;
    if (IsResurrection(s.skill_id)) return rnd::kRoleSupport;
    if (codes.foe >= 0 && s.target == codes.foe) return rnd::kRoleAttack;
    switch (s.type) {
    case T::Attack: case T::PetAttack: case T::Hex: case T::Trap: case T::Well: case T::Condition: return rnd::kRoleAttack;
    case T::Stance: case T::Ward: return rnd::kRoleDefense;
    case T::Enchantment:  // on an ally it protects, on yourself it is a buff
        return s.target != 0 && s.target != codes.self ? rnd::kRoleDefense : rnd::kRoleSupport;
    case T::Spell: case T::Signet: case T::Skill: case T::Skill2: return rnd::kRoleDefense;
    default: return rnd::kRoleSupport;
    }
}

}

struct Randomizer::Impl {
    Impl() : rng_(std::random_device{}()) {}
    RandomizerOptions settings_;

    void Update()
    {
        if (!pending_) return;
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) {
            pending_.reset();
            return;
        }
        auto& p = *pending_;
        const auto now = Clock::now();
        if (now < p.since) return;
        const auto state = StateOf(p.target);
        if (!state) {
            pending_.reset();
            return;
        }
        switch (p.stage) {
        case 0:
            if ((settings_.load_template || force_) && state->secondary != p.secondary && p.secondary != 0) {
                const uint32_t id = p.target.agent_id;
                const auto prof = static_cast<GW::Constants::Profession>(p.secondary);
                GW::GameThread::Enqueue([id, prof] { GW::SkillbarMgr::ChangeSecondProfession(id, prof); });
                p.stage = 1;
                p.since = now;
                return;
            }
            p.stage = 2;
            return;
        case 1:
            if (state->secondary == p.secondary) {
                p.stage = 2;
                p.since = now + std::chrono::milliseconds(150);
            }
            else if (now - p.since > std::chrono::seconds(3)) {
                sdk::Toast(sdk::LogLevel::Warn, TR("Could not change the secondary profession"));
                pending_.reset();
            }
            return;
        case 2:
            if (p.weapon_item_id && (settings_.equip_weapon || force_)) {
                const uint32_t item_id = p.weapon_item_id;
                const uint32_t agent_id = p.target.hero_id ? p.target.agent_id : 0;
                GW::GameThread::Enqueue([item_id, agent_id] {
                    const GW::Item* item = GW::Items::GetItemById(item_id);
                    if (item && IsInventoryBag(item->bag)) GW::Items::EquipItem(item, agent_id);
                });
                p.since = now + std::chrono::milliseconds(250);
            }
            p.stage = 3;
            return;
        case 3: {
            if (!settings_.load_template && !force_) {
                pending_.reset();
                return;
            }
            // The template code goes the same way as a pasted one: skills and attributes.
            const uint32_t id = p.target.agent_id;
            auto tmpl = p.tmpl;
            GW::GameThread::Enqueue([id, tmpl, code = p.code]() mutable {
                bool ok = !code.empty() && GW::SkillbarMgr::LoadSkillTemplate(id, code.c_str());
                if (!ok) ok = GW::SkillbarMgr::LoadSkillTemplate(id, tmpl);  // same build without the code
                if (!ok) sdk::Toast(sdk::LogLevel::Warn, TR("The game refused the template"));
            });
            ++p.loads;
            p.stage = 4;
            p.since = now + std::chrono::milliseconds(1000);
            return;
        }
        case 4:
            if (TemplateApplied(p.target.agent_id, p.tmpl)) {
                pending_.reset();
            }
            else if (p.loads < kTemplateLoads) {
                p.stage = 3;  // the game sometimes drops part of it right after a profession or weapon change
            }
            else {
                sdk::Toast(sdk::LogLevel::Warn, TR("Skills or attributes could not be set"));
                pending_.reset();
            }
            return;
        default: pending_.reset(); return;
        }
    }

    bool Draw(bool* visible)
    {
        changed_ = false;
        if (!*visible) return false;
        ImGui::SetNextWindowSize(ImVec2(420, 360), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Randomize##gwr"), visible)) {
            ImGui::End();
            return false;
        }
        const auto targets = Targets();
        if (selected_ >= static_cast<int>(targets.size())) selected_ = 0;
        ImGui::SetNextItemWidth(200 * sdk::Scale());
        if (ImGui::BeginCombo("##target", targets.empty() ? "-" : TargetName(targets[static_cast<size_t>(selected_)]).c_str())) {
            for (size_t i = 0; i < targets.size(); ++i) {
                if (ImGui::Selectable(TargetName(targets[i]).c_str(), selected_ == static_cast<int>(i))) selected_ = static_cast<int>(i);
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const bool outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
        if (ui::PrimaryButton(TR("Randomize"), "refresh", ImVec2(0, 0), outpost && !targets.empty() && !pending_)) {
            Roll(targets[static_cast<size_t>(selected_)]);
        }
        if (!outpost) ui::HelpTooltip(TR("Builds can only be changed in an outpost."));
        if (ImGui::Checkbox(TR("Equip weapon"), &settings_.equip_weapon)) changed_ = true;
        ImGui::SameLine();
        if (ImGui::Checkbox(TR("Load template"), &settings_.load_template)) changed_ = true;
        const bool has_build = build_.ok && !code_.empty();
        ImGui::BeginDisabled(!has_build);
        if (ImGui::Button(TR("Save"))) {
            save_request_ = SaveRequest{std::format("Random {}-{}", ProfessionName(build_.primary), ProfessionName(build_.secondary ? build_.secondary : static_cast<int>(last_secondary_))), code_};
        }
        ImGui::SetItemTooltip("%s", TR("Save this build in the build library."));
        ImGui::SameLine();
        ImGui::BeginDisabled(!outpost || pending_.has_value());
        if (ImGui::Button(TR("Use"))) Use();
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::Separator();
        DrawResult();
        ImGui::End();
        return changed_;
    }

    bool changed_ = false;

    static std::vector<Target> Targets()
    {
        std::vector<Target> out;
        const GW::AgentLiving* me = GW::Agents::GetControlledCharacter();
        if (!me) return out;
        out.push_back({me->agent_id, 0});
        const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
        if (party && party->heroes.valid()) {
            for (const auto& h : party->heroes) {
                if (h.owner_player_id == me->login_number) out.push_back({h.agent_id, static_cast<uint32_t>(h.hero_id)});
            }
        }
        return out;
    }

    static std::string TargetName(const Target& t)
    {
        return t.hero_id ? build_loader::HeroName(t.hero_id) : TR("You");
    }

    static void AddWeapons(const GW::Bag* bag, std::vector<rnd::Weapon>& out)
    {
        if (!bag || !bag->items.valid()) return;
        for (const GW::Item* item : bag->items) {
            if (!item || !IsInventoryBag(item->bag)) continue;
            if (auto w = AsWeapon(item)) out.push_back(*w);
        }
    }

    void Roll(const Target& target)
    {
        const auto state = StateOf(target);
        if (!state) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Could not read the professions of this character"));
            return;
        }

        rnd::Input in;
        in.primary = state->primary;
        in.current_secondary = state->secondary;
        in.level = state->level;
        in.unlocked_professions = state->unlocked_professions;
        in.unlocked_professions |= 1u << static_cast<uint32_t>(in.current_secondary);

        // The build always fits a weapon from the bags; "Equip weapon" only decides whether it is
        // equipped. Only the inventory (backpack, belt pouch, bags, equipment pack): no storage,
        // nothing equipped.
        for (auto id = GW::Constants::Bag::Backpack; id <= GW::Constants::Bag::Equipment_Pack; ++id) AddWeapons(GW::Items::GetBag(id), in.weapons);

        const TargetCodes codes = LearnTargetCodes();
        for (uint32_t id = 1; id <= kLastSkillId; ++id) {
            const auto skill_id = static_cast<SkillID>(id);
            const GW::Skill* s = GW::SkillbarMgr::GetSkillConstantData(skill_id);
            if (!s || static_cast<uint32_t>(s->skill_id) != id || !s->IsPlayable() || s->IsPvP()) continue;
            const int prof = static_cast<int>(s->profession);
            const bool pve = IsTitleSkill(*s);
            if (!pve && (prof <= 0 || prof > 10)) continue;
            if (IsCharmAnimal(skill_id)) continue;  // never: Comfort Animal brings the pet
            const bool known = target.hero_id ? GW::SkillbarMgr::GetIsSkillUnlocked(skill_id) : GW::SkillbarMgr::GetIsSkillLearnt(skill_id);
            if (!known) continue;
            rnd::Skill skill;
            if (pve) {
                // No attribute, rank from the title. Sunspear and Kurzick/Luxon skills only with
                // their profession as primary or secondary; the others fit every build.
                const int pve_prof = IsProfessionBoundTitleSkill(*s) && prof > 0 && prof <= 10 ? prof : 0;
                skill = {id, pve_prof, rnd::kNone, false, SkillRole(*s, codes), true, AllegianceGroup(skill_id)};
            } else {
                skill = {id, prof, static_cast<int>(s->attribute), s->IsElite(), SkillRole(*s, codes)};
            }
            skill.adrenaline = s->adrenaline > 0;
            skill.energy = IsEnergySkill(skill_id);
            skill.weapon_req = s->weapon_req;
            in.skills.push_back(skill);
        }

        in.pet_skill = static_cast<uint32_t>(SkillID::Comfort_Animal);
        build_ = rnd::Roll(in, rng_);
        target_ = target;
        if (!build_.ok) {
            sdk::Toast(sdk::LogLevel::Warn, TR("No build found for these professions and skills"));
            return;
        }
        weapon_name_.clear();
        if (const GW::Item* item = GW::Items::GetItemById(build_.weapon_item_id)) {
            const wchar_t* enc = item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
            if (enc) weapon_name_ = enc;
        }

        // No secondary rolled: the character keeps its current one (the game cannot remove
        // it); the build uses none of its skills or attributes, so loading it resets them.
        rnd::Build loaded = build_;
        if (!loaded.secondary) loaded.secondary = in.current_secondary;

        GW::SkillbarMgr::SkillTemplate tmpl{};
        tmpl.primary = static_cast<GW::Constants::Profession>(loaded.primary);
        tmpl.secondary = static_cast<GW::Constants::Profession>(loaded.secondary);
        auto attributes = build_.attributes;
        std::sort(attributes.begin(), attributes.end());  // by id, like the code
        tmpl.attributes_count = static_cast<uint32_t>(std::min<size_t>(attributes.size(), 12));
        for (uint32_t i = 0; i < tmpl.attributes_count; ++i) {
            tmpl.attribute_ids[i] = static_cast<GW::Constants::Attribute>(attributes[i].first);
            tmpl.attribute_values[i] = static_cast<uint32_t>(attributes[i].second);
        }
        for (size_t i = 0; i < 8; ++i) tmpl.skills[i] = static_cast<SkillID>(build_.skills[i]);
        // Own encoder: GWCA's pads short builds with extra 'A's and the game refuses those codes.
        code_ = rnd::TemplateCode(loaded);

        pending_ = Pending{target, loaded.secondary, build_.weapon_item_id, tmpl, code_, 0, 0, Clock::now()};
        last_ = *pending_;
        last_secondary_ = loaded.secondary;
        force_ = false;
    }

    // Applies the shown build again: weapon and template, whatever the checkboxes say.
    void Use()
    {
        if (!build_.ok || !last_.target.agent_id) return;
        force_ = true;
        pending_ = last_;
        pending_->stage = 0;
        pending_->loads = 0;
        pending_->since = Clock::now();
    }

    void DrawResult()
    {
        if (!build_.ok) {
            ui::TextSecondary("%s", TR("Pick yourself or a hero and roll a random build."));
            return;
        }
        ui::Heading(std::format("{} - {}/{}", TargetName(target_), ProfessionName(build_.primary), ProfessionName(build_.secondary)).c_str(), ui::kFontSizeTitle);
        if (build_.weapon_item_id) {
            const std::string& name = weapon_name_.empty() ? std::string() : game_text::Decode(weapon_name_);
            ImGui::Text("%s %s", TR("Weapon:"), name.empty() ? "..." : name.c_str());
            if (!settings_.equip_weapon) {
                ImGui::SameLine();
                ui::TextSecondary("%s", TR("(not equipped)"));
            }
        }
        else {
            ui::TextSecondary("%s", TR("No usable weapon in your bags."));
        }
        ImGui::Spacing();
        for (const auto& [attribute, rank] : build_.attributes) ImGui::BulletText("%s: %d", AttributeName(attribute).c_str(), rank);
        ImGui::Spacing();
        for (const uint32_t id : build_.skills) {
            if (!id) continue;
            const auto& name = game_text::SkillName(id);
            ImGui::BulletText("%s", name.empty() ? "..." : name.c_str());
        }
        if (!code_.empty()) {
            ImGui::Spacing();
            ImGui::TextDisabled("%s", code_.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Copy"))) ImGui::SetClipboardText(code_.c_str());
        }
    }

    std::mt19937 rng_;
    int selected_ = 0;
    rnd::Build build_;
    Target target_;
    std::wstring weapon_name_;
    std::string code_;
    std::optional<Pending> pending_;
    Pending last_;
    bool force_ = false;
    int last_secondary_ = 0;
    std::optional<SaveRequest> save_request_;
};

Randomizer::Randomizer() : impl_(std::make_unique<Impl>()) {}
Randomizer::~Randomizer() = default;
void Randomizer::Update() { impl_->Update(); }
std::optional<SaveRequest> Randomizer::TakeSaveRequest()
{
    auto r = std::move(impl_->save_request_);
    impl_->save_request_.reset();
    return r;
}
bool Randomizer::Draw(bool* visible, RandomizerOptions& options)
{
    impl_->settings_ = options;
    const bool changed = impl_->Draw(visible);
    options = impl_->settings_;
    return changed;
}

}
