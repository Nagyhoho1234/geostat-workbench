// =============================================================================
//  gs/gridding/src/grid_mincurv.cpp — Minimum Curvature gridding (Task T-041)
//
//  Smith & Wessel (1990) / Briggs (1974) tensioned biharmonic PDE:
//      (1 - T_i) * laplacian^4 u - T_i * laplacian^2 u = 0
//  discretised with the 13-point biharmonic stencil and the 5-point Laplacian
//  on anisotropic spacing (dx, dy).
//
//  Free-edge boundary closure (Smith & Wessel 1990 / Briggs 1974):
//    * First ghost node outside a boundary enforces
//          (1 - T_b) * (u_{-1} - 2 u_0 + u_1) + T_b * (u_{-1} - u_1) = 0
//      =>  u_{-1} = 2*(1 - T_b)*u_0 + (2*T_b - 1)*u_1.
//      (T_b = 0 => zero normal curvature d2u/dn2 = 0;
//       T_b = 1 => zero normal slope     du/dn   = 0.)
//    * Exterior Laplacian in the biharmonic operator enforces zero normal
//      shear d(lap u)/dn = 0  =>  L_{-1,j} = L_{1,j} (and symmetrically).
//    * In the degenerate pure-Laplace zero-boundary-tension corner case
//      (T_i = 1, T_b = 0), where both d2u/dx2 = 0 and d2u/dy2 = 0, the corner
//      uses the spacing-weighted average of its two edge neighbours so its
//      diagonal stays strictly positive and preserves the maximum principle.
//
//  Iteration uses 9-colour chessboard SOR ((row % 3) * 3 + (col % 3)):
//  every off-diagonal link (including boundary closures) stays within
//  |drow| <= 2 and |dcol| <= 2, so nodes of the same colour are strictly
//  independent and parallel colour sweeps are lock-free and bit-identical
//  for 1..N threads.
// =============================================================================

#include "grid_mincurv.hpp"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>  // GW-ADAPT: std::to_string in the ExtendGrid size error
#include <thread>
#include <utility>
#include <vector>
#include <span>

namespace gs::gridding {

namespace {

// -----------------------------------------------------------------------------
//  Small fixed-capacity accumulator for one stencil row (<= 25 entries)
// -----------------------------------------------------------------------------

struct RowEntry {
    size_t idx{0};
    double w{0.0};
};

struct RowAccumulator {
    RowEntry entries[32]{};
    size_t count{0};

    void clear() noexcept { count = 0; }

