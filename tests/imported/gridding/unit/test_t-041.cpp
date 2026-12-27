// =============================================================================
//  tests/unit/test_t-041.cpp — Minimum Curvature gridder (Task T-041)
//
//  Spec Ch. 4, Doc 03 §3.3, Oracle G-03.
//  Verification gate:
//    * converges < 1e-5 on harmonic test (Z = x^2 - y^2) & G-03 golden grid;
//    * bit-for-bit deterministic across 1 thread vs 8 threads;
//    * internal/boundary tension, faults/breaklines, multi-lattice convergence,
//      anisotropy, edge cases, and JobContext cancellation all verified.
// =============================================================================

#include "grid_mincurv.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <vector>
#include <chrono>
#include <span>
#include <string_view>
#include <utility>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::kNoDataValue;
using gs::core::Point2D;

namespace {

// Builds a Dirichlet problem for Z = x^2 - y^2 with two fixed boundary rings.
struct HarmonicProblem {
    GridGeometry geom;
    std::vector<double> u;
    std::vector<double> exact;
    std::vector<uint8_t> mask;
};

HarmonicProblem make_harmonic_problem(uint64_t rows, uint64_t cols,
                                      double xmin = -1.0, double xmax = 1.0,
                                      double ymin = -1.0, double ymax = 1.0) {
    HarmonicProblem p;
    p.geom = GridGeometry{rows, cols, xmin, xmax, ymin, ymax};
    const size_t n = static_cast<size_t>(rows * cols);
    p.u.assign(n, 0.0);
    p.exact.assign(n, 0.0);
    p.mask.assign(n, 0);
    for (uint64_t r = 0; r < rows; ++r) {
        const double y = p.geom.y_at(r);
        for (uint64_t c = 0; c < cols; ++c) {
            const double x = p.geom.x_at(c);
            const double z = x * x - y * y;
            const size_t k = static_cast<size_t>(r * cols + c);
            p.exact[k] = z;
            if (r < 2 || r + 2 >= rows || c < 2 || c + 2 >= cols) {
                p.mask[k] = 1;
                p.u[k] = z;
            }
        }
    }
    return p;
}

double max_abs_diff(const std::vector<double>& a, const std::vector<double>& b) {
    REQUIRE(a.size() == b.size());
    double mx = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        mx = std::max(mx, std::abs(a[i] - b[i]));
    }
    return mx;
}

bool bitwise_equal(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return false;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0;
}

bool load_surfer6_ascii(const std::string& path,
                        uint64_t& cols, uint64_t& rows,
                        std::vector<double>& z) {
    std::ifstream in(path);
    if (!in) return false;
    std::string magic;
    if (!(in >> magic) || magic != "DSAA") return false;
    double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0, zmin = 0.0, zmax = 0.0;
    if (!(in >> cols >> rows >> xmin >> xmax >> ymin >> ymax >> zmin >> zmax)) return false;
    const size_t n = static_cast<size_t>(rows * cols);
    z.resize(n);
    for (size_t i = 0; i < n; ++i) {
        if (!(in >> z[i])) return false;
    }
    return true;
}

}  // namespace

// =============================================================================
//  1. 9-color chromatic decomposition
// =============================================================================
TEST_CASE("T-041 9-color decomposition isolates the 13-point stencil reach") {
    for (uint64_t r = 0; r < 15; ++r) {
        for (uint64_t c = 0; c < 17; ++c) {
            const int color = mincurv_color(r, c);
            REQUIRE(color >= 0);
            REQUIRE(color < 9);
            for (int dr = -2; dr <= 2; ++dr) {
                for (int dc = -2; dc <= 2; ++dc) {
                    if (dr == 0 && dc == 0) continue;
                    const long long nr = static_cast<long long>(r) + dr;
                    const long long nc = static_cast<long long>(c) + dc;
                    if (nr < 0 || nc < 0) continue;
                    REQUIRE(mincurv_color(static_cast<uint64_t>(nr),
                                          static_cast<uint64_t>(nc)) != color);
                }
            }
        }
    }
}

