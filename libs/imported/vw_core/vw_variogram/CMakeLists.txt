# VarioWinReborn/src/core/vw_variogram/CMakeLists.txt
add_library(vw_variogram STATIC
    src/experimental_variogram.cpp
    src/variogram_surface.cpp
)
target_include_directories(vw_variogram PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(vw_variogram PUBLIC vw_types)
# GW-ADAPT: Workbench imported-code flags; SYSTEM include directories.
target_link_libraries(vw_variogram PRIVATE GW::ImportedFlags)
set_target_properties(vw_variogram PROPERTIES SYSTEM ON)
