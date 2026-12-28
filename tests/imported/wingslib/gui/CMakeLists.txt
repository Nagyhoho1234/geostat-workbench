# =============================================================================
#  WinGslib GUI tests (QtTest, kept as imported; owned by WS10). Offscreen,
#  labels "imported" and "ui".
#
#  Not built: test_mainwindow_appconfig, test_mainwindow_chart_integration and
#  test_settingsdialog test WinGslib's MainWindow/SettingsDialog, which the
#  snapshot keeps under libs/imported/wg_gui/reference/ only (the Workbench
#  shell replaces them). They stay here as the record of that behaviour.
# =============================================================================
if(NOT TARGET wg_gui OR NOT TARGET Qt6::Test)
    message(STATUS "[gw] wg_gui or Qt6::Test unavailable — skipping WinGslib GUI tests")
    return()
endif()

get_filename_component(_wg_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
get_filename_component(_wg_fixtures "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures" ABSOLUTE)

get_target_property(_wg_qtcore_loc Qt6::Core IMPORTED_LOCATION_RELEASE)
if(NOT _wg_qtcore_loc)
    get_target_property(_wg_qtcore_loc Qt6::Core LOCATION)
endif()
get_filename_component(_wg_qtbin "${_wg_qtcore_loc}" DIRECTORY)

function(wg_add_gui_test name)
    gw_add_qt_test(${name} SOURCES ${name}.cpp DEPS wg_gui LABELS "imported;ui")
    target_compile_definitions(${name} PRIVATE
        WINGSLIB_SCHEMAS_DIR="${_wg_repo}/schemas/gslib"
        WINGSLIB_FIXTURES_DIR="${_wg_fixtures}"
        WINGSLIB_SOURCE_DIR="${_wg_repo}")
    if(WIN32)
        set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${_wg_qtbin}")
    endif()
endfunction()

foreach(_t
        test_parameterformwidget test_parameterformwidget_sequence test_datapreviewwidget
        test_histogramchartview test_probabilitychartview test_quantilechartview
        test_scatterchartview test_bivariateplotchartview test_locationmapchartview
        test_pixelmapchartview test_variogramchartview)
    wg_add_gui_test(${_t})
endforeach()
