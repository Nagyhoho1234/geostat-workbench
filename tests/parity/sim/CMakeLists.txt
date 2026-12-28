# Native simulation (WS11) against the GSLIB oracle fixtures (tests/oracle/v1):
# postsim value by value, sgsim / sisim / lusim at statistical bounds
# (FUSION_PLAN §5.2). The fixtures are committed files: no GSLIB executable is needed.
if(NOT TARGET gw_estim)
    return()
endif()
set(_gw_root "${PROJECT_SOURCE_DIR}")
if(NOT EXISTS "${_gw_root}/tests/oracle/v1/manifest.json")
    get_filename_component(_gw_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
endif()
gw_add_catch2_test(test_parity_sim
    SOURCES test_parity_sim.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS "parity;geostat")
if(TARGET test_parity_sim)
    target_compile_definitions(test_parity_sim PRIVATE
        GW_ORACLE_V1_DIR="${_gw_root}/tests/oracle/v1"
        GW_REPO_ROOT="${_gw_root}")
endif()