    void add(size_t idx, double w) noexcept {
        if (w == 0.0) return;
        for (size_t e = 0; e < count; ++e) {
            if (entries[e].idx == idx) {
                entries[e].w += w;
                return;
            }
        }
        if (count < 32) {
            entries[count++] = RowEntry{idx, w};
        }
    }
};

// Accumulates the 1D second-difference (scaled by scale * h_inv2) along one
// axis into `acc` using the Smith-Wessel first-ring ghost elimination:
//     u_{-1} = 2*(1 - tb)*u_0 + (2*tb - 1)*u_1
// GW-ADAPT: Surfer formulation ported from Gridding Studio dc72a24 (findings V-F5).
// When `fixed` is given (Surfer-compatible mode) and the edge node u_0 is a
// fixed (data) node, its ghost stays 0 in residual space (on the trend plane)
// instead, i.e. contributes nothing.
inline void add_axis_d2(uint64_t i, uint64_t j, uint64_t nr, uint64_t nc, bool along_row,
                        double coeff, double tb, RowAccumulator& acc,
                        const uint8_t* fixed = nullptr) noexcept {
    const uint64_t n = along_row ? nr : nc;
    const uint64_t c = along_row ? i : j;
    auto node_idx = [i, j, nc, along_row](uint64_t cc) noexcept -> size_t {
        return along_row ? static_cast<size_t>(cc * nc + j)
                         : static_cast<size_t>(i * nc + cc);
    };

    // Centre weight: -2
    acc.add(node_idx(c), -2.0 * coeff);

    // Minus neighbour (c - 1)
    if (c > 0) {
        acc.add(node_idx(c - 1), coeff);
    } else if (fixed != nullptr && fixed[node_idx(0)] != 0) {
        // Surfer: ghost of a fixed edge node stays on the plane (0).
    } else {
        acc.add(node_idx(0), coeff * 2.0 * (1.0 - tb));
        acc.add(node_idx(1), coeff * (2.0 * tb - 1.0));
    }

    // Plus neighbour (c + 1)
    if (c + 1 < n) {
        acc.add(node_idx(c + 1), coeff);
    } else if (fixed != nullptr && fixed[node_idx(n - 1)] != 0) {
        // Surfer: ghost of a fixed edge node stays on the plane (0).
    } else {
        acc.add(node_idx(n - 1), coeff * 2.0 * (1.0 - tb));
        acc.add(node_idx(n - 2), coeff * (2.0 * tb - 1.0));
    }
}

// Accumulates the discrete 5-point anisotropic Laplacian L(i, j) scaled by
// `scale` into `acc`. Assumes nr >= 3 && nc >= 3.
inline void add_laplacian(uint64_t i, uint64_t j, uint64_t nr, uint64_t nc,
                          double px, double py, double tb, double scale,
                          RowAccumulator& acc, const uint8_t* fixed = nullptr) noexcept {
    if (scale == 0.0) return;
    add_axis_d2(i, j, nr, nc, true, scale * py, tb, acc, fixed);
    add_axis_d2(i, j, nr, nc, false, scale * px, tb, acc, fixed);
}

// Assembles the full mixed tensioned biharmonic operator row at node (i, j):
//     (1 - ti) * laplacian^2(u) - ti * laplacian(u)
// with natural free-edge closure (dL/dn = 0 => L_{-1} = L_1).
// Assumes nr >= 3 && nc >= 3 && dx > 0 && dy > 0.
// `fixed` (optional, Surfer-compatible mode): fixed-node mask of the level,
// see add_axis_d2.
inline void assemble_node_row(uint64_t i, uint64_t j, uint64_t nr, uint64_t nc,
                              double px, double py, double ti, double tb,
                              RowAccumulator& acc, const uint8_t* fixed = nullptr) noexcept {
    acc.clear();

    const double w_lap = -ti;
    const double w_bih = 1.0 - ti;

    // -ti * L(i, j)
    if (w_lap != 0.0) {
        add_laplacian(i, j, nr, nc, px, py, tb, w_lap, acc, fixed);
    }

    // (1 - ti) * (d_yy L + d_xx L) with L_{-1} = L_1 at free edges.
    if (w_bih != 0.0) {
        const double cy = w_bih * py;
        const double cx = w_bih * px;

        // Centre term: -2*(px + py) * L(i, j)
        add_laplacian(i, j, nr, nc, px, py, tb, -2.0 * (cx + cy), acc, fixed);

        // Y neighbours
        if (i == 0) {
            add_laplacian(1, j, nr, nc, px, py, tb, 2.0 * cy, acc, fixed);
        } else if (i == nr - 1) {
            add_laplacian(nr - 2, j, nr, nc, px, py, tb, 2.0 * cy, acc, fixed);
        } else {
            add_laplacian(i - 1, j, nr, nc, px, py, tb, cy, acc, fixed);
            add_laplacian(i + 1, j, nr, nc, px, py, tb, cy, acc, fixed);
        }

        // X neighbours
        if (j == 0) {
            add_laplacian(i, 1, nr, nc, px, py, tb, 2.0 * cx, acc, fixed);
        } else if (j == nc - 1) {
            add_laplacian(i, nc - 2, nr, nc, px, py, tb, 2.0 * cx, acc, fixed);
        } else {
            add_laplacian(i, j - 1, nr, nc, px, py, tb, cx, acc, fixed);
            add_laplacian(i, j + 1, nr, nc, px, py, tb, cx, acc, fixed);
        }
    }

    // Pure-Laplace + zero-boundary-tension corner regularization:
    // both d2u/dx2 and d2u/dy2 vanish at the 4 corners, leaving an empty row.
    // Use the positive-diagonal spacing-weighted average of the two adjacent
    // edge neighbours (same sign convention as -laplacian).
    const bool is_corner = (i == 0 || i == nr - 1) && (j == 0 || j == nc - 1);
    if (is_corner && ti == 1.0 && tb == 0.0) {
        acc.clear();
        const uint64_t ni = (i == 0) ? 1 : nr - 2;
        const uint64_t nj = (j == 0) ? 1 : nc - 2;
        const size_t self = static_cast<size_t>(i * nc + j);
        acc.add(self, px + py);
        acc.add(static_cast<size_t>(ni * nc + j), -py);
        acc.add(static_cast<size_t>(i * nc + nj), -px);
    }
}

// -----------------------------------------------------------------------------
//  CSR row assembly for one lattice level (64-bit safe indices)
// -----------------------------------------------------------------------------

struct LevelRows {
    uint64_t rows{0};
    uint64_t cols{0};
    double dx{0.0};
    double dy{0.0};
    // CSR over off-diagonal terms only.
    std::vector<size_t> row_begin;   // size = rows*cols + 1
    std::vector<size_t> col;         // neighbour node index
    std::vector<double> val;         // neighbour coefficient
    std::vector<double> diag;        // own coefficient (blocked links folded in)
};

// Geometry of a lattice level: same extent as the base geometry, reduced node
// counts.
inline gs::core::GridGeometry level_geometry(const gs::core::GridGeometry& base,
                                             uint64_t r, uint64_t c) noexcept {
    gs::core::GridGeometry g = base;
    g.rows = r;
    g.cols = c;
    return g;
}

// Builds the stencil rows for a level. A link whose centre-to-centre segment
// crosses a fault trace is folded into the diagonal (no flux across the barrier,
// row sum preserved).
LevelRows build_level_rows(const gs::core::GridGeometry& geom,
                           double ti,
                           double tb,
                           const std::vector<ConstraintLine>& faults,
                           const gs::core::JobContext* job = nullptr,
                           const uint8_t* fixed = nullptr) {
    LevelRows L;
    const uint64_t nr = geom.rows;
    const uint64_t nc = geom.cols;
    L.rows = nr;
    L.cols = nc;
    L.dx = geom.dx();
    L.dy = geom.dy();
    const double dx = L.dx > 0.0 ? L.dx : 1.0;
    const double dy = L.dy > 0.0 ? L.dy : 1.0;
    const double px = 1.0 / (dx * dx);
    const double py = 1.0 / (dy * dy);
    const size_t n = static_cast<size_t>(nr) * static_cast<size_t>(nc);
    const bool has_faults = !faults.empty();

    L.row_begin.resize(n + 1);
    L.diag.assign(n, 0.0);
    L.col.reserve(n * 12);
    L.val.reserve(n * 12);

    RowAccumulator acc;
    for (uint64_t i = 0; i < nr; ++i) {
        if (job != nullptr && (i & 15u) == 0u && job->is_cancelled()) {
            return L;
        }
        const double yi = geom.y_at(i);
        for (uint64_t j = 0; j < nc; ++j) {
            const size_t k = static_cast<size_t>(i) * static_cast<size_t>(nc) +
                             static_cast<size_t>(j);
            L.row_begin[k] = L.col.size();

            assemble_node_row(i, j, nr, nc, px, py, ti, tb, acc, fixed);

            const size_t self = k;
            double d = 0.0;
            if (has_faults) {
                const gs::core::Point2D p0{geom.x_at(j), yi};
                for (size_t e = 0; e < acc.count; ++e) {
                    const size_t nb = acc.entries[e].idx;
                    const double w = acc.entries[e].w;
                    if (w == 0.0) continue;
                    if (nb == self) {
                        d += w;
                        continue;
                    }
                    const uint64_t nbi = static_cast<uint64_t>(nb) / nc;
                    const uint64_t nbj = static_cast<uint64_t>(nb) % nc;
                    const gs::core::Point2D p1{geom.x_at(nbj), geom.y_at(nbi)};
                    if (crossed_by_fault(p0, p1, faults)) {
                        d += w;
                    } else {
                        L.col.push_back(nb);
                        L.val.push_back(w);
                    }
                }
            } else {
                for (size_t e = 0; e < acc.count; ++e) {
                    const size_t nb = acc.entries[e].idx;
                    const double w = acc.entries[e].w;
                    if (w == 0.0) continue;
                    if (nb == self) {
                        d += w;
                    } else {
                        L.col.push_back(nb);
                        L.val.push_back(w);
                    }
                }
            }
            L.diag[k] = d;
        }
    }
    L.row_begin[n] = L.col.size();
    return L;
}

// -----------------------------------------------------------------------------
//  Prolongation between lattice levels (bilinear in index space)
// -----------------------------------------------------------------------------

std::vector<double> prolongate(const std::vector<double>& coarse,
                               uint64_t cr, uint64_t cc, uint64_t fr, uint64_t fc) {
    const size_t sfr = static_cast<size_t>(fr);
    const size_t sfc = static_cast<size_t>(fc);
    const size_t scc = static_cast<size_t>(cc);
    std::vector<double> fine(sfr * sfc, 0.0);
    if (cr == 0 || cc == 0) return fine;
    if (cr == 1 || cc == 1) {
        std::fill(fine.begin(), fine.end(), coarse.empty() ? 0.0 : coarse[0]);
        return fine;
    }
    std::vector<double> ti(sfr);
    std::vector<double> tj(sfc);
    const double sr = static_cast<double>(cr - 1) / static_cast<double>(std::max<uint64_t>(1, fr - 1));
    const double sc = static_cast<double>(cc - 1) / static_cast<double>(std::max<uint64_t>(1, fc - 1));
    for (size_t i = 0; i < sfr; ++i) ti[i] = static_cast<double>(i) * sr;
    for (size_t j = 0; j < sfc; ++j) tj[j] = static_cast<double>(j) * sc;
    for (size_t i = 0; i < sfr; ++i) {
        const double t = ti[i];
        int64_t i0 = static_cast<int64_t>(std::floor(t));
        double f = t - static_cast<double>(i0);
        if (i0 < 0) { i0 = 0; f = 0.0; }
        if (static_cast<uint64_t>(i0) >= cr - 1) { i0 = static_cast<int64_t>(cr - 2); f = 1.0; }
        const size_t si0 = static_cast<size_t>(i0);
        const size_t si1 = si0 + 1;
        for (size_t j = 0; j < sfc; ++j) {
            const double s = tj[j];
            int64_t j0 = static_cast<int64_t>(std::floor(s));
            double g = s - static_cast<double>(j0);
            if (j0 < 0) { j0 = 0; g = 0.0; }
            if (static_cast<uint64_t>(j0) >= cc - 1) { j0 = static_cast<int64_t>(cc - 2); g = 1.0; }
            const size_t sj0 = static_cast<size_t>(j0);
            const size_t sj1 = sj0 + 1;
            const double v00 = coarse[si0 * scc + sj0];
            const double v01 = coarse[si0 * scc + sj1];
            const double v10 = coarse[si1 * scc + sj0];
            const double v11 = coarse[si1 * scc + sj1];
            const double top = v00 + g * (v01 - v00);
            const double bot = v10 + g * (v11 - v10);
            fine[i * sfc + j] = top + f * (bot - top);
        }
    }
    return fine;
}

// -----------------------------------------------------------------------------
//  9-colour SOR sweep engine (persistent thread pool, bit-identical)
// -----------------------------------------------------------------------------

struct ColorLists {
    std::vector<size_t> nodes[9];  // free nodes per colour (64-bit safe)
};

ColorLists make_color_lists(uint64_t nr, uint64_t nc, const std::vector<uint8_t>& fixed_mask) {
    ColorLists cl;
    for (uint64_t i = 0; i < nr; ++i) {
        const size_t row_off = static_cast<size_t>(i) * static_cast<size_t>(nc);
        for (uint64_t j = 0; j < nc; ++j) {
            const size_t k = row_off + static_cast<size_t>(j);
            if (!fixed_mask.empty() && fixed_mask[k] != 0) continue;
            cl.nodes[mincurv_color(i, j)].push_back(k);
        }
    }
    return cl;
}

struct LevelSolveOutcome {
    int iterations{0};
    double final_delta{0.0};
    bool converged{false};
    bool cancelled{false};
    bool diverged{false};
};

inline double update_node(size_t k,
                          const size_t* rb,
                          const size_t* col,
                          const double* val,
                          const double* diag,
                          std::vector<double>& u,
                          double omega) noexcept {
    const double d = diag[k];
    if (d == 0.0) return 0.0;
    const size_t b = rb[k];
    const size_t e = rb[k + 1];
    double s = 0.0;
    for (size_t q = b; q < e; ++q) {
        s += val[q] * u[col[q]];
    }
    const double target = -s / d;
    const double old = u[k];
    const double nu = old + omega * (target - old);
    u[k] = nu;
    const double change = std::abs(nu - old);
    if (!std::isfinite(nu) || !std::isfinite(change)) {
        return std::numeric_limits<double>::infinity();
    }
    return change;
}

LevelSolveOutcome solve_level_sequential(const LevelRows& L,
                                         const ColorLists& cl,
                                         std::vector<double>& u,
                                         double omega,
                                         double tol,
                                         int max_iters,
                                         gs::core::JobContext& job) {
    LevelSolveOutcome out;
    const size_t* col = L.col.data();
    const double* val = L.val.data();
    const size_t* rb = L.row_begin.data();
    const double* diag = L.diag.data();

    for (int it = 1; it <= max_iters; ++it) {
        if (job.is_cancelled()) {
            out.cancelled = true;
            return out;
        }
        double delta = 0.0;
        for (int color = 0; color < 9; ++color) {
            for (size_t k : cl.nodes[color]) {
                const double ch = update_node(k, rb, col, val, diag, u, omega);
                if (ch > delta) delta = ch;
            }
        }
        out.iterations = it;
        out.final_delta = delta;
        if (!std::isfinite(delta)) {
            out.diverged = true;
            return out;
        }
        if (delta <= tol) {
            out.converged = true;
            return out;
        }
    }
    return out;
}

// Persistent thread pool per level: spawns T threads once, synchronises after
// every colour sweep and checks convergence/cancellation in the sweep barrier
// completion function. Because each node reads only strictly different colours
// and sums in fixed CSR order, output is bit-for-bit identical for 1..N threads.
LevelSolveOutcome solve_level_parallel(const LevelRows& L,
                                       const ColorLists& cl,
                                       std::vector<double>& u,
                                       double omega,
                                       double tol,
                                       int max_iters,
                                       uint32_t threads,
                                       gs::core::JobContext& job) {
    if (threads <= 1) {
        return solve_level_sequential(L, cl, u, omega, tol, max_iters, job);
    }

    const uint32_t T = threads;
    const size_t* col = L.col.data();
    const double* val = L.val.data();
    const size_t* rb = L.row_begin.data();
    const double* diag = L.diag.data();

    std::vector<double> thread_delta(T, 0.0);
    LevelSolveOutcome out;
    int iter = 0;
    bool stop = false;

    std::barrier<> color_sync(static_cast<std::ptrdiff_t>(T));
    auto on_sweep_done = [&]() noexcept {
        double delta = 0.0;
        for (uint32_t q = 0; q < T; ++q) {
            const double v = thread_delta[q];
            if (v > delta) delta = v;
            thread_delta[q] = 0.0;
        }
        ++iter;
        out.iterations = iter;
        out.final_delta = delta;
        if (!std::isfinite(delta)) {
            out.diverged = true;
            stop = true;
        } else if (delta <= tol) {
            out.converged = true;
            stop = true;
        } else if (iter >= max_iters) {
            stop = true;
        } else if (job.is_cancelled()) {
            out.cancelled = true;
            stop = true;
        }
    };
    std::barrier<decltype(on_sweep_done)> sweep_sync(static_cast<std::ptrdiff_t>(T), on_sweep_done);

    if (job.is_cancelled()) {
        out.cancelled = true;
        return out;
    }

    std::vector<std::thread> pool;
    pool.reserve(T);
    for (uint32_t t = 0; t < T; ++t) {
        pool.emplace_back([&, t]() {
            while (true) {
                double local_delta = 0.0;
                for (int color = 0; color < 9; ++color) {
                    const auto& list = cl.nodes[color];
                    const size_t total = list.size();
                    const size_t begin = (total * t) / T;
                    const size_t end = (total * (t + 1)) / T;
                    for (size_t idx = begin; idx < end; ++idx) {
                        const double ch = update_node(list[idx], rb, col, val, diag, u, omega);
                        if (ch > local_delta) local_delta = ch;
                    }
                    color_sync.arrive_and_wait();
                }
                thread_delta[t] = local_delta;
                sweep_sync.arrive_and_wait();
                if (stop) break;
            }
        });
    }
    for (auto& th : pool) th.join();
    return out;
}

// -----------------------------------------------------------------------------
//  Multi-lattice level schedule
// -----------------------------------------------------------------------------

struct LevelSpec {
    uint64_t rows{0};
    uint64_t cols{0};
};

std::vector<LevelSpec> make_levels(uint64_t rows, uint64_t cols) {
    std::vector<LevelSpec> levels;
    levels.push_back(LevelSpec{rows, cols});
    while (true) {
        const uint64_t pr = levels.back().rows;
        const uint64_t pc = levels.back().cols;
        const uint64_t nr = (pr + 1) / 2;
        const uint64_t nc = (pc + 1) / 2;
        if (nr >= pr && nc >= pc) break;
        if (nr < 5 && nc < 5) break;
        if (nr < 3 || nc < 3) break;
        levels.push_back(LevelSpec{nr, nc});
        if (levels.size() > 24) break;
    }
    return levels;
}

}  // namespace

// =============================================================================
//  mincurv_operator
// =============================================================================

double mincurv_operator(const gs::core::GridGeometry& geom,
                        std::span<const double> u,
                        uint64_t row,
                        uint64_t col,
                        double internal_tension,
                        double boundary_tension) noexcept {
    if (!geom.is_valid()) return std::numeric_limits<double>::quiet_NaN();
    if (row >= geom.rows || col >= geom.cols) return std::numeric_limits<double>::quiet_NaN();
    if (!(internal_tension >= 0.0 && internal_tension <= 1.0)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (!(boundary_tension >= 0.0 && boundary_tension <= 1.0)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const auto n_opt = geom.checked_node_count();
    if (!n_opt.has_value() || *n_opt > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (u.size() != static_cast<size_t>(*n_opt)) return std::numeric_limits<double>::quiet_NaN();
    for (double v : u) {
        if (!std::isfinite(v)) return std::numeric_limits<double>::quiet_NaN();
    }
    const uint64_t nr = geom.rows;
    const uint64_t nc = geom.cols;
    if (nr < 3 || nc < 3) return std::numeric_limits<double>::quiet_NaN();
    const double dx = geom.dx();
    const double dy = geom.dy();
    if (!(dx > 0.0) || !(dy > 0.0)) return std::numeric_limits<double>::quiet_NaN();

    const double px = 1.0 / (dx * dx);
    const double py = 1.0 / (dy * dy);
    RowAccumulator acc;
    assemble_node_row(row, col, nr, nc, px, py, internal_tension, boundary_tension, acc);

    double sum = 0.0;
    for (size_t e = 0; e < acc.count; ++e) {
        sum += acc.entries[e].w * u[acc.entries[e].idx];
    }
    return sum;
}

// =============================================================================
//  solve_mincurvature_pde
// =============================================================================

Result<MinCurvatureSolveStats> solve_mincurvature_pde(
    const gs::core::GridGeometry& geom,
    std::vector<double>& u,
    std::span<const uint8_t> fixed_mask,
    std::span<const double> fixed_values,
    const MinCurvatureSolverConfig& cfg,
    gs::core::JobContext& job,
    std::span<const ConstraintLine> faults) {

    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: invalid grid geometry", "rows/cols or extents");
    }
    const auto n_opt = geom.checked_node_count();
    if (!n_opt.has_value()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: node count overflow", "");
    }
    const uint64_t n64 = *n_opt;
    if (n64 > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: node count exceeds size_t", "");
    }
    const size_t n = static_cast<size_t>(n64);
    if (u.size() != n) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: u size does not match grid geometry", "");
    }
    if (!fixed_mask.empty() && fixed_mask.size() != n) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: fixed_mask size mismatch", "");
    }
    if (!fixed_values.empty() && fixed_values.size() != n) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: fixed_values size mismatch", "");
    }
    if (!(cfg.internal_tension >= 0.0 && cfg.internal_tension <= 1.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: internal_tension out of [0,1]", "");
    }
    if (!(cfg.boundary_tension >= 0.0 && cfg.boundary_tension <= 1.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: boundary_tension out of [0,1]", "");
    }
    if (!(cfg.omega > 0.0 && cfg.omega < 2.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: omega out of (0,2)", "");
    }
    if (!(cfg.tolerance >= 0.0) || !std::isfinite(cfg.tolerance)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: tolerance must be finite and >= 0", "");
    }
    if (cfg.max_iterations < 1) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: max_iterations must be >= 1", "");
    }

    MinCurvatureSolveStats stats;
    stats.effective_tolerance = cfg.tolerance;
    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    "mincurv: cancelled before solve", "");
    }

