# VarioWinReborn/src/core/vw_types/CMakeLists.txt
add_library(vw_types STATIC
    src/dataset.cpp
    src/grid2d.cpp
    src/experimental_variogram.cpp
    src/variogram_model.cpp
    src/grid_rasterize.cpp
)
target_include_directories(vw_types PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
# GW-ADAPT: Qt6::Core dropped (the core code uses no Qt, and gw_engines must
# stay Qt-free); Workbench imported-code flags; SYSTEM so strict-warning
# consumers (gw_engines) do not see warnings from these headers.
target_link_libraries(vw_types PUBLIC gw_common_flags PRIVATE GW::ImportedFlags)
set_target_properties(vw_types PROPERTIES LINKER_LANGUAGE CXX SYSTEM ON)
