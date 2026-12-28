# Leftovers round (gw_app / Krige dialog): the GUI kriging runner on the three
# gw_app steps (review M7: no RunRecord while computing, cancel and project
# replacement leave no half-begun run) and the universal-drift kriging types (M10).
gw_ui_add_test(test_gui_krige_steps SOURCES test_gui_krige_steps.cpp)
if(TARGET test_gui_krige_steps)
    set_tests_properties(test_gui_krige_steps PROPERTIES TIMEOUT 600)
endif()
