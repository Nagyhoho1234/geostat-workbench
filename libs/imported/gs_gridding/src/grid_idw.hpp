#pragma once
// =============================================================================
//  gs_gridding/grid_idw.hpp — Task T-040: Inverse Distance to a Power (IDW)
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §3.1 and §1 (anisotropy),
//  Docs/02_ARCHITECTURE_AND_CONTRACTS.md (gridding library).
//
//  Model (Doc 03 §3.1)
//    Anisotropic lag  h_ij  between grid node j and sample i (Doc 03 §1):
//        u =  cos(theta) dx + sin(theta) dy
//        v = -rho sin(theta) dx + rho cos(theta) dy
//        h_ij = sqrt(u^2 + v^2),   dx = x_i - x_j, dy = y_i - y_j
//    Kernel distance:
//        d_ij = sqrt(h_ij^2 + smooth^2),      smooth = sigma >= 0
//    Weights:
//        w_ij = 1 / d_ij^power,               power = p > 0
//        Zhat_j = sum_i w_ij Z_i / sum_i w_ij
//    Exactness (G-01): when smooth == 0 and h_ij == 0 for some eligible
//    sample i, Zhat_j = Z_i (the first such sample in input order).
//
//  Numerical note: weights are evaluated as (d_min / d_ij)^p with d_min the
//  smallest kernel distance among the selected neighbours. That factor is a
//  positive constant across all weights, so the weighted mean is unchanged,
//  while every weight stays in (0, 1] and can never overflow to infinity.
//
//  Constraints (pipeline_core.hpp §3)
//    * Faults (ConstraintLine::is_fault == true) are barriers: a sample whose
//      line of sight to the node crosses a fault is excluded from the node.
//      A sample sitting exactly at the node (h == 0) is always admitted.
//    * Breaklines (is_fault == false, z set) are traversable and supersede
//      the Z of samples within `breakline_tolerance` (highest priority wins,
//      later line wins ties) before interpolation.
//
//  Neighbourhood selection
//    * search_radius > 0 limits candidates to h_ij <= search_radius in the
//      anisotropic working space (same metric as the variogram lag). 0 means
//      unlimited.
//    * max_neighbors > 0 keeps only the k nearest eligible candidates by
//      (h_ij, input index). 0 means all eligible candidates. With faults the
//      k nearest VISIBLE samples are taken from a growing KD-tree candidate
//      list (no scan over all samples); the selection is the same.
//    * A node (or query point) with no eligible candidate is NoData
//      (kNoDataValue).
//
//  Grid convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
//  Results are fully deterministic and independent of thread count.
// =============================================================================

#include "pipeline_core.hpp"
#include "variogram_exp.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace gs::gridding {

using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
// GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
// How IDW treats a sample whose line of sight to the node crosses a fault.
//   Exclude: the sample is not used (default).
//   Detour:  the sample is used with the length of the shortest path around
//            the fault, min over fault vertices e of h(q, e) + h(e, p) with
//            both legs unobstructed (Surfer's documented behaviour; one bend,
//            so a sample reachable only through several bends is excluded).
//            Ranking / max_neighbors use the detour length; the search radius
//            still applies to the straight-line lag.
enum class IdwFaultMode : uint8_t {
    Exclude = 0,
    Detour = 1,
};

struct IdwConfig {
    double power{2.0};                   // p > 0, finite
    double smooth{0.0};                  // sigma >= 0, finite (0 == exact interpolator)
    Anisotropy anisotropy{};             // ratio >= 1, finite angle_degrees (CCW from +X)
    double search_radius{0.0};           // > 0: max anisotropic lag h_ij; 0 == unlimited
    std::size_t max_neighbors{0};        // > 0: keep k nearest; 0 == all eligible
    std::vector<ConstraintLine> constraints{};  // faults block, breaklines supersede z
    double breakline_tolerance{0.0};     // >= 0, distance for breakline Z superseding
    bool apply_breakline_supersede{true};// apply Z-bearing breaklines to sample Z
    // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
    // true: samples whose lag equals search_radius are excluded (strict
    // h < R, as Surfer does); false (default): included (h <= R).
    bool surfer_search_boundary{false};
    // true: equally distant samples are ranked by smaller x, then smaller y
    // (Surfer); false (default): by input order.
    bool xy_tie_break{false};
    IdwFaultMode fault_mode{IdwFaultMode::Exclude};
};

