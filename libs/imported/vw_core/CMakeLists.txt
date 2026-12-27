# VarioWinReborn/src/core/CMakeLists.txt
add_subdirectory(vw_types)
add_subdirectory(vw_geometry)
add_subdirectory(vw_variogram)
add_subdirectory(vw_model)
add_subdirectory(vw_transform)

# GW-ADAPT: Workbench build glue (WS4). Everything below is new.
#
# vw_core: umbrella target over the five VarioWin core libraries. Consumers
# (gw_engines adapters, tests) link this one target. GW_HAVE_VW_CORE tells the
# adapters in libs/gw_engines/src/vw/ that the VarioWin code is available
# (it is not in GW_CONTRACTS_ONLY builds); GW_HAVE_VW_POLYGON_DECLUSTERING is
# set when GEOS was found and polygon declustering is compiled.
add_library(vw_core INTERFACE)
target_link_libraries(vw_core INTERFACE vw_types vw_geometry vw_variogram vw_model vw_transform)
target_compile_definitions(vw_core INTERFACE GW_HAVE_VW_CORE=1)
if(TARGET GEOS::geos_c)
    target_compile_definitions(vw_core INTERFACE GW_HAVE_VW_POLYGON_DECLUSTERING=1)
endif()
add_library(VW::core ALIAS vw_core)

# gw_engines (libs/gw_engines, configured after libs/imported) links vw_core.
# Its CMakeLists globs sources only, so the link is added here, deferred to
# the end of the top-level directory, when gw_engines exists.
function(_gw_vw_link_into_engines)
    if(TARGET gw_engines)
        get_target_property(_gw_engines_type gw_engines TYPE)
        if(NOT _gw_engines_type STREQUAL "INTERFACE_LIBRARY")
            target_link_libraries(gw_engines PUBLIC vw_core)
        endif()
    endif()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _gw_vw_link_into_engines)
