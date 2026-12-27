// =============================================================================
//  tests/unit/test_t-042.cpp — Task T-042: Radial Basis Function (RBF), 5 exact
//  kernels (MQ, IMQ, Multilog, NatCubic, TPS) + auto R^2 default.
// =============================================================================

#include "grid_rbf.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using Catch::Approx;
using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::Point2D;

namespace {

double franke(double x, double y) {
    return 0.75 * std::exp(-(9.0 * x - 2.0) * (9.0 * x - 2.0) / 4.0 -
                           (9.0 * y - 2.0) * (9.0 * y - 2.0) / 4.0) +
           0.75 * std::exp(-(9.0 * x + 1.0) * (9.0 * x + 1.0) / 49.0 -
                           (9.0 * y + 1.0) / 10.0) +
           0.50 * std::exp(-(9.0 * x - 7.0) * (9.0 * x - 7.0) / 4.0 -
                           (9.0 * y - 3.0) * (9.0 * y - 3.0) / 4.0) -
           0.20 * std::exp(-(9.0 * x - 4.0) * (9.0 * x - 4.0) -
                           (9.0 * y - 7.0) * (9.0 * y - 7.0));
}

std::vector<PipelinePoint> franke_samples(size_t n) {
    // Deterministic quasi-random scatter over the unit square.
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(n);
        const double x = std::fmod(0.7548776662466927 * static_cast<double>(i + 1), 1.0);
        const double y = std::fmod(0.5698402909980532 * static_cast<double>(i + 1), 1.0);
        (void)t;
        pts.push_back(PipelinePoint{x, y, franke(x, y)});
    }
    return pts;
}

GridGeometry make_geom() {
    GridGeometry g;
    g.rows = 21;
    g.cols = 21;
    g.xmin = 0.0;
    g.xmax = 1.0;
    g.ymin = 0.0;
    g.ymax = 1.0;
    return g;
}

} // namespace

// -----------------------------------------------------------------------------
//  Kernels exact values
// -----------------------------------------------------------------------------
TEST_CASE("T-042 kernel formulas are exact", "[t042][kernel]") {
    const double r2 = 0.25;
    const double h2 = 2.0;
    const double s = h2 + r2;
    REQUIRE(rbf_kernel_value(h2, r2, RbfKernel::Multiquadric) == Approx(std::sqrt(s)));
    REQUIRE(rbf_kernel_value(h2, r2, RbfKernel::InverseMultiquadric) == Approx(1.0 / std::sqrt(s)));
    REQUIRE(rbf_kernel_value(h2, r2, RbfKernel::Multilog) == Approx(std::log(s)));
    REQUIRE(rbf_kernel_value(h2, r2, RbfKernel::NaturalCubic) == Approx(s * std::sqrt(s)));
    REQUIRE(rbf_kernel_value(h2, r2, RbfKernel::ThinPlateSpline) == Approx(s * std::log(s)));

    // TPS at zero distance with R^2 == 0 must be exactly 0.
    REQUIRE(rbf_kernel_value(0.0, 0.0, RbfKernel::ThinPlateSpline) == 0.0);
    // TPS with R^2 > 0 at zero distance is R^2 * ln(R^2).
    REQUIRE(rbf_kernel_value(0.0, r2, RbfKernel::ThinPlateSpline) == Approx(r2 * std::log(r2)));
}

TEST_CASE("T-042 kernel names round-trip", "[t042][kernel]") {
    const RbfKernel all[] = {RbfKernel::Multiquadric, RbfKernel::InverseMultiquadric,
                             RbfKernel::Multilog, RbfKernel::NaturalCubic,
                             RbfKernel::ThinPlateSpline};
    for (RbfKernel k : all) {
        RbfKernel out = RbfKernel::Multilog;
        REQUIRE(rbf_kernel_from_name(rbf_kernel_name(k), out));
        REQUIRE(out == k);
    }
    RbfKernel out{};
    REQUIRE(rbf_kernel_from_name("imq", out));
    REQUIRE(out == RbfKernel::InverseMultiquadric);
    REQUIRE(rbf_kernel_from_name("natcubic", out));
    REQUIRE(out == RbfKernel::NaturalCubic);
    REQUIRE_FALSE(rbf_kernel_from_name("bogus", out));
}

