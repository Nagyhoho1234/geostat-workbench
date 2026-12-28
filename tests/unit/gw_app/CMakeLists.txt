# gw_app unit tests (wave 4, lead): grid builder, native operations as
# commands (declustering, normal score, back-transform, kriging with the
# std-dev convention, cross-validation), undo/redo and staleness, and the
# registry defaults (E-G-1).
if(NOT TARGET gw_app)
    return()
endif()
gw_add_catch2_test(test_gw_app
    SOURCES test_gw_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")

# Fix round B: one request for native and GSLIB engines, search-from-model,
# modelling settings in the Project (sill policy, seed, conventions).
gw_add_catch2_test(test_fix_b_requests
    SOURCES test_fix_b_requests.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
if(TARGET test_fix_b_requests)
    target_compile_definitions(test_fix_b_requests PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
endif()

# m8 integration: interactions between fix rounds A (GSLIB exchange), B (engine
# requests) and C (project integrity). Needs the GSLIB library (exchange rule).
if(TARGET gw_gslib)
gw_add_catch2_test(test_m8_interactions
    SOURCES test_m8_interactions.cpp
    DEPS gw_app gw_engines gw_model gw_gslib
    LABELS "unit;gw_app")
if(TARGET test_m8_interactions)
    target_compile_definitions(test_m8_interactions PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
endif()
endif()

# Neon review fix round (n1): rerun of Studio GSLIB runs, refused kriging
# records, grid export/builder guards.
gw_add_catch2_test(test_neon_n1_app
    SOURCES test_neon_n1_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
if(TARGET test_neon_n1_app)
    target_compile_definitions(test_neon_n1_app PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
endif()