// =============================================================================
//  2. Operator accuracy & G-03 harmonic/biharmonic convergence
// =============================================================================
TEST_CASE("T-041 mincurv_operator vanishes on Z = x^2 - y^2 and handles invalid inputs") {
    const GridGeometry iso{11, 11, -1.0, 1.0, -1.0, 1.0};
    const GridGeometry aniso{11, 13, -1.0, 3.0, -2.0, 2.0};

    for (const GridGeometry& g : {iso, aniso}) {
        std::vector<double> u(static_cast<size_t>(g.rows * g.cols));
        std::vector<double> plane(u.size());
        std::vector<double> constant(u.size(), 7.5);
        for (uint64_t r = 0; r < g.rows; ++r) {
            const double y = g.y_at(r);
            for (uint64_t c = 0; c < g.cols; ++c) {
                const double x = g.x_at(c);
                const size_t k = static_cast<size_t>(r * g.cols + c);
                u[k] = x * x - y * y;
                plane[k] = 2.0 * x - 3.0 * y + 4.0;
            }
        }
        // Interior nodes satisfy both lap^2 u = 0 and lap^4 u = 0 identically.
        for (double ti : {0.0, 0.35, 1.0}) {
            for (double tb : {0.0, 0.5, 1.0}) {
                for (uint64_t r = 2; r + 2 < g.rows; ++r) {
                    for (uint64_t c = 2; c + 2 < g.cols; ++c) {
                        const double op = mincurv_operator(g, u, r, c, ti, tb);
                        REQUIRE(std::abs(op) < 1e-10);
                    }
                }
                // Constant field vanishes everywhere including edges and corners.
                for (uint64_t r = 0; r < g.rows; ++r) {
                    for (uint64_t c = 0; c < g.cols; ++c) {
                        const double op = mincurv_operator(g, constant, r, c, ti, tb);
                        REQUIRE(std::abs(op) < 1e-10);
                    }
                }
            }
        }
        // With T_b = 0 (zero normal curvature), a linear plane vanishes at edges too.
        for (uint64_t r = 0; r < g.rows; ++r) {
            for (uint64_t c = 0; c < g.cols; ++c) {
                const double op = mincurv_operator(g, plane, r, c, 0.0, 0.0);
                REQUIRE(std::abs(op) < 1e-10);
            }
        }
    }

    // Non-harmonic quadratic u = x^2 + y^2: lap(u) = 4, lap^2(u) = 0.
    // So operator = (1 - T_i)*0 - T_i*4 = -4*T_i at interior nodes.
    {
        std::vector<double> paraboloid(static_cast<size_t>(aniso.rows * aniso.cols));
        for (uint64_t r = 0; r < aniso.rows; ++r) {
            const double y = aniso.y_at(r);
            for (uint64_t c = 0; c < aniso.cols; ++c) {
                const double x = aniso.x_at(c);
                paraboloid[static_cast<size_t>(r * aniso.cols + c)] = x * x + y * y;
            }
        }
        for (double ti : {0.0, 0.25, 0.7, 1.0}) {
            const double op = mincurv_operator(aniso, paraboloid, 5, 6, ti, 0.0);
            REQUIRE(std::abs(op - (-4.0 * ti)) < 1e-10);
        }
    }

    // Invalid inputs return NaN.
    std::vector<double> ok(static_cast<size_t>(iso.rows * iso.cols), 0.0);
    REQUIRE(std::isnan(mincurv_operator(GridGeometry{}, ok, 0, 0, 0.0)));
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 99, 0, 0.0)));
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 0, 99, 0.0)));
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 5, 5, -0.1)));
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 5, 5, 1.1)));
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 5, 5, 0.0, -0.1)));
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 5, 5, 0.0, 1.1)));
    std::vector<double> short_u(5, 0.0);
    REQUIRE(std::isnan(mincurv_operator(iso, short_u, 2, 2, 0.0)));
    ok[0] = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(std::isnan(mincurv_operator(iso, ok, 5, 5, 0.0)));
}

TEST_CASE("T-041 G-03 harmonic Z = x^2 - y^2 converges < 1e-5") {
    // 13x13, 17x17, and 33x33 grids.
    struct Case { uint64_t n; double omega; double tol; int max_it; bool multi; };
    const std::vector<Case> cases = {
        {13, 1.8, 1e-10, 5000, false},
        {17, 1.8, 1e-10, 5000, true},
        {33, 1.85, 1e-9, 15000, true},
    };
    for (const Case& cs : cases) {
        HarmonicProblem prob = make_harmonic_problem(cs.n, cs.n);
        MinCurvatureSolverConfig cfg;
        cfg.internal_tension = 0.0;
        cfg.boundary_tension = 0.0;
        cfg.omega = cs.omega;
        cfg.tolerance = cs.tol;
        cfg.max_iterations = cs.max_it;
        cfg.multi_lattice = cs.multi;
        cfg.threads = 1;
        JobContext job;

        auto stats = solve_mincurvature_pde(prob.geom, prob.u, prob.mask, prob.exact, cfg, job);
        REQUIRE(stats.has_value());
        REQUIRE(stats->converged);
        const double err = max_abs_diff(prob.u, prob.exact);
        INFO("n=" << cs.n << " it=" << stats->iterations << " delta=" << stats->final_delta
                  << " err=" << err);
        REQUIRE(err < 1e-5);
    }

    // Compare against the golden math oracle G-03 Surfer 6 ASCII file if present.
    uint64_t gcols = 0, grows = 0;
    std::vector<double> golden;
    if (load_surfer6_ascii(
            "C:/gridding-software/tests/golden_math/data/g03_mincurv_biharmonic.grdsaa",
            gcols, grows, golden)) {
        REQUIRE(grows == 33u);
        REQUIRE(gcols == 33u);
        HarmonicProblem prob = make_harmonic_problem(grows, gcols);
        MinCurvatureSolverConfig cfg;
        cfg.internal_tension = 0.0;
        cfg.boundary_tension = 0.0;
        cfg.omega = 1.85;
        cfg.tolerance = 1e-9;
        cfg.max_iterations = 15000;
        cfg.multi_lattice = true;
        cfg.threads = 1;
        JobContext job;
        auto stats = solve_mincurvature_pde(prob.geom, prob.u, prob.mask, prob.exact, cfg, job);
        REQUIRE(stats.has_value());
        REQUIRE(stats->converged);
        REQUIRE(max_abs_diff(prob.u, golden) < 1e-5);
    }
}

