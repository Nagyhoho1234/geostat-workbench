#pragma once
// =============================================================================
//  gw_engines/src/gs/gs_interpolators.hpp — Gridding Studio deterministic 2D
//  gridders behind IInterpolator (leftovers round, E-G-10 / E-D-3)
// =============================================================================
//  The factory and, for white-box tests, the gs_gridding configs each adapter
//  builds from its resolved options (resolve_interpolation_options). Only
//  compiled with gs_gridding (GW_HAVE_GS_GRIDDING).

#include "gw/engines/services.hpp"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#endif
#include "grid_idw.hpp"
#include "grid_mincurv.hpp"
#include "grid_natneigh.hpp"
#include "grid_nn_ma_poly.hpp"
#include "grid_rbf.hpp"
#include "grid_shepard.hpp"
#include "grid_triang.hpp"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <memory>
#include <string_view>
#include <vector>

namespace gw::engines::gsadapt {

struct InterpolatorEntry {
    std::string_view id;
    const char* title;
};
// Registration order (register_gs.cpp).
[[nodiscard]] std::vector<InterpolatorEntry> interpolators();
// nullptr for an unknown id.
[[nodiscard]] std::unique_ptr<IService> make_gs_interpolator(std::string_view id);

// gs_gridding configs from RESOLVED options (every key present).
[[nodiscard]] gs::gridding::IdwConfig idw_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::ShepardConfig shepard_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::MinCurvatureConfig min_curvature_config(const nlohmann::json&,
                                                                    const gs::core::GridGeometry&);
[[nodiscard]] gs::gridding::RbfConfig rbf_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::NatNeighConfig natural_neighbour_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::NearestNeighborConfig nearest_neighbour_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::MovingAverageConfig moving_average_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::PolynomialConfig polynomial_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::LocalPolynomialConfig local_polynomial_config(const nlohmann::json&);
[[nodiscard]] gs::gridding::TriangConfig triangulation_config(const nlohmann::json&);

}  // namespace gw::engines::gsadapt
