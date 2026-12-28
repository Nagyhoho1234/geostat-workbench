# Headless link tests (label "links"), docs/plan.md §2.5 and §8.3.
#   test_links_i1   I1: declus -> nscore -> directional variogram -> fit ->
#                   save/load project, on cluster.dat, through the service
#                   registry. Converters vs vmodel and 2D krige = GS are
#                   covered by test_gw_model (vmodel cases, label parity via
#                   test_variogram_vmodel.cpp) and test_gw_engines_gs
#                   ("gs.kriging2d equals the copied grid_kriging").
if(NOT TARGET gw_engines OR NOT TARGET vw_core)
    return()
endif()
get_filename_component(_gw_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
gw_add_catch2_test(test_links_i1
    SOURCES test_links_i1.cpp
    DEPS gw_engines gw_model
    LABELS links)
if(TARGET test_links_i1)
    target_compile_definitions(test_links_i1 PRIVATE
        GW_REPO_ROOT="${_gw_repo_root}"
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")
endif()
