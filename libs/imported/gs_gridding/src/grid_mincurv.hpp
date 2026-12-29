#pragma once
// =============================================================================
//  gs/gridding/src/grid_mincurv.hpp — Minimum Curvature gridding (Task T-041)
//
//  Smith & Wessel (1990) / Briggs (1974) minimum-curvature interpolation:
//    1. Fit global OLS plane P(x,y) = a*x + b*y + c; residuals r_i = z_i - P.
//    2. Solve the tensioned biharmonic PDE (Doc 03 §3.3)
//           (1 - T_i) * laplacian^4 u - T_i * laplacian^2 u = 0
//       on the grid with natural free-edge boundary conditions
//           (1 - T_b) d2u/dn2 + T_b du/dn = 0, d(laplacian^2 u)/dn = 0,
//       and corner regularization when T_i = 1, T_b = 0.
//    3. 13-point finite-difference stencil in index space with anisotropic
//       spacing (dx, dy), 9-color chessboard SOR ((row%3)*3 + (col%3)) where
//       all cells of one colour are updated independently (lock-free parallel
//       sweeps; bit-identical for 1..N threads), optional multi-lattice
//       coarse-to-fine initialisation.
//    4. Add the plane back: Z = P + u.
//
//  Faults split the stencil coupling across fault traces (no flux across the
//  barrier, so a discontinuity can form); Z-bearing breaklines are densified
//  into control points that supersede nearby samples.
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include "pipeline_core.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace gs::gridding {

// 9-color chessboard color of grid node (row, col): (row % 3) * 3 + (col % 3).
// Nodes of the same colour are never within the 13-point stencil reach
// (|drow| <= 2 and |dcol| <= 2), hence independent during a colour sweep.
[[nodiscard]] inline int mincurv_color(uint64_t row, uint64_t col) noexcept {
    return static_cast<int>((row % 3u) * 3u + (col % 3u));
}

// Low-level PDE solver parameters.
struct MinCurvatureSolverConfig {
    double internal_tension{0.0};   // T_i in [0, 1]
    double boundary_tension{0.0};   // T_b in [0, 1]
    double omega{1.5};              // SOR relaxation, strictly in (0, 2)
    double tolerance{1e-5};         // stop when max |u^(t+1) - u^(t)| <= tolerance
    int max_iterations{5000};       // sweeps per lattice level
    bool multi_lattice{true};       // coarse-to-fine initialisation (k = 2^m .. 1)
    uint32_t threads{0};            // 0 = auto (hardware), 1 = sequential
    // Opt-in: when true the stopping threshold is
    //     tolerance * (z-range of the fixed values)
    // instead of the absolute `tolerance`, i.e. `tolerance` is a fraction of
    // the data range: looser for large-valued data, tighter for small-valued
    // data (range 0 falls back to the largest |value|, then to 1; never below
    // 64 ulp of the largest |value|). Default false keeps the historical
    // absolute behaviour pinned by the golden tests.
    bool relative_tolerance{false};
    // GW-ADAPT (Gridding Studio dc72a24, findings V-F5):
    // Opt-in Surfer-compatible edge rule: the first ghost node outside an edge
    // node that is FIXED (holds data) stays 0 (on the trend plane in residual
    // space) instead of the Smith-Wessel extrapolation 2 u0 - u1 (with tension
    // 2 (1 - tb) u0 + (2 tb - 1) u1). Free edge nodes keep that rule. This is
    // what Surfer 30's converged grids show (surfer-compare mc_reference.py).
    bool fixed_edge_ghost_on_plane{false};
};

struct MinCurvatureSolveStats {
    int iterations{0};              // total SOR sweeps across lattice levels
    double final_delta{0.0};        // max |change| of the last sweep on the finest grid
    bool converged{false};          // final_delta <= effective tolerance on the finest grid
    double effective_tolerance{0.0}; // threshold actually used (see relative_tolerance)
};

// Solves the tensioned biharmonic PDE on `u` (row-major, rows*cols) for the
// residual field. Nodes with fixed_mask[i] != 0 are held at fixed_values[i]
// (when fixed_values is empty the current u[i] is used as the Dirichlet value).
// `faults` (is_fault == true constraint lines) split the stencil coupling:
// every stencil link crossing a fault trace is removed and folded into the
// diagonal, so flux cannot cross the barrier and a step may form there.
// Returns InvalidArgument for invalid geometry / config, Cancelled on cancel.
[[nodiscard]] Result<MinCurvatureSolveStats> solve_mincurvature_pde(
    const gs::core::GridGeometry& geom,
    std::vector<double>& u,
    std::span<const uint8_t> fixed_mask,
    std::span<const double> fixed_values,
    const MinCurvatureSolverConfig& cfg,
    gs::core::JobContext& job,
    std::span<const ConstraintLine> faults = {});

