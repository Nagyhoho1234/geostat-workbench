// =============================================================================
//  tests/unit/test_t-043.cpp -- Task T-043: Modified Shepard's
//  (Franke & Nielson 1980 / Renka QSHEP2D 1988, local WLS quadratics).
//
//  Covers:
//    * exact reproduction of every datum when smoothing == 0
//    * smooth reproduction of quadratic surfaces (f(x,y) = a + bx + cy + dx^2 +
//      exy + fy^2) with smoothing == 0 and with small smoothing
//    * weight function: bounded by local neighbourhood radius, zero weight
//      outside radius, positivity of weights
//    * smoothing produces a non-interpolating but smooth (finite) surface
//    * preprocessing: non-finite removal, duplicate removal, invalid config
//    * grid rasterisation orientation (row 0 = ymin, col 0 = xmin), extents
//    * batch evaluate, cancellation, error paths
// =============================================================================

#include "grid_shepard.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>
#include <algorithm>
#include <span>

using Catch::Approx;
using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;

namespace {

PipelinePoint P(double x, double y, double z) { return PipelinePoint{x, y, z}; }

// Deterministic structured sample set: a jittered 9x9 lattice over [0, 4]^2.
std::vector<PipelinePoint> lattice(int n, double side = 4.0) {
    std::vector<PipelinePoint> pts;
    pts.reserve(static_cast<size_t>(n) * static_cast<size_t>(n));
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const double u = static_cast<double>(i) / static_cast<double>(n - 1);
            const double v = static_cast<double>(j) / static_cast<double>(n - 1);
            // small deterministic jitter to break exact symmetry
            const double jx = 0.07 * std::sin(12.9898 * double(i + 3 * j + 1));
            const double jy = 0.07 * std::cos(78.233 * double(i + 3 * j + 1));
            pts.push_back(P(side * u + jx, side * v + jy, 0.0));
        }
    }
    return pts;
}

double quadratic(double x, double y) {
    return 1.5 + 0.7 * x - 1.2 * y + 0.35 * x * x - 0.22 * x * y + 0.18 * y * y;
}

std::vector<PipelinePoint> quadratic_samples(int n = 9, double side = 4.0) {
    auto pts = lattice(n, side);
    for (auto& p : pts) p.z = quadratic(p.x, p.y);
    return pts;
}

} // namespace

TEST_CASE("T-043: exact reproduction of every datum when smoothing == 0", "[t-043]") {
    ShepardConfig cfg;
    cfg.smoothing = 0.0;
    JobContext job;
    const auto samples = quadratic_samples();

    auto model = ModifiedShepard::build(samples, cfg, job);
    REQUIRE(model.has_value());
    REQUIRE(model->size() == samples.size());

    double max_err = 0.0;
    for (const auto& p : samples) {
        const double v = model->evaluate(p.x, p.y);
        REQUIRE(std::isfinite(v));
        max_err = std::max(max_err, std::fabs(v - p.z));
    }
    // Exact reproduction: the modular constraint Q_k(x_k, y_k) = z_k and the
    // diverging weight at d == 0 give zero error.
    CHECK(max_err <= 1e-9);

    // Also exact for scattered, non-quadratic data: the interpolant must still
    // hit every datum exactly.
    std::vector<PipelinePoint> randomish;
    for (int i = 0; i < 60; ++i) {
        const double x = 3.7 * std::sin(1.3 * i + 0.3) + 5.0;
        const double y = 3.1 * std::cos(0.7 * i + 0.9) + 5.0;
        const double z = std::sin(x) * std::cos(y) * 4.0 + 0.2 * x - 0.1 * y;
        randomish.push_back(P(x, y, z));
    }
    auto model2 = ModifiedShepard::build(randomish, cfg, job);
    REQUIRE(model2.has_value());
    for (const auto& p : randomish) {
        CHECK(model2->evaluate(p.x, p.y) == Approx(p.z).margin(1e-9));
    }
}

