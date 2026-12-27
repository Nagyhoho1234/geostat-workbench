# =============================================================================
#  wg_core — WinGslib core (schema loader, .par engine, process runner,
#  backend discovery, settings, GeoEAS reader), copied from WinGslib 766c7ec.
#  Build glue written for the Workbench (WS3); the sources keep their names
#  and global classes. Qt 6 Core only, no GUI.
# =============================================================================
#  WinGslib code and its tests include the headers as "core/<X>.h" and
#  "data/GeoEasData.h" (WinGslib's src/ layout). The snapshot keeps the files
#  flat in src/, so forwarding headers recreate that layout in the build tree.
if(NOT TARGET Qt6::Core)
    find_package(Qt6 6.5 QUIET COMPONENTS Core)
endif()
if(NOT TARGET Qt6::Core)
    message(STATUS "[gw] Qt6::Core not found — skipping wg_core")
    return()
endif()

set(_wg_src "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(_wg_core_headers BackendRegistry.h ConfigManager.h ParFile.h ProcessRunner.h ProgramSchema.h)
set(_wg_fwd "${CMAKE_CURRENT_BINARY_DIR}/include")
foreach(_h IN LISTS _wg_core_headers)
    file(CONFIGURE OUTPUT "${_wg_fwd}/core/${_h}"
         CONTENT "#pragma once\n#include \"${_wg_src}/${_h}\"\n" @ONLY)
endforeach()
file(CONFIGURE OUTPUT "${_wg_fwd}/data/GeoEasData.h"
     CONTENT "#pragma once\n#include \"${_wg_src}/GeoEasData.h\"\n" @ONLY)

add_library(wg_core STATIC
    src/BackendRegistry.cpp src/BackendRegistry.h
    src/ConfigManager.cpp   src/ConfigManager.h
    src/GeoEasData.cpp      src/GeoEasData.h
    src/ParFile.cpp         src/ParFile.h
    src/ProcessRunner.cpp   src/ProcessRunner.h
    src/ProgramSchema.cpp   src/ProgramSchema.h)
set_target_properties(wg_core PROPERTIES AUTOMOC ON)
target_link_libraries(wg_core PRIVATE GW::ImportedFlags)
target_link_libraries(wg_core PUBLIC gw_common_flags Qt6::Core)
target_include_directories(wg_core PUBLIC
    $<BUILD_INTERFACE:${_wg_fwd}>
    $<BUILD_INTERFACE:${_wg_src}>)
add_library(WG::core ALIAS wg_core)

# Directory the schemas are loaded from (tests, apps).
get_filename_component(_gw_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(GW_SCHEMAS_DIR "${_gw_repo}/schemas" CACHE INTERNAL "Operation schemas")
