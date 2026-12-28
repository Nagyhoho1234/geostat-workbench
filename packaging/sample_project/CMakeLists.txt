# Sample project generator (WS1 packaging). Builds samples/cluster-kt3d.gwproj
# in the build tree; gw_install.cmake installs it under samples/.
if(NOT TARGET gw_model)
    return()
endif()
add_executable(gw_make_sample_project make_sample_project.cpp)
target_link_libraries(gw_make_sample_project PRIVATE GW::BuildFlags gw_model)

set(GW_SAMPLE_PROJECT_DIR "${CMAKE_BINARY_DIR}/packaging/samples/cluster-kt3d.gwproj")
set(GW_SAMPLE_PROJECT_STAMP "${CMAKE_BINARY_DIR}/packaging/samples/cluster-kt3d.stamp")
add_custom_command(
    OUTPUT "${GW_SAMPLE_PROJECT_STAMP}"
    COMMAND gw_make_sample_project "${CMAKE_SOURCE_DIR}/third_party/gslib/data/cluster.dat" "${GW_SAMPLE_PROJECT_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${GW_SAMPLE_PROJECT_STAMP}"
    DEPENDS gw_make_sample_project "${CMAKE_SOURCE_DIR}/third_party/gslib/data/cluster.dat"
    COMMENT "Writing the sample project cluster-kt3d.gwproj"
    VERBATIM)
add_custom_target(gw_sample_project ALL DEPENDS "${GW_SAMPLE_PROJECT_STAMP}")
set(GW_SAMPLE_PROJECT_DIR "${GW_SAMPLE_PROJECT_DIR}" PARENT_SCOPE)
