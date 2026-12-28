# Unit tests of the native gridded variogram engine and the reproduction
# checks (WS12). Label unit. The comparison with vw.directional needs vw_core.
if(NOT TARGET gw_engines)
    return()
endif()
get_target_property(_gw_engines_type gw_engines TYPE)
if(_gw_engines_type STREQUAL "INTERFACE_LIBRARY")
    return()
endif()
gw_add_catch2_test(test_gw_engines_gridded
    SOURCES test_gridded_engine.cpp test_reproduction.cpp
    DEPS gw_engines gw_model
    LABELS unit)
if(TARGET test_gw_engines_gridded)
    target_compile_definitions(test_gw_engines_gridded PRIVATE
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")
    if(TARGET vw_core)
        target_compile_definitions(test_gw_engines_gridded PRIVATE GW_TEST_HAVE_VW=1)
    endif()
endif()
