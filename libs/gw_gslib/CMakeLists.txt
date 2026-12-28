# gw_gslib — roles (contract C5), binder, run orchestrator, importers (WS8).
# roles.hpp is Qt-free; the binder/orchestrator use Qt Core through wg_core
# (WinGslib schema loader and ProcessRunner). Sources are globbed.
file(GLOB_RECURSE GW_GSLIB_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_GSLIB_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

if(NOT TARGET wg_core)
    # Contracts-only builds (no Qt): roles only.
    list(FILTER GW_GSLIB_SOURCES INCLUDE REGEX "roles(_parse)?\\.cpp$")
    gw_add_library(gw_gslib
        SOURCES ${GW_GSLIB_SOURCES}
        HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/gw/gslib/roles.hpp
        DEPS gw_model gw_engines)
    return()
endif()

gw_add_library(gw_gslib
    SOURCES ${GW_GSLIB_SOURCES}
    HEADERS ${GW_GSLIB_HEADERS}
    DEPS gw_model gw_engines wg_core Qt6::Core)

get_filename_component(_gw_repo "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
target_compile_definitions(gw_gslib PRIVATE GW_SOURCE_SCHEMAS_DIR="${_gw_repo}/schemas")

# Copies the Qt runtime DLLs next to an executable that links gw_gslib (Windows),
# so tests and gwb run without PATH changes.
function(gw_gslib_copy_runtime target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_RUNTIME_DLLS:${target}> $<TARGET_FILE_DIR:${target}>
            COMMAND_EXPAND_LISTS)
    endif()
endfunction()