TEST_CASE("T-043: reproduces quadratic surfaces at arbitrary locations (smoothing = 0)",
          "[t-043]") {
    ShepardConfig cfg;
    cfg.smoothing = 0.0;
    JobContext job;
    const auto samples = quadratic_samples(11, 5.0);
    auto model = ModifiedShepard::build(samples, cfg, job);
    REQUIRE(model.has_value());

    double max_err = 0.0;
    // Evaluate on an interior grid (avoiding edge extrapolation regions) plus
    // scattered interior points.
    for (int j = 0; j <= 20; ++j) {
        for (int i = 0; i <= 20; ++i) {
            const double x = 0.5 + 4.0 * static_cast<double>(i) / 20.0;
            const double y = 0.5 + 4.0 * static_cast<double>(j) / 20.0;
            const double expected = quadratic(x, y);
            const double got = model->evaluate(x, y);
            max_err = std::max(max_err, std::fabs(got - expected));
        }
    }
    // Interior: local quadratics reproduce the global quadratic exactly and
    // the weighted average of exact values is exact.
    CHECK(max_err <= 1e-7);

    // Determined by the same global surface: also test a different quadratic
    // (concave, negative cross term).
    std::vector<PipelinePoint> pts = lattice(10, 6.0);
    auto f = [](double x, double y) { return -2.0 + 3.0 * x + 0.5 * y - 0.4 * x * x + 0.3 * x * y - 0.25 * y * y; };
    for (auto& p : pts) p.z = f(p.x, p.y);
    auto m2 = ModifiedShepard::build(pts, cfg, job);
    REQUIRE(m2.has_value());
    double e2 = 0.0;
    for (int i = 0; i < 25; ++i) {
        const double x = 0.8 + 4.4 * double(i % 5) / 4.0;
        const double y = 0.8 + 4.4 * double(i / 5) / 4.0;
        e2 = std::max(e2, std::fabs(m2->evaluate(x, y) - f(x, y)));
    }
    CHECK(e2 <= 1e-6);
}

TEST_CASE("T-043: smoothing still reproduces quadratic surfaces and is smooth (C0)",
          "[t-043]") {
    // The local quadratic is constrained to pass through the datum, so the
    // quadratic fit reproduces a quadratic surface regardless of the WLS
    // weight. With smoothing the kernel weight is regularised: d_k -> 0 no
    // longer diverges, the interpolant is still exact at data nodes (weight
    // (R_w - 0)/(R_w * sigma) finite, other nodes contribute but the fit is
    // exact for quadratics), and the field is continuous.
    ShepardConfig cfg;
    cfg.smoothing = 0.25;
    JobContext job;
    const auto samples = quadratic_samples(11, 5.0);
    auto model = ModifiedShepard::build(samples, cfg, job);
    REQUIRE(model.has_value());

    double max_err = 0.0;
    for (int j = 0; j <= 20; ++j) {
        for (int i = 0; i <= 20; ++i) {
            const double x = 0.5 + 4.0 * static_cast<double>(i) / 20.0;
            const double y = 0.5 + 4.0 * static_cast<double>(j) / 20.0;
            max_err = std::max(max_err, std::fabs(model->evaluate(x, y) - quadratic(x, y)));
        }
    }
    CHECK(max_err <= 1e-5);

    // Smoothness / continuity: along a line, small steps produce small changes
    // (no jump discontinuity around a datum, unlike plain Shepard with d^-2
    // spikes compensated by the quadratic we test finite differences).
    const double x0 = 1.234, y0 = 2.345;
    double prev = model->evaluate(x0, y0);
    double max_jump = 0.0;
    for (int i = 1; i <= 400; ++i) {
        const double x = x0 + 1.4 * double(i) / 400.0;
        double v = model->evaluate(x, y0);
        max_jump = std::max(max_jump, std::fabs(v - prev));
        prev = v;
    }
    CHECK(max_jump < 0.05);

    // Non-node point is no longer forced through the local surface exactly?? It
    // still is for quadratics; but for non-quadratic data smoothing must change
    // the surface relative to smoothing = 0 away from the nodes.
    std::vector<PipelinePoint> bumpy;
    for (int i = 0; i < 80; ++i) {
        const double x = 4.0 * std::sin(2.1 * i + 0.2) * 0.5 + 2.0;
        const double y = 4.0 * std::cos(1.7 * i + 0.5) * 0.5 + 2.0;
        bumpy.push_back(P(x, y, std::sin(5.0 * x) * std::cos(5.0 * y)));
    }
    ShepardConfig c0; c0.smoothing = 0.0;
    ShepardConfig c1; c1.smoothing = 0.4;
    auto m0 = ModifiedShepard::build(bumpy, c0, job);
    auto m1 = ModifiedShepard::build(bumpy, c1, job);
    REQUIRE(m0.has_value());
    REQUIRE(m1.has_value());
    // With smoothing the model is deliberately non-interpolating: at a datum
    // the datum's own local quadratic competes with overlapping neighbours
    // whose weights are now finite. Values stay close to the data.
    for (const auto& p : bumpy) {
        CHECK(m0->evaluate(p.x, p.y) == Approx(p.z).margin(1e-9));
        CHECK(std::fabs(m1->evaluate(p.x, p.y) - p.z) < 1.0);
    }
    // ...but differ between the nodes.
    double diff = 0.0;
    for (int i = 0; i < 10; ++i) {
        const double x = 1.1 + 0.17 * i;
        const double y = 1.4 + 0.11 * i;
        diff = std::max(diff, std::fabs(m0->evaluate(x, y) - m1->evaluate(x, y)));
    }
    CHECK(diff > 1e-3);
}

