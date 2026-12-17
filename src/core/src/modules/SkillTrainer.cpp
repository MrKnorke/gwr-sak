// Skill Trainer: all skills of the game, filtered by profession, known and unlocked (normal, elite and PvE skills) and where to
// get it. Elites name their capture boss (table of the World Map), normal skills a skill trainer the World
// Map has seen. A double click travels to that town, or to the nearest outpost.
#include "BuiltinModules.h"
#include "SkillTrainerApi.h"
#include "TravelApi.h"
#include "WorldMapEliteData.h"
#include "game/GameText.h"
#include "game/PartyWindow.h"
#include "game/WikiCache.h"
#include "worldmap/TraderLogic.h"

#include <gwr/I18n.h>
#include <gwr/Log.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GWCA.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>
#include <unordered_set>

#include <Windows.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gwr::core {

inline namespace skill_trainer_impl {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kMaxSkillId = 3600;

// --- the game's skill list control (GmCtlSkList.cpp), as GWToolbox "hide known skills" does it:
// the list of a skill trainer or tome adds each skill with frame message 0x47; wparam[1] & 3 marks a skill
// the character already knows. Dropping that message means the row is never created.

std::atomic<bool> g_hide_known{true};
GW::UI::UIInteractionCallback g_sklist_func = nullptr;
GW::UI::UIInteractionCallback g_sklist_ret = nullptr;

void __cdecl OnSkillList(GW::UI::InteractionMessage* message, void* wparam, void* lparam)
{
    GW::Hook::EnterHook();
    if (message && message->message_id == GW::UI::UIMessage::kFrameMessage_0x47 && wparam && g_hide_known.load() &&
        (static_cast<const uint32_t*>(wparam)[1] & 0x3) != 0) {
        GW::Hook::LeaveHook();
        return;
    }
    g_sklist_ret(message, wparam, lparam);
    GW::Hook::LeaveHook();
}

void InstallSkillListHook()
{
    if (g_sklist_func) return;
    const uintptr_t assertion = GW::Scanner::FindAssertion("GmCtlSkList.cpp", "!obj", 0xc71, 0);
    const uintptr_t func = assertion ? GW::Scanner::ToFunctionStart(assertion) : 0;
    if (!func) {
        log::Warn("[skill_trainer] skill list callback not found: known skills stay in the trainer list");
        return;
    }
    g_sklist_func = reinterpret_cast<GW::UI::UIInteractionCallback>(func);
    if (GW::Hook::CreateHook(&g_sklist_func, &OnSkillList, &g_sklist_ret) != 0) {
        log::Warn("[skill_trainer] could not hook the skill list callback");
        g_sklist_func = nullptr;
        return;
    }
    GW::Hook::EnableHooks(g_sklist_func);
    log::Info("[skill_trainer] skill list callback hooked");
}

void RemoveSkillListHook()
{
    if (!g_sklist_func) return;
    GW::Hook::DisableHooks(g_sklist_func);
    GW::Hook::RemoveHook(g_sklist_func);
    g_sklist_func = nullptr;
}

// The two states the game's trainer list shows: "Bekannt" (Known) = this character has learnt the skill,
// its own skill bit field; "Freigeschaltet" (Unlocked) = unlocked on the account but not learnt by this
// character. Unlocked on the account alone does not make a skill known.
bool IsKnown(uint32_t id)
{
    if (const auto* world = GW::GetWorldContext(); world && world->unlocked_character_skills.valid()) {
        const auto& bits = world->unlocked_character_skills;
        if (id / 32 < bits.size() && (bits[id / 32] >> (id % 32) & 1u)) return true;
    }
    return GW::SkillbarMgr::GetIsSkillLearnt(static_cast<GW::Constants::SkillID>(id));
}
constexpr const char* kProfessionShort[] = {"-", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};

struct SkillTrainerSettings {
    bool prof_primary = true;     // skills of your primary profession
    bool prof_secondary = true;   // skills of your secondary profession
    bool prof_other = false;      // skills of all other professions
    int known_view = 2;         // learnt or bought by this character: 0 all, 1 only known, 2 only not known (default: hide what you know)
    int campaign_filter = 0;      // 0 all campaigns, else campaign + 1 (6 = bonus)
    int unlocked_filter = 0;      // unlocked on the account: 0 all, 1 only unlocked, 2 only not unlocked
    bool hide_in_dialog = true;   // learnt skills are hidden in the game's skill trainer dialog
};

struct Row {
    uint32_t skill_id = 0;
    std::string name;
    uint32_t profession = 0;
    uint32_t campaign = 0;
    bool elite = false;
    bool pve = false;
    bool unlocked = false;
    bool known = false;
    uint32_t map_id = 0;  // where to go, 0 for unknown
    std::string where;    // boss or trainer
    const char* race = nullptr;  // EotN people for PvE skills
};

const char* CampaignName(uint32_t c)
{
    switch (c) {
    case 0: return TR("Core");
    case 1: return TR("Prophecies");
    case 2: return TR("Factions");
    case 3: return TR("Nightfall");
    case 4: return TR("Eye of the North");
    default: return TR("Bonus");
    }
}

std::string Lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Where the PvE-only skills are learnt (GW wiki "List of PvE-only skills"). Names are English; the row is
// matched against the English skill name, so this works in every game language.
enum class PveKind { Quest, HeroTrainer, Allegiance, Lightbringer, Sunspear };
struct PveLoc {
    const char* skill;
    PveKind kind;
    const char* detail;  // quest name, or NPC names
    GW::Constants::MapID map;
    const char* race = nullptr;  // Eye of the North people the skill comes from
};

constexpr auto kKamadan = GW::Constants::MapID::Kamadan_Jewel_of_Istan_outpost;
constexpr auto kTarnished = GW::Constants::MapID::Tarnished_Haven_outpost;
constexpr auto kRataSum = GW::Constants::MapID::Rata_Sum_outpost;
constexpr auto kBattledepths = GW::Constants::MapID::Battledepths_Level_1;
constexpr auto kCentral = GW::Constants::MapID::Central_Transfer_Chamber_outpost;
constexpr auto kGunnar = GW::Constants::MapID::Gunnars_Hold_outpost;
constexpr auto kSifhalla = GW::Constants::MapID::Sifhalla_outpost;
constexpr auto kEotN = GW::Constants::MapID::Eye_of_the_North_outpost;
constexpr auto kOlafstead = GW::Constants::MapID::Olafstead_outpost;
constexpr auto kHeltzer = GW::Constants::MapID::House_zu_Heltzer_outpost;

constexpr const char* kHeroTrainers = "Pikin, Shiloh, Libeh";
constexpr const char* kBureaucrats = "Kurzick Bureaucrat / Luxon Scavenger";

constexpr PveLoc kPveLocations[] = {
    // Allegiance skills (Factions): Kurzick Bureaucrat / Luxon Scavenger, after the first allegiance rank.
    {"\"Save Yourselves!\"", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Aura of Holy Might", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Elemental Lord", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Ether Nightmare", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Selfless Spirit", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Shadow Sanctuary", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Signet of Corruption", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Spear of Fury", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Summon Spirits", PveKind::Allegiance, kBureaucrats, kHeltzer},
    {"Triple Shot", PveKind::Allegiance, kBureaucrats, kHeltzer},
    // Nightfall: Lightbringer and Sunspear titles, and the hero skill trainers.
    {"Lightbringer Signet", PveKind::Lightbringer, "Seeker of Whispers", GW::Constants::MapID::Chantry_of_Secrets_outpost},
    {"Lightbringer's Gaze", PveKind::Lightbringer, "Seeker of Whispers", GW::Constants::MapID::Chantry_of_Secrets_outpost},
    {"Sunspear Rebirth Signet", PveKind::Sunspear, "Runduk", GW::Constants::MapID::Sunspear_Great_Hall_outpost},
    {"\"There's Nothing to Fear!\"", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Critical Agility", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Cry of Pain", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Eternal Aura", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Intensity", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Necrosis", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Never Rampage Alone", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Seed of Life", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Vampirism", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    {"Whirlwind Attack", PveKind::HeroTrainer, kHeroTrainers, kKamadan},
    // Asura skill quests.
    {"Air of Superiority", PveKind::Quest, "The Path to Revelations", kTarnished, "Asura"},
    {"Asuran Scan", PveKind::Quest, "The Cipher of Grenth", kTarnished, "Asura"},
    {"Mental Block", PveKind::Quest, "The Cipher of Balthazar", kTarnished, "Asura"},
    {"Mindbender", PveKind::Quest, "O Brave New World", GW::Constants::MapID::Vloxs_Falls, "Asura"},
    {"Pain Inverter", PveKind::Quest, "Spoiler-related Cipher", kTarnished, "Asura"},
    {"Radiation Field", PveKind::Quest, "The Cipher of Dwayna", kTarnished, "Asura"},
    {"Smooth Criminal", PveKind::Quest, "The Cipher of Melandru", kTarnished, "Asura"},
    {"Technobabble", PveKind::Quest, "The Cipher of Lyssa", kTarnished, "Asura"},
    {"Summon Ice Imp", PveKind::Quest, "Polymock: Defeat Necromancer Volumandus", kRataSum, "Asura"},
    {"Summon Mursaat", PveKind::Quest, "Polymock: Defeat Master Hoff", kRataSum, "Asura"},
    {"Summon Naga Shaman", PveKind::Quest, "Polymock: Defeat Dune Teardrinker", kRataSum, "Asura"},
    {"Summon Ruby Djinn", PveKind::Quest, "Polymock: Defeat Grulhammer Silverfist", kRataSum, "Asura"},
    // Deldrimor skill quests.
    {"\"By Ural's Hammer!\"", PveKind::Quest, "Attack on Jalis's Camp", kBattledepths, "Deldrimor"},
    {"Great Dwarf Weapon", PveKind::Quest, "Attack on Jalis's Camp", kBattledepths, "Deldrimor"},
    {"\"Don't Trip!\"", PveKind::Quest, "Krak's Cavalry", kSifhalla, "Deldrimor"},
    {"Alkar's Alchemical Acid", PveKind::Quest, "The Destroyer Challenge (High Priest Alkar)", kCentral, "Deldrimor"},
    {"Breath of the Great Dwarf", PveKind::Quest, "Destructive Research (High Priest Alkar)", kCentral, "Deldrimor"},
    {"Light of Deldrimor", PveKind::Quest, "Destructive Research (High Priest Alkar)", kCentral, "Deldrimor"},
    {"Black Powder Mine", PveKind::Quest, "In the Service of Revenge", kBattledepths, "Deldrimor"},
    {"Great Dwarf Armor", PveKind::Quest, "In the Service of Revenge", kBattledepths, "Deldrimor"},
    {"Brawling Headbutt", PveKind::Quest, "Punch the Clown (Kilroy Stonekin)", kGunnar, "Deldrimor"},
    {"Ear Bite", PveKind::Quest, "The Throwdown in a Norn Town", kGunnar, "Deldrimor"},
    {"Low Blow", PveKind::Quest, "The Throwdown in a Norn Town", kGunnar, "Deldrimor"},
    {"Drunken Master", PveKind::Quest, "Deeprunner's Map", GW::Constants::MapID::Umbral_Grotto_outpost, "Deldrimor"},
    {"Dwarven Stability", PveKind::Quest, "The Big Unfriendly Jotun (Undrath Blastrock)", kSifhalla, "Deldrimor"},
    {"Snow Storm", PveKind::Quest, "The Big Unfriendly Jotun (Undrath Blastrock)", kSifhalla, "Deldrimor"},
    // Ebon Vanguard skill quests.
    {"Deft Strike", PveKind::Quest, "Mano a Norn-o", kEotN, "Ebon Vanguard"},
    {"Ebon Battle Standard of Courage", PveKind::Quest, "Be Very, Very Quiet... (Vael)", GW::Constants::MapID::Grothmar_Wardowns, "Ebon Vanguard"},
    {"Ebon Battle Standard of Honor", PveKind::Quest, "The Smell of Titan in the Morning (Captain Langmar)", GW::Constants::MapID::Grothmar_Wardowns, "Ebon Vanguard"},
    {"Ebon Battle Standard of Wisdom", PveKind::Quest, "Forgotten Relics (Sergeant Weststar)", GW::Constants::MapID::Dalada_Uplands, "Ebon Vanguard"},
    {"Ebon Escape", PveKind::Quest, "Service: In Defense of the Eye", kEotN, "Ebon Vanguard"},
    {"Ebon Vanguard Assassin Support", PveKind::Quest, "Service: Practice, Dummy", kEotN, "Ebon Vanguard"},
    {"Ebon Vanguard Sniper Support", PveKind::Quest, "Falling Out (Corpse of Brave Brent Poltroon)", GW::Constants::MapID::Dalada_Uplands, "Ebon Vanguard"},
    {"Signet of Infection", PveKind::Quest, "The Hunting of the Charr", GW::Constants::MapID::Sacnoth_Valley, "Ebon Vanguard"},
    {"Sneak Attack", PveKind::Quest, "Plan A", GW::Constants::MapID::Grothmar_Wardowns, "Ebon Vanguard"},
    {"Tryptophan Signet", PveKind::Quest, "Forbidden Fruit", GW::Constants::MapID::Grothmar_Wardowns, "Ebon Vanguard"},
    {"Weakness Trap", PveKind::Quest, "Single Ugly Grawl Seeks Same for Mindless Destruction in Ascalon", GW::Constants::MapID::Sacnoth_Valley, "Ebon Vanguard"},
    {"Winds", PveKind::Quest, "Charr Invaders (Artificer Mullenix)", kEotN, "Ebon Vanguard"},
    // Norn skill quests.
    {"\"Dodge This!\"", PveKind::Quest, "Final Round: Fight!", kGunnar, "Norn"},
    {"\"Finish Him!\"", PveKind::Quest, "Final Round: Fight!", kGunnar, "Norn"},
    {"A Touch of Guile", PveKind::Quest, "Final Round: Fight!", kGunnar, "Norn"},
    {"\"I Am Unstoppable!\"", PveKind::Quest, "Cold as Ice", kSifhalla, "Norn"},
    {"\"I Am the Strongest!\"", PveKind::Quest, "Truthseeker", kGunnar, "Norn"},
    {"\"You Are All Weaklings!\"", PveKind::Quest, "Prenuptial Disagreement (Olaf Olafson)", kOlafstead, "Norn"},
    {"\"You Move Like a Dwarf!\"", PveKind::Quest, "Worthy Deeds (Done Dirt Cheap) (Sif Shadowhunter)", kSifhalla, "Norn"},
    {"Club of a Thousand Bears", PveKind::Quest, "Bear Club for Men / Bear Club for Women", GW::Constants::MapID::Varajar_Fells, "Norn"},
    {"Feel No Pain", PveKind::Quest, "The Great Norn Alemoot (Olaf Olafson)", kOlafstead, "Norn"},
    // Norn elite blessings, all from Hogni Truthseeker in Drakkar Lake.
    {"Ursan Blessing", PveKind::Quest, "A Hunter's Pride (Hogni Truthseeker)", GW::Constants::MapID::Drakkar_Lake, "Norn"},
    {"Raven Blessing", PveKind::Quest, "Shadows in the Night (Hogni Truthseeker)", GW::Constants::MapID::Drakkar_Lake, "Norn"},
    {"Volfen Blessing", PveKind::Quest, "Leader of the Pack (Hogni Truthseeker)", GW::Constants::MapID::Drakkar_Lake, "Norn"},
};

#include "PlayerSkills.inc"
#include "PlayerSkillIds.inc"

std::string PveWhere(const PveLoc& l)
{
    switch (l.kind) {
    case PveKind::Quest: return std::string(TR("Quest")) + ": " + l.detail;
    case PveKind::HeroTrainer: return std::string(TR("Hero skill trainer")) + ": " + l.detail;
    case PveKind::Allegiance: return l.detail;
    case PveKind::Lightbringer: return std::string(l.detail) + " (" + TR("Lightbringer title") + ")";
    case PveKind::Sunspear: return std::string(l.detail) + " (" + TR("Sunspear title") + ")";
    }
    return {};
}

class SkillTrainer final : public sdk::ModuleBase<SkillTrainerSettings> {
public:
    SkillTrainer() : ModuleBase("skill_trainer") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(560, 460), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Skill Trainer##gwr"), visible)) {
            const auto now = Clock::now();
            if (now >= next_scan_) {
                next_scan_ = now + std::chrono::seconds(3);
                Scan();
            }
            if (DrawFilters()) {
                RequestSave();
                next_scan_ = {};
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##skill_search", TR("Search skill"), &search_);
            if (ImGui::BeginTabBar("##skill_tabs")) {
                if (ImGui::BeginTabItem(TR("Skills"))) {
                    DrawTable(0);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(TR("Elite skills"))) {
                    DrawTable(1);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(TR("PvE skills"))) {
                    DrawTable(2);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }

    void __cdecl Initialize() override { InstallSkillListHook(); }

    void __cdecl Terminate() override { RemoveSkillListHook(); }

    void OnSettingsLoaded() override { g_hide_known = settings_.hide_in_dialog; }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Hide learnt skills at skill trainers"), &settings_.hide_in_dialog)) {
            g_hide_known = settings_.hide_in_dialog;
            RequestSave();
        }
        if (DrawFilters()) RequestSave();
    }

private:
    // 0 all, 1 yes, 2 no.
    static bool Tri(const char* label, int* v)
    {
        const char* items[] = {TR("All"), TR("Yes"), TR("No")};
        ImGui::SetNextItemWidth(90);
        const bool c = ImGui::Combo(label, v, items, 3);
        return c;
    }

    bool DrawFilters()
    {
        bool c = ImGui::Checkbox(TR("Primary profession"), &settings_.prof_primary);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Secondary profession"), &settings_.prof_secondary);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Other professions"), &settings_.prof_other);
        c |= Tri(TR("Known##flt"), &settings_.known_view);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Learnt by this character"));
        ImGui::SameLine();
        c |= Tri(TR("Unlocked##flt"), &settings_.unlocked_filter);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Unlocked on the account"));
        ImGui::SameLine();
        {
            const char* items[] = {TR("All"), TR("Core"), TR("Prophecies"), TR("Factions"), TR("Nightfall"), TR("Eye of the North"), TR("Bonus")};
            ImGui::SetNextItemWidth(140);
            c |= ImGui::Combo(TR("Campaign##flt"), &settings_.campaign_filter, items, 7);
        }
        return c;
    }

    // The first skill trainer seen in a town of the skill's campaign (any town for Core skills).
    const skill_trainers::Trainer* TrainerFor(uint32_t campaign) const
    {
        for (const auto& t : trainers_) {
            const auto* info = GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(t.map_id));
            if (!info) continue;
            if (campaign == 0 || static_cast<uint32_t>(info->campaign) == campaign) return &t;
        }
        return nullptr;
    }

    void Scan()
    {
        rows_.clear();
        const auto* me = GW::Agents::GetControlledCharacter();
        if (!me) return;
        trainers_ = skill_trainers::Seen();
        const uint32_t p1 = static_cast<uint32_t>(me->primary), p2 = static_cast<uint32_t>(me->secondary);
        static const std::unordered_set<std::string_view> player(std::begin(kPlayerSkills), std::end(kPlayerSkills));
        static const std::unordered_set<std::string_view> pve_only(std::begin(kPveOnlySkills), std::end(kPveOnlySkills));
        static const std::unordered_set<uint32_t> unused = [] {
            std::unordered_set<uint32_t> u;
            for (const auto id : GW::Constants::unused_skill_ids) u.insert(static_cast<uint32_t>(id));
            // No player skills either, named here in case the whitelist ever lets them through: an NPC
            // skill (Lawrence Crafton), a Wintersday event skill and one that never made it into the game.
            for (const auto id : {GW::Constants::SkillID::Ebon_Vanguard_Battle_Standard_of_Power,
                                  GW::Constants::SkillID::Icicles, GW::Constants::SkillID::Energy_Font})
                u.insert(static_cast<uint32_t>(id));
            return u;
        }();
        static const std::unordered_map<std::string_view, uint32_t> real_id = [] {
            std::unordered_map<std::string_view, uint32_t> m;
            for (const auto& p : kPlayerSkillIds) m.emplace(p.name, p.id);
            return m;
        }();

        // One entry per player skill. The skill table holds monster, NPC and leftover copies under the
        // English name of a player skill (Liquid Flame, Steam, Glyph of Immolation, ...): those fold into
        // one row, shown under the real skill's id (its name, campaign), and the skill counts as known if
        // any copy is. Kurzick and Luxon versions of one skill are two skills (title tells them apart).
        struct Entry {
            uint32_t id;
            bool known;
            bool unlocked;
        };
        std::vector<Entry> entries;
        std::unordered_map<std::string, size_t> by_name;
        bool decoding = false;
        for (uint32_t id = 1; id < kMaxSkillId; ++id) {
            if (unused.contains(id)) continue;
            const auto sid = static_cast<GW::Constants::SkillID>(id);
            const auto* s = GW::SkillbarMgr::GetSkillConstantData(sid);
            if (!s || !s->IsPlayable() || s->IsPvP()) continue;
            const uint32_t prof = static_cast<uint32_t>(s->profession);
            if (prof > 10) continue;
            // Bounty (heroes, NPCs), scrolls, environment, item and disguise "skills" are no skills to learn.
            switch (static_cast<uint32_t>(s->type)) {
            case 0: case 1: case 2: case 18: case 23: case 24: case 25: case 29: continue;
            default: break;
            }
            const std::string& en = game_text::SkillName(id, game_text::kEnglish);
            if (en.empty()) {
                decoding = true;
                continue;
            }
            if (!player.contains(en)) continue;  // monster, NPC, mission, unused or unreleased skill
            const bool pve = pve_only.contains(en);
            if (prof == 0 && !pve) continue;     // Resurrection Signet and the other common skills
            if (en == "Signet of Capture") continue;
            const bool known = IsKnown(id);
            // A skill the character knows is unlocked on the account as well.
            const bool unlocked = known || GW::SkillbarMgr::GetIsSkillUnlocked(sid);
            const bool faction = s->title == static_cast<uint16_t>(GW::Constants::TitleID::Kurzick) ||
                                 s->title == static_cast<uint16_t>(GW::Constants::TitleID::Luxon);
            const auto real = faction ? real_id.end() : real_id.find(en);
            // A copy may carry another title than the real skill: fold by the real id where there is one.
            const std::string key = real != real_id.end() ? "#" + std::to_string(real->second) : en + '\x1f' + std::to_string(s->title);
            const auto [it, inserted] = by_name.try_emplace(key, entries.size());
            if (inserted) {
                entries.push_back({id, known, unlocked});
            }
            else {
                entries[it->second].known |= known;
                entries[it->second].unlocked |= unlocked;
            }
            if (real != real_id.end() && real->second == id) entries[it->second].id = id;
        }
        if (decoding) next_scan_ = Clock::now() + std::chrono::milliseconds(500);  // names still coming in

        for (const Entry& entry : entries) {
            const uint32_t id = entry.id;
            const auto* s = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(id));
            const uint32_t prof = static_cast<uint32_t>(s->profession);
            const std::string en = game_text::SkillName(id, game_text::kEnglish);
            const bool pve = pve_only.contains(en);
            const bool mine = prof == 0 ? true : prof == p1 ? settings_.prof_primary : prof == p2 ? settings_.prof_secondary : settings_.prof_other;
            if (!mine) continue;
            const std::string& name = game_text::SkillName(id);
            if (name.empty() || name == " ") continue;  // still decoding
            const bool unlocked = entry.unlocked;
            const bool known = entry.known;
            if (settings_.known_view && (settings_.known_view == 1) != known) continue;
            if (settings_.unlocked_filter && (settings_.unlocked_filter == 1) != unlocked) continue;
            if (settings_.campaign_filter && std::min<uint32_t>(static_cast<uint32_t>(s->campaign), 5) + 1 != static_cast<uint32_t>(settings_.campaign_filter)) continue;
            Row r;
            r.skill_id = id;
            r.name = name;
            // Faction skills exist once per alliance (e.g. Shadow Refuge): name the title behind them.
            if (s->title == static_cast<uint16_t>(GW::Constants::TitleID::Kurzick)) r.name += " (Kurzick)";
            else if (s->title == static_cast<uint16_t>(GW::Constants::TitleID::Luxon)) r.name += " (Luxon)";
            r.profession = prof;
            r.campaign = static_cast<uint32_t>(s->campaign);
            r.elite = s->IsElite();
            r.pve = pve;
            r.unlocked = unlocked;
            r.known = known;
            // Elites with a boss to capture them from go to the elites, PvE-only or not (Over the Limit from
            // Abaddon's Cursed, Soul Taker, Seven Weapons Stance ...). The Norn blessings are elite PvE skills
            // too but have no boss: they stay PvE, learnt by quest.
            bool boss = false;
            if (r.elite) {
                for (const auto& e : world_map_data::elite_boss_locations) {
                    if (static_cast<uint32_t>(e.skill_id) != id) continue;
                    r.map_id = static_cast<uint32_t>(e.map_id);
                    r.where = e.boss_name;
                    r.pve = false;
                    boss = true;
                    break;
                }
            }
            if (!boss && r.pve) {
                for (const auto& l : kPveLocations) {
                    if (en != l.skill) continue;
                    r.map_id = static_cast<uint32_t>(l.map);
                    r.where = PveWhere(l);
                    r.race = l.race;
                    break;
                }
            }
            else if (!r.elite) {
                if (const auto* t = TrainerFor(r.campaign)) {
                    r.map_id = t->map_id;
                    r.where = t->name;
                }
            }
            rows_.push_back(std::move(r));
        }
        std::ranges::sort(rows_, [](const Row& a, const Row& b) {
            return a.campaign != b.campaign ? a.campaign < b.campaign : a.profession != b.profession ? a.profession < b.profession : a.name < b.name;
        });
    }

    // kind: 0 normal skills, 1 elites (boss captures), 2 PvE skills (elite ones too: the Norn blessings).
    void DrawTable(int kind)
    {
        if (!ImGui::BeginTable("##skill_table", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Skill"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Class"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn(TR("Campaign"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn(TR("Where"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(TR("Status"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableHeadersRow();
        const std::string needle = Lower(search_);
        for (const Row& r : rows_) {
            if (kind == 1 ? (!r.elite || r.pve) : kind == 2 ? !r.pve : (r.elite || r.pve)) continue;
            if (!needle.empty() && Lower(r.name).find(needle) == std::string::npos) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(r.skill_id));
            ImGui::PushStyleColor(ImGuiCol_Text, party_window::ProfessionColor(r.profession));
            const bool can_go = r.map_id != 0;
            ImGui::Selectable(r.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
            const bool dbl = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            ImGui::PopStyleColor();
            if (ImGui::BeginPopupContextItem("##skill_ctx")) {
                if (ImGui::MenuItem(TR("Travel"), nullptr, false, can_go)) travel_api::TravelToMap(r.map_id);
                if (ImGui::MenuItem(TR("Wiki"))) wiki_cache::Open(game_text::SkillName(r.skill_id, game_text::kEnglish));
                ImGui::EndPopup();
            }
            ImGui::PopID();
            if (ImGui::IsItemHovered() && !ImGui::IsPopupOpen("##skill_ctx")) {
                ImGui::SetTooltip("%s", can_go ? TR("Double-click: travel there") : TR("No place known yet. Skill trainers show up once the World Map has seen them."));
            }
            if (dbl && can_go) travel_api::TravelToMap(r.map_id);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(r.race ? r.race : kProfessionShort[r.profession]);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(CampaignName(r.campaign));
            ImGui::TableNextColumn();
            if (can_go) {
                const std::string& map = game_text::MapName(r.map_id);
                ImGui::Text("%s%s%s", r.where.c_str(), r.where.empty() ? "" : ", ", map.c_str());
            }
            else {
                ImGui::TextDisabled("%s", r.pve ? TR("Quest or title reward") : TR("Unknown"));
            }
            ImGui::TableNextColumn();
            // One state per skill, as the game's trainer list shows it.
            if (r.known) {
                ImGui::TextColored(ImVec4(0.5f, 0.8f, 1.0f, 1.0f), "%s", TR("Known"));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("This character has learnt the skill."));
            }
            else if (r.unlocked) {
                ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "%s", TR("Unlocked"));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Unlocked on the account, not learnt by this character yet."));
            }
            else {
                ImGui::TextDisabled("%s", TR("Locked"));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Not unlocked on the account yet."));
            }
        }
        ImGui::EndTable();
    }

    std::vector<Row> rows_;
    std::vector<skill_trainers::Trainer> trainers_;
    std::string search_;
    Clock::time_point next_scan_{};
};

}  // namespace skill_trainer_impl

sdk::IModule* CreateSkillTrainer()
{
    return new SkillTrainer();
}

}  // namespace gwr::core
