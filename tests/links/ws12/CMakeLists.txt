# WS12 (wave 3) link tests, docs/plan.md §2.5 / §8.3:
#   test_link2_realization_reproduction   link 2 for realizations, headless
#       (Catch2, label links): GeoEAS realizations → GridStack (WS8 importer)
#       → gridded variograms + histogram vs data and model; a live GSLIB
#       sgsim ensemble when the executables exist (label gslib_live too)
#   test_link4_krige_and_open_gslib_grid  link 4 in the GUI (QtTest offscreen,
#       labels links;ui): Krige dialog with native.krige3d / gs.kriging2d
#       (RunRecord + notes) and GSLIB kt3d through the Toolbox, GSLIB grids
#       opened as normal Grid / GridStack objects, 2D charts and the 3D view
if(NOT TARGET gw_engines OR NOT TARGET gw_gslib OR NOT TARGET wg_core)
    return()
endif()
get_filename_component(_ws12_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
set(_ws12_support "${_ws12_root}/tests/unit/gw_gslib")
set(_ws12_defs
    GW_REPO_ROOT="${_ws12_root}"
    GW_SCHEMAS_DIR_TEST="${_ws12_root}/schemas"
    GW_FAKE_SCHEMAS_DIR="${_ws12_support}/schemas"
    GW_FAKE_BIN_DIR=""
    GW_ORACLE_DIR_TEST="${_ws12_root}/tests/oracle/v1"
    GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}"
    GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")

gw_add_catch2_test(test_link2_realization_reproduction
    SOURCES test_link2_realization_reproduction.cpp "${_ws12_support}/gslib_test_support.cpp"
    DEPS gw_gslib gw_engines gw_model
    LABELS links)
if(TARGET test_link2_realization_reproduction)
    target_compile_definitions(test_link2_realization_reproduction PRIVATE ${_ws12_defs})
    target_include_directories(test_link2_realization_reproduction PRIVATE "${_ws12_support}")
endif()

if(NOT TARGET gw_ui OR NOT TARGET wg_gui)
    return()
endif()
gw_add_qt_test(test_link4_krige_and_open_gslib_grid
    SOURCES test_link4_krige_and_open_gslib_grid.cpp
    DEPS gw_ui
    LABELS "links;ui")
if(TARGET test_link4_krige_and_open_gslib_grid)
    target_compile_definitions(test_link4_krige_and_open_gslib_grid PRIVATE ${_ws12_defs})
    set_tests_properties(test_link4_krige_and_open_gslib_grid PROPERTIES TIMEOUT 600)
    if(WIN32 AND TARGET Qt6::Core)
        get_target_property(_ws12_qtcore Qt6::Core IMPORTED_LOCATION_RELEASE)
        if(NOT _ws12_qtcore)
            get_target_property(_ws12_qtcore Qt6::Core LOCATION)
        endif()
        get_filename_component(_ws12_qtbin "${_ws12_qtcore}" DIRECTORY)
        set_property(TEST test_link4_krige_and_open_gslib_grid APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${_ws12_qtbin}")
    endif()
endif()
