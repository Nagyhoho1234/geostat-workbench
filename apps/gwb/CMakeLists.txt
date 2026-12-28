# gwb — headless Workbench command line (WS8: "gwb gslib ...").
if(NOT TARGET gw_gslib OR NOT TARGET wg_core)
    message(STATUS "[gw] gwb needs gw_gslib with Qt Core — skipped")
    return()
endif()
file(GLOB GWB_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")
add_executable(gwb ${GWB_SOURCES})
target_link_libraries(gwb PRIVATE GW::BuildFlags gw_app gw_gslib gw_engines gw_model)
target_include_directories(gwb PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
