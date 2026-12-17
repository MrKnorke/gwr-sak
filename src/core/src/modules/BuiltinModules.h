#pragma once

#include <gwr/sdk/Module.h>

#include <string_view>

namespace gwr::core {

sdk::IModule* CreateBuiltinModule(std::string_view id);

sdk::IModule* CreateClock();
sdk::IModule* CreateInstanceTimer();
sdk::IModule* CreateTargetHealth();
sdk::IModule* CreateNotes();
sdk::IModule* CreateInfo();
sdk::IModule* CreateSkillbar();
sdk::IModule* CreateEffectDurations();
sdk::IModule* CreateBonds();
sdk::IModule* CreateTravel();
sdk::IModule* CreatePcons();
sdk::IModule* CreateBuildLibrary();
sdk::IModule* CreateHeroBoard();
sdk::IModule* CreateHotkeys();
sdk::IModule* CreateActionBar();
sdk::IModule* CreateAlcohol();
sdk::IModule* CreateLatency();
sdk::IModule* CreateDistance();
sdk::IModule* CreateExploitableCorpse();
sdk::IModule* CreateSkillMonitor();
sdk::IModule* CreateVanquish();
sdk::IModule* CreateDamage();
sdk::IModule* CreateChatCommands();
sdk::IModule* CreateMinimap();
sdk::IModule* CreateHeroFlags();
sdk::IModule* CreateMissionMap();
sdk::IModule* CreateWorldMap();
sdk::IModule* CreateMarket();
sdk::IModule* CreateTextureRecorder();
sdk::IModule* CreateDangerRings();
sdk::IModule* CreateSkillRangeRings();
sdk::IModule* CreateLootBeacons();
sdk::IModule* CreateWeather();
sdk::IModule* CreateInventoryManager();
sdk::IModule* CreateEasyQuest();
sdk::IModule* CreateHealpad();
sdk::IModule* CreateAlerting();
sdk::IModule* CreateSocialNetwork();
sdk::IModule* CreateCutSkip();
sdk::IModule* CreateMatSell();
sdk::IModule* CreateLauncher();
sdk::IModule* CreateCharSelect();
sdk::IModule* CreatePartyWindowCompact();
sdk::IModule* CreateUiStorage();
sdk::IModule* CreateHallOfMonuments();
sdk::IModule* CreateItemCollector();
sdk::IModule* CreateBossCounter();
sdk::IModule* CreateEnemyList();
sdk::IModule* CreateSkillTrainer();
sdk::IModule* CreateDropTracker();

}
