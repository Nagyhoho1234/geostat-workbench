# =============================================================================
#  Geostatistics Workbench — root build (contract C7)
# =============================================================================
#  Every library, app and test directory is registered here up front and is
#  built once a workstream has added its CMakeLists.txt (see docs/plan.md §8.4).
#  Workstreams edit only the CMakeLists.txt files inside directories they own.
#  The GSLIB Fortran programs are a separate CMake project (third_party/gslib)
#  so C++ developers never need a Fortran compiler.
# =============================================================================
cmake_minimum_required(VERSION 3.28)
# macOS: the oldest release the binaries run on (D53), set before project().
# macOS 15, the release of the macos-15 CI runner (owner's choice; the code
# itself needs 13.3, for floating-point std::to_chars in Apple's libc++).
# Floating-point parsing uses fast_float, not std::from_chars (macOS 26).
# An explicit -DCMAKE_OSX_DEPLOYMENT_TARGET or MACOSX_DEPLOYMENT_TARGET wins.
# (CMake caches an empty value on macOS, so an empty one counts as unset.)
if(CMAKE_HOST_APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version of the binaries" FORCE)
endif()
project(GeostatWorkbench VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(GW_BUILD_GUI "Build the Qt Widgets/Charts GUI (gw_ui, apps/workbench)" ON)
option(GW_BUILD_TESTS "Build tests" ON)
option(GW_CONTRACTS_ONLY "Build only gs_core, the gw_* contract libraries and the contract test" OFF)
if(GW_CONTRACTS_ONLY)
    set(GW_BUILD_GUI OFF CACHE BOOL "" FORCE)
endif()
set(GW_BUILD_GSLIB "AUTO" CACHE STRING "Build the GSLIB Fortran programs: ON, OFF or AUTO")
set_property(CACHE GW_BUILD_GSLIB PROPERTY STRINGS ON OFF AUTO)
set(GW_GSLIB_BIN_DIR "" CACHE PATH "Directory with prebuilt GSLIB executables (overrides GW_BUILD_GSLIB)")

include(gw_helpers)
include(gw_dependencies)

# ---- libraries (dependency order) ---------------------------------------------
add_subdirectory(libs)

# ---- applications ----------------------------------------------------------------
if(NOT GW_CONTRACTS_ONLY)
    gw_add_optional_subdirectory(apps/gwb)
    if(GW_BUILD_GUI)
        gw_add_optional_subdirectory(apps/workbench)
    endif()
endif()

# ---- GSLIB (separate Fortran project) --------------------------------------------
include(gw_gslib)

# ---- tests -------------------------------------------------------------------------
if(GW_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
# Every test finds Qt and vcpkg DLLs without relying on the caller's PATH.
if(BUILD_TESTING)
    gw_apply_test_runtime_env()
endif()

# ---- install rules and packaging (WS1, plan §6.3) ---------------------------------
include(gw_install)
