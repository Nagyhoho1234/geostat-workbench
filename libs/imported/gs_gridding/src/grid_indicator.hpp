#pragma once
// =============================================================================
//  gs_gridding/grid_indicator.hpp — Indicator Kriging (F-29):
//  Binary indicator transform I(x; z_c) = 1[z(x) <= z_c] and multi-cutoff
//  non-parametric conditional distribution (ccdf) estimation with Deutsch &
//  Journel [0, 1] order-relation correction, E-type mean and p-quantile grids.
//
//  Supports both Ordinary Indicator Kriging (OIK) and Simple Indicator Kriging
//  (SIK, using explicit or empirical prior CDF F(z_c)), with local search
//  ellipses, angular sectors, anisotropy and fault barriers.
// =============================================================================

#include "grid_kriging.hpp"
#include "pipeline_core.hpp"
#include "variogram_models.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Enumerations
// -----------------------------------------------------------------------------
enum class IndicatorKrigingType : std::uint8_t {
    Ordinary = 0,  // Ordinary Indicator Kriging (sum w_i = 1)
    Simple = 1,    // Simple Indicator Kriging around prior CDF F(z_c)
};

enum class IndicatorOutputMode : std::uint8_t {
    Probability = 0,  // Binary probability P(Z(x) <= z_c) in [0, 1] for cutoffs[0]
    EType = 1,        // Multi-cutoff conditional expectation E*[Z(x)]
    Quantile = 2,     // Multi-cutoff conditional p-quantile Q*(x; p)
};

[[nodiscard]] constexpr std::string_view
indicator_kriging_type_name(IndicatorKrigingType t) noexcept {
    switch (t) {
        case IndicatorKrigingType::Ordinary: return "Ordinary";
        case IndicatorKrigingType::Simple:   return "Simple";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::string_view
indicator_output_mode_name(IndicatorOutputMode m) noexcept {
    switch (m) {
        case IndicatorOutputMode::Probability: return "Probability";
        case IndicatorOutputMode::EType:       return "EType";
        case IndicatorOutputMode::Quantile:    return "Quantile";
    }
    return "Unknown";
}

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
struct IndicatorKrigingConfig {
    // Cutoff thresholds z_c (must be non-empty and finite; sorted ascending internally).
    std::vector<double> cutoffs{};
    // Optional per-cutoff indicator variogram models:
    //   - empty               -> uses `default_model` for all cutoffs
    //   - size == 1           -> uses `models[0]` for all cutoffs
    //   - size == cutoffs.size() -> uses `models[k]` for cutoff k (before sorting)
    std::vector<VariogramModel> models{};
    VariogramModel default_model{};
    // Optional per-cutoff prior CDF F(z_c) in [0, 1] for Simple Indicator Kriging.
    // When empty, estimated empirically as the fraction of samples with z <= z_c.
    std::vector<double> prior_cdf{};

    IndicatorKrigingType type{IndicatorKrigingType::Ordinary};
    IndicatorOutputMode output_mode{IndicatorOutputMode::Probability};
    double quantile{0.5};  // p in (0, 1) used when output_mode == Quantile

    // Optional tail limits for E-type and Quantile integration; default to
    // sample min/max clamped to [<= cutoffs.front(), >= cutoffs.back()].
    std::optional<double> lower_tail_min{};
    std::optional<double> upper_tail_max{};

    // Search & constraint parameters forwarded to KrigingSolver:
    std::size_t max_neighbors{0};
    double search_radius{0.0};
    double radius_minor{0.0};
    Anisotropy anisotropy{};
    int sectors{1};
    std::size_t max_per_sector{0};
    std::size_t min_neighbors{1};   // max_neighbors > 0 below this is InvalidArgument
    std::vector<ConstraintLine> constraints{};
    double breakline_tolerance{0.0};
    bool apply_breakline_supersede{true};
    double duplicate_tolerance{1e-12};
    // Scale guard and singular-system regularisation forwarded to the
    // per-cutoff KrigingSolver (same meaning and defaults as KrigingConfig):
    // with max_neighbors == 0 and no other local-search option, more than
    // global_max_samples samples switch to an automatic local search unless
    // allow_large_global is set. The switch is reported in
    // IndicatorKrigingResult::stats / warnings.
    std::size_t global_max_samples{10000};
    std::size_t auto_local_neighbors{64};
    bool allow_large_global{false};
    double singular_jitter{1e-8};
};

// Full multi-cutoff output containing order-relation-corrected CDF grids for
// every cutoff, plus the E-type mean and p-quantile grids.
struct IndicatorKrigingResult {
    std::vector<double> cutoffs;         // ascending cutoffs
    std::vector<Grid2D> probabilities;   // P*(Z <= z_k) in [0, 1], monotonic in k
    Grid2D e_type;                       // E*[Z(x)]
    Grid2D quantile_grid;                // Q*(x; cfg.quantile)
    // Kriging diagnostics accumulated over all cutoffs (KrigingGridStats::merge:
    // node counters are summed over the cutoffs, auto_local is OR-ed) and the
    // matching ready-to-show messages (kriging_stats_warnings). Callers should
    // surface `warnings` when it is not empty.
    KrigingGridStats stats{};
    std::vector<std::string> warnings;
};

// Validates cutoffs, variogram models, prior CDF, quantile and search params.
[[nodiscard]] Result<void> validate_indicator_kriging_config(const IndicatorKrigingConfig& cfg);

// Deutsch & Journel (1998) order-relation correction in-place:
// clamps every probability to [0, 1] and averages the upward cumulative max
// and downward cumulative min envelopes so 0 <= p[0] <= p[1] <= ... <= p[K-1] <= 1.
void indicator_order_relation_correct(std::span<double> probs) noexcept;

// E-type expected value from a monotonic corrected ccdf over sorted `cutoffs`.
[[nodiscard]] double indicator_etype_from_ccdf(std::span<const double> cutoffs,
                                               std::span<const double> probs,
                                               double z_min, double z_max) noexcept;

// Conditional p-quantile (p in [0, 1]) by piecewise linear inversion of the ccdf.
[[nodiscard]] double indicator_quantile_from_ccdf(std::span<const double> cutoffs,
                                                  std::span<const double> probs,
                                                  double z_min, double z_max,
                                                  double p) noexcept;

// Full multi-cutoff indicator kriging returning all corrected probability grids,
// E-type grid and quantile grid.
[[nodiscard]] Result<IndicatorKrigingResult>
grid_indicator_kriging_full(std::span<const PipelinePoint> samples,
                            const GridGeometry& geom,
                            const IndicatorKrigingConfig& cfg,
                            JobContext* job = nullptr);

// Single-grid indicator kriging returning the grid selected by `cfg.output_mode`
// (Probability for cutoffs[0], EType, or Quantile).
[[nodiscard]] Result<Grid2D>
grid_indicator_kriging(std::span<const PipelinePoint> samples,
                       const GridGeometry& geom,
                       const IndicatorKrigingConfig& cfg,
                       JobContext* job = nullptr);

[[nodiscard]] Result<Grid2D>
grid_indicator_kriging(std::span<const PipelinePoint> samples,
                       const GridGeometry& geom,
                       const IndicatorKrigingConfig& cfg,
                       JobContext& job);

// As above, also returning the accumulated kriging diagnostics
// (IndicatorKrigingResult::stats) in `stats` (may be nullptr).
[[nodiscard]] Result<Grid2D>
grid_indicator_kriging(std::span<const PipelinePoint> samples,
                       const GridGeometry& geom,
                       const IndicatorKrigingConfig& cfg,
                       JobContext* job, KrigingGridStats* stats);

}  // namespace gs::gridding
