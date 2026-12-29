# Third-party dependencies (owned by WS1 after wave 0). Found once at the top
# level; libraries test for the imported targets (if(TARGET ...)).
include_guard(GLOBAL)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(Catch2 3 CONFIG QUIET)
if(TARGET Catch2::Catch2)
    include(Catch OPTIONAL)
endif()

# GW_CONTRACTS_ONLY: build only gs_core + the gw_* contract libraries and the
# contract test (no GIS/geometry/Qt dependencies). Used while the full vcpkg
# dependency set is unavailable, and as a fast contract-check configuration.
if(GW_CONTRACTS_ONLY)
    message(STATUS "[gw] GW_CONTRACTS_ONLY: skipping Eigen/GDAL/PROJ/GEOS/CGAL/SQLite/libzip/Qt")
    return()
endif()

find_package(Eigen3 CONFIG REQUIRED)
find_package(GDAL CONFIG QUIET)
if(NOT GDAL_FOUND)
    find_package(GDAL REQUIRED)
endif()
find_package(PROJ CONFIG REQUIRED)
find_package(GEOS CONFIG REQUIRED)
find_package(CGAL CONFIG REQUIRED)
find_package(SQLite3 REQUIRED)
# Ubuntu 24.04 libzip-dev ships a CMake package whose targets file also
# imports the zipcmp/zipmerge/ziptool programs (Ubuntu 24.04: packages zipcmp, zipmerge, ziptool; older: libzip-tools) and stops
# the configure step when they are absent. gs_io falls back to find_library.
set(_gw_libzip_cfg "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/cmake/libzip/libzip-targets.cmake")
if(CMAKE_LIBRARY_ARCHITECTURE AND EXISTS "${_gw_libzip_cfg}" AND NOT EXISTS "/usr/bin/zipcmp")
    message(STATUS "[gw] libzip CMake package unusable (zipcmp/zipmerge/ziptool not installed); using find_library")
else()
    find_package(libzip CONFIG QUIET)
endif()

if(GW_BUILD_GUI)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Charts Test)
else()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Test)
endif()
# Qt 6.8.3's FindWrapOpenGL.cmake links the AGL framework on macOS. The macOS
# 26 SDK no longer ships AGL (deprecated since 10.14); find_library still finds
# the stub under /System/Library/Frameworks of the running system, so every
# executable linking Qt OpenGL/Charts fails with "framework 'AGL' not found".
# Nothing in Qt 6 uses AGL: drop it when the SDK we compile against lacks it.
# (CMake 4 leaves CMAKE_OSX_SYSROOT empty; the compiler then uses xcrun's SDK.)
set(_gw_sdk "${CMAKE_OSX_SYSROOT}")
if(APPLE AND NOT _gw_sdk)
    execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE _gw_sdk
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(APPLE AND _gw_sdk AND TARGET WrapOpenGL::WrapOpenGL
   AND NOT EXISTS "${_gw_sdk}/System/Library/Frameworks/AGL.framework")
    get_target_property(_gw_wgl WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
    if(_gw_wgl)
        list(FILTER _gw_wgl EXCLUDE REGEX "(^-framework AGL$|/AGL\\.framework$)")
        set_target_properties(WrapOpenGL::WrapOpenGL PROPERTIES INTERFACE_LINK_LIBRARIES "${_gw_wgl}")
    endif()
endif()
set(CMAKE_AUTOMOC OFF)  # enabled per Qt target