    const uint64_t nr = geom.rows;
    const uint64_t nc = geom.cols;

    // Degenerate lattices (no interior stencil possible) keep their values.
    if (nr < 3 || nc < 3 || geom.dx() <= 0.0 || geom.dy() <= 0.0) {
        stats.iterations = 0;
        stats.final_delta = 0.0;
        stats.converged = true;
        return stats;
    }

    std::vector<ConstraintLine> fault_list(faults.begin(), faults.end());
    fault_list.erase(std::remove_if(fault_list.begin(), fault_list.end(),
                                    [](const ConstraintLine& l) { return !l.is_fault; }),
                     fault_list.end());

    // Effective fixed values: explicit values, otherwise the current u.
    std::vector<double> fix_val;
    if (fixed_values.empty()) {
        fix_val = u;
    } else {
        fix_val.assign(fixed_values.begin(), fixed_values.end());
    }

    // Convergence tolerance: absolute by default (historical behaviour, pinned
    // by the golden tests). With relative_tolerance the threshold is
    //     tolerance * (z-range of the fixed (data) values),
    // i.e. `tolerance` becomes a fraction of the data range: it loosens for
    // large-valued data (elevations in metres do not demand sub-ulp changes)
    // AND tightens for small-valued data (a range of 1e-3 is not declared
    // converged by a 1e-5 absolute step). Degenerate range (constant or no
    // fixed values): the largest |value| is used instead, and 1 (absolute) if
    // that is 0 too. The threshold never drops below the round-off level of
    // the values (64 ulp of the largest |value|), which an SOR sweep cannot
    // resolve.
    double tol_eff = cfg.tolerance;
    if (cfg.relative_tolerance) {
        double zmin = std::numeric_limits<double>::infinity();
        double zmax = -std::numeric_limits<double>::infinity();
        double zabs = 0.0;
        for (size_t k = 0; k < n; ++k) {
            if (!fixed_mask.empty() && fixed_mask[k] == 0) continue;
            const double v = fix_val[k];
            if (!std::isfinite(v)) continue;
            zmin = std::min(zmin, v);
            zmax = std::max(zmax, v);
            zabs = std::max(zabs, std::fabs(v));
        }
        double zscale = (zmax >= zmin) ? (zmax - zmin) : 0.0;
        if (!(zscale > 0.0) || !std::isfinite(zscale)) zscale = zabs;
        if (!(zscale > 0.0) || !std::isfinite(zscale)) zscale = 1.0;
        const double floor_tol = std::max(64.0 * std::numeric_limits<double>::epsilon() * zabs,
                                          std::numeric_limits<double>::min());
        tol_eff = std::max(cfg.tolerance * zscale, floor_tol);
    }
    stats.effective_tolerance = tol_eff;

