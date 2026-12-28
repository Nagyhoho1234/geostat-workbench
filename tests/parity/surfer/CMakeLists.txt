# Surfer parity (validation stream, docs/validation/): Workbench 2D kriging
# against stored Surfer 30.1 grids from C:\gridding\surfer-compare. The
# fixtures in data/ are committed; Surfer is not needed at test time.
if(NOT TARGET gw_estim OR NOT TARGET gs_gridding)
    return()
endif()

# Driver used by tools/validation/three_way.py (not a test).
add_executable(gw_surfer_driver gw_surfer_driver.cpp surfer_case.hpp)
target_link_libraries(gw_surfer_driver PRIVATE GW::BuildFlags gw_estim gw_engines gw_model gs_gridding
                      nlohmann_json::nlohmann_json)

gw_add_catch2_test(test_parity_surfer
    SOURCES test_parity_surfer.cpp surfer_case.hpp
    DEPS gw_estim gw_engines gw_model nlohmann_json::nlohmann_json
    LABELS parity)
if(TARGET test_parity_surfer)
    target_compile_definitions(test_parity_surfer PRIVATE
        GW_SURFER_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
endif()
