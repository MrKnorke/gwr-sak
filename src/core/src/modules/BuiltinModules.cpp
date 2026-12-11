#include "BuiltinModules.h"

#include <map>
#include <string>

namespace gwr::core {

sdk::IModule* CreateBuiltinModule(std::string_view id)
{
    using Factory = sdk::IModule* (*)();
    static const std::map<std::string, Factory, std::less<>> factories = {
        {"clock", CreateClock},       {"instance_timer", CreateInstanceTimer}, {"objective_timer", CreateObjectiveTimer}, {"target_health", CreateTargetHealth},
        {"stopwatch", CreateStopwatch},          {"notes", CreateNotes},
        {"info", CreateInfo},
        {"skillbar", CreateSkillbar},
        {"effect_durations", CreateEffectDurations},
        {"bonds", CreateBonds},
        {"target_info", CreateTargetInfo},
        {"travel", CreateTravel},
        {"pcons", CreatePcons},
        {"builds", CreateBuilds},
        {"build_library", CreateBuildLibrary},
        {"hero_builds", CreateHeroBuilds},
        {"hero_board", CreateHeroBoard},
        {"hotkeys", CreateHotkeys},
        {"alcohol", CreateAlcohol},
        {"latency", CreateLatency},
        {"distance", CreateDistance},
        {"server_info", CreateServerInfo},
        {"skill_monitor", CreateSkillMonitor},
        {"vanquish", CreateVanquish},
        {"damage", CreateDamage},
        {"party_statistics", CreatePartyStatistics},
        {"daily_quests", CreateDailyQuests},
        {"chat_commands", CreateChatCommands},
        {"minimap", CreateMinimap},
        {"mission_map", CreateMissionMap},
        {"world_map", CreateWorldMap},
        {"market", CreateMarket},
        {"texture_recorder", CreateTextureRecorder},
        {"danger_rings", CreateDangerRings},
        {"skill_range_rings", CreateSkillRangeRings},
        {"loot_beacons", CreateLootBeacons},
        {"inventory_manager", CreateInventoryManager},
        {"easy_quest", CreateEasyQuest},
        {"healpad", CreateHealpad},
        {"alerting", CreateAlerting},
        {"social_network", CreateSocialNetwork},
        {"cut_skip", CreateCutSkip},
        {"party_window_compact", CreatePartyWindowCompact},
        {"ui_storage", CreateUiStorage},
        {"hall_of_monuments", CreateHallOfMonuments},
        {"history", CreateHistory},
    };
    const auto it = factories.find(id);
    return it == factories.end() ? nullptr : it->second();
}

}
