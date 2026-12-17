add_executable(gwr_tests
    KeyNamesTests.cpp
    CatalogProfileTests.cpp
    HealpadLayoutTests.cpp
    HealpadPresetsTests.cpp
    StopwatchTests.cpp
    AlarmTests.cpp
    PreventionTests.cpp
    WikiParseTests.cpp
    EnemyArmorTests.cpp
    DailyRotationTests.cpp
    NetworkProbeTests.cpp
    TexmodHashTests.cpp
    TerrainGridTests.cpp
    PartyStatsTests.cpp
    DamageLineTests.cpp
    ChatLineTests.cpp
    WorldOverlayTests.cpp
    PathingTests.cpp
    InventoryLogicTests.cpp
    CompassDrawingsTests.cpp
    DungeonFinderTests.cpp
    EasyQuestTests.cpp
    RandomizeTests.cpp
    BuildLibraryTests.cpp
    MapFileTests.cpp
    CartographyTests.cpp
    TraderLogicTests.cpp
    CollectorLogicTests.cpp
    PreSearingTests.cpp
    ItemCollectorTests.cpp
    BossCounterTests.cpp
    EnemyListTests.cpp
    LauncherTests.cpp
    I18nTests.cpp)
target_link_libraries(gwr_tests PRIVATE gwr_common gwr_core_logic gwr_sdk Catch2::Catch2WithMain)
target_compile_definitions(gwr_tests PRIVATE GWR_TEST_BIN_DIR="${GWR_BIN_DIR}")
add_dependencies(gwr_tests gwr_core)
gwr_target_defaults(gwr_tests)
set_target_properties(gwr_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
foreach(cfg IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set_target_properties(gwr_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${cfg} "${CMAKE_BINARY_DIR}/tests")
endforeach()

include(Catch)
catch_discover_tests(gwr_tests)
