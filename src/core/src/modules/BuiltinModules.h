#pragma once

#include <gwr/sdk/Module.h>

#include <string_view>

namespace gwr::core {

sdk::IModule* CreateBuiltinModule(std::string_view id);

sdk::IModule* CreateClock();
sdk::IModule* CreateInstanceTimer();
sdk::IModule* CreateObjectiveTimer();
sdk::IModule* CreateTargetHealth();
sdk::IModule* CreateStopwatch();
sdk::IModule* CreateNotes();
sdk::IModule* CreateInfo();
sdk::IModule* CreateSkillbar();
sdk::IModule* CreateEffectDurations();
sdk::IModule* CreateBonds();
sdk::IModule* CreateTargetInfo();
sdk::IModule* CreateTravel();
sdk::IModule* CreatePcons();
sdk::IModule* CreateBuilds();
sdk::IModule* CreateBuildLibrary();
sdk::IModule* CreateHeroBuilds();
sdk::IModule* CreateHeroBoard();
sdk::IModule* CreateHotkeys();
sdk::IModule* CreateAlcohol();
sdk::IModule* CreateLatency();
sdk::IModule* CreateDistance();
sdk::IModule* CreateServerInfo();
sdk::IModule* CreateSkillMonitor();
sdk::IModule* CreateVanquish();
sdk::IModule* CreateDamage();
sdk::IModule* CreatePartyStatistics();
sdk::IModule* CreateDailyQuests();
sdk::IModule* CreateChatCommands();
sdk::IModule* CreateMinimap();
sdk::IModule* CreateMissionMap();
sdk::IModule* CreateWorldMap();
sdk::IModule* CreateMarket();
sdk::IModule* CreateTextureRecorder();
sdk::IModule* CreateDangerRings();
sdk::IModule* CreateSkillRangeRings();
sdk::IModule* CreateLootBeacons();
sdk::IModule* CreateInventoryManager();
sdk::IModule* CreateEasyQuest();
sdk::IModule* CreateHealpad();
sdk::IModule* CreateAlerting();
sdk::IModule* CreateSocialNetwork();
sdk::IModule* CreateCutSkip();
sdk::IModule* CreatePartyWindowCompact();
sdk::IModule* CreateUiStorage();
sdk::IModule* CreateHallOfMonuments();
sdk::IModule* CreateHistory();

}
