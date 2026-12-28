#pragma once
// =============================================================================
//  gw/engines/gridded.hpp — native gridded experimental variograms (WS12)
// =============================================================================
//  Variograms of regular grids along grid steps (GSLIB `gam` semantics,
//  written from the method): for lag k = 1..nlags the pairs are every node u
//  and u + k·step with both values valid (finite, tmin <= v < tmax). Every
//  unordered pair is counted once (LagBin::pairs = distinct pairs, E36);
//  mean_distance = lag_center = k·|step| in data units.
//
//  Steps are cell offsets (dx, dy, dz): the grid axes and the diagonals
//  (axis_steps / diagonal_steps). Their direction in the GSLIB convention
//  (azimuth clockwise from north, dip positive up) is step_direction(); the
//  curves report it with zero tolerances and bandwidths.
//
//  Realization stacks: compute_stack() runs every requested realization and
//  returns the per-realization variograms with the ensemble mean and the
//  P05 / P50 / P95 envelope per curve and lag.
//
//  The IExperimentalEngine "native.gridded" (registered by
//  register_gridded_services) accepts a Dataset whose points lie on a regular
//  lattice (infer_lattice); each requested Direction3 maps to the nearest
//  grid step, scaled to the nearest multiple of lag_spacing. Directions with
//  az_tol >= 90 and dip_tol >= 90 (omnidirectional) pool the axis steps.
//
//  Estimators: Semivariogram, StandardizedSemivariogram, Covariance,
//  Correlogram, Madogram (Σ|Δ| / 2N) and Indicator (continuous cutoff,
//  I = v <= cutoff). Others return gw.not_implemented.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/grid.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gw::engines {
// Registers "native.gridded" (IExperimentalEngine, not the default).
void register_gridded_services(ServiceRegistry&);
}  // namespace gw::engines

namespace gw::engines::gridded {

inline constexpr std::string_view kNotRegular = "gw.gridded.not_regular";
inline constexpr std::string_view kBadStep = "gw.gridded.bad_step";
inline constexpr std::string_view kBadValues = "gw.gridded.bad_values";
inline constexpr std::string_view kMismatch = "gw.gridded.layout_mismatch";

struct GridStep {
    int dx = 1, dy = 0, dz = 0;
    friend bool operator==(const GridStep&, const GridStep&) = default;
};

struct GriddedParams {
    std::vector<GridStep> steps;        // empty = default_steps(def, /*diagonals*/ false)
    int nlags = 10;
    Estimator est = Estimator::Semivariogram;
    double cutoff = 0.0;                // Indicator only
    double tmin = -1e21, tmax = 1e21;   // trimming limits
    bool standardize_sill = false;      // divide by the variance of the valid values (GSLIB isill)
    std::string variable = "value";     // curve head/tail name
};

// x, y and (3D grids) z.
[[nodiscard]] std::vector<GridStep> axis_steps(const GridDef&);
// Horizontal diagonals (1,1,0), (1,-1,0); for 3D grids also (1,0,±1),
// (0,1,±1) and the four body diagonals (1,±1,±1).
[[nodiscard]] std::vector<GridStep> diagonal_steps(const GridDef&);
[[nodiscard]] std::vector<GridStep> default_steps(const GridDef&, bool diagonals);
// Length of one step in data units.
[[nodiscard]] double step_length(const GridDef&, GridStep) noexcept;
// GSLIB direction of a step (azimuth in [0, 360), dip in degrees); tolerances
// and bandwidths are 0.
[[nodiscard]] Direction3 step_direction(const GridDef&, GridStep) noexcept;
// Grid step (components in {-1, 0, 1}) closest to the direction, multiplied by
// max(1, round(lag_spacing / |step|)) when lag_spacing > 0.
[[nodiscard]] GridStep nearest_step(const GridDef&, const Direction3&, double lag_spacing = 0.0) noexcept;

// One grid band / realization (def.cell_count() values, GSLIB order, NaN = no data).
[[nodiscard]] Result<ExperimentalVariogram> compute(const GridDef&, std::span<const double> values,
                                                    const GriddedParams&, JobContext&);
[[nodiscard]] Result<ExperimentalVariogram> compute(const GridDef&, std::span<const float> values,
                                                    const GriddedParams&, JobContext&);

// Per-curve, per-lag statistics over variograms of the same layout (NaN where
// no variogram has pairs). Quantiles: linear interpolation between order
// statistics (Hyndman–Fan type 7).
struct Envelope {
    std::vector<std::vector<double>> mean, p05, p50, p95;   // [curve][lag]
};
[[nodiscard]] Result<Envelope> envelope(std::span<const ExperimentalVariogram> variograms);
// Quantile p ∈ [0, 1] of sorted values (type 7); NaN when empty.
[[nodiscard]] double sorted_quantile(std::span<const double> sorted, double p) noexcept;

struct EnsembleVariograms {
    std::vector<std::int64_t> realizations;               // 0-based indices that were computed
    std::vector<ExperimentalVariogram> per_realization;   // same order
    ExperimentalVariogram mean;                           // ensemble mean value per lag (pairs summed)
    Envelope env;
};
// realizations empty = all. Progress is reported per realization.
[[nodiscard]] Result<EnsembleVariograms> compute_stack(const GridStack&, std::span<const std::int64_t> realizations,
                                                       const GriddedParams&, JobContext&);

// A dataset whose points lie on a regular lattice: the grid and the cell of
// every row (-1 for rows with a missing coordinate). Spacing tolerance is
// relative to the cell size. Fails with gw.gridded.not_regular otherwise.
struct Lattice {
    GridDef def;
    std::vector<std::int64_t> cell_of_row;
};
[[nodiscard]] Result<Lattice> infer_lattice(const Dataset&, double rel_tol = 1e-6);

}  // namespace gw::engines::gridded
