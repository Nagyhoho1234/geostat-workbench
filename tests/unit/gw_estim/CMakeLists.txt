# gw_estim unit tests (WS7b): covariance evaluator, search, native.krige3d,
# equality with the gs.kriging2d adapter.
if(NOT TARGET gw_estim)
    return()
endif()
gw_add_catch2_test(test_gw_estim
    SOURCES test_gw_estim.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS "unit;gw_estim")
gw_add_optional_subdirectory(sim)   # WS11: native simulation unit tests
# D46: native indicator kriging.
gw_add_catch2_test(test_gw_estim_ik3d
    SOURCES test_ik3d.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS "unit;gw_estim")