    // Apply fixed values into u so neighbours see them immediately.
    if (!fixed_mask.empty()) {
        for (size_t k = 0; k < n; ++k) {
            if (fixed_mask[k] != 0) u[k] = fix_val[k];
        }
    }

    uint32_t threads = cfg.threads;
    if (threads == 0) {
        threads = job.max_threads() > 0
            ? job.max_threads()
            : std::max<uint32_t>(1, std::thread::hardware_concurrency());
    }

    // Level schedule: coarse-to-fine when multi_lattice, else the single finest.
    std::vector<LevelSpec> levels;
    if (cfg.multi_lattice) {
        levels = make_levels(nr, nc);
    } else {
        levels.push_back(LevelSpec{nr, nc});
    }

    int total_iterations = 0;
    double last_delta = 0.0;
    bool converged = false;

    std::vector<double> coarse_solution;
    uint64_t prev_r = 0;
    uint64_t prev_c = 0;

    for (int li = static_cast<int>(levels.size()) - 1; li >= 0; --li) {
        if (job.is_cancelled()) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "mincurv: cancelled during solve", "");
        }
        const uint64_t lr = levels[static_cast<size_t>(li)].rows;
        const uint64_t lc = levels[static_cast<size_t>(li)].cols;
        const size_t ln = static_cast<size_t>(lr) * static_cast<size_t>(lc);
        const bool finest = (li == 0);

        const gs::core::GridGeometry lgeom = level_geometry(geom, lr, lc);

        std::vector<double> lu;
        std::vector<uint8_t> lmask(ln, 0);
        std::vector<double> lfix_val(ln, 0.0);

        if (!coarse_solution.empty()) {
            lu = prolongate(coarse_solution, prev_r, prev_c, lr, lc);
        } else if (finest) {
            lu = u;
        } else {
            lu.assign(ln, 0.0);
        }

        if (finest) {
            if (!fixed_mask.empty()) {
                for (size_t k = 0; k < n; ++k) {
                    if (fixed_mask[k] != 0) {
                        lmask[k] = 1;
                        lfix_val[k] = fix_val[k];
                        lu[k] = fix_val[k];
                    }
                }
            }
        } else if (!fixed_mask.empty()) {
            // Restrict fine fixed constraints onto nearest coarse nodes (skipping
            // across faults) and average multiple hits per coarse node.
            std::vector<uint32_t> lcount(ln, 0);
            const double sr = (nr > 1) ? static_cast<double>(lr - 1) / static_cast<double>(nr - 1) : 0.0;
            const double sc = (nc > 1) ? static_cast<double>(lc - 1) / static_cast<double>(nc - 1) : 0.0;
            const bool has_faults = !fault_list.empty();
            for (uint64_t fi = 0; fi < nr; ++fi) {
                const uint64_t ci = static_cast<uint64_t>(std::clamp<int64_t>(
                    static_cast<int64_t>(std::llround(static_cast<double>(fi) * sr)),
                    0, static_cast<int64_t>(lr - 1)));
                const size_t frow = static_cast<size_t>(fi) * static_cast<size_t>(nc);
                for (uint64_t fj = 0; fj < nc; ++fj) {
                    const size_t fk = frow + static_cast<size_t>(fj);
                    if (fixed_mask[fk] == 0) continue;
                    const uint64_t cj = static_cast<uint64_t>(std::clamp<int64_t>(
                        static_cast<int64_t>(std::llround(static_cast<double>(fj) * sc)),
                        0, static_cast<int64_t>(lc - 1)));
                    if (has_faults) {
                        const gs::core::Point2D pf{geom.x_at(fj), geom.y_at(fi)};
                        const gs::core::Point2D pc{lgeom.x_at(cj), lgeom.y_at(ci)};
                        if (crossed_by_fault(pf, pc, fault_list)) continue;
                    }
                    const size_t lk = static_cast<size_t>(ci) * static_cast<size_t>(lc) +
                                      static_cast<size_t>(cj);
                    const double val = fix_val[fk];
                    if (lcount[lk] == 0) {
                        lmask[lk] = 1;
                        lfix_val[lk] = val;
                        lcount[lk] = 1;
                    } else {
                        const double cnt = static_cast<double>(lcount[lk]);
                        lfix_val[lk] = (lfix_val[lk] * cnt + val) / (cnt + 1.0);
                        ++lcount[lk];
                    }
                }
            }
            for (size_t k = 0; k < ln; ++k) {
                if (lmask[k] != 0) lu[k] = lfix_val[k];
            }
        }

        // GW-ADAPT (dc72a24): Surfer-compatible mode needs the level's fixed mask in the stencil.
        const LevelRows L = build_level_rows(
            lgeom, cfg.internal_tension, cfg.boundary_tension, fault_list, &job,
            cfg.fixed_edge_ghost_on_plane ? lmask.data() : nullptr);
        if (job.is_cancelled()) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "mincurv: cancelled during assembly", "");
        }

        const ColorLists cl = make_color_lists(lr, lc, lmask);

        const int level_budget = finest
            ? cfg.max_iterations
            : std::max(1, std::min(cfg.max_iterations, 128));
        const double level_tol = finest ? tol_eff
                                        : std::max(tol_eff * 16.0, 1e-6);

        const LevelSolveOutcome outcome = (threads > 1)
            ? solve_level_parallel(L, cl, lu, cfg.omega, level_tol, level_budget, threads, job)
            : solve_level_sequential(L, cl, lu, cfg.omega, level_tol, level_budget, job);

        total_iterations += outcome.iterations;
        if (outcome.cancelled) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "mincurv: cancelled during sweep", "");
        }
        if (outcome.diverged) {
            return gs::core::make_error(gs::core::ErrorCode::ConvergenceFailed,
                                        "mincurv: non-finite iterate detected",
                                        "reduce omega or adjust tension");
        }

        if (finest) {
            u = std::move(lu);
            last_delta = outcome.final_delta;
            converged = outcome.converged;
        } else {
            coarse_solution = std::move(lu);
            prev_r = lr;
            prev_c = lc;
        }

        if (li == 0) break;
    }

    stats.iterations = total_iterations;
    stats.final_delta = last_delta;
    stats.converged = converged;
    return stats;
}

