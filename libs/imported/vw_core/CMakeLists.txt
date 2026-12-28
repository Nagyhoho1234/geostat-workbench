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

# gw_engines links vw_core in libs/gw_engines/CMakeLists.txt (moved there at
# integration I1; libs/imported is configured first).
