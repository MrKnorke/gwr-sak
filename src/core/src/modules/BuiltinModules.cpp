#include "BuiltinModules.h"

#include <map>
#include <string>

namespace gwr::core {

sdk::IModule* CreateBuiltinModule(std::string_view id)
{
    using Factory = sdk::IModule* (*)();
    static const std::map<std::string, Factory, std::less<>> factories = {
        {"clock", CreateClock},       {"instance_timer", CreateInstanceTimer}, {"target_health", CreateTargetHealth},
        {"notes", CreateNotes},
        {"info", CreateInfo},
        {"skillbar", CreateSkillbar},
        {"effect_durations", CreateEffectDurations},
        {"bonds", CreateBonds},
        {"travel", CreateTravel},
        {"pcons", CreatePcons},
        {"build_library", CreateBuildLibrary},
        {"hero_board", CreateHeroBoard},
        {"hotkeys", CreateHotkeys},
        {"action_bar", CreateActionBar},
        {"alcohol", CreateAlcohol},
        {"latency", CreateLatency},
        {"distance", CreateDistance},
        {"exploitable_corpse", CreateExploitableCorpse},
        {"skill_monitor", CreateSkillMonitor},
        {"vanquish", CreateVanquish},
        {"damage", CreateDamage},
        {"chat_commands", CreateChatCommands},
        {"minimap", CreateMinimap},
        {"hero_flags", CreateHeroFlags},
        {"mission_map", CreateMissionMap},
        {"world_map", CreateWorldMap},
        {"market", CreateMarket},
        {"texture_recorder", CreateTextureRecorder},
        {"danger_rings", CreateDangerRings},
        {"skill_range_rings", CreateSkillRangeRings},
        {"loot_beacons", CreateLootBeacons},
        {"weather", CreateWeather},
        {"inventory_manager", CreateInventoryManager},
        {"easy_quest", CreateEasyQuest},
        {"healpad", CreateHealpad},
        {"alerting", CreateAlerting},
        {"social_network", CreateSocialNetwork},
        {"cut_skip", CreateCutSkip},
        {"mat_sell", CreateMatSell},
        {"launcher", CreateLauncher},
        {"char_select", CreateCharSelect},
        {"party_window_compact", CreatePartyWindowCompact},
        {"ui_storage", CreateUiStorage},
        {"hall_of_monuments", CreateHallOfMonuments},
        {"item_collector", CreateItemCollector},
        {"boss_counter", CreateBossCounter},
        {"drop_tracker", CreateDropTracker},
        {"enemy_list", CreateEnemyList},
        {"skill_trainer", CreateSkillTrainer},
    };
    const auto it = factories.find(id);
    return it == factories.end() ? nullptr : it->second();
}

}
