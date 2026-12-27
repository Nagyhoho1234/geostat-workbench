#pragma once
// =============================================================================
//  gs_gridding/grid_cokriging.hpp — Task T-039: Cokriging (Primary Z, Secondary U)
//  Simple / Ordinary (single constraint) / Traditional Ordinary (two constraints);
//  Point & 3x3 Gauss-Legendre Block; Fast & StdDev solvers.
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §3.2 (Cokriging) and §2.2
//  (nested theoretical variogram models, per-component anisotropy).
//
//  Model (Doc 03 §3.2)
//      gamma_ZZ(dp), gamma_UU(dp), gamma_ZU(dp) are nested variogram models
//      (variogram_models.hpp). Covariances use the generalised covariance form
//          C(dp) = C(0) - gamma(dp),    C(0) = model.covariance_c0()
//      (total_sill() plus Nugget-type components) for every cokriging type:
//      Simple has no constraint and the single Ordinary constraint is not
//      invariant to independent shifts of the three covariances, so C(0) must
//      not depend on how a nugget is encoded. The sills already contain the
//      error nuggets, so the diagonals of the auto-covariance blocks are
//          C_ZZ[i, i] = C_ZZ(0)       C_UU[k, k] = C_UU(0)
//      (NOT C(0) + nugget_error, which would count the error nugget twice).
//      Cross-covariance block:
//          C_ZU[i, k] = C_ZU(0) - gamma_ZU(p_i - u_k)      (C_UZ = C_ZU^T)
//      Measurement-error model (as kriging, see grid_kriging.hpp): the target
//      is the noise-free primary variable, so at exactly zero lag the RHS and
//      the target variance drop the error nuggets:
//          c_Z0[i]   = C_ZZ(0) - nugget_error(ZZ)   if p_i == p_0
//          c_U0[k]   = C_ZU(0) - nugget_error(ZU)   if u_k == p_0
//          C_ZZ_self = C_ZZ(0) - nugget_error(ZZ)
//
//  Cokriging system
//      [ C_ZZ  C_ZU  F_Z ] [ w_Z ]   [ c_Z0 ]
//      [ C_UZ  C_UU  F_U ] [ w_U ] = [ c_U0 ]
//      [ F_Z^T F_U^T  0  ] [  mu ]   [  f0  ]
//      Zhat = w_Z^T z + w_U^T u                         (Ordinary / Traditional)
//      Zhat = m_Z + w_Z^T (z - m_Z) + w_U^T (u - m_U)   (Simple, zero-mean residuals)
//      sigma_K^2 = C_ZZ_self - w_Z^T c_Z0 - w_U^T c_U0 - mu^T f0   (C_self - b^T x)
//      The system is equilibrated symmetrically before factorising (each
//      auto-covariance block scaled to O(1) by powers of two), so singularity
//      detection and the regularisation do not depend on the units of Z and U.
//
//  Constraint bases (one row per sample, f0 at the query / block centre)
//      Simple              : no constraints (p = 0)
//      Ordinary            : sum w_Z + sum w_U = 1              p = 1
//                            F_Z = [1], F_U = [1], f0 = [1]
//      Traditional Ordinary: sum w_Z = 1 and sum w_U = 0        p = 2
//                            F_Z = [1, 0], F_U = [0, 1], f0 = [1, 0]
//
//  Block cokriging (Doc 03 §3.2)
//      The RHS vectors c_Z0 and c_U0 are averaged over the grid cell
//      [block_dx x block_dy] centred on the node with the same 3x3 2D
//      Gauss-Legendre rule used by kriging (nodes +-sqrt(3/5), 0; normalised
//      weights 5/18, 4/9, 5/18 summing to 1):
//          c_Z0[i] = C_ZZ(0) - sum_q w_q gamma_ZZ(p_i - (centre + off_q))
//          c_U0[k] = C_ZU(0) - sum_q w_q gamma_ZU((centre + off_q) - u_k)
//      and the block self covariance is
//          C_ZZ_self = C_ZZ(0) - sum_{a,b} w_a w_b gamma_ZZ(off_a - off_b).
//      A zero block_dx / block_dy is filled from the grid spacing in the grid
//      entry points.
//
//  Solvers
//      Fast   : values only (variance / stddev stay 0).
//      StdDev : values + cokriging variance and standard deviation (sqrt of the
//               variance, clamped at 0 against round-off).
//
//  Neighbourhoods
//      max_neighbors == 0 keeps every sample. Otherwise the k nearest samples of
//      each variable (Euclidean, ties by input index) are used and the reduced
//      system is re-factorised only when the subset changes.
//
//  Grid convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
//  Grid evaluation is deterministic and sequential; a solver instance is not
//  thread-safe for concurrent evaluate() calls (its neighbour cache mutates).
// =============================================================================

