# =============================================================================
#  gs_gridding — WS-04 Scientific Gridding & Geostatistics Engine:
#  Pipeline Core, Cross-Validation & Reports, Experimental/Theoretical/AutoFit
#  Variograms, Kriging/Co-Kriging/Indicator, IDW, Minimum Curvature (9-color
#  SOR), RBF, Modified Shepard's, Natural Neighbor/Triangulation, NN/MA/Poly/
#  Metrics, Grid from Contours & Function (Tasks T-033..T-046)
# =============================================================================

set(_gs_gridding_deps
    gs_core
    gs_expr
    gs_geom
)
if(TARGET Eigen3::Eigen)
    list(APPEND _gs_gridding_deps Eigen3::Eigen)
endif()

gs_add_library(gs_gridding
    SOURCES
        src/pipeline_core.cpp
        src/cross_val.cpp
        src/reports.cpp
        src/variogram_exp.cpp
        src/variogram_models.cpp
        src/variogram_autofit.cpp
        src/grid_kriging.cpp
        src/grid_cokriging.cpp
        src/grid_indicator.cpp
        src/grid_idw.cpp
        src/grid_mincurv.cpp
        src/grid_rbf.cpp
        src/grid_shepard.cpp
        src/grid_triang.cpp
        src/grid_natneigh.cpp
        src/grid_nn_ma_poly.cpp
        src/grid_metrics.cpp
        src/grid_contours.cpp
        src/grid_func.cpp
    HEADERS
        src/gridding.hpp
        src/pipeline_core.hpp
        src/cross_val.hpp
        src/reports.hpp
        src/variogram_exp.hpp
        src/variogram_models.hpp
        src/variogram_autofit.hpp
        src/grid_kriging.hpp
        src/grid_cokriging.hpp
        src/grid_indicator.hpp
        src/grid_idw.hpp
        src/grid_mincurv.hpp
        src/grid_rbf.hpp
        src/grid_shepard.hpp
        src/grid_triang.hpp
        src/grid_natneigh.hpp
        src/grid_nn_ma_poly.hpp
        src/grid_metrics.hpp
        src/grid_contours.hpp
        src/grid_func.hpp
    DEPS
        ${_gs_gridding_deps}
)

target_include_directories(gs_gridding PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_library(GS::gridding ALIAS gs_gridding)
target_compile_features(gs_gridding PUBLIC cxx_std_23)
