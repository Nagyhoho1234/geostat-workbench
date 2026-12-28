# Geostatistics Workbench GUI executable (WS9).
if(NOT TARGET gw_ui)
    return()
endif()

add_executable(geostat-workbench WIN32 src/main.cpp src/self_test.cpp src/self_test.hpp)
target_link_libraries(geostat-workbench PRIVATE GW::BuildFlags gw_ui)
set_target_properties(geostat-workbench PROPERTIES OUTPUT_NAME "GeostatWorkbench")
target_compile_definitions(geostat-workbench PRIVATE GW_APP_VERSION="${PROJECT_VERSION}")
if(WIN32)
    target_link_libraries(geostat-workbench PRIVATE psapi)   # --self-test module list
endif()
