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
