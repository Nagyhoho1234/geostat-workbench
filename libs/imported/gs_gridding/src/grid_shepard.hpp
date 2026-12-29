#pragma once
// =============================================================================
//  gs_gridding/src/grid_shepard.hpp -- Task T-043: Modified Shepard's
//  (Franke & Nielson 1980 / Renka QSHEP2D 1988, local WLS quadratics).
//
//  Spec reference: docs/03_MATHEMATICAL_SPEC.md section 3.5
//  ("Remaining 7 XYZ Gridders + Koshel Contour Gridder").
//
//  Method
//  ------
//  For every datum k a local quadratic Q_k(x, y) is fitted by weighted least
//  squares to its NQ nearest neighbours (weight 1 / (d^2 + sigma^2)), subject to
//  the constraint Q_k(x_k, y_k) = z_k. Because the constant term is eliminated
//  by that constraint, every local fit reproduces its own datum exactly.
//
//  The interpolant is the weighted average
//
//      Zhat(x, y) = sum_k W_k(x, y) Q_k(x, y) / sum_k W_k(x, y)
//
//  with the Franke-Nielson / Renka weight
//
//      W_k(x, y) = [ max(0, R_w,k - d_k) / (R_w,k * (d_k + sigma)) ]^2
//
//  where d_k is the distance from the query to datum k, R_w,k is the distance
//  from datum k to its NW-th nearest neighbour (its weight radius) and sigma is
//  the smoothing parameter (sigma = 0 reproduces the exact spec formula).
//
//  Properties
//  ----------
//    * sigma == 0 : exact interpolation -- evaluating at a datum returns its
//      z value exactly and the surface is continuous with the interpolating
//      limit as x -> x_k.
//    * sigma > 0  : smoothing -- the surface no longer passes exactly through
//      the data but remains smooth (C^0 with continuous first derivative at the
//      data nodes since the weight denominator d + sigma is bounded away from 0).
//    * Global quadratic surfaces are reproduced (up to rounding) whenever the
//      NQ neighbourhoods are unisolvent for the 6-term quadratic basis.
//    * Queries outside every weight radius fall back to the local quadratic of
//      the nearest datum, so grid nodes are never NoData for non-empty input.
//
//  Coordinate convention follows gs::core::GridGeometry: row 0 = ymin,
//  col 0 = xmin, node (r, c) at (x_at(c), y_at(r)).
// =============================================================================

#include "pipeline_core.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gs::gridding {

using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
// GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
// Radius R_q of the nodal quadratic fit.
//   Renka:  distance to the (nq + 1)-th nearest other datum (QSHEP2D).
//   Surfer: 1.01 x distance to the nq-th nearest other datum (Surfer 30.1;
//           the fit uses exactly those nq neighbours in both modes).
enum class ShepardRqMode : uint8_t {
    Renka = 0,
    Surfer = 1,
};

struct ShepardConfig {
    // Number of nearest neighbours (excluding the datum itself) used in the
    // local weighted least-squares quadratic fit. Renka's recommended default
    // is 13. Values > n-1 are clamped. Values < 6 degenerate gracefully to a
    // linear (or constant) local fit.
    size_t nq{13};

    // Number of nearest neighbours (excluding the datum itself) whose furthest
    // distance defines the weight radius R_w,k. Renka's default is 19. Must be
    // >= 1; values > n-1 are clamped.
    size_t nw{19};

    // Smoothing sigma >= 0. 0 -> exact interpolation. Larger values smooth the
    // surface; the weight denominator becomes (d + sigma).
    double smoothing{0.0};

    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    ShepardRqMode rq_mode{ShepardRqMode::Renka};

    // Input preprocessing.
    bool remove_nonfinite{true};       // drop NaN/Inf x, y or z
    bool remove_duplicates{true};      // drop points closer than duplicate_tolerance
    double duplicate_tolerance{1e-9};  // >= 0; 0 == exact coordinate match
};

// -----------------------------------------------------------------------------
//  Build statistics
// -----------------------------------------------------------------------------
struct ShepardStats {
    size_t input_count{0};
    size_t output_count{0};      // data actually used in the model
    size_t dropped_nonfinite{0};
    size_t dropped_duplicates{0};
};

// -----------------------------------------------------------------------------
//  Modified Shepard interpolator
// -----------------------------------------------------------------------------
class ModifiedShepard {
public:
    ModifiedShepard();
    ~ModifiedShepard();
    ModifiedShepard(const ModifiedShepard&);
    ModifiedShepard& operator=(const ModifiedShepard&);
    ModifiedShepard(ModifiedShepard&&) noexcept;
    ModifiedShepard& operator=(ModifiedShepard&&) noexcept;

    // Preprocesses, deduplicates and fits the local quadratics. Returns an
    // error (InvalidArgument) when the configuration is invalid or no usable
    // sample survives, and ErrorCode::Cancelled when `job` is cancelled.
    [[nodiscard]] static Result<ModifiedShepard> build(
        std::span<const PipelinePoint> samples,
        const ShepardConfig& cfg,
        JobContext& job);

    // True when a model has been built (at least one datum).
    [[nodiscard]] bool empty() const noexcept;

    // Number of data points used to build the model.
    [[nodiscard]] size_t size() const noexcept;

    [[nodiscard]] const ShepardStats& stats() const noexcept;
    [[nodiscard]] const std::vector<PipelinePoint>& points() const noexcept;
    [[nodiscard]] const ShepardConfig& config() const noexcept;

    // Single query evaluation. Never fails for a built model; returns
    // kNoDataValue only when the model is empty.
    [[nodiscard]] double evaluate(double x, double y) const noexcept;

    // Batch evaluation. `out` must have the same size as `query`.
    [[nodiscard]] Result<void> evaluate(std::span<const Point2D> query,
                                        std::span<double> out,
                                        JobContext& job) const;

    // Rasterizes the interpolant onto `geom` (row-major, row 0 = ymin,
    // col 0 = xmin). Fills zmin/zmax/nodata_count on the returned grid.
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext& job) const;

private:
    struct Impl;
    explicit ModifiedShepard(std::shared_ptr<const Impl> impl) noexcept;
    std::shared_ptr<const Impl> impl_;
};

// One-shot convenience helper: build + rasterize a grid.
[[nodiscard]] Result<Grid2D> grid_modified_shepard(
    std::span<const PipelinePoint> samples,
    const GridGeometry& geom,
    const ShepardConfig& cfg,
    JobContext& job);

} // namespace gs::gridding
