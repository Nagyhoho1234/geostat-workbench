# Leftovers round (gw_app / Krige dialog): the GUI kriging runner on the three
# gw_app steps (review M7: no RunRecord while computing, cancel and project
# replacement leave no half-begun run) and the universal-drift kriging types (M10).
gw_ui_add_test(test_gui_krige_steps SOURCES test_gui_krige_steps.cpp)
if(TARGET test_gui_krige_steps)
    set_tests_properties(test_gui_krige_steps PROPERTIES TIMEOUT 600)
endif()
# Leftovers round, item 3: Coregionalization tab (cross variogram, LMC fit, sills)
# and the Cokriging dialog (runner, cancel, re-run of stale results).
gw_ui_add_test(test_gui_cokrige SOURCES test_gui_cokrige.cpp)
if(TARGET test_gui_cokrige)
    set_tests_properties(test_gui_cokrige PROPERTIES TIMEOUT 600)
endif()
# D46: the Indicator kriging dialog (runner, cancel, re-run of stale results).
gw_ui_add_test(test_gui_ik SOURCES test_gui_ik.cpp)
if(TARGET test_gui_ik)
    set_tests_properties(test_gui_ik PROPERTIES TIMEOUT 600)
endif()
