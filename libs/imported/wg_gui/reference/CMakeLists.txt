cmake_minimum_required(VERSION 3.24)
project(WinGslibQt
    VERSION 0.1.0
    DESCRIPTION "Cross-platform successor to WinGslib, driving GSLIB Reborn"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

find_package(Qt6 REQUIRED COMPONENTS Core Widgets Test Charts)

# Absolute path to GSLIB Reborn's compiled binaries, used by integration
# tests that need a real executable to run against. Overridable via
# -DWINGSLIB_GSLIB_REBORN_BIN_OPT_DIR=... if the machine differs. Defaults to
# a known Windows dev-machine path on Windows; empty elsewhere so integration
# tests cleanly QSKIP on platforms/machines without the backend built.
if(WIN32)
    set(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR "C:/Codename_EpicFury/gslib2_opt/bin_opt"
        CACHE PATH "Directory containing compiled GSLIB Reborn executables")
else()
    set(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR ""
        CACHE PATH "Directory containing compiled GSLIB Reborn executables")
endif()

add_subdirectory(src)

option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
