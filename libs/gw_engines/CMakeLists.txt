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

# WS7a: Gridding Studio adapters (src/gs/). Compiled to no-ops when gs_gridding
# is not built (GW_CONTRACTS_ONLY).
if(TARGET gs_gridding)
    target_link_libraries(gw_engines PRIVATE gs_gridding)
    target_compile_definitions(gw_engines PRIVATE GW_HAVE_GS_GRIDDING=1)
endif()
