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
find_package(libzip CONFIG QUIET)

if(GW_BUILD_GUI)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Charts Test)
else()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Test)
endif()
set(CMAKE_AUTOMOC OFF)  # enabled per Qt target
