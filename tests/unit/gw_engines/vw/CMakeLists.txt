# Unit and parity tests of the VarioWin adapters in gw_engines (WS4).
#   test_gw_engines_vw         label unit
#   test_gw_engines_vw_parity  label parity: GSLIB oracle fixtures v1
#                              (tests/oracle/v1) and, when GSLIB executables
#                              are available, live gamv runs (weighted case).
if(NOT TARGET gw_engines OR NOT TARGET vw_core)
    return()
endif()
get_filename_component(_gw_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
set(_gw_vw_test_defs
    GW_REPO_ROOT="${_gw_repo_root}"
    GW_GSLIB_BIN_DIR="${GW_GSLIB_RUNTIME_DIR}"
    GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")

gw_add_catch2_test(test_gw_engines_vw
    SOURCES test_vw_adapters.cpp test_vw_lm_fitter.cpp vw_test_support.cpp
    DEPS gw_engines vw_core vw_io_legacy
    LABELS unit)
gw_add_catch2_test(test_gw_engines_vw_parity
    SOURCES test_vw_parity.cpp vw_test_support.cpp
    DEPS gw_engines vw_core vw_io_legacy
    LABELS parity)
foreach(_t test_gw_engines_vw test_gw_engines_vw_parity)
    if(TARGET ${_t})
        target_compile_definitions(${_t} PRIVATE ${_gw_vw_test_defs})
        target_include_directories(${_t} PRIVATE "${_gw_repo_root}/libs/gw_engines/src/vw")
    endif()
endforeach()