// Validates power / smooth / anisotropy / search_radius / breakline_tolerance.
// Returns InvalidArgument with a descriptive message on the first violation.
[[nodiscard]] Result<void> validate_idw_config(const IdwConfig& cfg);

// Anisotropic lag h(a, b) per Doc 03 §1 (symmetric in a, b).
[[nodiscard]] double idw_anisotropic_lag(Point2D a, Point2D b,
                                         const Anisotropy& aniso) noexcept;

// Kernel distance sqrt(h^2 + sigma^2) (Doc 03 §3.1).
[[nodiscard]] inline double idw_kernel_distance(double h, double sigma) noexcept {
    return std::sqrt(h * h + sigma * sigma);
}

// Filters non-finite / NoData samples, then applies breakline Z superseding
// when enabled and a Z-bearing breakline exists. Returns InvalidArgument when
// the configuration is invalid or no valid sample remains.
[[nodiscard]] Result<std::vector<PipelinePoint>>
idw_prepare_samples(std::span<const PipelinePoint> samples, const IdwConfig& cfg);

// -----------------------------------------------------------------------------
//  Interpolator
// -----------------------------------------------------------------------------
class IdwInterpolator {
public:
    IdwInterpolator() = default;

    [[nodiscard]] static Result<IdwInterpolator>
    create(std::span<const PipelinePoint> samples, const IdwConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] std::size_t sample_count() const noexcept { return pts_.size(); }
    [[nodiscard]] const std::vector<PipelinePoint>& samples() const noexcept { return pts_; }
    [[nodiscard]] const IdwConfig& config() const noexcept { return cfg_; }

    // Interpolates at one query location. Returns kNoDataValue when the query
    // is non-finite or no eligible sample exists; errors only when not ready.
    [[nodiscard]] Result<double> evaluate(Point2D query) const;

    // Batch evaluation (same NoData rule per query). Cancellation is checked
    // every 256 queries; progress is reported as "idw".
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;

    // Rasterizes the model on `geom`. Node (r, c) is evaluated at
    // (geom.x_at(c), geom.y_at(r)). All-NoData grids are returned as a valid
    // success with nodata_count == node_count.
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext* job = nullptr) const;

private:
    struct Candidate {
        double d;         // kernel distance sqrt(h^2 + sigma^2)
        double z;
        std::size_t idx;  // input order (deterministic tie-break)
    };

    [[nodiscard]] double evaluate_node(Point2D query) const noexcept;

    // max_neighbors > 0 with faults: the k nearest visible samples from a
    // growing KD-tree candidate list, identical to the exhaustive scan (see
    // grid_idw.cpp). Fills `cands` in input order, or `exact_hit` when a
    // sample coincides with the query of an exact interpolator (smooth == 0).
    // Returns false when the caller must use the exhaustive scan instead.
    [[nodiscard]] bool select_knn_behind_faults(Point2D query, std::vector<Candidate>& cands,
                                                std::optional<double>& exact_hit) const;

    IdwConfig cfg_{};
    std::vector<PipelinePoint> pts_;          // effective samples (after superseding)
    std::vector<double> ux_, vy_;             // anisotropic working-space coords
    std::vector<ConstraintLine> faults_;      // fault barriers only
    SpatialIndex2D index_;                    // KD-tree for O(log N) neighbor queries
    double origin_x_{0.0}, origin_y_{0.0};    // working-space translation origin
    double sample_extent_{0.0};               // max |x - origin_x| + |y - origin_y| over samples
    double ct_{1.0}, st_{0.0}, rho_{1.0};     // cached anisotropy terms
    double theta_rad_{0.0};
    bool ready_{false};
};

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
[[nodiscard]] Result<double>
idw_interpolate_point(std::span<const PipelinePoint> samples, Point2D query,
                      const IdwConfig& cfg);

[[nodiscard]] Result<std::vector<double>>
idw_interpolate_points(std::span<const PipelinePoint> samples,
                       std::span<const Point2D> queries, const IdwConfig& cfg,
                       JobContext* job = nullptr);

[[nodiscard]] Result<Grid2D>
grid_idw(std::span<const PipelinePoint> samples, const GridGeometry& geom,
         const IdwConfig& cfg, JobContext& job);

[[nodiscard]] Result<Grid2D>
grid_idw(std::span<const PipelinePoint> samples, const GridGeometry& geom,
         const IdwConfig& cfg);

} // namespace gs::gridding
