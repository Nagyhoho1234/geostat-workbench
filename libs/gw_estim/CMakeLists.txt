# gw_estim — native estimators (WS7b: Krige3D; WS11 adds src/sim/). Qt-free.
# Depends on gw_engines (service interfaces, contract C4), gw_model and Eigen.
if(NOT TARGET gw_engines OR NOT TARGET Eigen3::Eigen)
    message(STATUS "[gw] gw_estim: gw_engines or Eigen3 missing — skipped")
    return()
endif()

file(GLOB_RECURSE GW_ESTIM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE GW_ESTIM_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")

gw_add_library(gw_estim
    SOURCES ${GW_ESTIM_SOURCES}
    HEADERS ${GW_ESTIM_HEADERS}
    DEPS gw_engines gw_model
    PRIVATE_DEPS Eigen3::Eigen)
