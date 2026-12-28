# gw_doc_screenshots: writes the user-guide screenshots offscreen (E-D-1).
# Added from tests/apps/CMakeLists.txt, which registers its ctest (label docs);
# docs/dev/testing.md has the command that refreshes docs/user/images/.
if(NOT TARGET gw_ui)
    return()
endif()
add_executable(gw_doc_screenshots gw_doc_screenshots.cpp)
target_link_libraries(gw_doc_screenshots PRIVATE GW::BuildFlags gw_ui)
target_compile_definitions(gw_doc_screenshots PRIVATE
    GW_CLUSTER_DAT="${CMAKE_SOURCE_DIR}/third_party/gslib/data/cluster.dat")
