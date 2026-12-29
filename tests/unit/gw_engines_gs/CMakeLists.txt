# Unit tests of the Gridding Studio adapters in gw_engines (WS7a).
if(NOT TARGET gs_gridding OR NOT TARGET gw_engines)
    return()
endif()
gw_add_catch2_test(test_gw_engines_gs
    SOURCES test_gs_adapters.cpp test_gs_interpolators.cpp test_gs_surfer_compat.cpp
    DEPS gw_engines gw_model gs_gridding
    LABELS "unit;gw_engines")
if(TARGET test_gw_engines_gs)
    # White-box access to the adapter helpers (gs_bridge.hpp).
    target_include_directories(test_gw_engines_gs PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/gw_engines/src/gs")
    target_compile_definitions(test_gw_engines_gs PRIVATE GW_HAVE_GS_GRIDDING=1)
    # Gridding Studio golden fixtures (imported verbatim, PROVENANCE.json) for the interpolator tests.
    target_compile_definitions(test_gw_engines_gs PRIVATE
        GW_GS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../imported/gridding/golden_math/data")
endif()