// Discrete mixed-tension operator at node (row, col):
//     (1 - T_i) * laplacian^4 u - T_i * laplacian^2 u
// using the 13-point biharmonic + 5-point Laplacian stencils (anisotropic
// spacing supported). Boundary nodes use the reflected ghost extension
// implied by `boundary_tension`. Returns NaN for invalid input.
[[nodiscard]] double mincurv_operator(const gs::core::GridGeometry& geom,
                                      std::span<const double> u,
                                      uint64_t row,
                                      uint64_t col,
                                      double internal_tension,
                                      double boundary_tension = 0.0) noexcept;

// GW-ADAPT: data outside the grid (docs/validation/findings.md V-F5).
//   Ignore     : samples more than half a cell outside the grid are dropped
//                (Gridding Studio, default)
//   ExtendGrid : the lattice is extended with the same spacing until every
//                sample maps to a node, solved there and cropped back to the
//                requested grid (Surfer-compatible: Surfer's surface is shaped
//                by data outside the grid limits too)
enum class MinCurvatureOutsideData : uint8_t { Ignore = 0, ExtendGrid = 1 };

// GW-ADAPT: largest extended lattice (nodes) ExtendGrid builds before refusing.
inline constexpr uint64_t kMinCurvatureMaxExtendedNodes = 64ull * 1024ull * 1024ull;

// High-level gridding request.
struct MinCurvatureConfig {
    gs::core::GridGeometry geom;
    double internal_tension{0.0};   // [0, 1]
    double boundary_tension{0.0};   // [0, 1]
    double omega{1.5};              // (0, 2)
    double tolerance{1e-5};
    int max_iterations{5000};
    bool multi_lattice{true};
    uint32_t threads{0};            // 0 = auto, 1 = sequential
    bool relative_tolerance{false}; // opt-in: threshold = tolerance * (residual z-range),
                                    // see MinCurvatureSolverConfig::relative_tolerance
    // GW-ADAPT (Gridding Studio dc72a24, findings V-F5): independent of
    // outside_data; with ExtendGrid the edge rule applies at the extended lattice's edge.
    // Opt-in Surfer-compatible formulation (validated against Surfer 30.1
    // converged grids):
    //   * a datum's residual is z - P(x, y) at its own location (default:
    //     z - P(node), P = the trend plane fitted to all data); data still
    //     attach to the nearest node within half a cell and are averaged;
    //   * the ghost outside a fixed edge node stays on the plane
    //     (MinCurvatureSolverConfig::fixed_edge_ghost_on_plane).
    bool surfer_compatible{false};

    // Faults (is_fault == true) block stencil coupling, breaklines
    // (is_fault == false with z) are densified into control points.
    std::vector<ConstraintLine> constraints;
    // When > 0, samples within this distance of a Z-bearing breakline have
    // their Z superseded by the breakline Z.
    double breakline_tolerance{0.0};
    // GW-ADAPT: see MinCurvatureOutsideData (default: Gridding Studio's behaviour).
    MinCurvatureOutsideData outside_data{MinCurvatureOutsideData::Ignore};
};

struct MinCurvatureResult {
    gs::core::Grid2D grid;
    double plane_a{0.0};
    double plane_b{0.0};
    double plane_c{0.0};
    int iterations{0};
    double final_delta{0.0};
    bool converged{false};              // check this: max_iterations may stop the sweep first
    double effective_tolerance{0.0};    // convergence threshold actually used
    uint64_t constrained_nodes{0};      // nodes fixed to sample residuals
    uint64_t extended_rows{0};          // GW-ADAPT: lattice actually solved (ExtendGrid:
    uint64_t extended_cols{0};          //   larger than the requested grid; else equal)
    size_t breakline_points_added{0};   // densified breakline control points
};

// Minimum curvature gridding of scattered (x, y, z) samples onto cfg.geom.
// Returns AllNoDataGrid when no finite sample exists, InvalidArgument for an
// invalid geometry/config, Cancelled when the job is cancelled.
[[nodiscard]] Result<MinCurvatureResult> grid_minimum_curvature(
    std::span<const PipelinePoint> points,
    const MinCurvatureConfig& cfg,
    gs::core::JobContext& job);

} // namespace gs::gridding
