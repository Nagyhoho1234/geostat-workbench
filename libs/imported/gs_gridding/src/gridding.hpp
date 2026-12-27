#pragma once
// =============================================================================
//  gs_gridding/gridding.hpp — Unified Facade for WS-04 Scientific Gridding &
//  Geostatistics Engine (F-29).
//
//  Includes all gridding, variogram, cross-validation, and statistical report
//  headers and provides a single `grid_data(...)` entry point dispatching
//  cleanly to every gridding method with optional post-gridding masking.
// =============================================================================

#include "cross_val.hpp"
#include "grid_cokriging.hpp"
#include "grid_contours.hpp"
#include "grid_func.hpp"
#include "grid_idw.hpp"
#include "grid_indicator.hpp"
#include "grid_kriging.hpp"
#include "grid_metrics.hpp"
#include "grid_mincurv.hpp"
#include "grid_natneigh.hpp"
#include "grid_nn_ma_poly.hpp"
#include "grid_rbf.hpp"
#include "grid_shepard.hpp"
#include "grid_triang.hpp"
#include "pipeline_core.hpp"
#include "reports.hpp"
#include "variogram_autofit.hpp"
#include "variogram_exp.hpp"
#include "variogram_models.hpp"

#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace gs::gridding {

// -----------------------------------------------------------------------------
//  All XYZ Gridding Methods
// -----------------------------------------------------------------------------
enum class GriddingMethod : std::uint8_t {
    Kriging = 0,
    Cokriging = 1,
    IndicatorKriging = 2,
    InverseDistance = 3,
    MinimumCurvature = 4,
    RadialBasisFunction = 5,
    ModifiedShepard = 6,
    Triangulation = 7,
    NaturalNeighbor = 8,
    NearestNeighbor = 9,
    MovingAverage = 10,
    PolynomialRegression = 11,
    LocalPolynomial = 12,
    DataMetrics = 13,
};

[[nodiscard]] inline constexpr std::string_view
gridding_method_name(GriddingMethod m) noexcept {
    switch (m) {
        case GriddingMethod::Kriging:              return "Kriging";
        case GriddingMethod::Cokriging:            return "Cokriging";
        case GriddingMethod::IndicatorKriging:     return "IndicatorKriging";
        case GriddingMethod::InverseDistance:      return "InverseDistance";
        case GriddingMethod::MinimumCurvature:     return "MinimumCurvature";
        case GriddingMethod::RadialBasisFunction:  return "RadialBasisFunction";
        case GriddingMethod::ModifiedShepard:      return "ModifiedShepard";
        case GriddingMethod::Triangulation:        return "Triangulation";
        case GriddingMethod::NaturalNeighbor:      return "NaturalNeighbor";
        case GriddingMethod::NearestNeighbor:      return "NearestNeighbor";
        case GriddingMethod::MovingAverage:        return "MovingAverage";
        case GriddingMethod::PolynomialRegression: return "PolynomialRegression";
        case GriddingMethod::LocalPolynomial:      return "LocalPolynomial";
        case GriddingMethod::DataMetrics:          return "DataMetrics";
    }
    return "Unknown";
}

// -----------------------------------------------------------------------------
//  Unified Gridding Options
// -----------------------------------------------------------------------------
struct GriddingOptions {
    GriddingMethod method{GriddingMethod::Kriging};

    KrigingConfig kriging{};
    CokrigingConfig cokriging{};
    std::span<const PipelinePoint> secondary_samples{};  // used by Cokriging
    IndicatorKrigingConfig indicator{};
    IdwConfig idw{};
    MinCurvatureConfig mincurv{};
    RbfConfig rbf{};
    ShepardConfig shepard{};
    TriangConfig triangulation{};
    NatNeighConfig natural_neighbor{};
    NearestNeighborConfig nearest_neighbor{};
    MovingAverageConfig moving_average{};
    PolynomialConfig polynomial{};
    LocalPolynomialConfig local_polynomial{};
    DataMetricsConfig data_metrics{};
    DataMetric metric{DataMetric::ZMean};

    // Optional post-gridding blanking mask (MaskMode::None disables masking).
    MaskConfig mask{};
};

// -----------------------------------------------------------------------------
//  Diagnostics of a grid_data() run
// -----------------------------------------------------------------------------
// Everything a caller should surface to the user even though the grid was
// produced successfully. `warnings` holds ready-to-show messages; the typed
// fields carry the same information for programmatic use.
struct GriddingDiagnostics {
    // Kriging / Cokriging / IndicatorKriging (summed over the cutoffs):
    // automatic local search (results differ from the requested global solve),
    // regularised / reduced-drift / singular / out-of-memory nodes and nodes
    // blanked for having too few neighbours.
    bool has_kriging_stats{false};
    KrigingGridStats kriging{};

    // MinimumCurvature: SOR convergence (a non-converged grid is still
    // returned; max_iterations stopped the sweep first).
    bool has_mincurv_stats{false};
    bool mincurv_converged{false};
    int mincurv_iterations{0};
    double mincurv_final_delta{0.0};
    double mincurv_effective_tolerance{0.0};

    std::vector<std::string> warnings;

    [[nodiscard]] bool has_warnings() const noexcept { return !warnings.empty(); }
};

