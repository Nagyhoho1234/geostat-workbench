#pragma once
// =============================================================================
//  gs_gridding/src/grid_nn_ma_poly.hpp -- Task T-045:
//    * Nearest Neighbor          (Doc 03 §3.5)
//    * Moving Average            (Doc 03 §3.5)
//    * Polynomial Regression     (Doc 03 §3.5, global OLS)
//    * Local Polynomial          (Doc 03 §3.5, weighted local OLS)
//
//  Spec references: docs/03_MATHEMATICAL_SPEC.md §3.5 and §1 (anisotropy),
//  docs/02_ARCHITECTURE_AND_CONTRACTS.md (gridding library).
//
//  Shared neighbourhood model
//  --------------------------
//  Every method works in the anisotropic working space of Doc 03 §1:
//      u =  cos(theta) dx + sin(theta) dy
//      v = -rho sin(theta) dx + rho cos(theta) dy
//  with rho = anisotropy.ratio >= 1, theta = anisotropy.angle_degrees
//  (CCW from +X). A search ellipse with semi-axes (R1, R2) centred on the
//  query is the set of samples with
//      d~ = sqrt((u/R1)^2 + (v/R2)^2) <= 1.
//  search_radius (R1) == 0 means "unlimited"; radius_minor (R2) == 0 means
//  R2 = R1. Samples whose line of sight to the node crosses a fault
//  (ConstraintLine::is_fault == true) are excluded, except a sample sitting
//  exactly on the node. Breaklines (is_fault == false, z set) supersede the Z
//  of samples within breakline_tolerance (highest priority wins, later line
//  wins ties) before any fitting, exactly as in the IDW interpolator.
//
//  Methods
//  -------
//  * Nearest Neighbor: nearest valid unblocked sample inside the search
//    ellipse (ties broken by input order); NoData when none exists.
//  * Moving Average: arithmetic mean of the Z of all (or the max_neighbors
//    nearest) samples inside the search ellipse; NoData when fewer than
//    min_neighbors samples exist.
//  * Polynomial Regression: global OLS
//        min_c  sum_i (Z_i - sum_{a <= Px, b <= Py, a+b <= Pt} c_ab x_i^a y_i^b)^2
//    solved by column-pivoted Householder QR on coordinates centred on the
//    sample bounding box and scaled to [-1, 1] (exact, well conditioned).
//    Term order follows the total-degree order [1, x, y, x^2, xy, y^2, ...]
//    (within a total degree, the exponent of x decreases). Px, Py, Pt default
//    to `degree` when left at 0.
//  * Local Polynomial: weighted OLS of order 1/2/3 (3/6/10 terms) inside the
//    search ellipse with the Doc 03 §3.5 weight
//        w_i = (1 - d~_i)^p,   d~_i = sqrt((u_i/R1)^2 + (v_i/R2)^2) <= 1.
//    The basis is centred on the query and scaled by (R1, R2), so the query
//    sits at the origin and the interpolated value is the constant
//    coefficient. If the requested order is not unisolvent in the
//    neighbourhood, the lower orders are tried in turn down to order 0
//    (weighted mean); NoData only when the ellipse is empty.
//
//  Coordinate convention follows gs::core::GridGeometry: row 0 = ymin,
//  col 0 = xmin, node (r, c) at (x_at(c), y_at(r)).
// =============================================================================

#include "pipeline_core.hpp"
#include "variogram_exp.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace gs::gridding {

using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Shared helpers (used by grid_nn_ma_poly.cpp and grid_metrics.cpp)
// -----------------------------------------------------------------------------

// A neighbourhood sample seen from the query in anisotropic working space.
struct GridNeighbor {
    std::size_t index{0};   // index into the prepared sample vector
    double u{0.0};          // anisotropic working-space offset from the query
    double v{0.0};
    double d2{0.0};         // u^2 + v^2 (squared anisotropic lag)
};

// Filters non-finite / NoData samples and applies breakline Z superseding
// when enabled. Returns InvalidArgument when no valid sample remains or a
// constraint vertex is non-finite.
[[nodiscard]] Result<std::vector<PipelinePoint>>
grid_prepare_samples(std::span<const PipelinePoint> samples,
                     std::span<const ConstraintLine> constraints,
                     double breakline_tolerance = 0.0,
                     bool apply_breakline_supersede = true);

// Keeps only the fault barriers (is_fault && >= 2 vertices) of a constraint list.
[[nodiscard]] std::vector<ConstraintLine>
grid_extract_faults(std::span<const ConstraintLine> constraints);

// Gathers the prepared samples inside the search ellipse centred on `query`,
// excluding fault-blocked samples. Sorted by (d2, index). `radius_major` <= 0
// means unlimited (all unblocked samples); `radius_minor` <= 0 means
// radius_minor = radius_major. `index` (optional) only accelerates the radius
// GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
// pre-filter. `surfer_boundary` applies Surfer's boundary rule
// (outside_surfer_boundary) instead of nd <= 1 (default).
// Never fails: an invalid query returns an empty vector.
[[nodiscard]] std::vector<GridNeighbor>
gather_neighbors(Point2D query,
                 std::span<const PipelinePoint> points,
                 const SpatialIndex2D* index,
                 const Anisotropy& anisotropy,
                 double radius_major,
                 double radius_minor,
                 std::span<const ConstraintLine> faults,
                 // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
                 bool surfer_boundary = false);

