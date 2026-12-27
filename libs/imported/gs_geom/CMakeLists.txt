# =============================================================================
#  gs_geom — WS-06 Vector Geometry, CAD Primitives, Reshape, Line Thinning /
#  Renka TSPACK, Connect/Break/Intersections, GEOS Polygon Ops, CGAL Delaunay/
#  Voronoi/Alpha Shapes, Layout Engine & Planar Measure (Tasks T-057..T-064)
# =============================================================================

# polygon_ops.cpp includes <geos_c.h> and triangulation.cpp includes CGAL
# headers unconditionally, so both are hard requirements of gs_geom. Fail at
# configure time with a clear message instead of an obscure compile error.
# Set -DGS_ALLOW_INCOMPLETE_LIBS=ON to skip gs_geom (and accept that its
# dependents will not build) when only e.g. gs_core is wanted.
option(GS_ALLOW_INCOMPLETE_LIBS "Skip libraries whose hard dependencies are missing" OFF)
if(GS_ALLOW_INCOMPLETE_LIBS)
    set(_gs_geom_missing_level WARNING)
else()
    set(_gs_geom_missing_level FATAL_ERROR)
endif()
set(_gs_geom_missing "")
set(_gs_geom_deps gs_core)
if(TARGET GEOS::geos_c)
    list(APPEND _gs_geom_deps GEOS::geos_c)
elseif(TARGET GEOS::geos)
    list(APPEND _gs_geom_deps GEOS::geos)
else()
    list(APPEND _gs_geom_missing GEOS)
    message(${_gs_geom_missing_level}
        "[gs_geom] GEOS (C API, target GEOS::geos_c) was not found, but gs_geom requires it "
        "for polygon overlay/buffer operations (src/polygon_ops.cpp). Install GEOS "
        "(MSYS2: pacman -S mingw-w64-ucrt-x86_64-geos; vcpkg: geos) and make sure "
        "GS_WITH_GEOS is not OFF, or point CMAKE_PREFIX_PATH / GEOS_DIR at its CMake config.")
endif()
if(TARGET CGAL::CGAL)
    list(APPEND _gs_geom_deps CGAL::CGAL)
else()
    list(APPEND _gs_geom_missing CGAL)
    message(${_gs_geom_missing_level}
        "[gs_geom] CGAL (target CGAL::CGAL) was not found, but gs_geom requires it for "
        "Delaunay/Voronoi/alpha-shape triangulation (src/triangulation.cpp). Install CGAL "
        "(MSYS2: pacman -S mingw-w64-ucrt-x86_64-cgal; vcpkg: cgal) and make sure "
        "GS_WITH_CGAL is not OFF, or point CMAKE_PREFIX_PATH / CGAL_DIR at its CMake config.")
endif()
if(_gs_geom_missing)
    message(WARNING "[gs_geom] skipped (missing: ${_gs_geom_missing}); GS_ALLOW_INCOMPLETE_LIBS=ON")
    return()
endif()

gs_add_library(gs_geom
    SOURCES
        src/primitives.cpp
        src/reshape.cpp
        src/thin.cpp
        src/tspack.cpp
        src/line_ops.cpp
        src/polygon_ops.cpp
        src/convert.cpp
        src/triangulation.cpp
        src/layout.cpp
        src/measure.cpp
    HEADERS
        src/primitives.hpp
        src/reshape.hpp
        src/thin.hpp
        src/tspack.hpp
        src/line_ops.hpp
        src/polygon_ops.hpp
        src/convert.hpp
        src/triangulation.hpp
        src/layout.hpp
        src/measure.hpp
    DEPS
        ${_gs_geom_deps}
)

target_include_directories(gs_geom PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_library(GS::geom ALIAS gs_geom)
target_compile_features(gs_geom PUBLIC cxx_std_23)
