# VarioWinReborn/src/core/vw_geometry/CMakeLists.txt
# GW-ADAPT: polygon declustering (GEOS) is compiled only when GEOS is found;
# cell declustering needs no third-party library. Workbench flags; SYSTEM.
set(_vw_geometry_sources src/cell_declustering.cpp)
if(TARGET GEOS::geos_c)
    list(APPEND _vw_geometry_sources src/polygon_declustering.cpp)
endif()
add_library(vw_geometry STATIC ${_vw_geometry_sources})
target_include_directories(vw_geometry PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(vw_geometry PUBLIC vw_types PRIVATE GW::ImportedFlags)
if(TARGET GEOS::geos_c)
    target_link_libraries(vw_geometry PUBLIC GEOS::geos_c)
endif()
set_target_properties(vw_geometry PROPERTIES SYSTEM ON)
