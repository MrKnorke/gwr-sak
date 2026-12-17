add_library(gwr_core SHARED
    src/dllmain.cpp
    src/Core.cpp
    src/GameApi.cpp
    src/ModuleManager.cpp
    src/Overlay.cpp
    src/TopBar.cpp
    src/SettingsWindow.cpp
    src/Toasts.cpp
    src/modules/BuiltinModules.cpp
    src/modules/Clock.cpp
    src/modules/Info.cpp
    src/modules/InstanceTimer.cpp
    src/modules/Notes.cpp
    src/modules/TargetHealth.cpp
    src/modules/Skillbar.cpp
    src/modules/EffectDurations.cpp
    src/modules/Bonds.cpp
    src/modules/TargetInfo.cpp
    src/modules/Travel.cpp
    src/modules/Pcons.cpp
    src/modules/BuildLibrary.cpp
    src/modules/HeroBoard.cpp
    src/game/Randomizer.cpp
    src/modules/Hotkeys.cpp
    src/modules/ActionBar.cpp
    src/modules/Alcohol.cpp
    src/modules/Latency.cpp
    src/modules/Launcher.cpp
    src/modules/Distance.cpp
    src/modules/ExploitableCorpse.cpp
    src/modules/SkillMonitor.cpp
    src/modules/Vanquish.cpp
    src/modules/Damage.cpp
    src/modules/DailyQuests.cpp
    src/modules/ChatCommands.cpp
    src/modules/Minimap.cpp
    src/modules/HeroFlags.cpp
    src/modules/MissionMap.cpp
    src/modules/worldmap/WorldMap.cpp
    src/modules/worldmap/CollectorCard.cpp
    src/modules/Market.cpp
    src/modules/TextureRecorder.cpp
    src/modules/DangerRings.cpp
    src/modules/SkillRangeRings.cpp
    src/modules/LootBeacons.cpp
    src/modules/Weather.cpp
    src/modules/InventoryManager.cpp
    src/modules/EasyQuest.cpp
    src/modules/Alerting.cpp
    src/modules/SocialNetwork.cpp
    src/modules/CutSkip.cpp
    src/modules/MatSell.cpp
    src/modules/ChatFilter.cpp
    src/modules/CharSelect.cpp
    src/modules/PartyWindowCompact.cpp
    src/modules/CompanionsPanel.cpp
    src/modules/UiStorage.cpp
    src/modules/HallOfMonuments.cpp
    src/modules/ItemCollector.cpp
    src/modules/BossCounter.cpp
    src/modules/EnemyList.cpp
    src/modules/SkillTrainer.cpp
    src/modules/DropTracker.cpp
    src/modules/healpad/Healpad.cpp
    src/modules/healpad/KeySender.cpp
    src/modules/healpad/Party.cpp
    src/modules/dungeonfinder/DungeonPanel.cpp
    src/modules/dungeonfinder/Outposts.cpp
    src/game/GameText.cpp
    src/game/GameUtil.cpp
    src/game/CustomEffects.cpp
    src/game/PartyWindow.cpp
    src/game/BuildLoader.cpp
    src/game/HeroNicknames.cpp
    src/game/MapGeometry.cpp
    src/game/QuestRoute.cpp
    src/game/MapFiles.cpp
    src/game/GwDat.cpp
    src/game/SkillIcons.cpp
    src/game/BuildCard.cpp
    src/game/WikiCache.cpp
    src/game/WikiImages.cpp
    src/game/WorldRenderer.cpp
    src/game/TerrainDrape.cpp
    src/game/TextureHook.cpp
    src/game/MapTextureMod.cpp
    src/game/AoeEffects.cpp
    src/game/CompassDrawings.cpp
    src/game/ChatSuggest.cpp)
