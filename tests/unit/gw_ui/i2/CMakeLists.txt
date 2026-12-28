# Integration I2 (lead): GUI link tests and the cluster.dat GUI workflow with
# the real GSLIB executables (GW_GSLIB_RUNTIME_DIR). Labels links, ui,
# gslib_live; skipped (QSKIP) without the executables.
if(NOT TARGET gw_gslib OR NOT TARGET wg_gui)
    return()
endif()
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
foreach(_t test_gui_links test_gui_workflow)
    gw_add_qt_test(${_t} SOURCES ${_t}.cpp i2_support.hpp DEPS gw_ui LABELS "links;ui;gslib_live")
    if(NOT TARGET ${_t})
        continue()
    endif()
    target_compile_definitions(${_t} PRIVATE
        GW_REPO_ROOT="${GW_UI_REPO_ROOT}"
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work"
        GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
    if(GW_UI_QT_BIN_DIR)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${GW_UI_QT_BIN_DIR}")
    endif()
    set_tests_properties(${_t} PROPERTIES TIMEOUT 600)
endforeach()
