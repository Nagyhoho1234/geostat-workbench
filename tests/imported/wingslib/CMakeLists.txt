# =============================================================================
#  WinGslib tests (QtTest, kept as imported). WS3 owns the non-GUI tests
#  below; the GUI tests in this directory (ParameterFormWidget, charts,
#  MainWindow, SettingsDialog, DataPreviewWidget) are registered by WS10 in
#  the GW_BUILD_GUI block at the end.
#
#  Live tests run the GSLIB executables from GW_GSLIB_RUNTIME_DIR (see
#  cmake/gw_gslib.cmake: GW_GSLIB_BIN_DIR or the ExternalProject build) and
#  QSKIP when an executable is absent. Reference .par files and inputs that
#  WinGslib read from a developer tree (C:/Codename_EpicFury/gslib2_opt/...)
#  come from third_party/gslib (smoke_test/, data/) — see the GW-ADAPT notes
#  in the test sources.
# =============================================================================
if(NOT TARGET wg_core OR NOT TARGET Qt6::Test)
    message(STATUS "[gw] wg_core or Qt6::Test unavailable — skipping WinGslib tests")
    return()
endif()

get_filename_component(_wg_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
# An empty directory makes every "<dir>/<prog>.exe" lookup fail, so the live
# parts skip; never point at a non-existent default.
set(_wg_bin "${GW_GSLIB_RUNTIME_DIR}")
if(_wg_bin AND NOT IS_DIRECTORY "${_wg_bin}")
    message(STATUS "[gw] WinGslib live tests: ${_wg_bin} does not exist, live parts skip")
endif()

function(wg_add_test name)
    cmake_parse_arguments(ARG "LIVE" "" "SOURCES" ${ARGN})
    if(NOT ARG_SOURCES)
        set(ARG_SOURCES ${name}.cpp)
    endif()
    set(_labels imported)
    if(ARG_LIVE)
        list(APPEND _labels gslib_live)
    endif()
    gw_add_qt_test(${name} SOURCES ${ARG_SOURCES} DEPS wg_core LABELS "${_labels}")
    target_compile_definitions(${name} PRIVATE
        WINGSLIB_SCHEMAS_DIR="${_wg_repo}/schemas/gslib"
        WINGSLIB_BINDINGS_SCHEMA="${_wg_repo}/schemas/bindings.schema.json"
        WINGSLIB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        WINGSLIB_SOURCE_DIR="${_wg_repo}"
        WINGSLIB_GSLIB_ROOT="${_wg_repo}/third_party/gslib"
        WINGSLIB_GSLIB_SMOKE_DIR="${_wg_repo}/third_party/gslib/smoke_test"
        WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR="${_wg_bin}")
    # Qt runtime DLLs for the test executables (Windows): put Qt's bin first.
    if(WIN32 AND TARGET Qt6::Core)
        get_target_property(_qtcore_loc Qt6::Core IMPORTED_LOCATION_RELEASE)
        if(NOT _qtcore_loc)
            get_target_property(_qtcore_loc Qt6::Core LOCATION)
        endif()
        get_filename_component(_qtbin "${_qtcore_loc}" DIRECTORY)
        set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${_qtbin}")
    endif()
endfunction()

# ---- core ---------------------------------------------------------------------
wg_add_test(test_programschema)
wg_add_test(test_programschema_sequence)
wg_add_test(test_programschema_gw LIVE)       # Workbench: backend/bindings, new schemas
wg_add_test(test_parfile_write)
wg_add_test(test_parfile_roundtrip)
wg_add_test(test_parfile_sequence)
wg_add_test(test_golden_par_roundtrip LIVE)   # skips: needs the proprietary Statios/ tree
wg_add_test(test_backendregistry)
wg_add_test(test_configmanager)
wg_add_test(test_processrunner LIVE)
wg_add_test(test_processrunner_tree)        # Workbench: process-tree cancel
wg_add_test(test_geoeasdata)

# ---- one test per schema ----------------------------------------------------------
set(_wg_live_schemas
    anneal backtr bicalib bigaus cokb3d declus draw ellipsim gam gamv gtsim
    histsmth ik3d kb2d kt3d lusim newvarmap nscore pfsim postik postsim rotcoord
    sasim scatsmth sgsim sgsim_fc sisim sisim_gs sisim_lm trans varmap vmodel)
set(_wg_offline_schemas
    accplt bivplt bootavg bootcorr gammabar getdata histplt histscale locmap maps
    pixelplt plotem probplt qpplt scatplt vargplt varscale)
foreach(_s IN LISTS _wg_live_schemas)
    wg_add_test(test_schema_${_s} LIVE)
endforeach()
foreach(_s IN LISTS _wg_offline_schemas)
    wg_add_test(test_schema_${_s})
endforeach()

# ---- every "bindings" block validates against schemas/bindings.schema.json -------
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME wingslib_schema_bindings
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/check_schema_bindings.py"
                "${_wg_repo}/schemas")
    # Exit code 4: the jsonschema module is missing (structural checks still ran).
    set_tests_properties(wingslib_schema_bindings PROPERTIES
        LABELS "imported" SKIP_RETURN_CODE 4)
endif()

# ---- GUI tests (WS10) -------------------------------------------------------------
if(GW_BUILD_GUI)
    # WS10 registers test_parameterformwidget*, test_*chartview,
    # test_datapreviewwidget, test_settingsdialog, test_mainwindow_* here.
endif()
