# Unified variogram model and converters (WS5): docs/plan.md §3.5.
#
#   test_gw_variogram            unit    model evaluation, GSLIB converters, LMC, .par shapes
#   test_gw_variogram_engines    unit    VarioWin / Gridding Studio converters against the
#                                        copied evaluators (vw::VariogramModel, gs::gridding)
#   test_gw_variogram_vmodel     parity  GSLIB vmodel executable as oracle (skipped if absent)
#
# The engines test compiles the converter sources of gw_engines/src/convention/
# and the two copied evaluators directly, so it does not depend on how far
# gw_engines' own adapter dependencies (vw_core, gs_gridding) are linked yet.

set(_gw_root "${PROJECT_SOURCE_DIR}")
if(NOT EXISTS "${_gw_root}/libs/gw_model/src/variogram_detail.hpp")
    get_filename_component(_gw_root "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
endif()
set(_gw_model_src "${_gw_root}/libs/gw_model/src")

gw_add_catch2_test(test_gw_variogram
    SOURCES
        test_variogram_model.cpp
        test_variogram_gslib.cpp
        test_variogram_lmc.cpp
        test_variogram_lmc_fit.cpp
        test_variogram_par.cpp
    DEPS gw_model
    LABELS unit)
if(TARGET test_gw_variogram)
    target_include_directories(test_gw_variogram PRIVATE "${_gw_model_src}" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(test_gw_variogram PRIVATE
        GW_GSLIB_SMOKE_DIR="${_gw_root}/third_party/gslib/smoke_test")
endif()

# Copied evaluators, compiled with the relaxed flags of imported code.
set(_vw_types "${_gw_root}/libs/imported/vw_core/vw_types")
set(_gs_gridding "${_gw_root}/libs/imported/gs_gridding/src")
if(EXISTS "${_vw_types}/src/variogram_model.cpp" AND EXISTS "${_gs_gridding}/variogram_models.cpp"
   AND TARGET gs_core)
    add_library(gw_variogram_test_evaluators STATIC
        "${_vw_types}/src/variogram_model.cpp"
        "${_gs_gridding}/variogram_models.cpp")
    target_include_directories(gw_variogram_test_evaluators PUBLIC
        "${_vw_types}/include" "${_gs_gridding}")
    target_link_libraries(gw_variogram_test_evaluators PRIVATE GW::ImportedFlags PUBLIC gs_core)

    gw_add_catch2_test(test_gw_variogram_engines
        SOURCES
            test_variogram_engines.cpp
            "${_gw_root}/libs/gw_engines/src/convention/convert_variowin.cpp"
            "${_gw_root}/libs/gw_engines/src/convention/convert_gs2d.cpp"
        DEPS gw_model gw_variogram_test_evaluators
        LABELS unit)
    if(TARGET test_gw_variogram_engines)
        target_include_directories(test_gw_variogram_engines PRIVATE "${_gw_model_src}" "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
endif()

# vmodel oracle. GW_VMODEL_EXE (cache or environment) wins; otherwise the
# build's GSLIB directory (prebuilt GW_GSLIB_BIN_DIR or the GSLIB
# ExternalProject), then the local WS2 build.
set(_vmodel_default "")
if(GW_GSLIB_RUNTIME_DIR)
    set(_vmodel_default "${GW_GSLIB_RUNTIME_DIR}/vmodel${CMAKE_EXECUTABLE_SUFFIX}")
elseif(WIN32 AND EXISTS "C:/gw/build/ws2-gslib/bin/vmodel.exe")
    set(_vmodel_default "C:/gw/build/ws2-gslib/bin/vmodel.exe")
endif()
set(GW_VMODEL_EXE "${_vmodel_default}" CACHE FILEPATH "GSLIB vmodel executable for the parity test")
gw_add_catch2_test(test_gw_variogram_vmodel
    SOURCES test_variogram_vmodel.cpp
    DEPS gw_model
    LABELS parity)
if(TARGET test_gw_variogram_vmodel)
    target_include_directories(test_gw_variogram_vmodel PRIVATE "${_gw_model_src}" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(test_gw_variogram_vmodel PRIVATE
        GW_VMODEL_EXE_DEFAULT="${GW_VMODEL_EXE}"
        GW_ORACLE_V1_DIR="${_gw_root}/tests/oracle/v1")
endif()

# Catch2 SKIP exits with code 4: report skipped parity cases as skipped, not failed.
foreach(_t test_gw_variogram_vmodel)
    if(TARGET ${_t})
        set(_f "${CMAKE_CURRENT_BINARY_DIR}/${_t}_skip.cmake")
        file(WRITE "${_f}"
            "foreach(_t IN LISTS ${_t}_TESTS)\n"
            "  set_tests_properties(\"\${_t}\" PROPERTIES SKIP_RETURN_CODE 4)\n"
            "endforeach()\n")
        set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${_f}")
    endif()
endforeach()