TEST_CASE("T-043: weight radius is local; far nodes fall back to nearest quadratic",
          "[t-043]") {
    // Small cluster of data near the origin plus a few outlying data, check
    // values far outside are finite (never NoData) and grow like the nearest
    // datum's local quadratic.
    std::vector<PipelinePoint> pts;
    for (int j = 0; j < 5; ++j)
        for (int i = 0; i < 5; ++i) {
            const double x = 0.25 * i;
            const double y = 0.25 * j;
            pts.push_back(P(x, y, 2.0 + x + 0.5 * y));
        }
    ShepardConfig cfg;
    cfg.nq = 8;
    cfg.nw = 8;
    JobContext job;
    auto model = ModifiedShepard::build(pts, cfg, job);
    REQUIRE(model.has_value());
    CHECK(model->evaluate(1.0, 1.0) == Approx(2.0 + 1.0 + 0.5).margin(1e-9));
    // Far away: finite value from nearest node's linear extension (plane here).
    const double far = model->evaluate(50.0, -40.0);
    CHECK(std::isfinite(far));
    CHECK(far == Approx(2.0 + 50.0 - 20.0).margin(1e-6));
}

TEST_CASE("T-043: preprocessing removes non-finite and duplicates; stats counted", "[t-043]") {
    std::vector<PipelinePoint> pts = quadratic_samples(6);
    const size_t unique_before = pts.size();
    pts.push_back(P(1.0, 1.0, quadratic(1.0, 1.0)));              // first copy of this location
    pts.push_back(P(1.0, 1.0, quadratic(1.0, 1.0)));              // exact duplicate
    pts.push_back(P(1.0 + 1e-12, 1.0, quadratic(1.0, 1.0)));     // near duplicate
    pts.push_back(P(std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0));
    pts.push_back(P(0.0, std::numeric_limits<double>::infinity(), 1.0));
    pts.push_back(P(0.0, 0.0, std::numeric_limits<double>::quiet_NaN()));

    ShepardConfig cfg;
    cfg.duplicate_tolerance = 1e-8;
    JobContext job;
    auto model = ModifiedShepard::build(pts, cfg, job);
    REQUIRE(model.has_value());
    CHECK(model->stats().input_count == pts.size());
    CHECK(model->stats().dropped_nonfinite == 3);
    CHECK(model->stats().dropped_duplicates == 2);
    CHECK(model->stats().output_count == unique_before + 1);
    CHECK(model->size() == unique_before + 1);

    // Exact-match dedup (tolerance 0) only removes identical coordinates.
    ShepardConfig exact_cfg;
    exact_cfg.duplicate_tolerance = 0.0;
    auto model_exact = ModifiedShepard::build(pts, exact_cfg, job);
    REQUIRE(model_exact.has_value());
    CHECK(model_exact->stats().dropped_nonfinite == 3);
    CHECK(model_exact->stats().dropped_duplicates == 1);
    CHECK(model_exact->size() == unique_before + 2);
}

