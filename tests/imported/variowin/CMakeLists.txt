# VarioWinReborn/tests/CMakeLists.txt
# GW-ADAPT: rewritten as Workbench build glue (WS4). The original registered
# every test with add_executable/add_test and a hand-made Qt PATH; here each
# core test goes through gw_add_qt_test (label "imported"), target names get a
# vw_ prefix (unique in the Workbench tree), and fixtures are read relative to
# this directory as before. GDAL tests are dropped (docs/plan.md §4.3); the
# GUI tests (vw_gui, WS9) are registered by gui_tests.cmake when WS9 adds it.
if(NOT TARGET vw_core)
    return()
endif()

set(_vw_qt_bin_dir "")
if(WIN32 AND TARGET Qt6::Core)
    get_target_property(_vw_qt_core_location Qt6::Core LOCATION)
    get_filename_component(_vw_qt_bin_dir "${_vw_qt_core_location}" DIRECTORY)
endif()

# vw_core_test(<name> <source> <deps...>)
function(vw_core_test name source)
    gw_add_qt_test(${name}
        SOURCES ${source}
        DEPS ${ARGN}
        LABELS imported
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    if(TARGET ${name} AND _vw_qt_bin_dir)
        # Qt DLLs must be on PATH for the test executable on Windows.
        set_property(TEST ${name} APPEND PROPERTY
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_vw_qt_bin_dir}")
    endif()
endfunction()

vw_core_test(vw_smoke_test                 smoke_test.cpp                  vw_types)
vw_core_test(vw_test_dataset               test_dataset.cpp                vw_types)
vw_core_test(vw_test_grid2d                test_grid2d.cpp                 vw_types)
vw_core_test(vw_test_experimental_variogram test_experimental_variogram.cpp vw_types)
vw_core_test(vw_test_variogram_model       test_variogram_model.cpp        vw_types)
vw_core_test(vw_test_grid_rasterize        test_grid_rasterize.cpp         vw_types)
vw_core_test(vw_test_geoeas_reader         test_geoeas_reader.cpp          vw_io_legacy)
vw_core_test(vw_test_gslib_export          test_gslib_export.cpp           vw_io_gslib)
vw_core_test(vw_test_surfer_grd            test_surfer_grd.cpp             vw_io_legacy)
vw_core_test(vw_test_cell_declustering     test_cell_declustering.cpp      vw_geometry)
vw_core_test(vw_test_variogram_computation test_variogram_computation.cpp  vw_variogram vw_io_legacy)
vw_core_test(vw_test_variogram_surface     test_variogram_surface.cpp      vw_variogram)
vw_core_test(vw_test_auto_fit              test_auto_fit.cpp               vw_model)
vw_core_test(vw_test_ordinary_kriging      test_ordinary_kriging.cpp       vw_model)
vw_core_test(vw_test_cross_validation      test_cross_validation.cpp       vw_model)
vw_core_test(vw_test_data_transform        test_data_transform.cpp         vw_transform)
if(TARGET GEOS::geos_c)
    vw_core_test(vw_test_geos_smoke            test_geos_smoke.cpp             GEOS::geos_c)
    vw_core_test(vw_test_polygon_declustering  test_polygon_declustering.cpp   vw_geometry)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/gui_tests.cmake" OPTIONAL)
