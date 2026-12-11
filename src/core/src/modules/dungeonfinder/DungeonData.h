#pragma once

// Dungeons with the outpost groups usually meet in. Entrances from the Guild Wars Wiki
// ("Dungeon", checked 2026-12-04); the outpost is the one closest to the entrance.

#include <GWCA/Constants/Maps.h>

#include <array>

namespace gwr::dungeonfinder {

struct Dungeon {
    const char* name;    // English, used in the chat post
    const char* region;  // list heading
    GW::Constants::MapID level1;
    GW::Constants::MapID outpost;
};

namespace dungeon_data {
using M = GW::Constants::MapID;
inline constexpr const char* kCharr = "Charr Homelands";
inline constexpr const char* kShiverpeaks = "Far Shiverpeaks";
inline constexpr const char* kTarnished = "Tarnished Coast";
inline constexpr const char* kDepths = "Depths of Tyria";
inline constexpr const char* kAscalon = "Ascalon (Reforged Mode)";
}

inline constexpr std::array kDungeons = {
    Dungeon{"Catacombs of Kathandrax", dungeon_data::kCharr, dungeon_data::M::Catacombs_of_Kathandrax_Level_1, dungeon_data::M::Doomlore_Shrine_outpost},
    Dungeon{"Rragar's Menagerie", dungeon_data::kCharr, dungeon_data::M::Rragars_Menagerie_Level_1, dungeon_data::M::Doomlore_Shrine_outpost},
    Dungeon{"Cathedral of Flames", dungeon_data::kCharr, dungeon_data::M::Cathedral_of_Flames_Level_1, dungeon_data::M::Doomlore_Shrine_outpost},
    Dungeon{"Ooze Pit", dungeon_data::kCharr, dungeon_data::M::Ooze_Pit_mission, dungeon_data::M::Longeyes_Ledge_outpost},

    Dungeon{"Darkrime Delves", dungeon_data::kShiverpeaks, dungeon_data::M::Darkrime_Delves_Level_1, dungeon_data::M::Longeyes_Ledge_outpost},
    Dungeon{"Frostmaw's Burrows", dungeon_data::kShiverpeaks, dungeon_data::M::Frostmaws_Burrows_Level_1, dungeon_data::M::Sifhalla_outpost},
    Dungeon{"Sepulchre of Dragrimmar", dungeon_data::kShiverpeaks, dungeon_data::M::Sepulchre_of_Dragrimmar_Level_1, dungeon_data::M::Sifhalla_outpost},
    Dungeon{"Raven's Point", dungeon_data::kShiverpeaks, dungeon_data::M::Ravens_Point_Level_1, dungeon_data::M::Olafstead_outpost},
    Dungeon{"Fronis Irontoe's Lair", dungeon_data::kShiverpeaks, dungeon_data::M::Fronis_Irontoes_Lair_mission, dungeon_data::M::Gunnars_Hold_outpost},

    Dungeon{"Vloxen Excavations", dungeon_data::kTarnished, dungeon_data::M::Vloxen_Excavations_Level_1, dungeon_data::M::Umbral_Grotto_outpost},
    Dungeon{"Bogroot Growths", dungeon_data::kTarnished, dungeon_data::M::Bogroot_Growths_Level_1, dungeon_data::M::Gadds_Encampment_outpost},
    Dungeon{"Bloodstone Caves", dungeon_data::kTarnished, dungeon_data::M::Bloodstone_Caves_Level_1, dungeon_data::M::Gadds_Encampment_outpost},
    Dungeon{"Shards of Orr", dungeon_data::kTarnished, dungeon_data::M::Shards_of_Orr_Level_1, dungeon_data::M::Vloxs_Falls},
    Dungeon{"Oola's Lab", dungeon_data::kTarnished, dungeon_data::M::Oolas_Lab_Level_1, dungeon_data::M::Rata_Sum_outpost},
    Dungeon{"Arachni's Haunt", dungeon_data::kTarnished, dungeon_data::M::Arachnis_Haunt_Level_1, dungeon_data::M::Rata_Sum_outpost},
    Dungeon{"Slavers' Exile", dungeon_data::kTarnished, dungeon_data::M::Slavers_Exile_Level_1, dungeon_data::M::Umbral_Grotto_outpost},
    Dungeon{"Secret Lair of the Snowmen", dungeon_data::kTarnished, dungeon_data::M::Secret_Lair_of_the_Snowmen, dungeon_data::M::Umbral_Grotto_outpost},

    Dungeon{"Heart of the Shiverpeaks", dungeon_data::kDepths, dungeon_data::M::Heart_of_the_Shiverpeaks_Level_1, dungeon_data::M::Central_Transfer_Chamber_outpost},

    Dungeon{"Forsaken Tunnels", dungeon_data::kAscalon, dungeon_data::M::Forsaken_Tunnels_Presearing_Level1, dungeon_data::M::Piken_Square_pre_Searing_outpost},
    Dungeon{"Tunnels of the Forsaken", dungeon_data::kAscalon, dungeon_data::M::Forsaken_Tunnels_Level1, dungeon_data::M::Piken_Square_outpost},
};

}