// =============================================================================
//  grid_minimum_curvature
// =============================================================================

namespace {

Result<void> validate_mincurv_config(const MinCurvatureConfig& cfg) {
    if (!cfg.geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: invalid geometry", "rows/cols or extents");
    }
    if (!cfg.geom.checked_node_count().has_value()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: node count overflow", "");
    }
    if (!(cfg.internal_tension >= 0.0 && cfg.internal_tension <= 1.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: internal_tension out of [0,1]", "");
    }
    if (!(cfg.boundary_tension >= 0.0 && cfg.boundary_tension <= 1.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: boundary_tension out of [0,1]", "");
    }
    if (!(cfg.omega > 0.0 && cfg.omega < 2.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: omega out of (0,2)", "");
    }
    if (!(cfg.tolerance >= 0.0) || !std::isfinite(cfg.tolerance)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: tolerance must be finite and >= 0", "");
    }
    if (cfg.max_iterations < 1) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: max_iterations must be >= 1", "");
    }
    if (!(cfg.breakline_tolerance >= 0.0) || !std::isfinite(cfg.breakline_tolerance)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mincurv: breakline_tolerance must be >= 0", "");
    }
    return gs::core::ok_result();
}

// Densifies Z-bearing breaklines into control points spaced along the polyline.
std::vector<PipelinePoint> densify_breaklines(const std::vector<ConstraintLine>& constraints,
                                              double dx, double dy,
                                              size_t* added_count) {
    std::vector<PipelinePoint> out;
    const double step = 0.5 * std::min(dx > 0.0 ? dx : 1.0, dy > 0.0 ? dy : 1.0);
    for (const ConstraintLine& line : constraints) {
        if (line.is_fault || !line.z.has_value()) continue;
        const double z = *line.z;
        const size_t nv = line.vertices.size();
        if (nv == 0) continue;
        if (nv == 1) {
            out.push_back(PipelinePoint{line.vertices[0].x, line.vertices[0].y, z});
            continue;
        }
        const size_t seg_count = line.closed ? nv : nv - 1;
        for (size_t s = 0; s < seg_count; ++s) {
            const gs::core::Point2D a = line.vertices[s];
            const gs::core::Point2D b = line.vertices[(s + 1) % nv];
            const double len = std::hypot(b.x - a.x, b.y - a.y);
            int steps = step > 0.0 ? static_cast<int>(std::ceil(len / step)) : 1;
            if (steps < 1) steps = 1;
            for (int k = 0; k < steps; ++k) {
                const double t = static_cast<double>(k) / static_cast<double>(steps);
                out.push_back(PipelinePoint{a.x + t * (b.x - a.x),
                                            a.y + t * (b.y - a.y), z});
            }
        }
        if (!line.closed && nv >= 2) {
            const gs::core::Point2D last = line.vertices.back();
            out.push_back(PipelinePoint{last.x, last.y, z});
        }
    }
    if (added_count) *added_count = out.size();
    return out;
}

}  // namespace

Result<MinCurvatureResult> grid_minimum_curvature(std::span<const PipelinePoint> points,
                                                  const MinCurvatureConfig& cfg,
                                                  gs::core::JobContext& job) {
    const Result<void> v = validate_mincurv_config(cfg);
    if (!v) return v.error();
    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    "mincurv: cancelled before gridding", "");
    }

