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

# Leftovers round (import): grid import (review D-10), vector point import via
# GDAL/OGR (E-G-10, E-D-3), band metadata on grids (review M3). The GeoPackage
# fixture is written with the GDAL C API when GDAL is available.
gw_add_catch2_test(test_import_exchange
    SOURCES test_import_exchange.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
if(TARGET test_import_exchange AND TARGET gs_io AND TARGET GDAL::GDAL)
    target_link_libraries(test_import_exchange PRIVATE GDAL::GDAL)
    target_compile_definitions(test_import_exchange PRIVATE GW_TEST_HAVE_GDAL=1)
endif()

# Leftovers round (gw_app): kriging in three steps (M7), the shared cancellation
# code of every registered service (L2), the default fit start model (E-D-3).
gw_add_catch2_test(test_leftovers_app
    SOURCES test_leftovers_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
if(TARGET test_leftovers_app)
    target_compile_definitions(test_leftovers_app PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
endif()

# Leftovers round (Variogram Studio computation): VarioJob begin/compute/finish
# (E-WS9-2), same-service replace and dropped weight sets (services M4, data D-06),
# engine notes and gs.polar_grid refusals (services L1, L4).
gw_add_catch2_test(test_vario_jobs
    SOURCES test_vario_jobs.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")

# Leftovers round (item 4): simulations recorded only on success (staging
# directory, commit with the record), cancel / failure / GSLIB failure through
# the fake GSLIB program, undo/redo, save/reload, unsaved projects.
gw_add_catch2_test(test_sim_record
    SOURCES test_sim_record.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
if(TARGET test_sim_record)
    target_compile_definitions(test_sim_record PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}"
                                                       GW_SCHEMAS_DIR_TEST="${PROJECT_SOURCE_DIR}/schemas")
    if(TARGET fake_gslib)
        target_compile_definitions(test_sim_record PRIVATE GW_FAKE_GSLIB_EXE="$<TARGET_FILE:fake_gslib>")
        add_dependencies(test_sim_record fake_gslib)
    endif()
endif()

# Leftovers round (services M10): external drift / locally varying mean kriging
# through the kriging request (drift binding, staleness, re-run, analytic cases,
# gslib.kt3d ktype 2/3 with extfl staged from the drift grid).
gw_add_catch2_test(test_drift_krige
    SOURCES test_drift_krige.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
if(TARGET test_drift_krige)
    target_compile_definitions(test_drift_krige PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
endif()

# Leftovers round, item 3: the cokriging request (native.cokrige3d through gw_app).
gw_add_catch2_test(test_cokrige_app
    SOURCES test_cokrige_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")

# D46: the indicator-kriging request (RunRecord, staleness, re-run).
gw_add_catch2_test(test_ik_app
    SOURCES test_ik_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")

# D47: CRS on datasets and grids (PROJ text, grid export/import, inheritance by runs).
gw_add_catch2_test(test_crs_app
    SOURCES test_crs_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
