# gw_ui — session-aware Qt Widgets/Charts panels (docs/plan.md §4.2).
#
# Sources are globbed so several workstreams add files without editing this
# file:
#   src/shell/, src/vario/      WS9  (app shell, project tree, Variogram Studio)
#   src/toolbox/, src/charts/   WS10 (GSLIB Toolbox, chart views)
#   src/checks/, src/view3d/    WS12 (wave 3)
#   src/sim/                    lead (I3: Simulate / Postsim dialogs)
# Public headers live under include/gw/ui/<area>/. WS10: if the toolbox needs
# wg_gui or gw_gslib, they are linked below when the targets exist; ask WS9
# (owner of this file) for anything else.
file(GLOB_RECURSE GW_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_UI_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

if(NOT TARGET Qt6::Widgets OR NOT TARGET gw_engines)
    return()
endif()

gw_add_library(gw_ui
    SOURCES ${GW_UI_SOURCES}
    HEADERS ${GW_UI_HEADERS}
    DEPS gw_model gw_engines Qt6::Widgets)
set_target_properties(gw_ui PROPERTIES AUTOMOC ON)
# WS10 code (and its tests) include "toolbox/..." and "charts/..." from src/.
target_include_directories(gw_ui PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)
if(TARGET Qt6::Charts)
    target_link_libraries(gw_ui PUBLIC Qt6::Charts)
endif()
if(TARGET vw_gui)
    target_link_libraries(gw_ui PUBLIC vw_gui)
endif()
if(TARGET gw_estim)
    # Session registers estim::register_estim_services as well (E-WS7b-5).
    target_link_libraries(gw_ui PUBLIC gw_estim)
    target_compile_definitions(gw_ui PRIVATE GW_UI_HAVE_ESTIM=1)
endif()
if(TARGET wg_gui)
    target_link_libraries(gw_ui PUBLIC wg_gui)
endif()
if(TARGET gw_gslib)
    target_link_libraries(gw_ui PUBLIC gw_gslib)
    if(TARGET wg_core)
        # Wave 4: Settings edits the GSLIB Toolbox config (ConfigManager, E17).
        target_compile_definitions(gw_ui PRIVATE GW_UI_HAVE_GSLIB=1)
    endif()
endif()
if(TARGET gw_app)
    # contracts-v3: Session registers every service through gw::app::register_all_services.
    target_link_libraries(gw_ui PUBLIC gw_app)
    target_compile_definitions(gw_ui PRIVATE GW_UI_HAVE_APP=1)
endif()
