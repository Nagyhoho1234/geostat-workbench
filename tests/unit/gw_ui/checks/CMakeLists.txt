# WS12: reproduction panel, Krige dialog and the Analysis menu (offscreen, label ui).
gw_ui_add_test(test_gw_ui_checks SOURCES test_checks.cpp)
# Leftovers round: the reproduction panel's data variogram on the worker, with Cancel.
gw_ui_add_test(test_gw_ui_repro_cancel SOURCES test_repro_cancel.cpp)
