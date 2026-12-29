# native.krige3d against the GSLIB kt3d / kb2d oracle fixtures (tests/oracle/v1).
# The fixtures are committed files: no GSLIB executable is needed.
if(NOT TARGET gw_estim)
    return()
endif()
set(_gw_root "${PROJECT_SOURCE_DIR}")
if(NOT EXISTS "${_gw_root}/tests/oracle/v1/manifest.json")
    get_filename_component(_gw_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
endif()
gw_add_catch2_test(test_parity_kriging
    SOURCES test_parity_kriging.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS parity)
if(TARGET test_parity_kriging)
    target_compile_definitions(test_parity_kriging PRIVATE
        GW_ORACLE_V1_DIR="${_gw_root}/tests/oracle/v1"
        GW_REPO_ROOT="${_gw_root}")
endif()

# Leftovers round, item 3: native.cokrige3d against the cokb3d oracle fixtures + analytic cases.
gw_add_catch2_test(test_parity_cokriging
    SOURCES test_parity_cokriging.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS parity)
if(TARGET test_parity_cokriging)
    target_compile_definitions(test_parity_cokriging PRIVATE
        GW_ORACLE_V1_DIR="${_gw_root}/tests/oracle/v1"
        GW_REPO_ROOT="${_gw_root}")
endif()

# D46: native.ik3d against the ik3d oracle fixtures.
gw_add_catch2_test(test_parity_ik
    SOURCES test_parity_ik.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS parity)
if(TARGET test_parity_ik)
    target_compile_definitions(test_parity_ik PRIVATE
        GW_ORACLE_V1_DIR="${_gw_root}/tests/oracle/v1"
        GW_REPO_ROOT="${_gw_root}")
endif()