// =============================================================================
//  3. Bit-for-bit determinism (1 thread vs 4 vs 8 threads)
// =============================================================================
TEST_CASE("T-041 bit-for-bit deterministic across 1 vs 8 threads") {
    // (a) Low-level PDE solver on harmonic test (multi-lattice).
    {
        HarmonicProblem p1 = make_harmonic_problem(25, 25);
        HarmonicProblem p4 = p1;
        HarmonicProblem p8 = p1;

        MinCurvatureSolverConfig cfg;
        cfg.internal_tension = 0.0;
        cfg.boundary_tension = 0.0;
        cfg.omega = 1.65;
        cfg.tolerance = 1e-7;
        cfg.max_iterations = 6000;
        cfg.multi_lattice = true;

        JobContext job;
        cfg.threads = 1;
        auto s1 = solve_mincurvature_pde(p1.geom, p1.u, p1.mask, p1.exact, cfg, job);
        cfg.threads = 4;
        auto s4 = solve_mincurvature_pde(p4.geom, p4.u, p4.mask, p4.exact, cfg, job);
        cfg.threads = 8;
        auto s8 = solve_mincurvature_pde(p8.geom, p8.u, p8.mask, p8.exact, cfg, job);

        REQUIRE(s1.has_value());
        REQUIRE(s4.has_value());
        REQUIRE(s8.has_value());
        REQUIRE(s1->iterations == s4->iterations);
        REQUIRE(s1->iterations == s8->iterations);
        REQUIRE(s1->final_delta == s8->final_delta);
        REQUIRE(s1->converged == s8->converged);
        REQUIRE(bitwise_equal(p1.u, p4.u));
        REQUIRE(bitwise_equal(p1.u, p8.u));
    }

    // (b) Full high-level pipeline with mixed tension, anisotropy, fault, breakline.
    {
        std::vector<PipelinePoint> pts = {
            {1.0, 1.0, 2.0}, {2.0, 8.0, 5.0}, {4.0, 4.0, 12.0},
            {7.0, 2.0, -3.0}, {8.0, 7.0, 9.0}, {9.0, 9.0, 1.5},
            {3.5, 6.5, 7.25}, {6.0, 5.0, -1.0},
        };
        ConstraintLine fault;
        fault.vertices = {Point2D{5.5, -1.0}, Point2D{5.5, 11.0}};
        fault.is_fault = true;

        ConstraintLine bl;
        bl.vertices = {Point2D{1.0, 5.0}, Point2D{4.0, 5.0}};
        bl.is_fault = false;
        bl.z = 8.0;

        MinCurvatureConfig cfg;
        cfg.geom = GridGeometry{23, 29, 0.0, 10.0, 0.0, 12.0};
        cfg.internal_tension = 0.25;
        cfg.boundary_tension = 0.5;
        cfg.omega = 1.5;
        cfg.tolerance = 1e-6;
        cfg.max_iterations = 4000;
        cfg.multi_lattice = true;
        cfg.constraints = {fault, bl};

        JobContext job;
        cfg.threads = 1;
        auto r1 = grid_minimum_curvature(pts, cfg, job);
        cfg.threads = 8;
        auto r8 = grid_minimum_curvature(pts, cfg, job);

        REQUIRE(r1.has_value());
        REQUIRE(r8.has_value());
        REQUIRE(r1->iterations == r8->iterations);
        REQUIRE(r1->final_delta == r8->final_delta);
        REQUIRE(r1->converged == r8->converged);
        REQUIRE(bitwise_equal(r1->grid.z, r8->grid.z));
    }
}

