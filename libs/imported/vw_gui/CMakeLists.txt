# vw_gui — VarioWin GUI widgets (WS9). Workbench build glue, not imported.
#
# Built: the two generic VarioWin views, LineChartWidget and PixelMapWidget,
# verbatim. They are used by the session-aware Variogram Studio in
# libs/gw_ui/src/vario/.
#
# Not built (kept verbatim as the reference the Studio was ported from):
# Project.*, the *TabWidget.* files and reference/. They are written against
# VarioWin's own Project (a private copy of the session state), which the
# Workbench replaces with gw::Project (docs/plan.md §2.1). Their session-aware
# rework lives in libs/gw_ui/src/vario/ (variogram, model and map tabs).
if(NOT TARGET Qt6::Widgets OR NOT TARGET vw_types)
    return()
endif()

add_library(vw_gui STATIC
    src/LineChartWidget.cpp
    src/LineChartWidget.hpp
    src/PixelMapWidget.cpp
    src/PixelMapWidget.hpp)
set_target_properties(vw_gui PROPERTIES AUTOMOC ON)
target_link_libraries(vw_gui PRIVATE GW::ImportedFlags)
target_link_libraries(vw_gui PUBLIC gw_common_flags Qt6::Widgets vw_types)
target_include_directories(vw_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_library(VW::gui ALIAS vw_gui)