// -----------------------------------------------------------------------------
//  Automatic R^2 default
// -----------------------------------------------------------------------------
TEST_CASE("T-042 automatic R^2 default is L_diag^2 / (25 n)", "[t042][auto_r2]") {
    const auto pts = franke_samples(100);
    // Diagonal squared of the actual sample bounding box.
    double xmin = 1e300, xmax = -1e300, ymin = 1e300, ymax = -1e300;
    for (const auto& p : pts) {
        xmin = std::min(xmin, p.x);
        xmax = std::max(xmax, p.x);
        ymin = std::min(ymin, p.y);
        ymax = std::max(ymax, p.y);
    }
    const double l_diag2 = (xmax - xmin) * (xmax - xmin) + (ymax - ymin) * (ymax - ymin);
    const double expected = l_diag2 / (25.0 * 100.0);
    const double expected_formula = 2.0 / (25.0 * 100.0);

    auto r = rbf_auto_r_squared(2.0, 100);
    REQUIRE(r.has_value());
    REQUIRE(*r == Approx(expected_formula).epsilon(1e-15));

    // Fitted model (auto) reports the same shaping parameter.
    for (RbfKernel k : {RbfKernel::Multiquadric, RbfKernel::InverseMultiquadric,
                        RbfKernel::Multilog, RbfKernel::NaturalCubic,
                        RbfKernel::ThinPlateSpline}) {
        RbfConfig cfg;
        cfg.kernel = k;
        REQUIRE(cfg.auto_r_squared);
        auto fit = fit_rbf(pts, cfg);
        REQUIRE(fit.has_value());
        REQUIRE(fit->r_squared == Approx(expected).epsilon(1e-15));
        REQUIRE(fit->sample_count() == 100);
    }

    // Disabling auto uses the provided value.
    RbfConfig cfg;
    cfg.kernel = RbfKernel::Multiquadric;
    cfg.auto_r_squared = false;
    cfg.r_squared = 0.5;
    auto fit = fit_rbf(pts, cfg);
    REQUIRE(fit.has_value());
    REQUIRE(fit->r_squared == Approx(0.5));

    // Invalid auto inputs.
    REQUIRE_FALSE(rbf_auto_r_squared(-1.0, 10).has_value());
    REQUIRE_FALSE(rbf_auto_r_squared(2.0, 0).has_value());
}

// -----------------------------------------------------------------------------
//  G-01: all 5 kernels exact < 1e-9 at data points
// -----------------------------------------------------------------------------
TEST_CASE("T-042 G-01 all 5 kernels are exact (< 1e-9) at data points", "[t042][g01]") {
    const auto pts = franke_samples(100);
    const double tol = 1e-9;

    const RbfKernel kernels[] = {RbfKernel::Multiquadric, RbfKernel::InverseMultiquadric,
                                 RbfKernel::Multilog, RbfKernel::NaturalCubic,
                                 RbfKernel::ThinPlateSpline};
    for (RbfKernel k : kernels) {
        INFO("kernel=" << rbf_kernel_name(k));
        RbfConfig cfg;
        cfg.kernel = k;
        auto fit = fit_rbf(pts, cfg);
        REQUIRE(fit.has_value());
        REQUIRE(fit->max_fit_residual < tol);

        // Evaluate at every sample through the model.
        for (const auto& p : pts) {
            const double v = fit->evaluate(p.x, p.y);
            REQUIRE(std::fabs(v - p.z) < tol);
        }

        // And through the batch evaluate API.
        std::vector<Point2D> q;
        q.reserve(pts.size());
        for (const auto& p : pts) q.push_back(Point2D{p.x, p.y});
        auto vals = evaluate_rbf(*fit, q);
        REQUIRE(vals.has_value());
        REQUIRE(vals->size() == pts.size());
        double worst = 0.0;
        for (size_t i = 0; i < pts.size(); ++i) {
            worst = std::max(worst, std::fabs((*vals)[i] - pts[i].z));
        }
        REQUIRE(worst < tol);
    }
}

TEST_CASE("T-042 G-01 exactness with explicit R^2 including TPS at R^2 = 0", "[t042][g01]") {
    const auto pts = franke_samples(60);
    const double tol = 1e-9;

    // TPS with R^2 == 0 (pure thin plate spline).
    {
        RbfConfig cfg;
        cfg.kernel = RbfKernel::ThinPlateSpline;
        cfg.auto_r_squared = false;
        cfg.r_squared = 0.0;
        auto fit = fit_rbf(pts, cfg);
        REQUIRE(fit.has_value());
        for (const auto& p : pts) {
            REQUIRE(std::fabs(fit->evaluate(p.x, p.y) - p.z) < tol);
        }
    }
    // All other kernels with explicit R^2.
    for (RbfKernel k : {RbfKernel::Multiquadric, RbfKernel::InverseMultiquadric,
                        RbfKernel::Multilog, RbfKernel::NaturalCubic}) {
        INFO("kernel=" << rbf_kernel_name(k));
        RbfConfig cfg;
        cfg.kernel = k;
        cfg.auto_r_squared = false;
        cfg.r_squared = 0.01;
        auto fit = fit_rbf(pts, cfg);
        REQUIRE(fit.has_value());
        for (const auto& p : pts) {
            REQUIRE(std::fabs(fit->evaluate(p.x, p.y) - p.z) < tol);
        }
    }
}