// =============================================================================
//  4. Internal & boundary tension (T_i, T_b in [0, 1])
// =============================================================================
TEST_CASE("T-041 internal and boundary tension all converge and behave physically") {
    const GridGeometry geom{21, 21, 0.0, 10.0, 0.0, 10.0};
    const std::vector<PipelinePoint> pts = {
        {2.0, 2.0, 1.0},
        {8.0, 2.0, 2.0},
        {2.0, 8.0, 3.0},
        {8.0, 8.0, 1.0},
        {5.0, 5.0, 10.0},
    };

    double prev_zmin_tb1 = -1e9;
    for (double ti : {0.0, 0.5, 1.0}) {
        for (double tb : {0.0, 0.5, 1.0}) {
            MinCurvatureConfig cfg;
            cfg.geom = geom;
            cfg.internal_tension = ti;
            cfg.boundary_tension = tb;
            cfg.omega = 1.5;
            cfg.tolerance = 1e-6;
            cfg.max_iterations = 8000;
            cfg.multi_lattice = true;
            cfg.threads = 4;
            JobContext job;

            auto res = grid_minimum_curvature(pts, cfg, job);
            REQUIRE(res.has_value());
            INFO("ti=" << ti << " tb=" << tb << " it=" << res->iterations
                       << " delta=" << res->final_delta);
            REQUIRE(res->converged);
            REQUIRE(res->grid.nodata_count == 0u);
            for (double v : res->grid.z) {
                REQUIRE(std::isfinite(v));
            }
            // Exact data reproduction at sample nodes.
            for (const PipelinePoint& p : pts) {
                const uint64_t c = static_cast<uint64_t>(std::llround((p.x - geom.xmin) / geom.dx()));
                const uint64_t r = static_cast<uint64_t>(std::llround((p.y - geom.ymin) / geom.dy()));
                REQUIRE(std::abs(res->grid.at(r, c) - p.z) < 1e-12);
            }
            // Pure membrane (T_i = 1) obeys the discrete maximum principle strictly.
            if (ti == 1.0) {
                REQUIRE(res->grid.zmin >= 1.0 - 1e-5);
                REQUIRE(res->grid.zmax <= 10.0 + 1e-5);
            }
            // Higher T_i monotonically reduces overshoot for T_b = 1.0.
            if (tb == 1.0) {
                REQUIRE(res->grid.zmin >= prev_zmin_tb1 - 1e-4);
                prev_zmin_tb1 = res->grid.zmin;
            }
        }
    }

    // Boundary tension direct BC check on pure spike residual (no plane tilt).
    {
        const GridGeometry g{15, 15, 0.0, 14.0, 0.0, 14.0};
        const size_t n = static_cast<size_t>(g.rows * g.cols);
        std::vector<uint8_t> mask(n, 0);
        std::vector<double> fval(n, 0.0);
        mask[7 * 15 + 7] = 1;
        fval[7 * 15 + 7] = 10.0;
        mask[2 * 15 + 7] = 1;
        fval[2 * 15 + 7] = 0.0;
        mask[12 * 15 + 7] = 1;
        fval[12 * 15 + 7] = 0.0;

        auto solve_with_tb = [&](double tb) {
            std::vector<double> u(n, 0.0);
            MinCurvatureSolverConfig sc;
            sc.internal_tension = 0.0;
            sc.boundary_tension = tb;
            sc.omega = 1.6;
            sc.tolerance = 1e-6;
            sc.max_iterations = 15000;
            sc.multi_lattice = false;
            sc.threads = 1;
            JobContext job;
            auto st = solve_mincurvature_pde(g, u, mask, fval, sc, job);
            REQUIRE(st.has_value());
            INFO("tb=" << tb << " it=" << st->iterations << " delta=" << st->final_delta);
            REQUIRE(st->converged);
            return u;
        };

        const auto u_tb0 = solve_with_tb(0.0);
        const auto u_tb1 = solve_with_tb(1.0);
        // T_b = 1.0 enforces centered du/dn = 0 (u[-1] = u[1]), so |u[0,7] - u[1,7]|
        // is strictly smaller than at T_b = 0.0; T_b = 0.0 enforces d2u/dn2 = 0
        // (u[-1] = 2*u[0] - u[1]), so |u[0,7] - 2*u[1,7] + u[2,7]| is smaller at T_b = 0.0.
        const double d1_tb0 = std::abs(u_tb0[0 * 15 + 7] - u_tb0[1 * 15 + 7]);
        const double d1_tb1 = std::abs(u_tb1[0 * 15 + 7] - u_tb1[1 * 15 + 7]);
        const double d2_tb0 = std::abs(u_tb0[0 * 15 + 7] - 2.0 * u_tb0[1 * 15 + 7] + u_tb0[2 * 15 + 7]);
        const double d2_tb1 = std::abs(u_tb1[0 * 15 + 7] - 2.0 * u_tb1[1 * 15 + 7] + u_tb1[2 * 15 + 7]);
        INFO("d1_tb0=" << d1_tb0 << " d1_tb1=" << d1_tb1
             << " d2_tb0=" << d2_tb0 << " d2_tb1=" << d2_tb1);
        REQUIRE(d1_tb1 < d1_tb0);
        REQUIRE(d2_tb0 < d2_tb1);
    }
}

