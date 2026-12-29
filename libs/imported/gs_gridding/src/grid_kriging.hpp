#pragma once
// =============================================================================
//  gs_gridding/grid_kriging.hpp — Task T-038: Kriging (Point & 3x3 Gauss block
//  kriging; Ordinary / Universal Linear & Quadratic / External Drift; Fast &
//  StdDev solvers).
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §3.2 (Kriging) and §2.2
//  (nested theoretical variogram models, per-component anisotropy).
//
//  Covariance model (Doc 03 §3.2)
//      gamma(dp)  = nested variogram from variogram_models.hpp (includes the
//                   nugget C_error + C_micro for dp != 0)
//      C(0)       = sill = model.total_sill()   (nugget + transition scales;
//                   it therefore already CONTAINS C_error);
//                   Simple kriging uses model.covariance_c0(), which also
//                   counts Nugget-type components (the true C(0) needed when
//                   there is no unbiasedness constraint)
//      C_ij       = C(0) - gamma(p_i - p_j)     data-to-data, i != j
//      C_ii       = C(0)                        (NOT C(0) + C_error: the error
//                                                 nugget is already in the sill)
//  Measurement-error model (Cressie 1993 §3.2.1; Surfer "Nugget Effect" error
//  variance; gstat Err; PyKrige exact_values=False): the data are
//  Z(p_i) = S(p_i) + eps_i with Var(eps_i) = C_error, and the estimation
//  target is the noise-free S(p_0). eps is uncorrelated with S, hence
//      c_0i       = C(0) - gamma(p_i - p_0)     for p_i != p_0
//      c_0i       = C(0) - C_error              for p_i == p_0 (zero lag)
//      C_self     = C(0) - C_error              (point target variance)
//  The micro-variance nugget C_micro belongs to S and is kept at zero lag.
//  With C_error == 0 the covariance matrix column of a sample equals the RHS
//  vector of a query at that sample, so the weights are e_k and the kriging
//  estimate reproduces the sample value exactly (G-01). With C_error > 0 the
//  estimate smooths the data, and (C_error = X, C_micro = 0) and
//  (C_error = 0, C_micro = X) give identical estimates away from the samples.
//
//  Kriging system (Doc 03 §3.2)
//      [ C   F  ] [ w ]   [ c0 ]
//      [ F^T 0  ] [ mu ] = [ f0 ]
//      Zhat = w^T z
//      sigma_K^2 = C_self - w^T c0 - mu^T f0      (computed as C_self - b^T x)
//  The system is equilibrated before factorising (covariance block divided by
//  a power of two ~ max|C_ij|; the drift block is O(1) by construction), so
//  singularity detection does not depend on the units of Z: scaling z by a
//  and the variogram by a^2 scales the estimates by a exactly.
//
//  Drift basis F (one row per sample) and f0 (at the query / block centre):
//      Ordinary   : [ 1 ]
//      Linear     : [ 1, u, v ]
//      Quadratic  : [ 1, u, v, u^2, u v, v^2 ]
//      External   : [ 1, g(p) ]   with g bilinearly sampled from the external
//                                 drift grid
//  u, v are the sample coordinates centred on the sample mean and scaled by
//  the largest absolute sample extent; g is centred and scaled in the same
//  way. The affine normalisation leaves the span of the drift unchanged (so
//  quadratic drift still reproduces any quadratic polynomial to round-off,
//  G-02) while keeping the augmented matrix well conditioned.
//
//  Block kriging (Doc 03 §3.2)
//      The RHS vector c0_i and the drift vector f0 are averaged over the grid
//      cell [block_dx x block_dy] centred on the node with a 3x3 2D
//      Gauss-Legendre rule:
//          nodes   xi_q in { -sqrt(3/5), 0, +sqrt(3/5) }
//          weights a_q in { 5/9, 8/9, 5/9 }  (normalised to sum 1: 5/18, 4/9, 5/18)
//      map q -> centre + xi_q * block / 2. With the product weights summing to
//      1 the block RHS is simply C(0) - sum_q w_q gamma(sample - q).
//      The block-to-block (self) covariance is
//          C_self = C(0) - sum_{a,b} w_a w_b gamma(q_a - q_b).
//      With C_error > 0 both are the quadrature averages of the point target
//      covariance above, i.e. C_error * w_q is also subtracted for every
//      quadrature node that coincides with the sample (RHS) and
//      C_error * sum_a w_a^2 from C_self.
//      In grid mode grid_kriging / grid_kriging_stddev a zero block_dx or
//      block_dy is filled in from the grid spacing (geom.dx(), geom.dy()).
//
//  Solvers
//      Fast   : values only (variance / stddev stay 0). Factorises the
//               augmented matrix once and reuses the LU for every query node.
//      StdDev : values + kriging variance and standard deviation (sqrt of the
//               variance, clamped at 0 against round-off).
//
//  Neighbourhoods
//      max_neighbors == 0 keeps every sample (single factorisation). Otherwise
//      the k nearest samples (Euclidean, ties by input index) are used and the
//      reduced system is re-factorised only when the subset changes.
//      Scale guard: with max_neighbors == 0 and no other local-search option,
//      more than global_max_samples samples switch automatically to a local
//      search of max(auto_local_neighbors, min_neighbors, drift terms) nearest
//      samples (the dense global system is O((n+p)^2) memory and O((n+p)^3)
//      time), unless allow_large_global is set. The switch CHANGES the result
//      (local instead of global kriging); it is reported through
//      KrigingGridStats::auto_local / kriging_stats_warnings() and callers must
//      surface it. The global factorisation checks JobContext cancellation and
//      maps allocation failure to OutOfMemory.
//
//  Per-node degradation (local neighbourhoods only)
//      A singular local system is retried (1) with a diagonal regularisation
//      of singular_jitter * max|C| on the covariance block, then (2) with the
//      drift lowered (Quadratic -> Linear -> Ordinary, External -> Ordinary).
//      If it is still singular the node is written as NoData and counted in
//      KrigingGridStats::singular_nodes; the grid as a whole still succeeds.
//      A local matrix that cannot be allocated is not retried and is counted
//      in out_of_memory_nodes (not as singular). Nodes with fewer neighbours
//      than max(min_neighbors, drift terms, 1) are NoData and counted in
//      insufficient_neighbor_nodes. A configuration that could never reach
//      that minimum — an explicit max_neighbors below min_neighbors (or below
//      the drift term count) — is rejected up front with InvalidArgument
//      instead of producing an all-NoData grid.
//      A singular GLOBAL system remains a hard SingularMatrix error.
//
//  Grid convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
//  Grid evaluation is deterministic and sequential; a solver instance is not
//  thread-safe for concurrent evaluate() calls (its neighbour cache mutates).
// =============================================================================

