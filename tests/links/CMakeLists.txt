# Headless link tests (label "links"), docs/plan.md §2.5 and §8.3.
#   test_links_i1   I1: declus -> nscore -> directional variogram -> fit ->
#                   save/load project, on cluster.dat, through the service
#                   registry. Converters vs vmodel and 2D krige = GS are
#                   covered by test_gw_model (vmodel cases, label parity via
#                   test_variogram_vmodel.cpp) and test_gw_engines_gs
#                   ("gs.kriging2d equals the copied grid_kriging").
gw_add_optional_subdirectory(ws12)   # WS12: link2 realizations, link4
if(NOT TARGET gw_engines OR NOT TARGET vw_core)
    return()
endif()
get_filename_component(_gw_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
gw_add_catch2_test(test_links_i1
    SOURCES test_links_i1.cpp
    DEPS gw_engines gw_model
    LABELS links)
if(TARGET test_links_i1)
    target_compile_definitions(test_links_i1 PRIVATE
        GW_REPO_ROOT="${_gw_repo_root}"
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")
endif()

# WS8 (I2): links 1 and 3 through the GSLIB binding layer.
#   test_links_ws8        link1_model_to_all_forms, link3_weights_and_trn
#                         (binder level, no executables)
#   test_links_ws8_live   the same links with GSLIB runs (label gslib_live)
if(NOT TARGET gw_gslib OR NOT TARGET wg_core)
    return()
endif()
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
set(_ws8_support "${_gw_repo_root}/tests/unit/gw_gslib")
set(_ws8_defs
    GW_REPO_ROOT="${_gw_repo_root}"
    GW_SCHEMAS_DIR_TEST="${_gw_repo_root}/schemas"
    GW_FAKE_SCHEMAS_DIR="${_ws8_support}/schemas"
    GW_FAKE_BIN_DIR=""
    GW_ORACLE_DIR_TEST="${_gw_repo_root}/tests/oracle/v1"
    GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}"
    GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")
gw_add_catch2_test(test_links_ws8
    SOURCES test_links_ws8.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS links)
gw_add_catch2_test(test_links_ws8_live
    SOURCES test_links_ws8_live.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS "links;gslib_live")
foreach(_t test_links_ws8 test_links_ws8_live)
    if(TARGET ${_t})
        target_compile_definitions(${_t} PRIVATE ${_ws8_defs})
        target_include_directories(${_t} PRIVATE "${_ws8_support}")
    endif()
endforeach()
if(TARGET test_links_ws8_live AND TARGET gwb)
    add_dependencies(test_links_ws8_live gwb)
    target_compile_definitions(test_links_ws8_live PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
endif()

# I3 (lead): 2D data on grids with zmn != 0 (native.krige3d, native.sgsim,
# GSLIB kt3d through the binder; the kt3d run is skipped without the
# executables) and link 2 with native SGSIM realizations, headless.
if(TARGET gw_app AND TARGET gw_estim)
    gw_add_catch2_test(test_links_i3
        SOURCES test_links_i3.cpp "${_ws8_support}/gslib_test_support.cpp"
        DEPS gw_app gw_estim gw_gslib gw_engines gw_model
        LABELS links)
    if(TARGET test_links_i3)
        target_compile_definitions(test_links_i3 PRIVATE ${_ws8_defs})
        target_include_directories(test_links_i3 PRIVATE "${_ws8_support}")
    endif()
endif()

# Wave 4 (gaps): gwb native commands (grid, declus, nscore, krige with the
# std-dev convention, cross-validation) and the E-D-4 grid-override runs
# (CLI and Toolbox pins; skipped without the executables).
gw_add_catch2_test(test_links_w4
    SOURCES test_links_w4.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS links)
if(TARGET test_links_w4)
    target_compile_definitions(test_links_w4 PRIVATE ${_ws8_defs})
    target_include_directories(test_links_w4 PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_w4 gwb)
        target_compile_definitions(test_links_w4 PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# m7 decision round: gwb data import-csv; gwb gslib run sgsim -> postsim with the
# GridStack bound as postsim input and the output imported as a Grid (live part
# skipped without the executables).
gw_add_catch2_test(test_links_dec
    SOURCES test_links_dec.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS links)
if(TARGET test_links_dec)
    target_compile_definitions(test_links_dec PRIVATE ${_ws8_defs})
    target_include_directories(test_links_dec PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_dec gwb)
        target_compile_definitions(test_links_dec PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# Leftovers round (gw_app / gwb): gwb vario / fit (E-D-3), krige drift types and
# trimming limits (M10), the three kriging steps in gwb krige (M7).
gw_add_catch2_test(test_links_leftovers_app
    SOURCES test_links_leftovers_app.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model gw_app
    LABELS links)
if(TARGET test_links_leftovers_app)
    target_compile_definitions(test_links_leftovers_app PRIVATE ${_ws8_defs})
    target_include_directories(test_links_leftovers_app PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_leftovers_app gwb)
        target_compile_definitions(test_links_leftovers_app PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# Leftovers round (E-G-10): gwb grid data / grid methods (Gridding Studio interpolators).
gw_add_catch2_test(test_links_grid_data
    SOURCES test_links_grid_data.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model gw_app
    LABELS links)
if(TARGET test_links_grid_data)
    target_compile_definitions(test_links_grid_data PRIVATE ${_ws8_defs})
    target_include_directories(test_links_grid_data PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_grid_data gwb)
        target_compile_definitions(test_links_grid_data PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# Neon review fix round (n1): gwb option parsing and plumbing.
gw_add_catch2_test(test_links_neon_n1
    SOURCES test_links_neon_n1.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS links)
if(TARGET test_links_neon_n1)
    target_compile_definitions(test_links_neon_n1 PRIVATE ${_ws8_defs})
    target_include_directories(test_links_neon_n1 PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_neon_n1 gwb)
        target_compile_definitions(test_links_neon_n1 PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# Leftovers round (import): gwb data import-vector (GDAL/OGR point layers) and
# gwb data import-grid (Surfer / GeoEAS grids), E-G-10 / E-D-3 / review D-10.
if(TARGET gwb AND TARGET gw_gslib)
    gw_add_catch2_test(test_links_import
        SOURCES test_links_import.cpp
        DEPS gw_gslib gw_engines gw_model
        LABELS links)
    if(TARGET test_links_import)
        add_dependencies(test_links_import gwb)
        target_compile_definitions(test_links_import PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# Leftovers round (GSLIB Toolbox, E-G-10): gwb gslib bind/run --par (.par import).
gw_add_catch2_test(test_links_leftovers_toolbox
    SOURCES test_links_leftovers_toolbox.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS links)
if(TARGET test_links_leftovers_toolbox)
    target_compile_definitions(test_links_leftovers_toolbox PRIVATE ${_ws8_defs})
    target_include_directories(test_links_leftovers_toolbox PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_leftovers_toolbox gwb)
        target_compile_definitions(test_links_leftovers_toolbox PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()

# Leftovers round, item 3: gwb cokrige (native.cokrige3d / gslib.cokb3d).
gw_add_catch2_test(test_links_cokrige
    SOURCES test_links_cokrige.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model gw_app
    LABELS links)
if(TARGET test_links_cokrige)
    target_compile_definitions(test_links_cokrige PRIVATE ${_ws8_defs})
    target_include_directories(test_links_cokrige PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_cokrige gwb)
        target_compile_definitions(test_links_cokrige PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()


# D46: gwb ik (native.ik3d / gslib.ik3d).
gw_add_catch2_test(test_links_ik
    SOURCES test_links_ik.cpp "${_ws8_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model gw_app
    LABELS links)
if(TARGET test_links_ik)
    target_compile_definitions(test_links_ik PRIVATE ${_ws8_defs})
    target_include_directories(test_links_ik PRIVATE "${_ws8_support}")
    if(TARGET gwb)
        add_dependencies(test_links_ik gwb)
        target_compile_definitions(test_links_ik PRIVATE GW_GWB_EXE="$<TARGET_FILE:gwb>")
    endif()
endif()
