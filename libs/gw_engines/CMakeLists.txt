# gw_engines — service interfaces (contract C4) and adapters around the copied
# libraries. Qt-free. Sources are globbed: WS4 adds src/vw/, WS7a src/gs/,
# WS12 src/gridded/. Adapter dependencies (gs_gridding, vw_core, Eigen3) are
# linked by the owning workstream when its adapters land.
file(GLOB_RECURSE GW_ENGINES_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_ENGINES_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

gw_add_library(gw_engines
    SOURCES ${GW_ENGINES_SOURCES}
    HEADERS ${GW_ENGINES_HEADERS}
    DEPS gw_model)

# WS12: public headers of the gridded engine and reproduction checks
# (gw/engines/gridded.hpp, gw/engines/reproduction.hpp) live with their sources.
target_include_directories(gw_engines PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gridded/include>)

# WS7a: Gridding Studio adapters (src/gs/). Compiled to no-ops when gs_gridding
# is not built (GW_CONTRACTS_ONLY).
if(TARGET gs_gridding)
    target_link_libraries(gw_engines PRIVATE gs_gridding)
    target_compile_definitions(gw_engines PRIVATE GW_HAVE_GS_GRIDDING=1)
endif()

# WS4: VarioWin adapters (src/vw/). vw_core is an INTERFACE umbrella target
# defined in libs/imported/vw_core (configured before this directory); it
# carries GW_HAVE_VW_CORE. Absent in GW_CONTRACTS_ONLY builds.
get_target_property(_gw_engines_type gw_engines TYPE)
if(TARGET vw_core AND NOT _gw_engines_type STREQUAL "INTERFACE_LIBRARY")
    target_link_libraries(gw_engines PUBLIC vw_core)
endif()