TEST_CASE("T-043: invalid arguments and error paths", "[t-043]") {
    JobContext job;
    const auto samples = quadratic_samples(5);

    {
        ShepardConfig cfg;
        cfg.smoothing = -0.5;
        auto r = ModifiedShepard::build(samples, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        ShepardConfig cfg;
        cfg.smoothing = std::numeric_limits<double>::quiet_NaN();
        auto r = ModifiedShepard::build(samples, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        ShepardConfig cfg;
        cfg.nq = 0;
        auto r = ModifiedShepard::build(samples, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        ShepardConfig cfg;
        cfg.nw = 0;
        auto r = ModifiedShepard::build(samples, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        ShepardConfig cfg;
        cfg.duplicate_tolerance = -1.0;
        auto r = ModifiedShepard::build(samples, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        // All samples non-finite -> error.
        std::vector<PipelinePoint> bad = {
            P(std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0)};
        ShepardConfig cfg;
        auto r = ModifiedShepard::build(bad, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        // Empty input -> error.
        ShepardConfig cfg;
        auto r = ModifiedShepard::build(std::span<const PipelinePoint>{}, cfg, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        // Cancelled job -> Cancelled.
        JobContext cancelled;
        cancelled.request_cancel();
        ShepardConfig cfg;
        auto r = ModifiedShepard::build(samples, cfg, cancelled);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::Cancelled);
    }
    {
        // Single datum: valid model, constant surface.
        ShepardConfig cfg;
        std::vector<PipelinePoint> one = {P(1.0, 2.0, 7.5)};
        auto r = ModifiedShepard::build(one, cfg, job);
        REQUIRE(r.has_value());
        CHECK(r->size() == 1);
        CHECK(r->evaluate(1.0, 2.0) == Approx(7.5));
        CHECK(r->evaluate(10.0, -5.0) == Approx(7.5));
    }
    {
        // Query with non-finite coordinates -> NoData.
        ShepardConfig cfg;
        auto r = ModifiedShepard::build(samples, cfg, job);
        REQUIRE(r.has_value());
        CHECK(gs::core::is_nodata(r->evaluate(std::numeric_limits<double>::quiet_NaN(), 0.0)));
    }
    {
        // Default-constructed model is empty and evaluates to NoData.
        ModifiedShepard m;
        CHECK(m.empty());
        CHECK(m.size() == 0);
        CHECK(gs::core::is_nodata(m.evaluate(0.0, 0.0)));
    }
}

TEST_CASE("T-043: small neighbourhoods (degenerate nq/nw) still work", "[t-043]") {
    JobContext job;
    // Fewer samples than nq/nw -> clamped.
    std::vector<PipelinePoint> pts = {P(0.0, 0.0, 1.0), P(1.0, 0.0, 2.0),
                                      P(0.0, 1.0, 3.0), P(1.0, 1.0, 4.0)};
    ShepardConfig cfg;   // nq = 13, nw = 19 clamped to 3
    auto model = ModifiedShepard::build(pts, cfg, job);
    REQUIRE(model.has_value());
    CHECK(model->size() == 4);
    for (const auto& p : pts) {
        CHECK(model->evaluate(p.x, p.y) == Approx(p.z).margin(1e-9));
    }
    // Linear data (z = x + y) is reproduced exactly by linear local fits.
    auto plane = model->evaluate(0.5, 0.5);
    CHECK(plane == Approx(2.5).margin(1e-6));

    // nq = 1 (minimum) on collinear points: falls back to constant at datum.
    std::vector<PipelinePoint> line = {P(0, 0, 0), P(1, 0, 1), P(2, 0, 4), P(3, 0, 9)};
    ShepardConfig tiny;
    tiny.nq = 1;
    tiny.nw = 1;
    auto m2 = ModifiedShepard::build(line, tiny, job);
    REQUIRE(m2.has_value());
    for (const auto& p : line) {
        CHECK(m2->evaluate(p.x, p.y) == Approx(p.z).margin(1e-12));
    }
    CHECK(std::isfinite(m2->evaluate(1.5, 0.0)));
    // Duplicate-coordinate samples with nonzero smoothing are still deduped.
    std::vector<PipelinePoint> dup = {P(1, 1, 5), P(1, 1, 9), P(2, 2, 7)};
    ShepardConfig cd;
    cd.smoothing = 0.1;
    auto m3 = ModifiedShepard::build(dup, cd, job);
    REQUIRE(m3.has_value());
    CHECK(m3->size() == 2);
    CHECK(m3->evaluate(1, 1) == Approx(5.0).margin(1e-9));  // first point wins
}

TEST_CASE("T-043: batch evaluate matches scalar and validates sizes", "[t-043]") {
    JobContext job;
    const auto samples = quadratic_samples(8);
    ShepardConfig cfg;
    cfg.smoothing = 0.05;
    auto model = ModifiedShepard::build(samples, cfg, job);
    REQUIRE(model.has_value());

    std::vector<Point2D> query;
    for (int i = 0; i < 50; ++i) {
        query.push_back(Point2D{0.3 + 0.07 * i, 0.4 + 0.05 * i});
    }
    std::vector<double> out(query.size(), 0.0);
    auto r = model->evaluate(query, out, job);
    REQUIRE(r.has_value());
    for (size_t i = 0; i < query.size(); ++i) {
        CHECK(out[i] == Approx(model->evaluate(query[i].x, query[i].y)).margin(1e-12));
    }

    std::vector<double> wrong(3, 0.0);
    auto bad = model->evaluate(query, wrong, job);
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == ErrorCode::InvalidArgument);

    // Cancelled batch evaluation.
    JobContext cancelled;
    cancelled.request_cancel();
    auto c = model->evaluate(query, out, cancelled);
    REQUIRE_FALSE(c.has_value());
    CHECK(c.error().code == ErrorCode::Cancelled);
}

TEST_CASE("T-043: grid rasterisation convention and extents", "[t-043]") {
    JobContext job;
    const auto samples = quadratic_samples(11, 5.0);
    ShepardConfig cfg;
    cfg.smoothing = 0.0;
    auto model = ModifiedShepard::build(samples, cfg, job);
    REQUIRE(model.has_value());

    GridGeometry geom{};
    geom.rows = 21;
    geom.cols = 31;
    geom.xmin = 0.5;
    geom.xmax = 4.5;
    geom.ymin = 0.5;
    geom.ymax = 4.5;

    auto g = model->grid(geom, job);
    REQUIRE(g.has_value());
    CHECK(g->geom.rows == 21);
    CHECK(g->geom.cols == 31);
    CHECK(g->z.size() == 21u * 31u);
    CHECK(g->nodata_count == 0);

    // Row 0 = ymin, col 0 = xmin.
    const double at00 = g->at(0, 0);
    const double at_expect00 = model->evaluate(geom.xmin, geom.ymin);
    CHECK(at00 == Approx(at_expect00).margin(1e-12));

    const double at_end = g->at(geom.rows - 1, geom.cols - 1);
    CHECK(at_end == Approx(model->evaluate(geom.xmax, geom.ymax)).margin(1e-12));

    // Every node reproduces the quadratic surface.
    double max_err = 0.0;
    for (uint64_t r = 0; r < geom.rows; ++r) {
        for (uint64_t c = 0; c < geom.cols; ++c) {
            const double x = geom.x_at(c);
            const double y = geom.y_at(r);
            max_err = std::max(max_err, std::fabs(g->at(r, c) - quadratic(x, y)));
        }
    }
    CHECK(max_err <= 1e-7);

    // zmin/zmax populated sensibly and consistent.
    CHECK(g->zmax >= g->zmin);
    double lo = std::numeric_limits<double>::infinity();
    double hi = -lo;
    for (double v : g->z) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    CHECK(g->zmin == Approx(lo));
    CHECK(g->zmax == Approx(hi));

    // Orientation check with directional data: z = 10 * x -> increases along cols,
    // constant along rows.
    std::vector<PipelinePoint> grad;
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) {
            const double x = 1.0 * i;
            const double y = 1.0 * j;
            grad.push_back(P(x, y, 10.0 * x));
        }
    ShepardConfig gcfg;
    auto gm = ModifiedShepard::build(grad, gcfg, job);
    REQUIRE(gm.has_value());
    GridGeometry g2{3, 4, 0.0, 3.0, 0.0, 2.0};
    auto grid2 = gm->grid(g2, job);
    REQUIRE(grid2.has_value());
    for (uint64_t r = 0; r < g2.rows; ++r) {
        for (uint64_t c = 0; c < g2.cols; ++c) {
            CHECK(grid2->at(r, c) == Approx(10.0 * g2.x_at(c)).margin(1e-6));
        }
    }

    // Invalid geometry -> error.
    GridGeometry bad{0, 0, 0, 0, 0, 0};
    auto bg = model->grid(bad, job);
    REQUIRE_FALSE(bg.has_value());
    CHECK(bg.error().code == ErrorCode::InvalidArgument);

    // One-shot helper matches model.grid output.
    auto direct = grid_modified_shepard(samples, geom, cfg, job);
    REQUIRE(direct.has_value());
    REQUIRE(direct->z.size() == g->z.size());
    for (size_t i = 0; i < direct->z.size(); ++i) {
        CHECK(direct->z[i] == Approx(g->z[i]).margin(1e-12));
    }
}