target_include_directories(gwr_core PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")

# HLSL shaders (shaders/*_vs.hlsl, *_ps.hlsl) compiled by fxc into generated/<name>.h byte arrays.
get_filename_component(WINDOWS_KITS_ROOT "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]" ABSOLUTE)
file(GLOB FXC_PATHS "${WINDOWS_KITS_ROOT}/bin/*/x86" "C:/Program Files (x86)/Windows Kits/10/bin/*/x86")
find_program(FXC fxc DOC "HLSL compiler" PATHS ${FXC_PATHS})
if(NOT FXC)
    message(SEND_ERROR "fxc.exe (Windows SDK) not found: needed for src/core/shaders")
endif()
file(GLOB GWR_SHADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.hlsl")
set(GWR_SHADER_HEADERS "")
foreach(shader IN LISTS GWR_SHADERS)
    get_filename_component(shader_name "${shader}" NAME_WE)
    string(REGEX MATCH "_(vs|ps)$" shader_kind "${shader_name}")
    string(SUBSTRING "${shader_kind}" 1 2 shader_kind)
    set(shader_header "${CMAKE_CURRENT_BINARY_DIR}/generated/${shader_name}.h")
    add_custom_command(OUTPUT "${shader_header}"
        COMMAND "${FXC}" /nologo /E main /T ${shader_kind}_3_0 /Vn ${shader_name} /O3 /Fh "${shader_header}" "${shader}"
        MAIN_DEPENDENCY "${shader}"
        COMMENT "HLSL ${shader_name}"
        VERBATIM)
    list(APPEND GWR_SHADER_HEADERS "${shader_header}")
endforeach()
add_custom_target(gwr_shaders DEPENDS ${GWR_SHADER_HEADERS})
set_target_properties(gwr_shaders PROPERTIES FOLDER "GWR")
add_dependencies(gwr_core gwr_shaders)

target_link_libraries(gwr_core PRIVATE gwr_core_logic gwr_gwdat gwr_common gwr_ui gwr_sdk imgui_dx9 gwca delayimp winmm winhttp windowscodecs ole32)
# gwca.dll is loaded by Core.cpp from the install folder before the first GWCA call.
target_link_options(gwr_core PRIVATE /DELAYLOAD:gwca.dll)
gwr_target_defaults(gwr_core)

add_custom_command(TARGET gwr_core POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${GWCA_DIR}/bin/gwca.dll" "${GWR_BIN_DIR}/gwca.dll")

# Gw.dat decompression and ATEX decoding, from GuildWarsMapBrowser (see src/game/gwdat/CREDITS.txt).
add_library(gwr_gwdat STATIC src/game/gwdat/xentax.cpp src/game/gwdat/AtexReader.cpp src/game/gwdat/AtexDecompress.cpp src/game/gwdat/AtexAsm.cpp)
target_compile_options(gwr_gwdat PRIVATE /W1 /utf-8)
set_target_properties(gwr_gwdat PROPERTIES FOLDER "GWR")

# data/enemy_armor.csv (tools/crawl_enemy_armor.py) embedded into the DLL as raw string chunks: no file to ship.
set(ENEMY_ARMOR_CSV "${CMAKE_SOURCE_DIR}/data/enemy_armor.csv")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ENEMY_ARMOR_CSV}")
if(EXISTS "${ENEMY_ARMOR_CSV}")
    file(READ "${ENEMY_ARMOR_CSV}" enemy_armor_csv)
else()
    message(WARNING "data/enemy_armor.csv missing: enemy armor table will be empty. Generate it with: python tools/crawl_enemy_armor.py")
    set(enemy_armor_csv "")
endif()
string(LENGTH "${enemy_armor_csv}" enemy_armor_len)
set(enemy_armor_inc "\"\",\n")  # leading empty chunk keeps the array non-empty when the CSV is missing
set(enemy_armor_pos 0)
while(enemy_armor_pos LESS enemy_armor_len)
    string(SUBSTRING "${enemy_armor_csv}" ${enemy_armor_pos} 8000 enemy_armor_chunk)
    string(APPEND enemy_armor_inc "R\"csv(${enemy_armor_chunk})csv\",\n")
    math(EXPR enemy_armor_pos "${enemy_armor_pos}+8000")
endwhile()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/EnemyArmorData.inc" "${enemy_armor_inc}")

# assets/texmods/realm-of-torment/GW.EXE_0x<hash>.png (the Realm of Torment world map tiles) embedded as byte arrays.
file(GLOB realm_tiles "${CMAKE_SOURCE_DIR}/assets/texmods/realm-of-torment/GW.EXE_0x*.png")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${realm_tiles})
set(realm_tiles_inc "")
set(realm_tiles_table "")
foreach(tile IN LISTS realm_tiles)
    get_filename_component(tile_name "${tile}" NAME_WLE)
    string(REPLACE "GW.EXE_0x" "" tile_hash "${tile_name}")
    file(READ "${tile}" tile_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," tile_bytes "${tile_hex}")
    string(APPEND realm_tiles_inc "static const unsigned char kTile${tile_hash}[] = {${tile_bytes}};\n")
    string(APPEND realm_tiles_table "    {0x${tile_hash}u, kTile${tile_hash}, sizeof(kTile${tile_hash})},\n")
endforeach()
string(APPEND realm_tiles_inc "static const TileData kTiles[] = {\n${realm_tiles_table}};\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/RealmOfTormentTiles.inc" "${realm_tiles_inc}")

# Game-independent logic of the built-in modules, shared with the unit tests.
add_library(gwr_core_logic STATIC src/modules/StopwatchLogic.cpp src/modules/AlarmLogic.cpp src/modules/PreventionLogic.cpp src/modules/DailyRotation.cpp src/modules/PartyStatsLogic.cpp src/modules/DamageLineLogic.cpp src/modules/ChatLineLogic.cpp src/modules/InventoryLogic.cpp src/modules/EasyQuestLogic.cpp src/modules/LauncherLogic.cpp src/modules/RandomizeLogic.cpp src/modules/BuildLibraryLogic.cpp src/modules/healpad/HealpadLayout.cpp src/modules/healpad/HealpadPresets.cpp src/modules/dungeonfinder/DungeonFinderLogic.cpp src/game/WikiParse.cpp src/game/EnemyArmor.cpp src/game/WebSocket.cpp src/game/Http.cpp src/game/TexmodHash.cpp src/game/TerrainGrid.cpp src/game/MapFile.cpp src/modules/worldmap/CartographyLogic.cpp src/modules/worldmap/TraderLogic.cpp src/modules/worldmap/CollectorLogic.cpp src/game/WorldOverlayLogic.cpp src/game/Pathing.cpp src/game/CompassDrawingsLogic.cpp)
target_include_directories(gwr_core_logic PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(gwr_core_logic PUBLIC glaze::glaze)
target_link_libraries(gwr_core_logic PUBLIC gwr_common winhttp)
target_include_directories(gwr_core_logic PUBLIC src/modules src/modules/healpad src/modules/dungeonfinder src/modules/worldmap src/game)
# Header-only GWCA constants (map ids) for the collector table; no GWCA code is linked.
target_include_directories(gwr_core_logic PUBLIC "${GWCA_DIR}/include")
gwr_target_defaults(gwr_core_logic)
