# gw_model — session types, project, commands, persistence, conventions
# (contracts C1-C3, C6). Qt-free; depends only on gs_core and nlohmann_json.
# Sources are globbed so several workstreams (WS5: src/variogram*,
# src/convention/; WS6: the rest) can add files without editing this file.
file(GLOB_RECURSE GW_MODEL_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_MODEL_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

gw_add_library(gw_model
    SOURCES ${GW_MODEL_SOURCES}
    HEADERS ${GW_MODEL_HEADERS}
    DEPS gs_core nlohmann_json::nlohmann_json)