// -----------------------------------------------------------------------------
//  Grid rasterization
// -----------------------------------------------------------------------------
TEST_CASE("T-042 grid_rbf rasterizes and matches spot evaluations", "[t042][grid]") {
    const auto pts = franke_samples(50);
    const GridGeometry geom = make_geom();

    RbfConfig cfg;
    cfg.kernel = RbfKernel::Multiquadric;
    auto grid = grid_rbf(pts, geom, cfg);
    REQUIRE(grid.has_value());
    REQUIRE(grid->has_consistent_size());
    REQUIRE(grid->geom.rows == 21);
    REQUIRE(grid->geom.cols == 21);
    REQUIRE(grid->nodata_count == 0);

    // Row 0 is ymin, col 0 is xmin; corners match the model exactly.
    auto model = fit_rbf(pts, cfg);
    REQUIRE(model.has_value());
    REQUIRE(grid->at(0, 0) == Approx(model->evaluate(0.0, 0.0)).epsilon(1e-14));
    REQUIRE(grid->at(20, 20) == Approx(model->evaluate(1.0, 1.0)).epsilon(1e-14));
    REQUIRE(grid->at(10, 5) == Approx(model->evaluate(0.25, 0.5)).epsilon(1e-14));

    // Extents are populated.
    REQUIRE(grid->zmin <= grid->zmax);
}

// -----------------------------------------------------------------------------
//  Error handling
// -----------------------------------------------------------------------------
TEST_CASE("T-042 error paths", "[t042][errors]") {
    // No samples.
    {
        std::vector<PipelinePoint> none;
        auto fit = fit_rbf(none);
        REQUIRE_FALSE(fit.has_value());
        REQUIRE(fit.error().code == ErrorCode::InvalidArgument);
    }
    // Non-finite sample.
    {
        std::vector<PipelinePoint> pts = {{0.0, 0.0, 1.0},
                                          {1.0, std::nan(""), 2.0},
                                          {2.0, 1.0, 3.0}};
        auto fit = fit_rbf(pts);
        REQUIRE_FALSE(fit.has_value());
        REQUIRE(fit.error().code == ErrorCode::InvalidArgument);
    }
    // Duplicate location -> invalid.
    {
        std::vector<PipelinePoint> pts = {{0.0, 0.0, 1.0}, {0.0, 0.0, 2.0}, {1.0, 1.0, 3.0}};
        auto fit = fit_rbf(pts);
        REQUIRE_FALSE(fit.has_value());
        REQUIRE(fit.error().code == ErrorCode::InvalidArgument);
    }
    // Negative R^2 rejected.
    {
        const auto pts = franke_samples(10);
        RbfConfig cfg;
        cfg.auto_r_squared = false;
        cfg.r_squared = -0.1;
        auto fit = fit_rbf(pts, cfg);
        REQUIRE_FALSE(fit.has_value());
        REQUIRE(fit.error().code == ErrorCode::InvalidArgument);
    }
    // R^2 == 0 rejected for non-TPS kernels.
    {
        const auto pts = franke_samples(10);
        for (RbfKernel k : {RbfKernel::Multiquadric, RbfKernel::InverseMultiquadric,
                            RbfKernel::Multilog, RbfKernel::NaturalCubic}) {
            RbfConfig cfg;
            cfg.kernel = k;
            cfg.auto_r_squared = false;
            cfg.r_squared = 0.0;
            auto fit = fit_rbf(pts, cfg);
            REQUIRE_FALSE(fit.has_value());
            REQUIRE(fit.error().code == ErrorCode::InvalidArgument);
        }
    }
    // Invalid grid geometry.
    {
        const auto pts = franke_samples(10);
        GridGeometry bad;
        bad.rows = 0;
        bad.cols = 10;
        auto grid = grid_rbf(pts, bad);
        REQUIRE_FALSE(grid.has_value());
        REQUIRE(grid.error().code == ErrorCode::InvalidArgument);
    }
    // Unfitted model.
    {
        RbfModel empty;
        std::vector<Point2D> q = {{0.0, 0.0}};
        auto vals = evaluate_rbf(empty, q);
        REQUIRE_FALSE(vals.has_value());
        REQUIRE(vals.error().code == ErrorCode::InvalidArgument);
    }
}

TEST_CASE("T-042 single sample interpolates exactly", "[t042][edge]") {
    std::vector<PipelinePoint> pts = {{0.5, 0.5, 3.25}};
    for (RbfKernel k : {RbfKernel::Multiquadric, RbfKernel::InverseMultiquadric,
                        RbfKernel::Multilog, RbfKernel::NaturalCubic,
                        RbfKernel::ThinPlateSpline}) {
        INFO("kernel=" << rbf_kernel_name(k));
        RbfConfig cfg;
        cfg.kernel = k;
        cfg.auto_r_squared = false;
        cfg.r_squared = 2.0;
        auto fit = fit_rbf(pts, cfg);
        REQUIRE(fit.has_value());
        REQUIRE(std::fabs(fit->evaluate(0.5, 0.5) - 3.25) < 1e-12);
    }
}
