# Copied code, original namespaces kept (see PROVENANCE.json). Build glue for
# the WinGslib and VarioWin parts is added by WS3/WS4.
gw_add_optional_subdirectory(gs_core)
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