// -----------------------------------------------------------------------------
//  Unified Dispatch Facade
// -----------------------------------------------------------------------------
// `diagnostics` (may be nullptr) is reset on entry and filled with the
// method-specific diagnostics above once the method has produced its grid (it
// stays empty when gridding fails).
[[nodiscard]] inline Result<Grid2D> grid_data(
    std::span<const PipelinePoint> samples,
    const GridGeometry& geom,
    const GriddingOptions& options,
    JobContext* job,
    GriddingDiagnostics* diagnostics) {
    JobContext local_job;
    JobContext& ctx = job != nullptr ? *job : local_job;
    if (diagnostics != nullptr) *diagnostics = GriddingDiagnostics{};

    Result<Grid2D> result = gs::core::make_error(
        gs::core::ErrorCode::InvalidArgument, "unknown gridding method");

    auto report_kriging = [&](const KrigingGridStats& stats, std::string_view method) {
        if (diagnostics == nullptr || !result) return;
        diagnostics->has_kriging_stats = true;
        diagnostics->kriging = stats;
        diagnostics->warnings = kriging_stats_warnings(stats, method);
    };

    switch (options.method) {
        case GriddingMethod::Kriging: {
            KrigingGridStats stats{};
            result = grid_kriging(samples, geom, options.kriging, &ctx, &stats);
            report_kriging(stats, "kriging");
            break;
        }
        case GriddingMethod::Cokriging: {
            KrigingGridStats stats{};
            result = grid_cokriging(samples, options.secondary_samples, geom,
                                    options.cokriging, &ctx, &stats);
            report_kriging(stats, "cokriging");
            break;
        }
        case GriddingMethod::IndicatorKriging: {
            KrigingGridStats stats{};
            result = grid_indicator_kriging(samples, geom, options.indicator, &ctx, &stats);
            report_kriging(stats, "indicator kriging");
            break;
        }
        case GriddingMethod::InverseDistance:
            result = grid_idw(samples, geom, options.idw, ctx);
            break;
        case GriddingMethod::MinimumCurvature: {
            MinCurvatureConfig mc = options.mincurv;
            mc.geom = geom;
            auto r = grid_minimum_curvature(samples, mc, ctx);
            if (!r) return r.error();
            if (diagnostics != nullptr) {
                diagnostics->has_mincurv_stats = true;
                diagnostics->mincurv_converged = r->converged;
                diagnostics->mincurv_iterations = r->iterations;
                diagnostics->mincurv_final_delta = r->final_delta;
                diagnostics->mincurv_effective_tolerance = r->effective_tolerance;
                if (!r->converged) {
                    diagnostics->warnings.push_back(
                        "minimum curvature: not converged after " +
                        std::to_string(r->iterations) + " iterations (max change " +
                        std::to_string(r->final_delta) + " > tolerance " +
                        std::to_string(r->effective_tolerance) +
                        "); raise max_iterations or the tolerance");
                }
            }
            result = std::move(r->grid);
            break;
        }
        case GriddingMethod::RadialBasisFunction:
            result = grid_rbf(samples, geom, options.rbf, &ctx);
            break;
        case GriddingMethod::ModifiedShepard:
            result = grid_modified_shepard(samples, geom, options.shepard, ctx);
            break;
        case GriddingMethod::Triangulation:
            result = grid_triangulation(samples, geom, options.triangulation, ctx);
            break;
        case GriddingMethod::NaturalNeighbor:
            result = grid_natural_neighbor(samples, geom, options.natural_neighbor, ctx);
            break;
        case GriddingMethod::NearestNeighbor:
            result = grid_nearest_neighbor(samples, geom, options.nearest_neighbor, ctx);
            break;
        case GriddingMethod::MovingAverage:
            result = grid_moving_average(samples, geom, options.moving_average, ctx);
            break;
        case GriddingMethod::PolynomialRegression:
            result = grid_polynomial_regression(samples, geom, options.polynomial, &ctx);
            break;
        case GriddingMethod::LocalPolynomial:
            result = grid_local_polynomial(samples, geom, options.local_polynomial, ctx);
            break;
        case GriddingMethod::DataMetrics:
            result = grid_data_metric(samples, geom, options.metric, options.data_metrics, ctx);
            break;
    }

    if (!result) return result;

    if (options.mask.mode != MaskMode::None) {
        std::vector<Point2D> pts2d;
        pts2d.reserve(samples.size());
        for (const PipelinePoint& p : samples) {
            if (std::isfinite(p.x) && std::isfinite(p.y)) {
                pts2d.push_back(Point2D{p.x, p.y});
            }
        }
        auto mask = build_mask(geom, pts2d, options.mask);
        if (!mask) return mask.error();
        auto applied = apply_mask(*result, *mask);
        if (!applied) return applied.error();
    }
    return result;
}

[[nodiscard]] inline Result<Grid2D> grid_data(
    std::span<const PipelinePoint> samples,
    const GridGeometry& geom,
    const GriddingOptions& options,
    JobContext* job = nullptr) {
    return grid_data(samples, geom, options, job, nullptr);
}

[[nodiscard]] inline Result<Grid2D> grid_data(
    std::span<const PipelinePoint> samples,
    const GridGeometry& geom,
    const GriddingOptions& options,
    JobContext& job) {
    return grid_data(samples, geom, options, &job);
}

[[nodiscard]] inline Result<Grid2D> grid_data(
    std::span<const PipelinePoint> samples,
    const GridGeometry& geom,
    const GriddingOptions& options,
    JobContext& job,
    GriddingDiagnostics& diagnostics) {
    return grid_data(samples, geom, options, &job, &diagnostics);
}

}  // namespace gs::gridding
