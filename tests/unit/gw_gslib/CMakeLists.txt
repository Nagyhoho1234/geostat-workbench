# WS8 unit tests (label unit) and live GSLIB tests (label gslib_live).
#   test_gw_gslib        roles/bindings parsing, values and .par text, importers
#                        (on the oracle fixtures), binder, orchestrator edge
#                        cases against fake_gslib (a stand-in executable)
#   test_gw_gslib_live   orchestrator and the GslibGamv engine with the real
#                        GSLIB executables (GW_GSLIB_RUNTIME_DIR); skipped
#                        (exit 4) when they are absent
if(NOT TARGET gw_gslib OR NOT TARGET wg_core)
    return()
endif()
get_filename_component(_gw_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()

# Fake GSLIB executables, one per invocation mode, in their own bin directory.
add_executable(fake_gslib fake_gslib.cpp)
target_link_libraries(fake_gslib PRIVATE gw_common_flags)
set(_fake_bin "${CMAKE_CURRENT_BINARY_DIR}/fakebin")
add_custom_command(TARGET fake_gslib POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_fake_bin}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:fake_gslib> "${_fake_bin}/fake_argv${CMAKE_EXECUTABLE_SUFFIX}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:fake_gslib> "${_fake_bin}/fake_stdin${CMAKE_EXECUTABLE_SUFFIX}")

set(_defs
    GW_REPO_ROOT="${_gw_repo}"
    GW_SCHEMAS_DIR_TEST="${_gw_repo}/schemas"
    GW_FAKE_SCHEMAS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/schemas"
    GW_FAKE_BIN_DIR="${_fake_bin}"
    GW_ORACLE_DIR_TEST="${_gw_repo}/tests/oracle/v1"
    GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}"
    GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")

gw_add_catch2_test(test_gw_gslib
    SOURCES test_gslib_roles.cpp test_gslib_values.cpp test_gslib_importers.cpp
            test_gslib_binder.cpp test_gslib_orchestrator.cpp test_gslib_rerun.cpp test_gslib_postsim.cpp test_gslib_exchange.cpp test_gslib_neon.cpp test_gslib_par_import.cpp test_gslib_grid_input.cpp test_gslib_e18.cpp gslib_test_support.cpp
    DEPS gw_gslib gw_engines gw_model
    LABELS unit)
if(TARGET test_gw_gslib)
    target_compile_definitions(test_gw_gslib PRIVATE ${_defs})
    add_dependencies(test_gw_gslib fake_gslib)
endif()

gw_add_catch2_test(test_gw_gslib_live
    SOURCES test_gslib_live.cpp test_gslib_exchange_live.cpp test_gslib_neon_live.cpp test_gslib_m5_live.cpp test_gslib_grid_input_live.cpp test_gslib_e18_live.cpp gslib_test_support.cpp
    DEPS gw_gslib gw_engines gw_model
    LABELS "unit;gslib_live")
if(TARGET test_gw_gslib_live)
    target_compile_definitions(test_gw_gslib_live PRIVATE ${_defs})
endif()

# m7: GSLIB postsim/postsim2 on a GridStack, imported as a Grid and compared
# with the native postsim (needs gw_estim; skipped without the executables).
if(TARGET gw_estim)
    gw_add_catch2_test(test_gw_gslib_postsim_live
        SOURCES test_gslib_postsim_live.cpp gslib_test_support.cpp
        DEPS gw_gslib gw_estim gw_engines gw_model
        LABELS "unit;gslib_live")
    if(TARGET test_gw_gslib_postsim_live)
        target_compile_definitions(test_gw_gslib_postsim_live PRIVATE ${_defs})
    endif()
endif()

# Leftovers round, item 3: cross semivariogram (vw.directional vs gamv) and
# gslib.cokb3d behind the cokriging request (vs the oracle and native.cokrige3d).
if(TARGET gw_estim)
    gw_add_catch2_test(test_gw_gslib_cokriging_live
        SOURCES test_gslib_cokriging_live.cpp gslib_test_support.cpp
        DEPS gw_gslib gw_estim gw_engines gw_model
        LABELS "unit;gslib_live")
    if(TARGET test_gw_gslib_cokriging_live)
        target_compile_definitions(test_gw_gslib_cokriging_live PRIVATE ${_defs})
    endif()
endif()

# D46: gslib.ik3d behind the indicator-kriging request (vs the oracle and native.ik3d).
if(TARGET gw_estim)
    gw_add_catch2_test(test_gw_gslib_ik_live
        SOURCES test_gslib_ik_live.cpp gslib_test_support.cpp
        DEPS gw_gslib gw_estim gw_engines gw_model
        LABELS "unit;gslib_live")
    if(TARGET test_gw_gslib_ik_live)
        target_compile_definitions(test_gw_gslib_ik_live PRIVATE ${_defs})
    endif()
endif()

# Neon review fix round n2: gslib.kt3d drift with the unlimited radius (N-12,
# live, skipped without the executables) and the declus optimum (N-69).
gw_add_catch2_test(test_gw_gslib_neon_n2
    SOURCES test_gslib_neon_n2.cpp gslib_test_support.cpp
    DEPS gw_gslib gw_engines gw_model
    LABELS "unit;gslib_live")
if(TARGET test_gw_gslib_neon_n2)
    target_compile_definitions(test_gw_gslib_neon_n2 PRIVATE ${_defs})
endif()
