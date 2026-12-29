# gw_model session tests (WS6: project, commands, undo, persistence, GeoEAS, GridStack, .vwproj).
set(GW_MODEL_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../libs/gw_model/src")
get_filename_component(GW_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)

gw_add_catch2_test(test_gw_model_session
    SOURCES
        test_support.cpp
        test_model_project.cpp
        test_model_undo_property.cpp
        test_model_persistence.cpp
        test_model_crash_safety.cpp
        test_model_geoeas.cpp
        test_model_gridstack.cpp
        test_model_vwproj.cpp
        test_model_gwpz.cpp
        test_model_csv.cpp
        test_model_exchange_types.cpp
        test_model_integrity.cpp
        test_model_lmc_migration.cpp
        test_model_crs.cpp
    DEPS gw_model
    LABELS unit)
if(TARGET test_gw_model_session)
    # White-box tests use the internal headers (fault injection, codec).
    target_include_directories(test_gw_model_session PRIVATE "${GW_MODEL_SRC_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(test_gw_model_session PRIVATE
        GW_VARIOWIN_FIXTURES="${GW_REPO_ROOT}/tests/imported/variowin/fixtures"
        GW_GWPROJ_FIXTURES="${GW_REPO_ROOT}/tests/data/gwproj")
endif()


# Stress tests (label "stress", E-D-7): repeated save/open cycles, large grids.
gw_add_catch2_test(test_gw_model_stress
    SOURCES
        test_support.cpp
        test_model_stress.cpp
    DEPS gw_model
    LABELS gw_model
    STRESS)
if(TARGET test_gw_model_stress)
    target_include_directories(test_gw_model_stress PRIVATE "${GW_MODEL_SRC_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