// True when the common neighbourhood fields (anisotropy, radii, breakline
// tolerance) are valid; on failure `what` names the offending field.
[[nodiscard]] Result<void> validate_ellipse_params(const Anisotropy& anisotropy,
                                                   double radius_major,
                                                   double radius_minor,
                                                   double breakline_tolerance,
                                                   std::span<const ConstraintLine> constraints,
                                                   const char* method);

// -----------------------------------------------------------------------------
//  Nearest Neighbor
// -----------------------------------------------------------------------------
struct NearestNeighborConfig {
    Anisotropy anisotropy{};               // ratio >= 1, finite angle (CCW from +X)
    double search_radius{0.0};             // > 0: max anisotropic lag; 0 == unlimited
    std::vector<ConstraintLine> constraints{};  // faults block, breaklines supersede z
    double breakline_tolerance{0.0};       // >= 0, distance for breakline Z superseding
    bool apply_breakline_supersede{true};
    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    // true: data exactly on the search ellipse / radius are excluded (strict
    // d < R, as Surfer does); false (default): included (d <= R).
    bool surfer_search_boundary{false};
    // true: equally distant samples are ranked by smaller x, then smaller y
    // (Surfer); false (default): by input order.
    bool xy_tie_break{false};
};

[[nodiscard]] Result<void> validate_nearest_neighbor_config(const NearestNeighborConfig& cfg);

class NearestNeighborInterpolator {
public:
    NearestNeighborInterpolator() = default;

    [[nodiscard]] static Result<NearestNeighborInterpolator>
    create(std::span<const PipelinePoint> samples, const NearestNeighborConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] std::size_t sample_count() const noexcept { return pts_.size(); }
    [[nodiscard]] const std::vector<PipelinePoint>& samples() const noexcept { return pts_; }
    [[nodiscard]] const NearestNeighborConfig& config() const noexcept { return cfg_; }

    [[nodiscard]] Result<double> evaluate(Point2D query) const;
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext* job = nullptr) const;

private:
    [[nodiscard]] double evaluate_node(Point2D query) const noexcept;

    NearestNeighborConfig cfg_{};
    std::vector<PipelinePoint> pts_;
    std::vector<ConstraintLine> faults_;
    SpatialIndex2D index_;
    bool ready_{false};
};

[[nodiscard]] Result<double>
nearest_neighbor_interpolate(std::span<const PipelinePoint> samples, Point2D query,
                             const NearestNeighborConfig& cfg);

[[nodiscard]] Result<Grid2D>
grid_nearest_neighbor(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                      const NearestNeighborConfig& cfg, JobContext& job);

[[nodiscard]] Result<Grid2D>
grid_nearest_neighbor(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                      const NearestNeighborConfig& cfg);

// -----------------------------------------------------------------------------
//  Moving Average
// -----------------------------------------------------------------------------
struct MovingAverageConfig {
    Anisotropy anisotropy{};
    double search_radius{0.0};             // R1 > 0 ellipse major radius; 0 == unlimited
    double radius_minor{0.0};              // R2; 0 => R2 = R1
    std::size_t min_neighbors{1};          // < min_neighbors inside ellipse => NoData
    std::size_t max_neighbors{0};          // > 0: use only the k nearest (must be
                                           // >= min_neighbors, else InvalidArgument); 0 == all
    std::vector<ConstraintLine> constraints{};
    double breakline_tolerance{0.0};
    bool apply_breakline_supersede{true};
    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    // true: data exactly on the search ellipse / radius are excluded (strict
    // d < R, as Surfer does); false (default): included (d <= R).
    bool surfer_search_boundary{false};
};

[[nodiscard]] Result<void> validate_moving_average_config(const MovingAverageConfig& cfg);

class MovingAverageInterpolator {
public:
    MovingAverageInterpolator() = default;

    [[nodiscard]] static Result<MovingAverageInterpolator>
    create(std::span<const PipelinePoint> samples, const MovingAverageConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] std::size_t sample_count() const noexcept { return pts_.size(); }
    [[nodiscard]] const std::vector<PipelinePoint>& samples() const noexcept { return pts_; }
    [[nodiscard]] const MovingAverageConfig& config() const noexcept { return cfg_; }

    [[nodiscard]] Result<double> evaluate(Point2D query) const;
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext* job = nullptr) const;

private:
    [[nodiscard]] double evaluate_node(Point2D query) const noexcept;

    MovingAverageConfig cfg_{};
    std::vector<PipelinePoint> pts_;
    std::vector<ConstraintLine> faults_;
    SpatialIndex2D index_;
    bool ready_{false};
};

[[nodiscard]] Result<Grid2D>
grid_moving_average(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                    const MovingAverageConfig& cfg, JobContext& job);

[[nodiscard]] Result<Grid2D>
grid_moving_average(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                    const MovingAverageConfig& cfg);

