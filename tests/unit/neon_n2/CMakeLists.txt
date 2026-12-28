# Regression tests of the Neon review fix round n2 (docs/review/neon-verdicts.md):
# gw_estim, gw_engines and the variogram-model parts of gw_model. White-box
# access to the simulation internals (sim_common.hpp). Label unit.
if(NOT TARGET gw_estim OR NOT TARGET gw_engines OR NOT TARGET gs_gridding OR NOT TARGET Eigen3::Eigen)
    return()
endif()
get_filename_component(_gw_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
gw_add_catch2_test(test_neon_n2
    SOURCES test_neon_n2_estim.cpp test_neon_n2_engines.cpp test_neon_n2_model.cpp
    DEPS gw_estim gw_engines gw_model Eigen3::Eigen
    LABELS "unit;gw_estim;gw_engines")
if(TARGET test_neon_n2)
    target_include_directories(test_neon_n2 PRIVATE "${_gw_repo}/libs/gw_estim/src/sim")
endif()
