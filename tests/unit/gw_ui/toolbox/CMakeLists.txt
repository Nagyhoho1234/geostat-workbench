# gw_ui toolbox tests (WS10): BoundFormWidget, run console, ToolboxPanel with
# a fake binder/orchestrator (toolbox_fakes.hpp). QtTest, offscreen.
if(NOT TARGET gw_ui)
    return()
endif()
foreach(_t test_bound_form_widget test_toolbox_panel)
    gw_add_qt_test(${_t} SOURCES ${_t}.cpp toolbox_fakes.hpp DEPS gw_ui LABELS "unit;ui")
    target_compile_definitions(${_t} PRIVATE GW_SCHEMAS_DIR="${GW_SCHEMAS_DIR}")
    if(WIN32)
        get_target_property(_qtcore_loc Qt6::Core IMPORTED_LOCATION_RELEASE)
        get_filename_component(_qtbin "${_qtcore_loc}" DIRECTORY)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qtbin}")
    endif()
endforeach()

# Leftovers round (E-G-10, M9): Load .par into a form, the input GridStack picker
# (real GslibBinder) and the band names of a Toolbox kt3d run (live: GSLIB
# executables, skipped without them).
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
get_filename_component(_gw_tb_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
gw_add_qt_test(test_toolbox_leftovers SOURCES test_toolbox_leftovers.cpp toolbox_fakes.hpp DEPS gw_ui
               LABELS "unit;ui;gslib_live")
if(TARGET test_toolbox_leftovers)
    target_compile_definitions(test_toolbox_leftovers PRIVATE
        GW_SCHEMAS_DIR="${GW_SCHEMAS_DIR}"
        GW_REPO_ROOT="${_gw_tb_repo}"
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work"
        GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
    if(WIN32)
        get_target_property(_qtcore_loc Qt6::Core IMPORTED_LOCATION_RELEASE)
        get_filename_component(_qtbin "${_qtcore_loc}" DIRECTORY)
        set_property(TEST test_toolbox_leftovers APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qtbin}")
    endif()
endif()