#include "pipeline_core.hpp"
#include "variogram_models.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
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
enum class KrigingDrift : std::uint8_t {
    Ordinary = 0,   // [1]
    Linear = 1,     // [1, x, y]
    Quadratic = 2,  // [1, x, y, x^2, xy, y^2]
    External = 3,   // [1, g(x, y)] from the external drift grid
    Simple = 4,     // known stationary mean (0 Lagrange constraints)
};

enum class KrigingKind : std::uint8_t {
    Point = 0,      // point kriging RHS c0
    Block = 1,      // 3x3 Gauss-Legendre block-averaged RHS
};

// GW-ADAPT: block quadrature weight table (decision round, docs/validation/findings.md V-F8).
// GaussLegendre is Gridding Studio's normalised 3x3 product rule (weights sum to 1).
// Surfer is the table Surfer 30 uses: same nodes, centre 64/324, edges 40/324,
// but corners 25/384 instead of 25/324 (weights sum to 0.95177), in the
// covariance terms only; the drift row keeps the plain Gauss-Legendre weights
// (exact cell average: x^2 -> x0^2 + dx^2 / 12; GW-ADAPT fix from Gridding
// Studio 85a89ca), so the unbiasedness constraint stays sum(lambda) = 1.
// Reproduces Surfer's block estimates and standard deviations to ~1e-9, with
// linear and quadratic drift.
enum class KrigingBlockRule : std::uint8_t {
    GaussLegendre = 0,
    Surfer = 1,
};

enum class KrigingSolverMode : std::uint8_t {
    Fast = 0,       // values only
    StdDev = 1,     // values + kriging variance / standard deviation
};

