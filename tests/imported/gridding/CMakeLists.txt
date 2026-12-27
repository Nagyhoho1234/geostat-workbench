# =============================================================================
#  Imported Gridding Studio Catch2 tests (WS7a)
# =============================================================================
#  Mirrors gridding-software tests/gs_*/CMakeLists.txt @ 4570c17. The test
#  sources are verbatim (see PROVENANCE.json); only this file is Workbench glue.
#  Requires gs_add_catch2_test() (gridding-software cmake/helpers.cmake) and
#  Catch2::Catch2WithMain. Each suite is registered only if its library target
#  exists, so a partial build (e.g. gs_core + gs_expr) still runs its tests.
# =============================================================================

if(NOT TARGET Catch2::Catch2WithMain)
    message(STATUS "[gw:tests] Catch2 not found - skipping imported gridding tests")
    return()
endif()

# Several sources include library-private headers by their path in the source
# tree, "../../libs/gs_<lib>/src/<header>". Here the libraries live under
# libs/imported/, so generate forwarding headers at shim/libs/gs_<lib>/src/ and
# put shim/a/b on the include path: "../../libs/..." then resolves into shim/.
set(_gw_gs_shim "${CMAKE_CURRENT_BINARY_DIR}/shim")
file(MAKE_DIRECTORY "${_gw_gs_shim}/a/b")
get_filename_component(_gw_gs_libs "${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/imported" ABSOLUTE)
file(GLOB _gw_gs_private_headers RELATIVE "${_gw_gs_libs}" "${_gw_gs_libs}/gs_*/src/*.hpp")
foreach(_h IN LISTS _gw_gs_private_headers)
    set(_content "#pragma once\n#include \"${_gw_gs_libs}/${_h}\"\n")
    set(_out "${_gw_gs_shim}/libs/${_h}")
    if(EXISTS "${_out}")
        file(READ "${_out}" _old)
    else()
        set(_old "")
    endif()
    if(NOT _old STREQUAL _content)
        file(WRITE "${_out}" "${_content}")
    endif()
endforeach()

set(_u "${CMAKE_CURRENT_SOURCE_DIR}/unit")

function(gw_gs_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;LABELS" ${ARGN})
    foreach(_d IN LISTS ARG_DEPS)
        if(NOT TARGET ${_d})
            message(STATUS "[gw:tests] ${_d} not built - skipping ${name}")
            return()
        endif()
    endforeach()
    gs_add_catch2_test(${name}
        SOURCES ${ARG_SOURCES}
        DEPS ${ARG_DEPS} Catch2::Catch2WithMain
        LABELS ${ARG_LABELS})
    target_include_directories(${name} PRIVATE "${_gw_gs_shim}/a/b")
endfunction()

gw_gs_test(gs_core_tests
    SOURCES
        ${_u}/test_core_types.cpp
        ${_u}/test_core_scheduler.cpp
        ${_u}/test_t-003.cpp
        ${_u}/test_t-004.cpp
        ${_u}/test_t-005.cpp
        ${_u}/test_t-006.cpp
    DEPS gs_core
    LABELS "imported;gridding;unit;gs_core")

gw_gs_test(gs_expr_tests
    SOURCES
        ${_u}/test_t-009.cpp
        ${_u}/test_t-010.cpp
        ${_u}/test_t-011.cpp
        ${_u}/test_review_expr_hardening.cpp
        ${_u}/test_charconv_fallback.cpp
    DEPS gs_expr gs_core
    LABELS "imported;gridding;unit;gs_expr")

# Only meaningful where Boost.Math replaces the std:: special functions.
if(TARGET gs_expr AND TARGET Boost::headers)
    gw_gs_test(gs_expr_special_math_tests
        SOURCES ${_u}/test_special_math_boost.cpp
        DEPS gs_expr Boost::headers
        LABELS "imported;gridding;unit;gs_expr")
endif()

gw_gs_test(gs_mathtext_tests
    SOURCES
        ${_u}/test_t-012.cpp
        ${_u}/test_t-013.cpp
        ${_u}/test_t-014.cpp
        ${_u}/test_t-015.cpp
    DEPS gs_mathtext gs_core
    LABELS "imported;gridding;unit;gs_mathtext")

gw_gs_test(gs_crs_tests
    SOURCES
        ${_u}/test_t-016.cpp
        ${_u}/test_t-017.cpp
        ${_u}/test_t-018.cpp
        ${_u}/test_t-019.cpp
        ${_u}/test_t-020.cpp
        ${_u}/test_t-021.cpp
        ${_u}/test_t-022.cpp
        ${_u}/test_crs_axis_order.cpp
    DEPS gs_crs gs_core
    LABELS "imported;gridding;unit;gs_crs")

gw_gs_test(gs_io_tests
    SOURCES
        ${_u}/test_t-023.cpp
        ${_u}/test_t-024.cpp
        ${_u}/test_t-025.cpp
        ${_u}/test_t-026.cpp
        ${_u}/test_t-027.cpp
        ${_u}/test_t-028.cpp
        ${_u}/test_t-029.cpp
        ${_u}/test_t-030.cpp
        ${_u}/test_t-031.cpp
        ${_u}/test_t-032.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_io/test_f32_io.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_io/test_f33_formats.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_io/test_review_io_hardening.cpp
        ${_u}/test_review_round3_io.cpp
    DEPS gs_io gs_crs gs_mathtext gs_core
    LABELS "imported;gridding;unit;gs_io")

gw_gs_test(gs_geom_tests
    SOURCES
        ${_u}/test_t-057.cpp
        ${_u}/test_t-058.cpp
        ${_u}/test_t-059.cpp
        ${_u}/test_t-060.cpp
        ${_u}/test_t-061.cpp
        ${_u}/test_t-062.cpp
        ${_u}/test_t-063.cpp
        ${_u}/test_t-064.cpp
    DEPS gs_geom gs_core
    LABELS "imported;gridding;unit;gs_geom")

gw_gs_test(gs_gridding_tests
    SOURCES
        ${_u}/test_t-033.cpp
        ${_u}/test_t-034.cpp
        ${_u}/test_t-035.cpp
        ${_u}/test_t-036.cpp
        ${_u}/test_t-037.cpp
        ${_u}/test_t-038.cpp
        ${_u}/test_t-039.cpp
        ${_u}/test_t-040.cpp
        ${_u}/test_t-041.cpp
        ${_u}/test_t-042.cpp
        ${_u}/test_t-043.cpp
        ${_u}/test_t-044.cpp
        ${_u}/test_t-045.cpp
        ${_u}/test_t-046.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_gridding/test_f29_gridding.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_gridding/test_review_fixes.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_gridding/test_review_round3_gridding.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/gs_gridding/test_review_round4_gridding.cpp
    DEPS gs_gridding gs_geom gs_expr gs_core
    LABELS "imported;gridding;unit;gs_gridding")
