# gw_gslib — roles (contract C5), binder, run orchestrator, importers (WS8).
# roles.hpp is Qt-free; the binder/orchestrator use Qt Core through wg_core,
# which WS8 links here when it lands. Sources are globbed.
file(GLOB_RECURSE GW_GSLIB_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_GSLIB_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

gw_add_library(gw_gslib
    SOURCES ${GW_GSLIB_SOURCES}
    HEADERS ${GW_GSLIB_HEADERS}
    DEPS gw_model gw_engines)
