# Integration I3 (lead): Simulate / Postsim dialogs and the project-tree hooks
# of the Analysis tools (label ui; the GSLIB sgsim case is skipped without the
# executables), and the cluster.dat GUI workflow with native SGSIM
# realizations, reproduction check, postsim and the 3D view (labels links;ui).
if(NOT TARGET gw_gslib OR NOT TARGET wg_gui)
    return()
endif()
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
function(gw_i3_gui_test name labels)
    gw_add_qt_test(${name} SOURCES ${name}.cpp ../i2/i2_support.hpp DEPS gw_ui LABELS "${labels}")
    if(NOT TARGET ${name})
        return()
    endif()
    target_compile_definitions(${name} PRIVATE
        GW_REPO_ROOT="${GW_UI_REPO_ROOT}"
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work"
        GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
    if(GW_UI_QT_BIN_DIR)
        set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${GW_UI_QT_BIN_DIR}")
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT 600)
endfunction()
gw_i3_gui_test(test_gui_simulate "ui")
gw_i3_gui_test(test_gui_i3_workflow "links;ui;stress")   # SGSIM x20, 3D view, save and reopen
