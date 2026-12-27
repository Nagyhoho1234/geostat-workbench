# =============================================================================
#  gs_crs — WS-02 CRS Catalog, 28 Projections, Sidecars, Parallel Vector
#  Reprojection & 10-Method Spatial Warp Engine (Tasks T-016..T-022)
# =============================================================================

set(_gs_crs_deps gs_core)
if(TARGET PROJ::proj)
    list(APPEND _gs_crs_deps PROJ::proj)
endif()
if(TARGET GDAL::GDAL)
    list(APPEND _gs_crs_deps GDAL::GDAL)
endif()
if(TARGET nlohmann_json::nlohmann_json)
    list(APPEND _gs_crs_deps nlohmann_json::nlohmann_json)
endif()

gs_add_library(gs_crs
    SOURCES
        src/catalog.cpp
        src/custom_crs.cpp
        src/projections.cpp
        src/sidecars.cpp
        src/reproject_vector.cpp
        src/warp_poly.cpp
        src/warp_rbf.cpp
        src/georef_io.cpp
        src/warp_raster.cpp
        src/proj_env.cpp
    HEADERS
        src/catalog.hpp
        src/custom_crs.hpp
        src/projections.hpp
        src/sidecars.hpp
        src/reproject_vector.hpp
        src/warp_poly.hpp
        src/warp_rbf.hpp
        src/georef_io.hpp
        src/warp_raster.hpp
        src/proj_env.hpp
    DEPS
        ${_gs_crs_deps}
)

target_include_directories(gs_crs PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_library(GS::crs ALIAS gs_crs)

# Last-resort proj.db location for developer builds: the PROJ data directory of
# the toolchain found at configure time. Installed/staged builds resolve
# <exe>/../share/proj (or PROJ_DATA) first; see src/proj_env.cpp.
set(_gs_proj_build_data_dir "")
set(_gs_proj_candidates "")
if(DEFINED PROJ_DIR AND PROJ_DIR)
    list(APPEND _gs_proj_candidates "${PROJ_DIR}/../../../share/proj")
endif()
if(TARGET PROJ::proj)
    get_target_property(_gs_proj_incs PROJ::proj INTERFACE_INCLUDE_DIRECTORIES)
    if(_gs_proj_incs)
        foreach(_inc IN LISTS _gs_proj_incs)
            if(NOT _inc MATCHES "\\$<")
                list(APPEND _gs_proj_candidates "${_inc}/../share/proj")
            endif()
        endforeach()
    endif()
endif()
foreach(_cand IN LISTS _gs_proj_candidates)
    get_filename_component(_cand_abs "${_cand}" ABSOLUTE)
    if(EXISTS "${_cand_abs}/proj.db")
        set(_gs_proj_build_data_dir "${_cand_abs}")
        break()
    endif()
endforeach()
if(_gs_proj_build_data_dir)
    target_compile_definitions(gs_crs PRIVATE
        GS_PROJ_BUILD_DATA_DIR="${_gs_proj_build_data_dir}")
    message(STATUS "[gs_crs] build-time PROJ data dir: ${_gs_proj_build_data_dir}")
else()
    message(STATUS "[gs_crs] build-time PROJ data dir not found (runtime uses PROJ_DATA / <exe>/../share/proj)")
endif()
target_compile_features(gs_crs PUBLIC cxx_std_23)
