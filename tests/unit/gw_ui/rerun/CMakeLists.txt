# Re-run of stale results and the GSLIB binding options (decision round, gui2):
# tree context menu, Analysis > Re-run all stale, native kriging / simulation /
# postsim / data operations, GSLIB nscore when the executables exist (QSKIP
# otherwise), and the Binding options box of the Toolbox forms (label ui).
if(NOT TARGET gw_gslib OR NOT TARGET wg_gui)
    return()
endif()
if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
    set(GW_GSLIB_RUNTIME_DIR "")
endif()
gw_ui_add_test(test_gui_rerun SOURCES test_gui_rerun.cpp)
if(TARGET test_gui_rerun)
    target_compile_definitions(test_gui_rerun PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
    set_tests_properties(test_gui_rerun PROPERTIES TIMEOUT 600)
endif()
