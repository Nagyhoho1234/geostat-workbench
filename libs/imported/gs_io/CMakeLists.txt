# =============================================================================
#  gs_io — WS-03 Universal I/O, Codecs & Project Persistence (Tasks T-023..T-032)
# =============================================================================

set(_gs_io_deps gs_core gs_crs gs_mathtext)
set(_gs_io_defs "")
if(TARGET GDAL::GDAL)
    list(APPEND _gs_io_deps GDAL::GDAL)
    list(APPEND _gs_io_defs GS_IO_HAS_GDAL=1)
endif()
if(TARGET PROJ::proj)
    list(APPEND _gs_io_deps PROJ::proj)
    list(APPEND _gs_io_defs GS_IO_HAS_PROJ=1)
endif()
if(TARGET SQLite3::SQLite3)
    list(APPEND _gs_io_deps SQLite3::SQLite3)
    list(APPEND _gs_io_defs GS_IO_HAS_SQLITE3=1)
elseif(TARGET SQLite::SQLite3)
    list(APPEND _gs_io_deps SQLite::SQLite3)
    list(APPEND _gs_io_defs GS_IO_HAS_SQLITE3=1)
endif()
if(TARGET libzip::zip)
    list(APPEND _gs_io_deps libzip::zip)
    list(APPEND _gs_io_defs GS_IO_HAS_LIBZIP=1)
else()
    find_library(GS_LIBZIP_LIBRARY NAMES zip libzip)
    if(GS_LIBZIP_LIBRARY)
        list(APPEND _gs_io_deps "${GS_LIBZIP_LIBRARY}")
        list(APPEND _gs_io_defs GS_IO_HAS_LIBZIP=1)
    endif()
endif()
if(TARGET nlohmann_json::nlohmann_json)
    list(APPEND _gs_io_deps nlohmann_json::nlohmann_json)
    list(APPEND _gs_io_defs GS_IO_HAS_JSON=1)
endif()
if(WIN32)
    list(APPEND _gs_io_deps odbc32)
endif()
find_library(GS_PQ_LIBRARY NAMES pq libpq)
if(GS_PQ_LIBRARY)
    list(APPEND _gs_io_deps "${GS_PQ_LIBRARY}")
    list(APPEND _gs_io_defs GS_IO_HAS_LIBPQ=1)
endif()
# Debian/Ubuntu ship the serial HDF5 as "libhdf5_serial" with its headers in
# <prefix>/include/hdf5/serial, which is not on the default include path.
find_library(GS_HDF5_LIBRARY NAMES hdf5 libhdf5 hdf5_serial)
set(_gs_io_hdf5_include "")
set(_gs_io_has_hdf5 OFF)
if(GS_HDF5_LIBRARY MATCHES "hdf5_serial")
    find_path(GS_HDF5_SERIAL_INCLUDE_DIR NAMES hdf5.h PATH_SUFFIXES hdf5/serial)
    mark_as_advanced(GS_HDF5_SERIAL_INCLUDE_DIR)
    if(GS_HDF5_SERIAL_INCLUDE_DIR)
        set(_gs_io_hdf5_include "${GS_HDF5_SERIAL_INCLUDE_DIR}")
        set(_gs_io_has_hdf5 ON)
    endif()
elseif(GS_HDF5_LIBRARY)
    set(_gs_io_has_hdf5 ON)
endif()
if(_gs_io_has_hdf5)
    list(APPEND _gs_io_deps "${GS_HDF5_LIBRARY}")
    list(APPEND _gs_io_defs GS_IO_HAS_HDF5=1)
endif()

gs_add_library(gs_io
    SOURCES
        src/surfer_grd.cpp
        src/gdal_grids.cpp
        src/tiled_raster.cpp
        src/raster_export.cpp
        src/bln_codec.cpp
        src/vector_codecs.cpp
        src/tabular_text.cpp
        src/excel_codec.cpp
        src/db_import.cpp
        src/style_codecs.cpp
        src/project_io.cpp
    HEADERS
        src/surfer_grd.hpp
        src/gdal_grids.hpp
        src/tiled_raster.hpp
        src/raster_export.hpp
        src/bln_codec.hpp
        src/vector_codecs.hpp
        src/tabular_text.hpp
        src/excel_codec.hpp
        src/db_import.hpp
        src/style_codecs.hpp
        src/project_io.hpp
        src/gs_io_internal.hpp
    DEPS
        ${_gs_io_deps}
)

target_include_directories(gs_io PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(_gs_io_hdf5_include)
    target_include_directories(gs_io SYSTEM PRIVATE "${_gs_io_hdf5_include}")
endif()
if(_gs_io_defs)
    target_compile_definitions(gs_io PUBLIC ${_gs_io_defs})
endif()
add_library(GS::io ALIAS gs_io)
target_compile_features(gs_io PUBLIC cxx_std_23)
