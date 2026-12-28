# Workbench glue (not imported): builds the GSLIB Fortran project in this
# directory as an ExternalProject when no prebuilt GW_GSLIB_BIN_DIR is given
# (included by cmake/gw_gslib.cmake). Needs a Fortran compiler: Intel ifx
# (Windows/Linux; on Windows run from a oneAPI environment) or gfortran.
# GW_BUILD_GSLIB=AUTO skips quietly when none is found; ON fails.
include_guard(GLOBAL)
include(ExternalProject)

set(GW_GSLIB_FORTRAN_COMPILER "" CACHE FILEPATH "Fortran compiler for the GSLIB ExternalProject (empty: search ifx, gfortran)")
set(_gw_fc "${GW_GSLIB_FORTRAN_COMPILER}")
if(NOT _gw_fc)
    find_program(_gw_fc_found NAMES ifx gfortran
        HINTS "$ENV{IFX_ROOT}/bin" "$ENV{ONEAPI_ROOT}/compiler/latest/bin"
              "C:/Program Files (x86)/Intel/oneAPI/compiler/latest/bin")
    set(_gw_fc "${_gw_fc_found}")
endif()

if(NOT _gw_fc)
    if(GW_BUILD_GSLIB STREQUAL "ON")
        message(FATAL_ERROR "[gw] GW_BUILD_GSLIB=ON but no Fortran compiler (ifx/gfortran) was found")
    endif()
    set(GW_GSLIB_RUNTIME_DIR "")
    return()
endif()

set(_gw_gslib_bin "${CMAKE_BINARY_DIR}/gslib/bin")
ExternalProject_Add(gslib_fortran
    SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}"
    BINARY_DIR "${CMAKE_BINARY_DIR}/gslib"
    CMAKE_GENERATOR "${CMAKE_GENERATOR}"
    CMAKE_ARGS
        -DCMAKE_Fortran_COMPILER=${_gw_fc}
        -DCMAKE_BUILD_TYPE=Release
        -DGSLIB_OUTPUT_DIR=${_gw_gslib_bin}
    INSTALL_COMMAND ""
    BUILD_ALWAYS OFF
    USES_TERMINAL_BUILD ON)
set(GW_GSLIB_RUNTIME_DIR "${_gw_gslib_bin}")