// =============================================================================
//  5. Multi-lattice coarse-to-fine convergence
// =============================================================================
TEST_CASE("T-041 multi-lattice prolongation accelerates convergence on large grids") {
    const GridGeometry geom{33, 33, 0.0, 10.0, 0.0, 10.0};
    std::vector<PipelinePoint> pts = {
        {0.0, 0.0, 0.0}, {10.0, 0.0, 0.0}, {0.0, 10.0, 0.0}, {10.0, 10.0, 0.0},
        {5.0, 5.0, 10.0},
    };
    const int budget = 250;

    MinCurvatureConfig cfg;
    cfg.geom = geom;
    cfg.internal_tension = 0.5;
    cfg.boundary_tension = 1.0;
    cfg.omega = 1.5;
    cfg.tolerance = 1e-8;
    cfg.max_iterations = budget;
    cfg.threads = 1;

    JobContext job;
    cfg.multi_lattice = false;
    auto r_single = grid_minimum_curvature(pts, cfg, job);
    cfg.multi_lattice = true;
    auto r_multi = grid_minimum_curvature(pts, cfg, job);

    REQUIRE(r_single.has_value());
    REQUIRE(r_multi.has_value());
    // Multi-lattice produces a much smaller residual after the same fine-grid budget
    // and actually uses the prolongated coarse solution (different from single-grid).
    REQUIRE(r_multi->final_delta < r_single->final_delta);
    REQUIRE(max_abs_diff(r_multi->grid.z, r_single->grid.z) > 1e-6);

    // Fixed nodes are still reproduced exactly with multi-lattice on.
    for (const PipelinePoint& p : pts) {
        const uint64_t c = static_cast<uint64_t>(std::llround(p.x / geom.dx()));
        const uint64_t r = static_cast<uint64_t>(std::llround(p.y / geom.dy()));
        REQUIRE(std::abs(r_multi->grid.at(r, c) - p.z) < 1e-12);
    }
}

// =============================================================================
//  6. Anisotropic grid spacing (dx != dy)
// =============================================================================
TEST_CASE("T-041 anisotropy with dx != dy converges on harmonic surface") {
    HarmonicProblem prob = make_harmonic_problem(17, 17, -1.0, 1.0, -5.0, 5.0);
    MinCurvatureSolverConfig cfg;
    cfg.internal_tension = 0.0;
    cfg.boundary_tension = 0.0;
    cfg.omega = 1.6;
    cfg.tolerance = 1e-10;
    cfg.max_iterations = 12000;
    cfg.multi_lattice = false;
    cfg.threads = 4;
    JobContext job;

    auto stats = solve_mincurvature_pde(prob.geom, prob.u, prob.mask, prob.exact, cfg, job);
    REQUIRE(stats.has_value());
    REQUIRE(stats->converged);
    REQUIRE(max_abs_diff(prob.u, prob.exact) < 1e-5);

    // High-level anisotropic spacing: unit impulse relaxes further in index steps
    // along the tightly spaced axis than along the widely spaced axis.
    GridGeometry g{21, 21, 0.0, 20.0, 0.0, 100.0};  // dx=1, dy=5
    std::vector<PipelinePoint> pts = {
        {10.0, 50.0, 10.0},
        {0.0, 0.0, 0.0}, {20.0, 0.0, 0.0}, {0.0, 100.0, 0.0}, {20.0, 100.0, 0.0},
    };
    MinCurvatureConfig gcfg;
    gcfg.geom = g;
    gcfg.internal_tension = 1.0;
    gcfg.boundary_tension = 1.0;
    gcfg.omega = 1.5;
    gcfg.tolerance = 1e-6;
    gcfg.max_iterations = 5000;
    gcfg.threads = 1;
    auto res = grid_minimum_curvature(pts, gcfg, job);
    REQUIRE(res.has_value());
    REQUIRE(res->converged);
    // 2 grid steps in X (dist 2) stays much higher than 2 grid steps in Y (dist 10).
    REQUIRE(res->grid.at(10, 12) > res->grid.at(12, 10) + 0.5);
}

