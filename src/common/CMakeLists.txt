add_library(gwr_common STATIC
    src/Catalog.cpp
    src/I18n.cpp
    src/KeyCombo.cpp
    src/KeyNames.cpp
    src/Log.cpp
    src/Paths.cpp
    src/Profile.cpp
    src/TextUtil.cpp)
target_include_directories(gwr_common PUBLIC include "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(gwr_common PUBLIC glaze::glaze shell32 ole32)
gwr_target_defaults(gwr_common)
