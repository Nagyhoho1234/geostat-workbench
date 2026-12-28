# Native simulation unit tests (WS11): normal scores, back-transform, postsim,
# determinism, cancellation, data reproduction, services, SISIM categorical.
if(NOT TARGET gw_estim)
    return()
endif()
gw_add_catch2_test(test_gw_estim_sim
    SOURCES test_gw_estim_sim.cpp
    DEPS gw_estim gw_engines gw_model
    LABELS "unit;gw_estim")
