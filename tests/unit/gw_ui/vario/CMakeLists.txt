# WS9: Variogram Studio UI tests (fit -> object updated + dependents stale,
# undo of a model edit, save/load round trip through the UI path).
gw_ui_add_test(test_gw_ui_vario SOURCES test_vario.cpp)
# Leftover review items of the Model tab (UI L6, data D-19): accept a stale model,
# 3D columns by model.vertical_defined, export wording. No variogram computations.
gw_ui_add_test(test_gw_ui_vario_leftovers SOURCES test_vario_leftovers.cpp)
# Leftovers round (Studio computation): worker-thread jobs with Cancel and the
# project-replaced guard (E-WS9-2, services M5), map engine choice and refused
# weight sets (services M4, data D-06), engine of a loaded object (services L4).
gw_ui_add_test(test_gw_ui_vario_jobs SOURCES test_vario_jobs.cpp)
if(TARGET test_gw_ui_vario_jobs)
    if(NOT DEFINED GW_GSLIB_RUNTIME_DIR)
        set(GW_GSLIB_RUNTIME_DIR "")
    endif()
    target_compile_definitions(test_gw_ui_vario_jobs PRIVATE GW_GSLIB_BIN_TEST="${GW_GSLIB_RUNTIME_DIR}")
endif()
