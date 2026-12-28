# =============================================================================
#  wg_gui — WinGslib GUI widgets (ParameterFormWidget, DataPreviewWidget and
#  the Qt Charts views), copied from WinGslib 766c7ec. Build glue written for
#  the Workbench (WS10); sources keep their names and global classes.
#  reference/ (MainWindow, SettingsDialog, main.cpp, the original CMake) is
#  kept for reference only and is not built: the Workbench shell replaces it.
#
#  Qt Charts is used only here and in libs/gw_ui/src/charts (decision
#  "Qt Charts": keep the views, settle the licence before release).
# =============================================================================
#  WinGslib code and its tests include the headers as "gui/<X>.h" and
#  "gui/charts/<X>.h" (WinGslib's src/ layout). The snapshot keeps them in
#  src/ and src/charts/, so forwarding headers recreate that layout.
if(NOT TARGET wg_core)
    message(STATUS "[gw] wg_core unavailable — skipping wg_gui")
    return()
endif()
if(NOT TARGET Qt6::Widgets OR NOT TARGET Qt6::Charts)
    find_package(Qt6 6.5 QUIET COMPONENTS Widgets Charts)
endif()
if(NOT TARGET Qt6::Widgets OR NOT TARGET Qt6::Charts)
    message(STATUS "[gw] Qt6::Widgets/Charts not found — skipping wg_gui")
    return()
endif()

set(_wg_gui_src "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(_wg_gui_fwd "${CMAKE_CURRENT_BINARY_DIR}/include")
set(_wg_gui_headers ParameterFormWidget.h DataPreviewWidget.h)
set(_wg_gui_chart_headers
    ChartView.h HistogramChartView.h ProbabilityChartView.h QuantileChartView.h
    ScatterChartView.h BivariatePlotChartView.h LocationMapChartView.h
    PixelMapChartView.h VariogramChartView.h)
foreach(_h IN LISTS _wg_gui_headers)
    file(CONFIGURE OUTPUT "${_wg_gui_fwd}/gui/${_h}"
         CONTENT "#pragma once\n#include \"${_wg_gui_src}/${_h}\"\n" @ONLY)
endforeach()
set(_wg_gui_chart_sources)
foreach(_h IN LISTS _wg_gui_chart_headers)
    file(CONFIGURE OUTPUT "${_wg_gui_fwd}/gui/charts/${_h}"
         CONTENT "#pragma once\n#include \"${_wg_gui_src}/charts/${_h}\"\n" @ONLY)
    string(REPLACE ".h" ".cpp" _c "${_h}")
    list(APPEND _wg_gui_chart_sources src/charts/${_c} src/charts/${_h})
endforeach()

add_library(wg_gui STATIC
    src/ParameterFormWidget.cpp src/ParameterFormWidget.h
    src/DataPreviewWidget.cpp   src/DataPreviewWidget.h
    ${_wg_gui_chart_sources})
set_target_properties(wg_gui PROPERTIES AUTOMOC ON)
target_link_libraries(wg_gui PRIVATE GW::ImportedFlags)
target_link_libraries(wg_gui PUBLIC gw_common_flags wg_core Qt6::Widgets Qt6::Charts)
target_include_directories(wg_gui PUBLIC
    $<BUILD_INTERFACE:${_wg_gui_fwd}>
    $<BUILD_INTERFACE:${_wg_gui_src}>)
add_library(WG::gui ALIAS wg_gui)