// =============================================================================
//  7. Faults and breaklines
// =============================================================================
TEST_CASE("T-041 fault barrier creates sharp discontinuity across fault trace") {
    const GridGeometry geom{15, 21, 0.0, 20.0, 0.0, 14.0};
    // Low plateau (z = 0) on the left of x = 10, high plateau (z = 100) on the right.
    std::vector<PipelinePoint> pts;
    for (int r = 2; r <= 12; r += 5) {
        pts.push_back(PipelinePoint{2.0, static_cast<double>(r), 0.0});
        pts.push_back(PipelinePoint{7.0, static_cast<double>(r), 0.0});
        pts.push_back(PipelinePoint{13.0, static_cast<double>(r), 100.0});
        pts.push_back(PipelinePoint{18.0, static_cast<double>(r), 100.0});
    }

    ConstraintLine fault;
    fault.vertices = {Point2D{10.5, -1.0}, Point2D{10.5, 15.0}};
    fault.is_fault = true;

    MinCurvatureConfig cfg;
    cfg.geom = geom;
    cfg.internal_tension = 0.5;
    cfg.boundary_tension = 1.0;
    cfg.omega = 1.5;
    cfg.tolerance = 1e-6;
    cfg.max_iterations = 6000;
    cfg.multi_lattice = true;
    cfg.threads = 4;
    JobContext job;

    auto res_free = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(res_free.has_value());
    REQUIRE(res_free->converged);

    cfg.constraints = {fault};
    auto res_fault = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(res_fault.has_value());
    REQUIRE(res_fault->converged);

    // Across the fault (col 10 vs col 11), the jump is dramatically sharper than
    // the unconstrained surface (note: global OLS plane detrending contributes a
    // linear background across the gap x = 7..13 for T_i = 0.5).
    const double step_fault = res_fault->grid.at(7, 11) - res_fault->grid.at(7, 10);
    const double step_free = res_free->grid.at(7, 11) - res_free->grid.at(7, 10);
    INFO("step_fault=" << step_fault << " step_free=" << step_free
         << " z10=" << res_fault->grid.at(7, 10) << " z11=" << res_fault->grid.at(7, 11));
    REQUIRE(step_fault > 55.0);
    REQUIRE(step_fault > step_free + 35.0);

    // Pure PDE test (zero plane tilt): constant left (0) and right (100)
    // plateaus separated by the fault must give an exact 100.0 step across it.
    {
        const size_t n = static_cast<size_t>(geom.rows * geom.cols);
        std::vector<double> u(n, 0.0), fval(n, 0.0);
        std::vector<uint8_t> fmask(n, 0);
        for (int r = 2; r <= 12; r += 5) {
            for (int c : {2, 7}) {
                const size_t k = static_cast<size_t>(r) * static_cast<size_t>(geom.cols) + static_cast<size_t>(c);
                fmask[k] = 1; fval[k] = 0.0;
            }
            for (int c : {13, 18}) {
                const size_t k = static_cast<size_t>(r) * static_cast<size_t>(geom.cols) + static_cast<size_t>(c);
                fmask[k] = 1; fval[k] = 100.0;
            }
        }
        MinCurvatureSolverConfig sc;
        sc.internal_tension = 0.5;
        sc.boundary_tension = 1.0;
        sc.omega = 1.5;
        sc.tolerance = 1e-6;
        sc.max_iterations = 6000;
        sc.multi_lattice = true;
        sc.threads = 4;
        auto st = solve_mincurvature_pde(geom, u, fmask, fval, sc, job, std::span<const ConstraintLine>(&fault, 1));
        REQUIRE(st.has_value());
        REQUIRE(st->converged);
        // Every node left of the fault is 0, every node right of the fault is 100.
        for (uint64_t r = 0; r < geom.rows; ++r) {
            for (uint64_t c = 0; c <= 10; ++c) {
                REQUIRE(std::abs(u[static_cast<size_t>(r * geom.cols + c)] - 0.0) < 1e-4);
            }
            for (uint64_t c = 11; c < geom.cols; ++c) {
                REQUIRE(std::abs(u[static_cast<size_t>(r * geom.cols + c)] - 100.0) < 1e-4);
            }
        }
    }

    // Non-fault line (breakline without Z) must NOT block coupling.
    cfg.constraints[0].is_fault = false;
    auto res_bl = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(res_bl.has_value());
    REQUIRE(max_abs_diff(res_bl->grid.z, res_free->grid.z) < 1e-12);
}

TEST_CASE("T-041 Z-bearing breaklines are densified and supersede nearby samples") {
    const GridGeometry geom{15, 15, 0.0, 14.0, 0.0, 14.0};
    std::vector<PipelinePoint> pts = {
        {2.0, 2.0, 0.0},
        {12.0, 2.0, 0.0},
        {2.0, 12.0, 0.0},
        {12.0, 12.0, 0.0},
        {7.0, 7.2, 2.0},  // within breakline_tolerance of y = 7.0
    };

    ConstraintLine bl;
    bl.vertices = {Point2D{3.0, 7.0}, Point2D{11.0, 7.0}};
    bl.is_fault = false;
    bl.z = 25.0;

    MinCurvatureConfig cfg;
    cfg.geom = geom;
    cfg.internal_tension = 0.5;
    cfg.boundary_tension = 1.0;
    cfg.omega = 1.5;
    cfg.tolerance = 1e-6;
    cfg.max_iterations = 4000;
    cfg.constraints = {bl};
    cfg.breakline_tolerance = 0.5;
    cfg.threads = 1;
    JobContext job;

    auto res = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(res.has_value());
    REQUIRE(res->converged);
    REQUIRE(res->breakline_points_added > 0u);
    for (uint64_t c = 3; c <= 11; ++c) {
        REQUIRE(std::abs(res->grid.at(7, c) - 25.0) < 1e-12);
    }
}

// =============================================================================
//  8. Plane detrending, edge cases & validation
// =============================================================================
TEST_CASE("T-041 exact planar surface reproduction") {
    const GridGeometry geom{17, 19, -2.0, 4.0, 1.0, 5.0};
    const double a = 2.0, b = -3.0, c = 5.0;
    std::vector<PipelinePoint> pts = {
        {-2.0, 1.0, a * (-2.0) + b * 1.0 + c},
        { 4.0, 1.0, a * 4.0 + b * 1.0 + c},
        {-2.0, 5.0, a * (-2.0) + b * 5.0 + c},
        { 4.0, 5.0, a * 4.0 + b * 5.0 + c},
        { 1.0, 3.0, a * 1.0 + b * 3.0 + c},
    };
    MinCurvatureConfig cfg;
    cfg.geom = geom;
    cfg.tolerance = 1e-8;
    cfg.threads = 2;
    JobContext job;

    auto res = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(res.has_value());
    REQUIRE(res->converged);
    REQUIRE(std::abs(res->plane_a - a) < 1e-12);
    REQUIRE(std::abs(res->plane_b - b) < 1e-12);
    REQUIRE(std::abs(res->plane_c - c) < 1e-12);
    for (uint64_t r = 0; r < geom.rows; ++r) {
        for (uint64_t col = 0; col < geom.cols; ++col) {
            const double expected = a * geom.x_at(col) + b * geom.y_at(r) + c;
            REQUIRE(std::abs(res->grid.at(r, col) - expected) < 1e-12);
        }
    }
}

