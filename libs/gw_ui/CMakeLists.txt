# =============================================================================
#  gw_ui — session-aware Qt Widgets/Charts panels (WS9 shell + Variogram
#  Studio, WS10 toolbox + charts, WS12 checks/3D).
#
#  TEMPORARY (WS10): minimal stand-in until WS9's gw_ui CMake lands on main.
#  WS9 owns this file; the lead keeps WS9's version at integration. The only
#  assumptions WS10 code makes: sources under src/ are globbed recursively,
#  src/ is a PUBLIC include root ("toolbox/…", "charts/…"), AUTOMOC is on,
#  and the library links gw_model, gw_gslib, wg_gui, Qt6::Widgets/Charts.
# =============================================================================
if(NOT TARGET wg_gui OR NOT TARGET gw_model OR NOT TARGET gw_gslib)
    message(STATUS "[gw] wg_gui/gw_model/gw_gslib unavailable — skipping gw_ui")
    return()
endif()

file(GLOB_RECURSE GW_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_UI_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

gw_add_library(gw_ui
    SOURCES ${GW_UI_SOURCES}
    HEADERS ${GW_UI_HEADERS}
    DEPS gw_model gw_gslib wg_gui Qt6::Widgets Qt6::Charts)
set_target_properties(gw_ui PROPERTIES AUTOMOC ON)
target_include_directories(gw_ui PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)
