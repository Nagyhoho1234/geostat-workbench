# Wave 4 (gaps, lead): Data menu dialogs (grid definition, declustering,
# normal score, back-transform, indicator model set → native SISIM), the
# Krige dialog's std-dev convention and cross-validation, the GSLIB folder
# setting (label ui).
gw_ui_add_test(test_gui_w4 SOURCES test_gui_w4.cpp)
if(TARGET test_gui_w4)
    set_tests_properties(test_gui_w4 PROPERTIES TIMEOUT 600)
endif()