TEST_CASE("T-041 edge cases and argument validation") {
    JobContext job;

    // Empty / non-finite / NoData / outside-grid inputs => AllNoDataGrid.
    {
        MinCurvatureConfig cfg;
        cfg.geom = GridGeometry{11, 11, 0.0, 10.0, 0.0, 10.0};
        std::vector<PipelinePoint> empty;
        auto r0 = grid_minimum_curvature(empty, cfg, job);
        REQUIRE_FALSE(r0.has_value());
        REQUIRE(r0.error().code == ErrorCode::AllNoDataGrid);

        std::vector<PipelinePoint> bad_pts = {
            {std::numeric_limits<double>::quiet_NaN(), 1.0, 2.0},
            {1.0, 2.0, kNoDataValue},
            {1.0, std::numeric_limits<double>::infinity(), 2.0},
        };
        auto r1 = grid_minimum_curvature(bad_pts, cfg, job);
        REQUIRE_FALSE(r1.has_value());
        REQUIRE(r1.error().code == ErrorCode::AllNoDataGrid);

        std::vector<PipelinePoint> outside = {{50.0, 50.0, 5.0}};
        auto r2 = grid_minimum_curvature(outside, cfg, job);
        REQUIRE_FALSE(r2.has_value());
        REQUIRE(r2.error().code == ErrorCode::AllNoDataGrid);
    }

    // Single sample reproduces constant value everywhere.
    {
        MinCurvatureConfig cfg;
        cfg.geom = GridGeometry{9, 9, 0.0, 8.0, 0.0, 8.0};
        std::vector<PipelinePoint> one = {{4.0, 4.0, 42.0}};
        auto r = grid_minimum_curvature(one, cfg, job);
        REQUIRE(r.has_value());
        REQUIRE(r->converged);
        for (double z : r->grid.z) REQUIRE(std::abs(z - 42.0) < 1e-12);
    }

    // Duplicate/coincident samples average cleanly on the same node.
    {
        MinCurvatureConfig cfg;
        cfg.geom = GridGeometry{7, 7, 0.0, 6.0, 0.0, 6.0};
        std::vector<PipelinePoint> dup = {
            {3.0, 3.0, 10.0},
            {3.0, 3.0, 20.0},
        };
        auto r = grid_minimum_curvature(dup, cfg, job);
        REQUIRE(r.has_value());
        REQUIRE(r->constrained_nodes == 1u);
        REQUIRE(std::abs(r->grid.at(3, 3) - 15.0) < 1e-12);
    }

    // Degenerate small grids (< 3 rows or cols) succeed without dividing by zero.
    for (auto [nr, nc] : std::vector<std::pair<uint64_t, uint64_t>>{{1, 1}, {2, 2}, {2, 5}}) {
        MinCurvatureConfig cfg;
        cfg.geom = GridGeometry{nr, nc, 0.0, 4.0, 0.0, 4.0};
        std::vector<PipelinePoint> pts = {{0.0, 0.0, 7.0}};
        auto r = grid_minimum_curvature(pts, cfg, job);
        REQUIRE(r.has_value());
        REQUIRE(r->converged);
        REQUIRE(r->iterations == 0);
        REQUIRE(r->grid.at(0, 0) == 7.0);
    }

    // Invalid configurations => InvalidArgument.
    {
        MinCurvatureConfig base;
        base.geom = GridGeometry{9, 9, 0.0, 8.0, 0.0, 8.0};
        std::vector<PipelinePoint> pts = {{4.0, 4.0, 1.0}};

        auto check_bad = [&](auto mutator) {
            MinCurvatureConfig c = base;
            mutator(c);
            auto r = grid_minimum_curvature(pts, c, job);
            REQUIRE_FALSE(r.has_value());
            REQUIRE(r.error().code == ErrorCode::InvalidArgument);
        };
        check_bad([](auto& c) { c.geom.rows = 0; });
        check_bad([](auto& c) { c.internal_tension = -0.01; });
        check_bad([](auto& c) { c.internal_tension = 1.01; });
        check_bad([](auto& c) { c.internal_tension = std::numeric_limits<double>::quiet_NaN(); });
        check_bad([](auto& c) { c.boundary_tension = -0.1; });
        check_bad([](auto& c) { c.boundary_tension = 1.5; });
        check_bad([](auto& c) { c.omega = 0.0; });
        check_bad([](auto& c) { c.omega = 2.0; });
        check_bad([](auto& c) { c.tolerance = -1e-6; });
        check_bad([](auto& c) { c.tolerance = std::numeric_limits<double>::infinity(); });
        check_bad([](auto& c) { c.max_iterations = 0; });
        check_bad([](auto& c) { c.breakline_tolerance = -1.0; });
    }

    // Solver size mismatches => InvalidArgument.
    {
        const GridGeometry g{5, 5, 0.0, 4.0, 0.0, 4.0};
        std::vector<double> u(25, 0.0);
        std::vector<uint8_t> bad_mask(10, 0);
        std::vector<double> bad_val(10, 0.0);
        MinCurvatureSolverConfig sc;
        REQUIRE(solve_mincurvature_pde(g, u, bad_mask, {}, sc, job).error().code ==
                ErrorCode::InvalidArgument);
        REQUIRE(solve_mincurvature_pde(g, u, {}, bad_val, sc, job).error().code ==
                ErrorCode::InvalidArgument);
        std::vector<double> short_u(5, 0.0);
        REQUIRE(solve_mincurvature_pde(g, short_u, {}, {}, sc, job).error().code ==
                ErrorCode::InvalidArgument);
    }

    // Non-converged return (max_iterations = 1).
    {
        HarmonicProblem p = make_harmonic_problem(17, 17);
        MinCurvatureSolverConfig sc;
        sc.tolerance = 1e-12;
        sc.max_iterations = 1;
        sc.multi_lattice = false;
        sc.threads = 1;
        auto st = solve_mincurvature_pde(p.geom, p.u, p.mask, p.exact, sc, job);
        REQUIRE(st.has_value());
        REQUIRE_FALSE(st->converged);
        REQUIRE(st->iterations == 1);
    }

    // Implicit fixed_values (empty span uses current u at fixed nodes).
    {
        HarmonicProblem p = make_harmonic_problem(9, 9);
        MinCurvatureSolverConfig sc;
        sc.omega = 1.6;
        sc.tolerance = 1e-9;
        sc.max_iterations = 3000;
        sc.multi_lattice = false;
        sc.threads = 1;
        auto st = solve_mincurvature_pde(p.geom, p.u, p.mask, {}, sc, job);
        REQUIRE(st.has_value());
        REQUIRE(st->converged);
        REQUIRE(max_abs_diff(p.u, p.exact) < 1e-6);
    }
}

