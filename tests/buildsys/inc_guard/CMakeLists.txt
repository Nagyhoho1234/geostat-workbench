# Fixture for test_gw_no_incremental_guard: gw_helpers on its own, plus one
# executable that asks for /INCREMENTAL when GUARD_CASE=target.
cmake_minimum_required(VERSION 3.28)
project(gw_inc_guard CXX)
list(APPEND CMAKE_MODULE_PATH "${GW_CMAKE_DIR}")
include(gw_helpers)
add_executable(t main.cpp)
if(GUARD_CASE STREQUAL "target")
    target_link_options(t PRIVATE /INCREMENTAL)
endif()
