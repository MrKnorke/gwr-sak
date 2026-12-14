// The pre-Searing quests of the Guild Wars Wiki's "List of Prophecies quests" (Ascalon (pre-Searing)):
// who gives them, where, and which quests must be done first. The World Map shows a figure at each giver.
#pragma once

#include <cstdint>

#include <GWCA/Constants/Maps.h>

namespace gwr::pre_searing_data {

using M = GW::Constants::MapID;

struct Quest {
    const char* name;      // English quest name
    const char* giver;     // English NPC name
    GW::Constants::MapID map;
    bool primary;
    // Quests of which one must be done first ('|'-separated, "" = none); "@Test" = any profession test.
    const char* requires_one_of;
};

inline constexpr Quest kQuests[] = {
    {"A Bastion In the North", "Ben Wolfson", M::Lakeside_County, false, "Across the Wall"},
    {"A Gift for Althea", "Captain Osric", M::Lakeside_County, false, ""},
    {"A Mesmer's Burden", "Lady Althea", M::Lakeside_County, false, "@Test"},
    {"A Monk's Mission", "Brother Mhenlo", M::Ashford_Abbey_outpost, false, "@Test"},
    {"A New Elementalist Trainer", "Haversdan", M::Lakeside_County, false, "Further Adventures"},
    {"A New Mesmer Trainer", "Haversdan", M::Lakeside_County, false, "Further Adventures"},
    {"A New Monk Trainer", "Haversdan", M::Lakeside_County, false, "Further Adventures"},
    {"A New Necromancer Trainer", "Haversdan", M::Lakeside_County, false, "Further Adventures"},
    {"A New Ranger Trainer", "Haversdan", M::Lakeside_County, false, "Further Adventures"},
    {"A New Warrior Trainer", "Haversdan", M::Lakeside_County, false, "Further Adventures"},
    {"A Second Profession", "Armin Saberlin", M::Ascalon_City_pre_searing, true, "@Test"},
    {"A Test of Marksmanship", "Ivor Trueshot", M::Regent_Valley_pre_Searing, false, ""},
    {"Across the Wall", "Gate Guard Torin", M::Lakeside_County, false, ""},
    {"Adventure with an Ally", "Lina the Healer", M::Lakeside_County, false, "@Test"},
    {"Bandit Raid", "Baron Egan", M::Ascalon_City_pre_searing, false, ""},
    {"Charr at the Gate", "Prince Rurik", M::Ascalon_City_pre_searing, false, ""},
    {"Charr in the Catacombs", "Prince Rurik", M::Ascalon_City_pre_searing, false, "Trouble in the Woods"},
    {"Charr in the Tunnels", "Lieutenant Greywind", M::Piken_Square_pre_Searing_outpost, false, "Long Thought Forgotten"},
    {"Domination Magic", "Vassar", M::Foibles_Fair_outpost, false, ""},
    {"Elementalist Test", "Howland the Elementalist", M::Lakeside_County, true, "War Preparations"},
    {"Further Adventures", "Haversdan", M::Lakeside_County, true, "@Test"},
    {"Getting Started in Guild Wars", "Town Crier", M::Ascalon_City_pre_searing, true, ""},
    {"Grawl Invasion", "Warmaster Grast", M::Green_Hills_County, false, "@Test"},
    {"Gwen's Flute", "Gwen", M::Lakeside_County, false, ""},
    {"Little Thom's Big Cloak", "Alison the Tanner", M::Lakeside_County, false, ""},
    {"Long Thought Forgotten", "Adept Mullenix", M::Piken_Square_pre_Searing_outpost, false, "A Bastion In the North"},
    {"Mesmer Test", "Sebedoh the Mesmer", M::Lakeside_County, true, "War Preparations"},
    {"Message from a Friend", "Town Crier", M::Ascalon_City_pre_searing, false, ""},
    {"Monk Test", "Ciglo the Monk", M::Lakeside_County, true, "War Preparations"},
    {"Necromancer Test", "Verata the Necromancer", M::Lakeside_County, true, "War Preparations"},
    {"Opposition to the King", "Devona", M::Lakeside_County, false, "Unsettling Rumors"},
    {"Poor Tenant", "Namar", M::Ascalon_City_pre_searing, false, ""},
    {"Protection Prayers", "Grazden the Protector", M::Green_Hills_County, false, ""},
    {"Ranger Test", "Artemis the Ranger", M::Lakeside_County, true, "War Preparations"},
    {"Rites of Remembrance", "Necromancer Munne", M::The_Catacombs, false, ""},
    {"The Accursed Path", "Oberan the Reviled", M::The_Catacombs, false, ""},
    {"The Blessings of Balthazar", "Brother Mhenlo", M::Ashford_Abbey_outpost, false, ""},
    {"The Egg Hunter", "Duke Gaban", M::Lakeside_County, false, ""},
    {"The Elementalist Experiment", "Elementalist Aziure", M::Wizards_Folly, false, "@Test"},
    {"The Hunter's Horn", "Chantalle the Troubadour", M::Lakeside_County, false, ""},
    {"The Necromancer's Novice", "Necromancer Munne", M::The_Catacombs, false, "@Test"},
    {"The Orchard", "Mary Malone", M::Regent_Valley_pre_Searing, false, ""},
    {"The Path to Glory", "Armin Saberlin", M::Ascalon_City_pre_searing, true, "A Second Profession"},
    {"The Poison Devourer", "Baron Egan", M::Ascalon_City_pre_searing, false, "@Test"},
    {"The Power of Blood", "Kasha Blackblood", M::Green_Hills_County, false, ""},
    {"The Prize Moa Bird", "Pitney", M::Lakeside_County, false, "The Worm Problem"},
    {"The Ranger's Companion", "Master Ranger Nente", M::Regent_Valley_pre_Searing, false, "@Test"},
    {"The Rogue's Replacement", "Old Mac", M::Lakeside_County, false, "A Mesmer's Burden"},
    {"The Scourge Beneath", "Devona", M::Piken_Square_pre_Searing_outpost, false, "Charr in the Tunnels"},
    {"The Supremacy of Air", "Ralena Stormbringer", M::Foibles_Fair_outpost, false, ""},
    {"The True King", "Duke Barradin", M::The_Barradin_Estate_outpost, false, "Trouble in the Woods"},
    {"The Vineyard Problem", "Little Thom", M::The_Barradin_Estate_outpost, false, ""},
    {"The Wayward Wizard", "Sandre Elek", M::Ascalon_City_pre_searing, false, ""},
    {"The Worm Problem", "Pitney", M::Lakeside_County, false, ""},
    {"Tithe for Ashford Abbey", "Devona", M::Lakeside_County, false, "Unsettling Rumors"},
    {"Trouble in the Woods", "Town Crier", M::Ascalon_City_pre_searing, false, "@Test"},
    {"Unnatural Growths", "Aidan", M::Wizards_Folly, false, ""},
    {"Unsettling Rumors", "Devona", M::Lakeside_County, true, "@Test"},
    {"Vanguard Annihilation: Bandits", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Annihilation: Charr", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Annihilation: Undead", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Bounty: Blazefiend Griefblade", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Bounty: Countess Nadya", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Bounty: Utini Wupwup", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Rescue: Farmer Hamnet", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Rescue: Footman Tate", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"Vanguard Rescue: Save the Ascalonian Noble", "Lieutenant Langmar", M::Ascalon_City_pre_searing, false, ""},
    {"War Preparations", "Sir Tydus", M::Ascalon_City_pre_searing, true, ""},
    {"Warrior Test", "Van the Warrior", M::Lakeside_County, true, "War Preparations"},
    {"Warrior's Challenge", "Duke Barradin", M::The_Barradin_Estate_outpost, false, ""},
};

// Skill trainers of pre-Searing (wiki pages of the NPCs and presearing.com's list). Profession: 1 W, 2 R, 3 Mo,
// 4 N, 5 Me, 6 E, 0 = all (Halbrik). Only Halbrik also teaches the secondary profession's skills.
struct Trainer {
    const char* name;
    GW::Constants::MapID map;
    int profession;
    bool secondary;
    const char* skills;  // ';'-separated, "" = the wiki names none
};

inline constexpr Trainer kTrainers[] = {
    {"Aidan", M::Wizards_Folly, 2, false, ""},
    {"Artemis the Ranger", M::Lakeside_County, 2, false, "Troll Unguent"},
    {"Ciglo the Monk", M::Lakeside_County, 3, false, "Heal Area"},
    {"Duke Barradin", M::The_Barradin_Estate_outpost, 1, false, ""},
    {"Elementalist Aziure", M::Wizards_Folly, 6, false, "Aura of Restoration;Ward Against Harm"},
    {"Grazden the Protector", M::Green_Hills_County, 3, false, "Heal Area"},
    {"Halbrik", M::Ascalon_City_pre_searing, 0, true, "Cyclone Axe;Executioner's Strike;Frenzy;Gash;Hammer Bash;Healing Signet;Sever Artery;Charm Animal;Comfort Animal;Dual Shot;Ignite Arrows;Point Blank Shot;Power Shot;Read the Wind;Troll Unguent;Bane Signet;Banish;Healing Breeze;Orison of Healing;Retribution;Reversal of Fortune;Shielding Hands;Symbol of Wrath;Animate Bone Horror;Blood Renewal;Deathly Swarm;Faintheartedness;Life Siphon;Soul Barbs;Vampiric Gaze;Vampiric Touch;Backfire;Conjure Phantasm;Empathy;Ether Feast;Imagined Burden;Shatter Delusions;Aura of Restoration;Blinding Flash;Fire Storm;Flare;Glyph of Lesser Energy;Lightning Javelin"},
    {"Howland the Elementalist", M::Lakeside_County, 6, false, ""},
    {"Ivor Trueshot", M::Regent_Valley_pre_Searing, 2, false, "Troll Unguent"},
    {"Kasha Blackblood", M::Green_Hills_County, 4, false, "Life Siphon;Animate Bone Horror"},
    {"Lady Althea", M::Lakeside_County, 5, false, "Ether Feast"},
    {"Lina the Healer", M::Lakeside_County, 3, false, "Heal Other;Orison of Healing"},
    {"Little Thom", M::The_Barradin_Estate_outpost, 1, false, ""},
    {"Master Ranger Nente", M::Regent_Valley_pre_Searing, 2, false, "Troll Unguent"},
    {"Brother Mhenlo", M::Ashford_Abbey_outpost, 3, false, ""},
    {"Necromancer Munne", M::The_Catacombs, 4, false, "Life Siphon"},
    {"Oberan the Reviled", M::The_Catacombs, 4, false, "Animate Bone Horror;Life Siphon"},
    {"Ralena Stormbringer", M::Foibles_Fair_outpost, 6, false, ""},
    {"Sebedoh the Mesmer", M::Lakeside_County, 5, false, ""},
    {"Van the Warrior", M::Lakeside_County, 1, false, "Healing Signet"},
    {"Vassar", M::Foibles_Fair_outpost, 5, false, ""},
    {"Verata the Necromancer", M::Lakeside_County, 4, false, ""},
    {"Warmaster Grast", M::Green_Hills_County, 1, false, "Healing Signet"},
};

}  // namespace gwr::pre_searing_data