// =============================================================================
//  9. Cancellation & progress via JobContext
// =============================================================================
TEST_CASE("T-041 JobContext cancellation and progress reporting") {
    const std::vector<PipelinePoint> pts = {
        {0.0, 0.0, 0.0}, {10.0, 0.0, 2.0}, {0.0, 10.0, 1.0},
        {10.0, 10.0, 3.0}, {5.0, 5.0, 20.0},
    };
    MinCurvatureConfig cfg;
    cfg.geom = GridGeometry{25, 25, 0.0, 10.0, 0.0, 10.0};
    cfg.max_iterations = 50000;
    cfg.tolerance = 1e-12;

    // Pre-cancelled.
    {
        JobContext job;
        job.request_cancel();
        auto r = grid_minimum_curvature(pts, cfg, job);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::Cancelled);

        HarmonicProblem p = make_harmonic_problem(9, 9);
        MinCurvatureSolverConfig sc;
        auto s = solve_mincurvature_pde(p.geom, p.u, p.mask, p.exact, sc, job);
        REQUIRE_FALSE(s.has_value());
        REQUIRE(s.error().code == ErrorCode::Cancelled);
    }

    // Mid-solve cancellation (both sequential and parallel).
    for (uint32_t th : {1u, 4u}) {
        JobContext job;
        HarmonicProblem p = make_harmonic_problem(33, 33);
        MinCurvatureSolverConfig sc;
        sc.omega = 1.5;
        sc.tolerance = 1e-15;
        sc.max_iterations = 200000;
        sc.multi_lattice = false;
        sc.threads = th;

        std::atomic<bool> started{false};
        std::thread canceller([&]() {
            while (!started.load(std::memory_order_relaxed)) std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            job.request_cancel();
        });
        started.store(true, std::memory_order_relaxed);
        auto st = solve_mincurvature_pde(p.geom, p.u, p.mask, p.exact, sc, job);
        canceller.join();

        REQUIRE_FALSE(st.has_value());
        REQUIRE(st.error().code == ErrorCode::Cancelled);
    }

    // Progress callback fires with 0.0 and 1.0 under stage "mincurv".
    {
        JobContext job(2);  // threads == 0 should respect job.max_threads()
        std::vector<double> fracs;
        std::string last_stage;
        job.set_progress_callback([&](double f, std::string_view stage) {
            fracs.push_back(f);
            last_stage = std::string(stage);
        });
        cfg.tolerance = 1e-5;
        cfg.max_iterations = 2000;
        cfg.threads = 0;
        auto r = grid_minimum_curvature(pts, cfg, job);
        REQUIRE(r.has_value());
        REQUIRE(fracs.size() >= 2u);
        REQUIRE(fracs.front() == 0.0);
        REQUIRE(fracs.back() == 1.0);
        REQUIRE(last_stage == "mincurv");
    }
}