    // 1. Gather finite samples.
    std::vector<PipelinePoint> samples;
    samples.reserve(points.size());
    for (const PipelinePoint& p : points) {
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
            !gs::core::is_nodata(p.z)) {
            samples.push_back(p);
        }
    }
    if (samples.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::AllNoDataGrid,
                                    "mincurv: no finite sample", "");
    }

    // 2. Breakline Z superseding (optional) before plane fit / residuals.
    if (cfg.breakline_tolerance > 0.0 && !cfg.constraints.empty()) {
        (void)supersede_points_by_breaklines(samples, cfg.constraints,
                                             cfg.breakline_tolerance, nullptr);
    }

    // 3. Densify Z-bearing breaklines into control points.
    size_t breakline_added = 0;
    const std::vector<PipelinePoint> bl_pts =
        densify_breaklines(cfg.constraints, cfg.geom.dx(), cfg.geom.dy(), &breakline_added);

    // 4. Global OLS plane fit z = a*x + b*y + c on the samples.
    double plane_a = 0.0, plane_b = 0.0, plane_c = 0.0;
    {
        double sx = 0.0, sy = 0.0, sz = 0.0;
        for (const PipelinePoint& p : samples) { sx += p.x; sy += p.y; sz += p.z; }
        const double m = static_cast<double>(samples.size());
        const double mx = sx / m, my = sy / m, mz = sz / m;
        double sxx = 0.0, sxy = 0.0, syy = 0.0, sxz = 0.0, syz = 0.0;
        for (const PipelinePoint& p : samples) {
            const double dxp = p.x - mx, dyp = p.y - my, dzp = p.z - mz;
            sxx += dxp * dxp;
            sxy += dxp * dyp;
            syy += dyp * dyp;
            sxz += dxp * dzp;
            syz += dyp * dzp;
        }
        const double det = sxx * syy - sxy * sxy;
        const double scale = std::max({sxx, syy, 1.0});
        if (samples.size() >= 3 && std::abs(det) > 1e-12 * scale * scale) {
            plane_a = (sxz * syy - syz * sxy) / det;
            plane_b = (syz * sxx - sxz * sxy) / det;
            plane_c = mz - plane_a * mx - plane_b * my;
        } else {
            plane_a = 0.0;
            plane_b = 0.0;
            plane_c = mz;
        }
    }

    // GW-ADAPT: ExtendGrid solves on a lattice extended (same spacing, nodes
    // aligned with the requested ones) until every sample maps to a node;
    // the result is cropped back to cfg.geom at the end (findings V-F5).
    gs::core::GridGeometry work_geom = cfg.geom;
    uint64_t crop_c0 = 0, crop_r0 = 0;
    if (cfg.outside_data == MinCurvatureOutsideData::ExtendGrid && cfg.geom.cols > 1 &&
        cfg.geom.rows > 1) {
        const double gdx = cfg.geom.dx();
        const double gdy = cfg.geom.dy();
        double c_lo = 0.0, c_hi = static_cast<double>(cfg.geom.cols - 1);
        double r_lo = 0.0, r_hi = static_cast<double>(cfg.geom.rows - 1);
        auto widen = [&](const PipelinePoint& p) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
            const double fc = std::round((p.x - cfg.geom.xmin) / gdx);
            const double fr = std::round((p.y - cfg.geom.ymin) / gdy);
            c_lo = std::min(c_lo, fc);
            c_hi = std::max(c_hi, fc);
            r_lo = std::min(r_lo, fr);
            r_hi = std::max(r_hi, fr);
        };
        for (const PipelinePoint& p : samples) widen(p);
        for (const PipelinePoint& p : bl_pts) widen(p);
        const double ncols_e = c_hi - c_lo + 1.0;
        const double nrows_e = r_hi - r_lo + 1.0;
        if (!(ncols_e * nrows_e <= static_cast<double>(kMinCurvatureMaxExtendedNodes))) {
            return gs::core::make_error(
                gs::core::ErrorCode::InvalidArgument,
                "mincurv: the grid extended to the data outside it is too large",
                std::to_string(static_cast<uint64_t>(ncols_e)) + " x " +
                    std::to_string(static_cast<uint64_t>(nrows_e)) + " nodes (limit " +
                    std::to_string(kMinCurvatureMaxExtendedNodes) +
                    "); enlarge the grid spacing or drop the distant data");
        }
        crop_c0 = static_cast<uint64_t>(-c_lo);
        crop_r0 = static_cast<uint64_t>(-r_lo);
        work_geom.cols = static_cast<uint64_t>(ncols_e);
        work_geom.rows = static_cast<uint64_t>(nrows_e);
        work_geom.xmin = cfg.geom.xmin + c_lo * gdx;
        work_geom.xmax = cfg.geom.xmin + c_hi * gdx;
        work_geom.ymin = cfg.geom.ymin + r_lo * gdy;
        work_geom.ymax = cfg.geom.ymin + r_hi * gdy;
    }
    const gs::core::GridGeometry& geom = work_geom;
    const uint64_t nr = geom.rows;
    const uint64_t nc = geom.cols;
    const size_t n = static_cast<size_t>(*geom.checked_node_count());

    // 5. Map control points onto grid nodes (fixed residuals).
    std::vector<uint8_t> fixed_mask(n, 0);
    std::vector<double> fixed_values(n, 0.0);
    std::vector<uint16_t> fixed_count(n, 0);
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto map_point = [&](const PipelinePoint& p, bool override_existing) -> bool {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        const double fc = (dx > 0.0) ? (p.x - geom.xmin) / dx : 0.0;
        const double fr = (dy > 0.0) ? (p.y - geom.ymin) / dy : 0.0;
        if (fc < -0.5 || fr < -0.5) return false;
        if (fc > static_cast<double>(nc - 1) + 0.5) return false;
        if (fr > static_cast<double>(nr - 1) + 0.5) return false;
        const long long ci = static_cast<long long>(std::llround(fc));
        const long long ri = static_cast<long long>(std::llround(fr));
        if (ci < 0 || ri < 0) return false;
        if (static_cast<uint64_t>(ci) >= nc || static_cast<uint64_t>(ri) >= nr) return false;

        const size_t k = static_cast<size_t>(ri) * static_cast<size_t>(nc) +
                         static_cast<size_t>(ci);
        // GW-ADAPT (dc72a24): residual against the plane at the node (default) or, Surfer-
        // compatible, at the datum's own location.
        const double px = cfg.surfer_compatible ? p.x : geom.x_at(static_cast<uint64_t>(ci));
        const double py = cfg.surfer_compatible ? p.y : geom.y_at(static_cast<uint64_t>(ri));
        const double residual = p.z - (plane_a * px + plane_b * py + plane_c);
        if (fixed_mask[k] == 0) {
            fixed_mask[k] = 1;
            fixed_values[k] = residual;
            fixed_count[k] = 1;
        } else if (override_existing) {
            fixed_values[k] = residual;
            fixed_count[k] = 1;
        } else {
            const double cnt = static_cast<double>(fixed_count[k]);
            fixed_values[k] = (fixed_values[k] * cnt + residual) / (cnt + 1.0);
            if (fixed_count[k] < 0xFFFFu) {
                fixed_count[k] = static_cast<uint16_t>(fixed_count[k] + 1);
            }
        }
        return true;
    };

    for (const PipelinePoint& p : samples) (void)map_point(p, false);
    for (const PipelinePoint& p : bl_pts) (void)map_point(p, true);

    uint64_t constrained = 0;
    for (size_t k = 0; k < n; ++k) {
        if (fixed_mask[k] != 0) ++constrained;
    }
    if (constrained == 0) {
        return gs::core::make_error(gs::core::ErrorCode::AllNoDataGrid,
                                    "mincurv: no sample falls on the grid",
                                    "samples outside grid extent");
    }

    // 6. Solve the PDE on residuals.
    MinCurvatureSolverConfig solver_cfg;
    solver_cfg.internal_tension = cfg.internal_tension;
    solver_cfg.boundary_tension = cfg.boundary_tension;
    solver_cfg.omega = cfg.omega;
    solver_cfg.tolerance = cfg.tolerance;
    solver_cfg.relative_tolerance = cfg.relative_tolerance;
    solver_cfg.max_iterations = cfg.max_iterations;
    solver_cfg.multi_lattice = cfg.multi_lattice;
    solver_cfg.threads = cfg.threads;
    solver_cfg.fixed_edge_ghost_on_plane = cfg.surfer_compatible;  // GW-ADAPT (dc72a24)

    std::vector<double> u(n, 0.0);
    job.report_progress(0.0, "mincurv");
    const Result<MinCurvatureSolveStats> solved = solve_mincurvature_pde(
        geom, u, fixed_mask, fixed_values, solver_cfg, job, cfg.constraints);
    if (!solved) return solved.error();
    job.report_progress(1.0, "mincurv");

    // 7. Add the plane back.
    // GW-ADAPT: written on cfg.geom; with ExtendGrid the solved lattice is
    // cropped (node (r, c) of cfg.geom is node (r + crop_r0, c + crop_c0)).
    const gs::core::GridGeometry& out_geom = cfg.geom;
    const uint64_t onr = out_geom.rows;
    const uint64_t onc = out_geom.cols;
    MinCurvatureResult result;
    result.grid.geom = out_geom;
    result.grid.z.resize(static_cast<size_t>(onr * onc));
    for (uint64_t r = 0; r < onr; ++r) {
        const double y = out_geom.y_at(r);
        for (uint64_t c = 0; c < onc; ++c) {
            const double x = out_geom.x_at(c);
            const size_t k = static_cast<size_t>(r) * static_cast<size_t>(onc) +
                             static_cast<size_t>(c);
            const size_t kw = static_cast<size_t>(r + crop_r0) * static_cast<size_t>(nc) +
                              static_cast<size_t>(c + crop_c0);
            result.grid.z[k] = plane_a * x + plane_b * y + plane_c + u[kw];
        }
    }
    result.extended_rows = nr;
    result.extended_cols = nc;
    result.grid.recompute_extents();
    result.plane_a = plane_a;
    result.plane_b = plane_b;
    result.plane_c = plane_c;
    result.iterations = solved->iterations;
    result.final_delta = solved->final_delta;
    result.converged = solved->converged;
    result.effective_tolerance = solved->effective_tolerance;
    result.constrained_nodes = constrained;
    result.breakline_points_added = breakline_added;
    return result;
}

}  // namespace gs::gridding
