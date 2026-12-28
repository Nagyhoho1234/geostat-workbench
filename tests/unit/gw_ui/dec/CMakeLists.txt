# Decision round (m6 -> m7, GUI gaps): Data > Import CSV (dialog + DataTools),
# the CrossValidation view opened from the project (E-G-9) (label ui).
gw_ui_add_test(test_gui_dec_views SOURCES test_gui_dec_views.cpp)
if(TARGET test_gui_dec_views)
    set_tests_properties(test_gui_dec_views PROPERTIES TIMEOUT 300)
endif()