// -----------------------------------------------------------------------------
//  Polynomial Regression (global OLS)
// -----------------------------------------------------------------------------
struct PolyTerm {
    int a{0};   // exponent of x
    int b{0};   // exponent of y
};

struct PolynomialConfig {
    int degree{2};                // total degree >= 1 (Px, Py, Pt default to this)
    int px{0};                    // max exponent of x; 0 => degree
    int py{0};                    // max exponent of y; 0 => degree
    int pt{0};                    // max a + b; 0 => degree
    std::vector<ConstraintLine> constraints{};
    double breakline_tolerance{0.0};
    bool apply_breakline_supersede{true};
};

// Ordered basis terms of the configuration: total degree 0..Pt, within each
// total degree the x exponent decreases. Degree 2 gives
// [(0,0), (1,0), (0,1), (2,0), (1,1), (0,2)] i.e. [1, x, y, x^2, xy, y^2].
[[nodiscard]] Result<std::vector<PolyTerm>> polynomial_terms(const PolynomialConfig& cfg);

struct PolynomialModel {
    std::vector<PolyTerm> terms;
    std::vector<double> coefficients;   // aligned with `terms`
    double center_x{0.0};               // scaling: t = (x - center_x) / scale_x
    double center_y{0.0};
    double scale_x{1.0};
    double scale_y{1.0};
    std::size_t sample_count{0};
    double rms_residual{0.0};

    [[nodiscard]] double evaluate(double x, double y) const noexcept;
    [[nodiscard]] std::size_t term_count() const noexcept { return terms.size(); }
};

[[nodiscard]] Result<void> validate_polynomial_config(const PolynomialConfig& cfg);

// Fits the global least-squares polynomial. Returns InvalidArgument when the
// configuration is invalid or fewer samples than terms exist, SingularMatrix
// when the design matrix is rank deficient.
[[nodiscard]] Result<PolynomialModel>
fit_polynomial_regression(std::span<const PipelinePoint> samples,
                          const PolynomialConfig& cfg);

[[nodiscard]] Result<Grid2D>
grid_polynomial_regression(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                           const PolynomialConfig& cfg, JobContext* job = nullptr);

// -----------------------------------------------------------------------------
//  Local Polynomial (weighted local OLS)
// -----------------------------------------------------------------------------
struct LocalPolynomialConfig {
    int order{2};                  // 1, 2 or 3  (3 / 6 / 10 terms)
    Anisotropy anisotropy{};
    double search_radius{0.0};     // R1 > 0; 0 == unlimited
    double radius_minor{0.0};      // R2; 0 => R2 = R1
    double weight_power{2.0};      // p > 0 in w_i = (1 - d~_i)^p
    std::size_t max_neighbors{0};  // > 0: use only the k nearest; 0 == all
    std::vector<ConstraintLine> constraints{};
    double breakline_tolerance{0.0};
    bool apply_breakline_supersede{true};
    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    // true: data exactly on the search ellipse / radius are excluded (strict
    // d < R, as Surfer does); false (default): included (d <= R).
    bool surfer_search_boundary{false};
    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    // Surfer-compatible local polynomial (validated against Surfer 30.1):
    // least-squares weight (1 - d~)^(2p) (Surfer applies W = (1 - d~)^p to the
    // residual), only the requested order (no lower-order / weighted-mean
    // fallback), NoData when fewer than (order+1)(order+2)/2 data lie strictly
    // inside the ellipse or the weighted design is rank deficient.
    bool surfer_compatible{false};
};

[[nodiscard]] Result<void> validate_local_polynomial_config(const LocalPolynomialConfig& cfg);

class LocalPolynomialInterpolator {
public:
    LocalPolynomialInterpolator() = default;

    [[nodiscard]] static Result<LocalPolynomialInterpolator>
    create(std::span<const PipelinePoint> samples, const LocalPolynomialConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] std::size_t sample_count() const noexcept { return pts_.size(); }
    [[nodiscard]] const std::vector<PipelinePoint>& samples() const noexcept { return pts_; }
    [[nodiscard]] const LocalPolynomialConfig& config() const noexcept { return cfg_; }

    // Interpolates at a query. Returns kNoDataValue when the ellipse is empty
    // or the query is non-finite.
    [[nodiscard]] Result<double> evaluate(Point2D query) const;
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext* job = nullptr) const;

private:
    [[nodiscard]] double evaluate_node(Point2D query) const noexcept;

    LocalPolynomialConfig cfg_{};
    std::vector<PipelinePoint> pts_;
    std::vector<ConstraintLine> faults_;
    SpatialIndex2D index_;
    bool ready_{false};
};

[[nodiscard]] Result<double>
local_polynomial_interpolate(std::span<const PipelinePoint> samples, Point2D query,
                             const LocalPolynomialConfig& cfg);

[[nodiscard]] Result<Grid2D>
grid_local_polynomial(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                      const LocalPolynomialConfig& cfg, JobContext& job);

[[nodiscard]] Result<Grid2D>
grid_local_polynomial(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                      const LocalPolynomialConfig& cfg);

} // namespace gs::gridding
