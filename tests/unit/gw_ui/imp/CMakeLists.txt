# Leftovers round (import): Data > Import vector points… / Import grid…
# (DataTools::importVector / importGrid) and the properties panel showing band
# notes and RunRecord parameters and notes (review M3) (label ui).
gw_ui_add_test(test_gui_import SOURCES test_gui_import.cpp)
if(TARGET test_gui_import)
    set_tests_properties(test_gui_import PROPERTIES TIMEOUT 300)
endif()
