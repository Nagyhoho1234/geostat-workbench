# gw_app — application-level glue shared by apps/workbench (through gw_ui) and
# apps/gwb (contracts-v3). It may depend on every service library: gw_engines,
# gw_estim and gw_gslib. Owned by the lead.
file(GLOB_RECURSE GW_APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_APP_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")

if(NOT TARGET gw_engines)
    return()
endif()

gw_add_library(gw_app
    SOURCES ${GW_APP_SOURCES}
    HEADERS ${GW_APP_HEADERS}
    DEPS gw_model gw_engines)
if(TARGET gw_estim)
    target_link_libraries(gw_app PUBLIC gw_estim)
    target_compile_definitions(gw_app PRIVATE GW_APP_HAVE_ESTIM=1)
endif()
if(TARGET gw_gslib AND TARGET wg_core)
    target_link_libraries(gw_app PUBLIC gw_gslib)
    target_compile_definitions(gw_app PRIVATE GW_APP_HAVE_GSLIB=1)
endif()
if(TARGET gs_io)
    # Wave 4: grid export (Surfer .grd, GeoTIFF, ESRI ASCII, VTK) through gs_io.
    target_link_libraries(gw_app PRIVATE gs_io)
    target_compile_definitions(gw_app PRIVATE GW_APP_HAVE_GS_IO=1)
    if(TARGET GDAL::GDAL)
        target_compile_definitions(gw_app PRIVATE GW_APP_HAVE_GDAL=1)
    endif()
endif()