#include "grid_kriging.hpp"
#include "pipeline_core.hpp"
#include "variogram_models.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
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
enum class CokrigingType : std::uint8_t {
    Simple = 0,               // no constraint, zero-mean residuals
    Ordinary = 1,             // single constraint: sum w_Z + sum w_U = 1
    TraditionalOrdinary = 2,  // two constraints: sum w_Z = 1, sum w_U = 0
};

enum class CokrigingKind : std::uint8_t {
    Point = 0,  // point cokriging RHS c_Z0 / c_U0
    Block = 1,  // 3x3 Gauss-Legendre block-averaged RHS
};

enum class CokrigingSolverMode : std::uint8_t {
    Fast = 0,    // values only
    StdDev = 1,  // values + cokriging variance / standard deviation
};

[[nodiscard]] constexpr std::string_view cokriging_type_name(CokrigingType t) noexcept {
    switch (t) {
        case CokrigingType::Simple:              return "Simple";
        case CokrigingType::Ordinary:            return "Ordinary";
        case CokrigingType::TraditionalOrdinary: return "TraditionalOrdinary";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::string_view cokriging_kind_name(CokrigingKind k) noexcept {
    switch (k) {
        case CokrigingKind::Point: return "Point";
        case CokrigingKind::Block: return "Block";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::string_view
cokriging_solver_mode_name(CokrigingSolverMode m) noexcept {
    switch (m) {
        case CokrigingSolverMode::Fast:   return "Fast";
        case CokrigingSolverMode::StdDev: return "StdDev";
    }
    return "Unknown";
}

// Number of Lagrange constraints: 0 (Simple), 1 (Ordinary), 2 (Traditional).
[[nodiscard]] constexpr std::size_t cokriging_constraint_count(CokrigingType t) noexcept {
    switch (t) {
        case CokrigingType::Simple:              return 0;
        case CokrigingType::Ordinary:            return 1;
        case CokrigingType::TraditionalOrdinary: return 2;
    }
    return 0;
}

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
struct CokrigingConfig {
    VariogramModel model_zz{};                        // primary auto-variogram
    VariogramModel model_uu{};                        // secondary auto-variogram
    VariogramModel model_zu{};                        // cross-variogram gamma_ZU(dp); scale may be negative
    CokrigingType type{CokrigingType::Ordinary};
    CokrigingKind kind{CokrigingKind::Point};
    CokrigingSolverMode solver_mode{CokrigingSolverMode::Fast};
    double block_dx{0.0};                             // block size in X (> 0 for Block)
    double block_dy{0.0};                             // block size in Y (> 0 for Block)
    std::size_t max_neighbors{0};                     // 0 == all; per variable
    double duplicate_tolerance{1e-12};                // >= 0; nearer samples merged (first wins)
    // Local search ellipse, anisotropy, angular sectors and fault/breakline constraints:
    double search_radius{0.0};                        // > 0: semi-major search radius; 0 == unlimited
    double radius_minor{0.0};                         // > 0: semi-minor search radius; 0 => search_radius / anisotropy.ratio
    Anisotropy anisotropy{};                          // search ellipse anisotropy (ratio >= 1, angle CCW deg)
    int sectors{1};                                   // 1..32 angular sectors
    std::size_t max_per_sector{0};                    // 0 == unlimited per sector
    std::vector<ConstraintLine> constraints{};        // faults block sightlines; breaklines supersede primary Z
    double breakline_tolerance{0.0};                  // >= 0
    bool apply_breakline_supersede{true};
    // Scale guard (as KrigingConfig): max_neighbors == 0 with nz + nu above
    // global_max_samples switches to a local search of auto_local_neighbors per
    // variable unless allow_large_global is set.
    std::size_t global_max_samples{10000};
    std::size_t auto_local_neighbors{64};
    bool allow_large_global{false};
    // Singular LOCAL systems are retried once with singular_jitter * max|C|
    // (per auto-covariance block) added to the covariance diagonal, then
    // written as NoData (counted in KrigingGridStats). A singular global
    // system stays a hard error.
    double singular_jitter{1e-8};
};

// Validates the three variogram models (ZZ, UU, ZU), block sizes (finite, >= 0;
// Block requires > 0 here — the grid entry points fill zeros from the spacing),
// duplicate tolerance (finite, >= 0) and the sill matrix positivity:
// C_ZZ(0) > 0, C_UU(0) > 0 and C_ZU(0)^2 <= C_ZZ(0) * C_UU(0) (Cauchy-Schwarz
// on the 2x2 sill matrix; tolerance 1e-12 relative).
[[nodiscard]] Result<void> validate_cokriging_config(const CokrigingConfig& cfg);

// -----------------------------------------------------------------------------
//  Covariance helpers
// -----------------------------------------------------------------------------
// Auto-covariance C(dp) = C(0) - gamma(dp), C(0) = model.covariance_c0()
// (data-to-data; the solver additionally drops nugget_error at zero lag on
// the right-hand side, see the header comment).
[[nodiscard]] double cokriging_covariance(const VariogramModel& model, double dx,
                                          double dy) noexcept;

// Cross-covariance C_ZU(dp) = sill_ZU - gamma_ZU(dp) with
// sill_ZU = cfg.model_zu.covariance_c0(). Symmetric in (dx, dy).
[[nodiscard]] double cokriging_cross_covariance(const CokrigingConfig& cfg, double dx,
                                                double dy) noexcept;

// -----------------------------------------------------------------------------
//  Result of a single cokriging solve
// -----------------------------------------------------------------------------
struct CokrigingEstimate {
    double value{gs::core::kNoDataValue};   // kNoDataValue when valid == false
    double variance{0.0};                   // 0 in Fast mode
    double stddev{0.0};                     // sqrt(variance), 0 in Fast mode
    bool valid{false};                      // false -> NoData node
    std::vector<double> weights_primary;    // w_Z, one per active primary sample
    std::vector<double> weights_secondary;  // w_U, one per active secondary sample
    std::vector<double> lagrange;           // constraint multipliers (0, 1 or 2)

    [[nodiscard]] double sum_primary() const noexcept;
    [[nodiscard]] double sum_secondary() const noexcept;
    [[nodiscard]] double weight_sum() const noexcept { return sum_primary() + sum_secondary(); }
};

// -----------------------------------------------------------------------------
//  Solver
// -----------------------------------------------------------------------------
class CokrigingSolver {
public:
    CokrigingSolver() = default;
    ~CokrigingSolver();
    CokrigingSolver(const CokrigingSolver&);
    CokrigingSolver& operator=(const CokrigingSolver&);
    CokrigingSolver(CokrigingSolver&&) noexcept;
    CokrigingSolver& operator=(CokrigingSolver&&) noexcept;

    // Prepares the solver: validates the config, filters non-finite samples,
    // merges duplicates within cfg.duplicate_tolerance (first occurrence kept)
    // per variable, computes the Simple-cokriging means, assembles and
    // factorises the augmented cokriging matrix.
    // Errors: InvalidArgument (bad config / no valid sample / too few samples),
    //         SingularMatrix (rank-deficient augmented matrix).
    [[nodiscard]] static Result<CokrigingSolver>
    create(std::span<const PipelinePoint> primary,
           std::span<const PipelinePoint> secondary,
           const CokrigingConfig& cfg = {});
    // As above; the global factorisation polls `job` for cancellation.
    [[nodiscard]] static Result<CokrigingSolver>
    create(std::span<const PipelinePoint> primary,
           std::span<const PipelinePoint> secondary,
           const CokrigingConfig& cfg, JobContext* job);

    [[nodiscard]] bool auto_local() const noexcept;

    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] std::size_t primary_count() const noexcept;
    [[nodiscard]] std::size_t secondary_count() const noexcept;
    [[nodiscard]] std::size_t constraint_count() const noexcept;
    [[nodiscard]] const CokrigingConfig& config() const noexcept;

    // Solves the cokriging system for one node. Non-finite queries yield
    // valid == false (NoData).
    [[nodiscard]] Result<CokrigingEstimate> evaluate(Point2D query) const;

    // Value-only batch evaluation; NoData for invalid queries. Cancellation is
    // checked every 256 queries; progress stage "cokriging".
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;

    // Rasterises the cokriging estimate on `geom` (row 0 = ymin, col 0 = xmin).
    // In Block mode a zero block_dx / block_dy is filled from geom.dx()/dy().
    [[nodiscard]] Result<Grid2D> evaluate_grid(const GridGeometry& geom,
                                               JobContext* job = nullptr) const;
    // As above, also reporting the scale-guard / fallback diagnostics in
    // `stats` (may be nullptr); kriging_stats_warnings(stats, "cokriging")
    // turns them into messages.
    [[nodiscard]] Result<Grid2D> evaluate_grid(const GridGeometry& geom, JobContext* job,
                                               KrigingGridStats* stats) const;

    // Rasterises the cokriging standard deviation on `geom` (StdDev solver).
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
[[nodiscard]] Result<CokrigingEstimate>
solve_cokriging_node(std::span<const PipelinePoint> primary,
                     std::span<const PipelinePoint> secondary,
                     Point2D query,
                     const CokrigingConfig& cfg = {});

// Cokriging value grid.
[[nodiscard]] Result<Grid2D> grid_cokriging(std::span<const PipelinePoint> primary,
                                            std::span<const PipelinePoint> secondary,
                                            const GridGeometry& geom,
                                            const CokrigingConfig& cfg,
                                            JobContext* job = nullptr);
[[nodiscard]] Result<Grid2D> grid_cokriging(std::span<const PipelinePoint> primary,
                                            std::span<const PipelinePoint> secondary,
                                            const GridGeometry& geom,
                                            const CokrigingConfig& cfg,
                                            JobContext& job);
[[nodiscard]] Result<Grid2D> grid_cokriging(std::span<const PipelinePoint> primary,
                                            std::span<const PipelinePoint> secondary,
                                            const GridGeometry& geom,
                                            const CokrigingConfig& cfg,
                                            JobContext* job, KrigingGridStats* stats);

// Cokriging standard deviation grid (StdDev solver).
[[nodiscard]] Result<Grid2D> grid_cokriging_stddev(std::span<const PipelinePoint> primary,
                                                   std::span<const PipelinePoint> secondary,
                                                   const GridGeometry& geom,
                                                   const CokrigingConfig& cfg,
                                                   JobContext* job = nullptr);
[[nodiscard]] Result<Grid2D> grid_cokriging_stddev(std::span<const PipelinePoint> primary,
                                                   std::span<const PipelinePoint> secondary,
                                                   const GridGeometry& geom,
                                                   const CokrigingConfig& cfg,
                                                   JobContext& job);
[[nodiscard]] Result<Grid2D> grid_cokriging_stddev(std::span<const PipelinePoint> primary,
                                                   std::span<const PipelinePoint> secondary,
                                                   const GridGeometry& geom,
                                                   const CokrigingConfig& cfg,
                                                   JobContext* job, KrigingGridStats* stats);

}  // namespace gs::gridding