[[nodiscard]] constexpr std::string_view kriging_drift_name(KrigingDrift d) noexcept {
    switch (d) {
        case KrigingDrift::Ordinary:  return "Ordinary";
        case KrigingDrift::Linear:    return "Linear";
        case KrigingDrift::Quadratic: return "Quadratic";
        case KrigingDrift::External:  return "External";
        case KrigingDrift::Simple:    return "Simple";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::string_view kriging_kind_name(KrigingKind k) noexcept {
    switch (k) {
        case KrigingKind::Point: return "Point";
        case KrigingKind::Block: return "Block";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::string_view kriging_solver_mode_name(KrigingSolverMode m) noexcept {
    switch (m) {
        case KrigingSolverMode::Fast:   return "Fast";
        case KrigingSolverMode::StdDev: return "StdDev";
    }
    return "Unknown";
}

// Number of drift basis columns: 1 (Ordinary), 3 (Linear), 6 (Quadratic),
// 2 (External), 0 (Simple).
[[nodiscard]] constexpr std::size_t kriging_drift_term_count(KrigingDrift drift) noexcept {
    switch (drift) {
        case KrigingDrift::Ordinary:  return 1;
        case KrigingDrift::Linear:    return 3;
        case KrigingDrift::Quadratic: return 6;
        case KrigingDrift::External:  return 2;
        case KrigingDrift::Simple:    return 0;
    }
    return 1;
}

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
struct KrigingConfig {
    VariogramModel model{};                          // nested variogram (validated)
    KrigingDrift drift{KrigingDrift::Ordinary};
    KrigingKind kind{KrigingKind::Point};
    KrigingSolverMode solver_mode{KrigingSolverMode::Fast};
    std::optional<Grid2D> external_drift{};          // required when drift == External
    std::optional<double> simple_mean{};             // known stationary mean for Simple kriging (defaults to sample mean)
    double block_dx{0.0};                            // block size in X (> 0 for Block)
    double block_dy{0.0};                            // block size in Y (> 0 for Block)
    KrigingBlockRule block_rule{KrigingBlockRule::GaussLegendre};  // GW-ADAPT: Surfer-compatible block weights
    std::size_t max_neighbors{0};                    // 0 == use all samples; > 0 must be >= min_neighbors
    double duplicate_tolerance{1e-12};               // >= 0; samples closer are merged (first wins)
    // Local search ellipse, anisotropy, angular sectors and fault/breakline constraints:
    double search_radius{0.0};                       // > 0: semi-major search radius; 0 == unlimited
    double radius_minor{0.0};                        // > 0: semi-minor search radius; 0 => search_radius / anisotropy.ratio
    Anisotropy anisotropy{};                         // search ellipse anisotropy (ratio >= 1, angle CCW deg)
    int sectors{1};                                  // 1..32 angular sectors
    std::size_t max_per_sector{0};                   // 0 == unlimited per sector
    std::size_t min_neighbors{1};                    // minimum neighbors required (clamped >= drift terms)
    std::vector<ConstraintLine> constraints{};       // faults block sightlines; breaklines supersede Z
    double breakline_tolerance{0.0};                 // >= 0
    bool apply_breakline_supersede{true};
    // Scale guard for the default global solve (see "Neighbourhoods" above):
    std::size_t global_max_samples{10000};           // max_neighbors == 0 && n > this => automatic local search
    std::size_t auto_local_neighbors{64};            // k used by the automatic local search (>= 1;
                                                     // raised to min_neighbors / drift terms if smaller)
    bool allow_large_global{false};                  // opt-in: keep the dense global solve for any n
    // Per-node degradation of singular local systems:
    double singular_jitter{1e-8};                    // relative diagonal regularisation; 0 disables the retry
};

// Per-grid diagnostics of the scale guard and local-neighbourhood fallbacks.
// Callers should surface a warning when auto_local is true (results come from
// a k-nearest local search instead of the requested global solve) or when
// warning_count() > 0 (singular_nodes / out_of_memory_nodes are NoData nodes
// caused by failed local systems, not by missing data).
// KrigingSolver::auto_local() reports the same flag without a grid
// evaluation. kriging_stats_warnings() turns the stats into ready-to-show
// messages.
struct KrigingGridStats {
    std::size_t regularized_nodes{0};    // nodes solved only after diagonal regularisation
    std::size_t reduced_drift_nodes{0};  // nodes solved only after lowering the drift order
    std::size_t singular_nodes{0};       // nodes left NoData because the system stayed singular
    bool auto_local{false};              // the automatic local search replaced the global solve
    std::size_t effective_max_neighbors{0};  // neighbour cap actually used (0 == global)
    // Nodes left NoData because fewer than min_neighbors_required samples were
    // found. This is the normal blanking outside a search radius, so it is NOT
    // part of warning_count(); kriging_stats_warnings() reports it only when
    // it blanks the whole grid (max_neighbors < min_neighbors, which would make
    // it unavoidable, is a validation error and never gets this far).
    std::size_t insufficient_neighbor_nodes{0};
    std::size_t out_of_memory_nodes{0};      // nodes left NoData: local matrix allocation failed
    std::size_t min_neighbors_required{0};   // max(min_neighbors, drift terms, 1)
    std::size_t sample_count{0};             // samples used after filtering / de-duplication
    std::size_t total_nodes{0};              // nodes evaluated (summed by merge())

    [[nodiscard]] std::size_t warning_count() const noexcept {
        return regularized_nodes + reduced_drift_nodes + singular_nodes + out_of_memory_nodes;
    }

    // Accumulates another run (e.g. one indicator-kriging cutoff): counters
    // add up, auto_local is OR-ed, the remaining fields keep the maximum.
    void merge(const KrigingGridStats& other) noexcept;
};

// Human-readable warnings for a kriging / cokriging / indicator-kriging run:
// automatic local search, regularised / reduced-drift / singular / out-of-
// memory nodes and neighbour-count blanking that is certainly unintended (see
// insufficient_neighbor_nodes). Empty when there is nothing to report.
// `method` prefixes every message.
[[nodiscard]] std::vector<std::string>
kriging_stats_warnings(const KrigingGridStats& stats, std::string_view method = "kriging");

// Validates the variogram model, block sizes (finite, >= 0; zero allowed here
// and filled from the grid spacing by the grid entry points), duplicate
// tolerance (finite, >= 0) and — for External drift — that an external drift
// grid with a valid geometry and consistent size is present. Simple kriging
// is rejected with unbounded variogram components (Linear / Power /
// Logarithmic): it needs a true covariance C(0) - gamma(h). An explicit
// max_neighbors (> 0) below min_neighbors is rejected as well
// (validate_neighbor_limits, pipeline_core.hpp): "max_neighbors (4) is smaller
// than min_neighbors (8)".
[[nodiscard]] Result<void> validate_kriging_config(const KrigingConfig& cfg);

// -----------------------------------------------------------------------------
//  Covariance & quadrature helpers
// -----------------------------------------------------------------------------
// Data-to-data covariance C(dp) = C(0) - gamma(dp) with C(0) =
// model.total_sill() (the solver uses model.covariance_c0() instead for Simple
// kriging, and subtracts model.nugget_error at zero lag on the right-hand
// side / target variance, see the header comment). At dp == (0, 0)
// gamma is 0, so the result is the sill; with unbounded variograms (Linear,
// Power, Logarithmic) the sill is 0 and C(dp) = -gamma(dp), which keeps the
// ordinary kriging system solvable in its generalised-covariance form.
[[nodiscard]] double kriging_covariance(const VariogramModel& model, double dx,
                                        double dy) noexcept;

// 3-point 1D Gauss-Legendre rule on [-1, 1] mapped to a sum-1 weight set:
//   nodes   = { -sqrt(3/5), 0, +sqrt(3/5) }
//   weights = { 5/18, 4/9, 5/18 }   (raw Doc 03 weights {5/9, 8/9, 5/9} / 2)
struct Gauss3Rule {
    std::array<double, 3> nodes{};
    std::array<double, 3> weights{};
};

[[nodiscard]] Gauss3Rule gauss3_rule() noexcept;

// Bilinear sample of a drift grid at (x, y). Returns false when the grid is
// unusable, (x, y) lies outside the grid extent (tolerance 1e-9 nodes), any of
// the four bilinear corners is NoData / non-finite, or the result is
// non-finite.
[[nodiscard]] bool sample_external_drift(const Grid2D& grid, double x, double y,
                                         double& out) noexcept;

// -----------------------------------------------------------------------------
//  Result of a single kriging solve
// -----------------------------------------------------------------------------
struct KrigingEstimate {
    double value{gs::core::kNoDataValue};   // kNoDataValue when valid == false
    double variance{0.0};                   // 0 in Fast mode
    double stddev{0.0};                     // sqrt(variance), 0 in Fast mode
    bool valid{false};                      // false -> NoData node
    std::vector<double> weights;            // one per active sample (solve_kriging_node / evaluate)
    std::vector<double> lagrange;           // drift multipliers, one per drift term
};

// -----------------------------------------------------------------------------
//  Solver
// -----------------------------------------------------------------------------
class KrigingSolver {
public:
    KrigingSolver() = default;
    ~KrigingSolver();
    KrigingSolver(const KrigingSolver&);
    KrigingSolver& operator=(const KrigingSolver&);
    KrigingSolver(KrigingSolver&&) noexcept;
    KrigingSolver& operator=(KrigingSolver&&) noexcept;

    // Prepares the solver: filters non-finite samples, merges duplicates
    // within cfg.duplicate_tolerance (first occurrence kept), normalises the
    // drift, assembles and factorises the (n + p) augmented kriging matrix.
    // Errors: InvalidArgument (bad config / no valid sample / external drift
    // constant or missing), SingularMatrix (rank-deficient augmented matrix).
    [[nodiscard]] static Result<KrigingSolver>
    create(std::span<const PipelinePoint> samples, const KrigingConfig& cfg = {});

    // Same as create(samples, cfg); the global factorisation (if any) checks
    // `job` for cancellation (ErrorCode::Cancelled).
    [[nodiscard]] static Result<KrigingSolver>
    create(std::span<const PipelinePoint> samples, const KrigingConfig& cfg,
           JobContext* job);

    // True when the automatic local search replaced the global solve.
    [[nodiscard]] bool auto_local() const noexcept;

    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] std::size_t sample_count() const noexcept;
    [[nodiscard]] std::size_t drift_term_count() const noexcept;
    [[nodiscard]] const KrigingConfig& config() const noexcept;

    // Solves the kriging system for one node. Non-finite queries, queries
    // whose external drift cannot be sampled and singular local systems (after
    // the regularisation / drift fallbacks) yield valid == false (NoData).
    // `variance` is that of the noise-free target (see "Measurement-error
    // model" above): C(0) - C_error - w^T c0 - mu^T f0.
    [[nodiscard]] Result<KrigingEstimate> evaluate(Point2D query) const;

    // Value-only batch evaluation; NoData for invalid queries. Cancellation is
    // checked every 256 queries; progress stage "kriging".
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;

    // Rasterises the kriging estimate on `geom` (row 0 = ymin, col 0 = xmin).
    // In Block mode a zero block_dx / block_dy is filled from geom.dx()/geom.dy().
    [[nodiscard]] Result<Grid2D> evaluate_grid(const GridGeometry& geom,
                                               JobContext* job = nullptr) const;
    // As above, also reporting fallback / singular-node counts in `stats`
    // (may be nullptr).
    [[nodiscard]] Result<Grid2D> evaluate_grid(const GridGeometry& geom, JobContext* job,
                                               KrigingGridStats* stats) const;

    // Rasterises the kriging standard deviation on `geom` (StdDev solver).
    [[nodiscard]] Result<Grid2D> evaluate_grid_stddev(const GridGeometry& geom,
                                                      JobContext* job = nullptr) const;
    [[nodiscard]] Result<Grid2D> evaluate_grid_stddev(const GridGeometry& geom,
                                                      JobContext* job,
                                                      KrigingGridStats* stats) const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
// Single-node solve including weights and Lagrange multipliers.
[[nodiscard]] Result<KrigingEstimate>
solve_kriging_node(std::span<const PipelinePoint> samples, Point2D query,
                   const KrigingConfig& cfg = {});

// Kriging value grid.
[[nodiscard]] Result<Grid2D> grid_kriging(std::span<const PipelinePoint> samples,
                                          const GridGeometry& geom,
                                          const KrigingConfig& cfg,
                                          JobContext* job = nullptr);
[[nodiscard]] Result<Grid2D> grid_kriging(std::span<const PipelinePoint> samples,
                                          const GridGeometry& geom,
                                          const KrigingConfig& cfg,
                                          JobContext& job);
// Kriging value grid with fallback diagnostics (`stats` may be nullptr).
[[nodiscard]] Result<Grid2D> grid_kriging(std::span<const PipelinePoint> samples,
                                          const GridGeometry& geom,
                                          const KrigingConfig& cfg,
                                          JobContext* job,
                                          KrigingGridStats* stats);

// Kriging standard deviation grid (StdDev solver).
[[nodiscard]] Result<Grid2D> grid_kriging_stddev(std::span<const PipelinePoint> samples,
                                                 const GridGeometry& geom,
                                                 const KrigingConfig& cfg,
                                                 JobContext* job = nullptr);
[[nodiscard]] Result<Grid2D> grid_kriging_stddev(std::span<const PipelinePoint> samples,
                                                 const GridGeometry& geom,
                                                 const KrigingConfig& cfg,
                                                 JobContext& job);
[[nodiscard]] Result<Grid2D> grid_kriging_stddev(std::span<const PipelinePoint> samples,
                                                 const GridGeometry& geom,
                                                 const KrigingConfig& cfg,
                                                 JobContext* job,
                                                 KrigingGridStats* stats);

}  // namespace gs::gridding
