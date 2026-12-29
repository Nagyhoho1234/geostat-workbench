# Copied code, original namespaces kept (see PROVENANCE.json). Build glue for
# the WinGslib and VarioWin parts is added by WS3/WS4.
gw_add_optional_subdirectory(gs_core)
# fast_float (third_party/fast_float, header-only): floating-point parsing for
# gs::core::from_chars on every platform (D53).
if(TARGET gs_core)
    add_library(gw_fast_float INTERFACE)
    target_include_directories(gw_fast_float SYSTEM INTERFACE
        "${PROJECT_SOURCE_DIR}/third_party/fast_float/include")
    target_link_libraries(gs_core PUBLIC gw_fast_float)
endif()
if(GW_CONTRACTS_ONLY)
    return()   # gw_model needs only gs_core
endif()
gw_add_optional_subdirectory(gs_mathtext)
gw_add_optional_subdirectory(gs_expr)
gw_add_optional_subdirectory(gs_geom)
gw_add_optional_subdirectory(gs_crs)
gw_add_optional_subdirectory(gs_io)
gw_add_optional_subdirectory(gs_gridding)
gw_add_optional_subdirectory(vw_core)       # WS4
gw_add_optional_subdirectory(vw_io)         # WS4
gw_add_optional_subdirectory(wg_core)       # WS3
if(GW_BUILD_GUI)
    gw_add_optional_subdirectory(wg_gui)    # WS10
    gw_add_optional_subdirectory(vw_gui)    # WS9
endif()
