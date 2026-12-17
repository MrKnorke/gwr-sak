add_executable(gwr_launcher WIN32
    src/main.cpp
    src/LauncherApp.cpp
    src/Injector.cpp
    src/GamePlugins.cpp
    src/MultiLaunch.cpp
    src/D3D11Window.cpp
    launcher.rc)
target_link_libraries(gwr_launcher PRIVATE gwr_common gwr_ui imgui_dx11 psapi shcore comdlg32 ole32)
gwr_target_defaults(gwr_launcher)
set_target_properties(gwr_launcher PROPERTIES OUTPUT_NAME "GWR-SAK")
target_link_options(gwr_launcher PRIVATE /MANIFEST:NO)
set_source_files_properties(launcher.rc PROPERTIES OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/assets/branding/app.ico")

# Texture mods (and gMod.dll) that ship with GWR SAK; the launcher lists them as permanent plugins.
add_custom_command(TARGET gwr_launcher POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${PROJECT_SOURCE_DIR}/assets/game-plugins" "${GWR_BIN_DIR}/game-plugins"
    VERBATIM)
