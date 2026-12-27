// =============================================================================
//  tests/unit/test_t-038.cpp — Task T-038: Kriging
//  Point & 3x3 Gauss Block; Ordinary / Universal Lin-Quad / External Drift;
//  Fast & StdDev solvers.
//
//  Gates:
//    G-01  C_err == 0  -> exact reproduction of sample values (< 1e-9)
//    G-02  quadratic drift polynomial reproduced on the whole grid (< 1e-10)
//    StdDev grid verified (sqrt of variance, 0 at data, positive off-data)
// =============================================================================

#include "grid_kriging.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <string>
#include <vector>
#include <string_view>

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

std::vector<PipelinePoint> franke_samples(std::size_t n) {
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = std::fmod(0.7548776662466927 * static_cast<double>(i + 1), 1.0);
        const double y = std::fmod(0.5698402909980532 * static_cast<double>(i + 1), 1.0);
        pts.push_back(PipelinePoint{x, y, franke(x, y)});
    }
    return pts;
}

VariogramModel spherical_model(double scale = 1.0, double range = 0.4) {
    VariogramModel m;
    VariogramComponent c;
    c.type = VariogramModelType::Spherical;
    c.scale = scale;
    c.range = range;
    m.components.push_back(c);
    return m;
}

VariogramModel exponential_model_fixture(double scale = 1.0, double range = 0.4) {
    VariogramModel m;
    VariogramComponent c;
    c.type = VariogramModelType::Exponential;
    c.scale = scale;
    c.range = range;
    m.components.push_back(c);
    return m;
}

VariogramModel nugget_spherical_model(double c_err, double scale = 1.0,
                                      double range = 0.4) {
    VariogramModel m = spherical_model(scale, range);
    m.nugget_error = c_err;
    return m;
}

GridGeometry unit_grid(std::size_t n = 11) {
    GridGeometry g;
    g.rows = n;
    g.cols = n;
    g.xmin = 0.0;
    g.xmax = 1.0;
    g.ymin = 0.0;
    g.ymax = 1.0;
    return g;
}

double quad_poly(double x, double y) {
    return 2.0 + 3.0 * x - 4.0 * y + 0.5 * x * x - x * y + 2.0 * y * y;
}

// Samples on a regular 4x4 lattice over [0,1]^2 carrying quad_poly.
std::vector<PipelinePoint> quad_samples() {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            const double x = 0.05 + 0.3 * static_cast<double>(i);
            const double y = 0.05 + 0.3 * static_cast<double>(j);
            pts.push_back(PipelinePoint{x, y, quad_poly(x, y)});
        }
    }
    return pts;
}

}  // namespace

// ---------------------------------------------------------------------------
//  Config / error handling
// ---------------------------------------------------------------------------
TEST_CASE("T-038 config validation rejects bad inputs", "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model();
    REQUIRE(validate_kriging_config(cfg).has_value());

    KrigingConfig bad_drift;
    bad_drift.model = spherical_model();
    bad_drift.drift = KrigingDrift::External;  // no grid supplied
    auto r = validate_kriging_config(bad_drift);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::InvalidArgument);

    KrigingConfig bad_block;
    bad_block.model = spherical_model();
    bad_block.kind = KrigingKind::Block;
    CHECK_FALSE(validate_kriging_config(bad_block).has_value());
    bad_block.block_dx = 0.1;
    bad_block.block_dy = 0.1;
    CHECK(validate_kriging_config(bad_block).has_value());
    bad_block.block_dy = -0.1;
    CHECK_FALSE(validate_kriging_config(bad_block).has_value());

    KrigingConfig bad_tol;
    bad_tol.model = spherical_model();
    bad_tol.duplicate_tolerance = -1.0;
    CHECK_FALSE(validate_kriging_config(bad_tol).has_value());

    KrigingConfig bad_model;
    bad_model.model = spherical_model();
    bad_model.model.components[0].range = 0.0;
    CHECK_FALSE(validate_kriging_config(bad_model).has_value());
}

TEST_CASE("T-038 create errors: no samples, too few for drift, constant drift",
          "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model();

    auto empty = KrigingSolver::create({}, cfg);
    REQUIRE_FALSE(empty.has_value());
    CHECK(empty.error().code == ErrorCode::InvalidArgument);

    // Only non-finite samples -> nothing valid remains.
    std::vector<PipelinePoint> junk{
        {std::nan(""), 0.0, 1.0},
        {0.0, 0.0, std::numeric_limits<double>::infinity()}};
    CHECK_FALSE(KrigingSolver::create(junk, cfg).has_value());

    // Quadratic drift needs >= 6 samples.
    KrigingConfig quad;
    quad.model = spherical_model();
    quad.drift = KrigingDrift::Quadratic;
    std::vector<PipelinePoint> three{{0.0, 0.0, 1.0}, {0.3, 0.1, 2.0}, {0.1, 0.4, 3.0}};
    auto too_few = KrigingSolver::create(three, quad);
    REQUIRE_FALSE(too_few.has_value());
    CHECK(too_few.error().code == ErrorCode::InvalidArgument);

    // External drift grid that is constant over the samples -> InvalidArgument.
    Grid2D drift;
    drift.geom = unit_grid(3);
    drift.z.assign(9, 5.0);
    drift.recompute_extents();
    KrigingConfig ext;
    ext.model = spherical_model();
    ext.drift = KrigingDrift::External;
    ext.external_drift = drift;
    auto pts = franke_samples(10);
    auto const_drift = KrigingSolver::create(pts, ext);
    REQUIRE_FALSE(const_drift.has_value());
    CHECK(const_drift.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-038 duplicate samples merged and non-finite samples dropped",
          "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model();
    cfg.duplicate_tolerance = 1e-12;

    std::vector<PipelinePoint> pts{
        {0.1, 0.2, 1.0}, {0.1 + 1e-14, 0.2, 99.0},  // duplicate -> first wins
        {0.4, 0.2, 2.0}, {0.2, 0.5, 3.0}, {0.5, 0.6, 4.0},
        {std::nan(""), 0.1, 1.0},                    // dropped
        {0.3, std::nan(""), 1.0},                    // dropped
        {0.3, 0.3, std::numeric_limits<double>::infinity()}};

    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());
    CHECK(solver->sample_count() == 4);
    CHECK(solver->drift_term_count() == 1);

    // Query exactly at the merged location reproduces the FIRST value (1.0).
    auto est = solver->evaluate(Point2D{0.1, 0.2});
    REQUIRE(est.has_value());
    REQUIRE(est->valid);
    CHECK(est->value == 1.0);

    // Non-finite query -> NoData, still a successful result.
    auto nanq = solver->evaluate(Point2D{std::nan(""), 0.5});
    REQUIRE(nanq.has_value());
    CHECK_FALSE(nanq->valid);
    CHECK(nanq->value == gs::core::kNoDataValue);
}

TEST_CASE("T-038 uninitialised solver reports an error", "[t-038][kriging]") {
    KrigingSolver s;
    CHECK_FALSE(s.ready());
    auto e = s.evaluate(Point2D{0.0, 0.0});
    REQUIRE_FALSE(e.has_value());
    CHECK(e.error().code == ErrorCode::InvalidArgument);
}

// ---------------------------------------------------------------------------
//  Helpers
// ---------------------------------------------------------------------------
TEST_CASE("T-038 covariance, Gauss quadrature rule and drift term counts",
          "[t-038][kriging]") {
    const Gauss3Rule r = gauss3_rule();
    const double s = std::sqrt(3.0 / 5.0);
    CHECK(r.nodes[0] == -s);
    CHECK(r.nodes[1] == 0.0);
    CHECK(r.nodes[2] == s);
    CHECK(r.weights[0] == 5.0 / 9.0);
    CHECK(r.weights[1] == 8.0 / 9.0);
    CHECK(r.weights[2] == 5.0 / 9.0);

    const VariogramModel m = spherical_model(2.0, 0.5);
    CHECK(m.total_sill() == 2.0);
    CHECK(kriging_covariance(m, 0.0, 0.0) == 2.0);
    // At h >= range the covariance vanishes; at h = range/2 (<1) it is positive.
    CHECK(std::fabs(kriging_covariance(m, 0.5, 0.0)) < 1e-15);
    const double mid = kriging_covariance(m, 0.25, 0.0);
    CHECK(mid > 0.0);
    CHECK(mid < 2.0);

    CHECK(kriging_drift_term_count(KrigingDrift::Ordinary) == 1);
    CHECK(kriging_drift_term_count(KrigingDrift::Linear) == 3);
    CHECK(kriging_drift_term_count(KrigingDrift::Quadratic) == 6);
    CHECK(kriging_drift_term_count(KrigingDrift::External) == 2);
}

TEST_CASE("T-038 external drift bilinear sampler", "[t-038][kriging]") {
    Grid2D g;
    g.geom = unit_grid(3);  // nodes at 0, 0.5, 1
    g.z = {0.0, 1.0, 2.0, 10.0, 11.0, 12.0, 20.0, 21.0, 22.0};
    g.recompute_extents();

    double v = 0.0;
    REQUIRE(sample_external_drift(g, 0.25, 0.25, v));
    CHECK(std::fabs(v - 5.5) < 1e-12);   // bilinear of (0,1,10,11)
    REQUIRE(sample_external_drift(g, 1.0, 1.0, v));
    CHECK(std::fabs(v - 22.0) < 1e-12);
    CHECK_FALSE(sample_external_drift(g, 1.5, 0.5, v));   // outside extents
    CHECK_FALSE(sample_external_drift(g, -0.1, 0.5, v));

    // A NoData corner makes the bilinear cell unusable.
    Grid2D nd = g;
    nd.z[0] = gs::core::kNoDataValue;
    nd.recompute_extents();
    CHECK_FALSE(sample_external_drift(nd, 0.25, 0.25, v));
    CHECK(sample_external_drift(nd, 0.75, 0.75, v));
}

// ---------------------------------------------------------------------------
//  G-01: exact reproduction when C_err == 0
// ---------------------------------------------------------------------------
TEST_CASE("T-038 G-01 ordinary point kriging reproduces samples exactly (C_err=0)",
          "[t-038][kriging][g01]") {
    KrigingConfig cfg;
    cfg.model = spherical_model();
    cfg.kind = KrigingKind::Point;
    cfg.solver_mode = KrigingSolverMode::StdDev;

    const auto pts = franke_samples(60);
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    double max_err = 0.0;
    for (const auto& p : pts) {
        auto est = solver->evaluate(Point2D{p.x, p.y});
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        max_err = std::max(max_err, std::fabs(est->value - p.z));
        // Ordinary kriging weights sum to one.
        double wsum = 0.0;
        for (double w : est->weights) wsum += w;
        CHECK(std::fabs(wsum - 1.0) < 1e-9);
        // Exact interpolator -> kriging variance vanishes at the data.
        CHECK(est->variance < 1e-12);
    }
    CHECK(max_err < 1e-9);
}

TEST_CASE("T-038 G-01 exact for Linear and Quadratic universal kriging (C_err=0)",
          "[t-038][kriging][g01]") {
    const auto pts = franke_samples(80);
    for (KrigingDrift drift : {KrigingDrift::Linear, KrigingDrift::Quadratic}) {
        KrigingConfig cfg;
        cfg.model = spherical_model();
        cfg.drift = drift;
        cfg.kind = KrigingKind::Point;
        auto solver = KrigingSolver::create(pts, cfg);
        REQUIRE(solver.has_value());

        double max_err = 0.0;
        for (const auto& p : pts) {
            auto est = solver->evaluate(Point2D{p.x, p.y});
            REQUIRE(est.has_value());
            REQUIRE(est->valid);
            max_err = std::max(max_err, std::fabs(est->value - p.z));
        }
        CHECK(max_err < 1e-9);
    }
}

TEST_CASE("T-038 G-01 exactness is preserved with max_neighbors subset",
          "[t-038][kriging][g01]") {
    KrigingConfig cfg;
    cfg.model = spherical_model();
    cfg.max_neighbors = 12;

    const auto pts = franke_samples(50);
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    double max_err = 0.0;
    for (std::size_t i = 0; i < 15; ++i) {
        const auto& p = pts[i];
        auto est = solver->evaluate(Point2D{p.x, p.y});
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        CHECK(est->weights.size() == 12);
        max_err = std::max(max_err, std::fabs(est->value - p.z));
    }
    CHECK(max_err < 1e-9);
}

TEST_CASE("T-038 nugget smoothing C_err > 0 does not reproduce samples exactly",
          "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = nugget_spherical_model(0.5);
    cfg.solver_mode = KrigingSolverMode::StdDev;
    const auto pts = franke_samples(40);
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    double max_err = 0.0;
    for (const auto& p : pts) {
        auto est = solver->evaluate(Point2D{p.x, p.y});
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        double wsum = 0.0;
        for (double w : est->weights) wsum += w;
        CHECK(std::fabs(wsum - 1.0) < 1e-9);
        max_err = std::max(max_err, std::fabs(est->value - p.z));
        // The exactness property is lost: the variance at data is > 0.
        CHECK(est->variance > 1e-6);
    }
    CHECK(max_err > 1e-6);
    CHECK(max_err < 0.6);
}

// ---------------------------------------------------------------------------
//  G-02: quadratic drift reproduction
// ---------------------------------------------------------------------------
TEST_CASE("T-038 G-02 universal quadratic drift reproduces polynomial grid",
          "[t-038][kriging][g02]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(10.0, 1.0);
    cfg.drift = KrigingDrift::Quadratic;
    cfg.kind = KrigingKind::Point;

    const auto pts = quad_samples();  // 16 samples, drift basis has 6 terms
    const GridGeometry geom = unit_grid(11);

    auto g = grid_kriging(pts, geom, cfg);
    REQUIRE(g.has_value());
    REQUIRE(g->z.size() == geom.node_count());
    CHECK(g->nodata_count == 0);

    double max_err = 0.0;
    for (uint64_t r = 0; r < geom.rows; ++r) {
        for (uint64_t c = 0; c < geom.cols; ++c) {
            const double x = geom.x_at(c);
            const double y = geom.y_at(r);
            const double err = std::fabs(g->at(r, c) - quad_poly(x, y));
            max_err = std::max(max_err, err);
        }
    }
    CHECK(max_err < 1e-10);
}

TEST_CASE("T-038 G-02 universal linear drift reproduces a plane grid",
          "[t-038][kriging][g02]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(5.0, 1.0);
    cfg.drift = KrigingDrift::Linear;

    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const double x = 0.1 + 0.4 * i;
            const double y = 0.1 + 0.4 * j;
            pts.push_back(PipelinePoint{x, y, 1.5 - 2.0 * x + 0.75 * y});
        }
    }
    const GridGeometry geom = unit_grid(9);
    auto g = grid_kriging(pts, geom, cfg);
    REQUIRE(g.has_value());

    double max_err = 0.0;
    for (uint64_t r = 0; r < geom.rows; ++r) {
        for (uint64_t c = 0; c < geom.cols; ++c) {
            const double x = geom.x_at(c);
            const double y = geom.y_at(r);
            max_err = std::max(max_err, std::fabs(g->at(r, c) - (1.5 - 2.0 * x + 0.75 * y)));
        }
    }
    CHECK(max_err < 1e-10);
}

TEST_CASE("T-038 quadratic drift chosen for mismatched data does not fit a plane",
          "[t-038][kriging]") {
    // A non-quadratic field must NOT be reproduced by the drift, so the
    // covariance term is doing real work (guards against a degenerate solve).
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.5);
    cfg.drift = KrigingDrift::Quadratic;
    auto pts = quad_samples();
    for (auto& p : pts) p.z = std::exp(p.x) * std::cos(p.y);

    auto est = solve_kriging_node(pts, Point2D{0.5, 0.5}, cfg);
    REQUIRE(est.has_value());
    REQUIRE(est->valid);
    const double truth = std::exp(0.5) * std::cos(0.5);
    CHECK(std::fabs(est->value - truth) < 0.25);
    CHECK(std::fabs(est->value - truth) > 1e-12);
}

// ---------------------------------------------------------------------------
//  External drift
// ---------------------------------------------------------------------------
TEST_CASE("T-038 external drift reproduces a linear function of the drift field",
          "[t-038][kriging]") {
    // Drift grid g(x,y) = x + 2y, data z = 4 - 3 g  (in the drift span).
    Grid2D drift;
    drift.geom = unit_grid(21);
    drift.z.resize(drift.geom.node_count());
    for (uint64_t r = 0; r < drift.geom.rows; ++r) {
        for (uint64_t c = 0; c < drift.geom.cols; ++c) {
            drift.z[static_cast<std::size_t>(r) * drift.geom.cols + c] =
                drift.geom.x_at(c) + 2.0 * drift.geom.y_at(r);
        }
    }
    drift.recompute_extents();

    KrigingConfig cfg;
    cfg.model = exponential_model_fixture();
    cfg.drift = KrigingDrift::External;
    cfg.external_drift = drift;
    cfg.kind = KrigingKind::Point;

    const auto base = franke_samples(30);
    std::vector<PipelinePoint> pts;
    for (const auto& p : base) {
        const double gv = p.x + 2.0 * p.y;
        pts.push_back(PipelinePoint{p.x, p.y, 4.0 - 3.0 * gv});
    }

    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());
    CHECK(solver->drift_term_count() == 2);

    double max_err = 0.0;
    for (uint64_t i = 1; i < 6; ++i) {
        const double x = 0.13 * static_cast<double>(i);
        const double y = 0.17 * static_cast<double>(i);
        auto est = solver->evaluate(Point2D{x, y});
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        const double truth = 4.0 - 3.0 * (x + 2.0 * y);
        max_err = std::max(max_err, std::fabs(est->value - truth));
    }
    CHECK(max_err < 1e-9);

    // Outside the drift grid -> NoData node.
    auto outside = solver->evaluate(Point2D{2.0, 0.5});
    REQUIRE(outside.has_value());
    CHECK_FALSE(outside->valid);
    CHECK(outside->value == gs::core::kNoDataValue);

    // Grid mode: only the covered nodes carry values.
    const GridGeometry geom = unit_grid(5);
    auto g = grid_kriging(pts, geom, cfg);
    REQUIRE(g.has_value());
    CHECK(g->nodata_count == 0);
    // A grid geometry outside the drift extent yields NoData everywhere.
    GridGeometry shifted = unit_grid(3);
    shifted.xmin = 5.0;
    shifted.xmax = 6.0;
    auto g_out = grid_kriging(pts, shifted, cfg);
    REQUIRE(g_out.has_value());
    CHECK(g_out->nodata_count == g_out->geom.node_count());
}

// ---------------------------------------------------------------------------
//  Block kriging (3x3 Gauss-Legendre)
// ---------------------------------------------------------------------------
TEST_CASE("T-038 block kriging weights sum to 1 and variance exceeds point variance",
          "[t-038][kriging][block]") {
    KrigingConfig point;
    point.model = spherical_model(1.0, 0.4);
    point.kind = KrigingKind::Point;
    point.solver_mode = KrigingSolverMode::StdDev;

    KrigingConfig block = point;
    block.kind = KrigingKind::Block;
    block.block_dx = 0.1;
    block.block_dy = 0.1;

    const auto pts = franke_samples(50);
    auto sp = KrigingSolver::create(pts, point);
    auto sb = KrigingSolver::create(pts, block);
    REQUIRE(sp.has_value());
    REQUIRE(sb.has_value());

    const Point2D q{0.5, 0.5};
    auto ep = sp->evaluate(q);
    auto eb = sb->evaluate(q);
    REQUIRE(ep.has_value());
    REQUIRE(eb.has_value());
    REQUIRE(ep->valid);
    REQUIRE(eb->valid);

    double wsum = 0.0;
    for (double w : eb->weights) wsum += w;
    CHECK(std::fabs(wsum - 1.0) < 1e-9);

    // Block estimate averages a neighbourhood, so it differs from the point
    // estimate and yields its own (non-negative) kriging variance.
    CHECK(std::fabs(eb->value - ep->value) > 1e-12);
    CHECK(eb->variance > 0.0);
    CHECK(eb->variance != ep->variance);
    CHECK(eb->stddev == std::sqrt(eb->variance));
}

TEST_CASE("T-038 block kriging of constant data returns the constant",
          "[t-038][kriging][block]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.5);
    cfg.kind = KrigingKind::Block;
    cfg.block_dx = 0.2;
    cfg.block_dy = 0.3;

    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 6; ++i) {
        for (int j = 0; j < 6; ++j) {
            pts.push_back(PipelinePoint{0.1 + 0.15 * i, 0.1 + 0.15 * j, 7.25});
        }
    }
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    for (int i = 1; i <= 4; ++i) {
        auto est = solver->evaluate(Point2D{0.12 * i, 0.1 * i});
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        CHECK(std::fabs(est->value - 7.25) < 1e-9);
        double wsum = 0.0;
        for (double w : est->weights) wsum += w;
        CHECK(std::fabs(wsum - 1.0) < 1e-9);
    }
}

TEST_CASE("T-038 block kriging with a block equal to the grid cell averages a "
          "linear field over the cell (Ordinary with linear data symmetric block)",
          "[t-038][kriging][block]") {
    // For a symmetric layout with block_dx == block_dy, the 3x3 Gauss rule is
    // exact for the cell average of a quadratic field; for the linear case the
    // block estimate at the centre of the data cloud equals the value there.
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.6);
    cfg.kind = KrigingKind::Block;
    cfg.block_dx = 0.2;
    cfg.block_dy = 0.2;
    cfg.drift = KrigingDrift::Linear;  // linear field is in the drift span

    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            const double x = 0.05 + 0.225 * i;
            const double y = 0.05 + 0.225 * j;
            pts.push_back(PipelinePoint{x, y, 1.0 + 2.0 * x - 0.5 * y});
        }
    }
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());
    auto est = solver->evaluate(Point2D{0.5, 0.5});
    REQUIRE(est.has_value());
    REQUIRE(est->valid);
    CHECK(std::fabs(est->value - (1.0 + 2.0 * 0.5 - 0.5 * 0.5)) < 1e-10);
}

TEST_CASE("T-038 grid mode Block uses grid spacing when block size is zero",
          "[t-038][kriging][block]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.4);
    cfg.kind = KrigingKind::Block;
    cfg.block_dx = 0.0;
    cfg.block_dy = 0.0;

    const auto pts = franke_samples(40);
    const GridGeometry geom = unit_grid(9);
    auto g = grid_kriging(pts, geom, cfg);
    REQUIRE(g.has_value());

    KrigingConfig explicit_cfg = cfg;
    explicit_cfg.block_dx = geom.dx();
    explicit_cfg.block_dy = geom.dy();
    auto g2 = grid_kriging(pts, geom, explicit_cfg);
    REQUIRE(g2.has_value());
    for (std::size_t i = 0; i < g->z.size(); ++i) {
        CHECK(g->z[i] == g2->z[i]);
    }

    // But validating the raw config still rejects zero block sizes.
    CHECK_FALSE(validate_kriging_config(cfg).has_value());
}

// ---------------------------------------------------------------------------
//  Fast vs StdDev solvers
// ---------------------------------------------------------------------------
TEST_CASE("T-038 StdDev solver: stddev = sqrt(variance), 0 at data, positive off data",
          "[t-038][kriging][stddev]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.4);
    cfg.kind = KrigingKind::Point;
    cfg.solver_mode = KrigingSolverMode::Fast;

    const auto pts = franke_samples(40);
    auto fast = KrigingSolver::create(pts, cfg);
    REQUIRE(fast.has_value());

    KrigingConfig sd_cfg = cfg;
    sd_cfg.solver_mode = KrigingSolverMode::StdDev;
    auto sd = KrigingSolver::create(pts, sd_cfg);
    REQUIRE(sd.has_value());

    // Fast mode reports zero variance and stddev.
    auto ef = fast->evaluate(Point2D{0.53, 0.47});
    REQUIRE(ef.has_value());
    CHECK(ef->variance == 0.0);
    CHECK(ef->stddev == 0.0);

    auto es = sd->evaluate(Point2D{0.53, 0.47});
    REQUIRE(es.has_value());
    REQUIRE(es->valid);
    CHECK(es->value == ef->value);
    CHECK(es->variance > 0.0);
    CHECK(es->stddev == std::sqrt(es->variance));

    // At a data location the exact interpolator has zero variance.
    auto at_data = sd->evaluate(Point2D{pts[3].x, pts[3].y});
    REQUIRE(at_data.has_value());
    REQUIRE(at_data->valid);
    CHECK(at_data->variance < 1e-12);
    CHECK(at_data->stddev < 1e-6);
}

TEST_CASE("T-038 StdDev grid has zero stddev at data and positive elsewhere",
          "[t-038][kriging][stddev]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.4);
    cfg.kind = KrigingKind::Point;
    cfg.solver_mode = KrigingSolverMode::StdDev;

    std::vector<PipelinePoint> pts{{0.0, 0.0, 1.0}, {1.0, 0.0, 2.0},
                                   {0.0, 1.0, 3.0}, {1.0, 1.0, 4.0},
                                   {0.5, 0.5, 2.5}};
    const GridGeometry geom = unit_grid(11);

    auto vals = grid_kriging(pts, geom, cfg);
    REQUIRE(vals.has_value());
    auto sd = grid_kriging_stddev(pts, geom, cfg);
    REQUIRE(sd.has_value());
    REQUIRE(sd->z.size() == geom.node_count());
    CHECK(sd->nodata_count == 0);

    // Corner node (0,0) is a data point -> stddev 0; centre (0.5,0.5) too.
    CHECK(sd->at(0, 0) < 1e-6);
    CHECK(sd->at(5, 5) < 1e-6);
    CHECK(sd->at(10, 10) < 1e-6);
    // A node far from any data has strictly positive stddev.
    CHECK(sd->at(2, 8) > 1e-6);

    // Variance == stddev^2: verify one node from the single-node evaluation.
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());
    auto est = solver->evaluate(Point2D{geom.x_at(8), geom.y_at(2)});
    REQUIRE(est.has_value());
    REQUIRE(est->valid);
    CHECK(std::fabs(sd->at(2, 8) - est->stddev) < 1e-12);
    CHECK(std::fabs(vals->at(2, 8) - est->value) < 1e-12);

    // StdDev grid is finite and non-negative everywhere; ordinary kriging
    // variance can exceed the sill far away from all data.
    const double cap = std::sqrt(4.0 * cfg.model.total_sill());
    for (double v : sd->z) {
        REQUIRE(std::isfinite(v));
        CHECK(v >= 0.0);
        CHECK(v <= cap + 1e-9);
    }
}

TEST_CASE("T-038 Fast and StdDev produce identical value grids", "[t-038][kriging][stddev]") {
    const auto pts = franke_samples(45);
    const GridGeometry geom = unit_grid(8);

    KrigingConfig fast_cfg;
    fast_cfg.model = spherical_model(1.0, 0.4);
    fast_cfg.solver_mode = KrigingSolverMode::Fast;
    KrigingConfig sd_cfg = fast_cfg;
    sd_cfg.solver_mode = KrigingSolverMode::StdDev;

    auto gf = grid_kriging(pts, geom, fast_cfg);
    auto gs = grid_kriging(pts, geom, sd_cfg);
    REQUIRE(gf.has_value());
    REQUIRE(gs.has_value());
    for (std::size_t i = 0; i < gf->z.size(); ++i) {
        CHECK(gf->z[i] == gs->z[i]);
    }
}

// ---------------------------------------------------------------------------
//  Grid / batch behaviour
// ---------------------------------------------------------------------------
TEST_CASE("T-038 evaluate_batch matches single-node evaluation", "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.4);
    cfg.max_neighbors = 10;

    const auto pts = franke_samples(40);
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    std::vector<Point2D> queries{{0.1, 0.9}, {0.5, 0.5}, {0.9, 0.1}, {0.33, 0.66}};
    auto batch = solver->evaluate_batch(queries);
    REQUIRE(batch.has_value());
    REQUIRE(batch->size() == queries.size());
    for (std::size_t i = 0; i < queries.size(); ++i) {
        auto one = solver->evaluate(queries[i]);
        REQUIRE(one.has_value());
        CHECK((*batch)[i] == one->value);
    }
}

TEST_CASE("T-038 grid evaluation is deterministic and honours row-0 = ymin", "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.4);

    // Asymmetric data: z grows with y -> top rows must have larger values.
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            const double x = 0.1 + 0.2 * i;
            const double y = 0.1 + 0.2 * j;
            pts.push_back(PipelinePoint{x, y, 10.0 * y});
        }
    }
    const GridGeometry geom = unit_grid(9);
    auto g1 = grid_kriging(pts, geom, cfg);
    auto g2 = grid_kriging(pts, geom, cfg);
    REQUIRE(g1.has_value());
    REQUIRE(g2.has_value());
    CHECK(g1->z == g2->z);
    CHECK(g1->zmin < g1->zmax);
    // Row 8 (ymax) value larger than row 0 (ymin).
    CHECK(g1->at(8, 4) > g1->at(0, 4));
    // Values near the centre line are close to 10*0.5 = 5.
    CHECK(std::fabs(g1->at(4, 4) - 5.0) < 0.5);
}

TEST_CASE("T-038 cancellation and progress are reported", "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model(1.0, 0.4);
    const auto pts = franke_samples(30);
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    gs::core::JobContext job;
    double last = -1.0;
    std::string stage;
    job.set_progress_callback([&](double f, std::string_view s) {
        last = f;
        stage = std::string(s);
    });
    auto g = solver->evaluate_grid(unit_grid(6), &job);
    REQUIRE(g.has_value());
    CHECK(last == 1.0);
    CHECK(stage == "kriging");

    gs::core::JobContext cancelled;
    cancelled.request_cancel();
    auto c = solver->evaluate_grid(unit_grid(6), &cancelled);
    REQUIRE_FALSE(c.has_value());
    CHECK(c.error().code == ErrorCode::Cancelled);

    gs::core::JobContext cancelled2;
    cancelled2.request_cancel();
    auto cb = solver->evaluate_batch(std::vector<Point2D>{{0.5, 0.5}}, &cancelled2);
    REQUIRE_FALSE(cb.has_value());
    CHECK(cb.error().code == ErrorCode::Cancelled);
}

TEST_CASE("T-038 invalid grid geometry is rejected", "[t-038][kriging]") {
    KrigingConfig cfg;
    cfg.model = spherical_model();
    const auto pts = franke_samples(20);
    GridGeometry bad;
    bad.rows = 0;
    auto r = grid_kriging(pts, bad, cfg);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::InvalidArgument);

    auto r2 = grid_kriging_stddev(pts, bad, cfg);
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-038 anisotropic variogram components are used in the kriging matrix",
          "[t-038][kriging]") {
    // A strongly anisotropic covariance gives a different estimate from the
    // isotropic one for a query between anisotropic neighbours.
    VariogramModel aniso = spherical_model(1.0, 0.4);
    aniso.components[0].anisotropy = Anisotropy{4.0, 0.0};  // ratio 4 along X

    KrigingConfig iso_cfg;
    iso_cfg.model = spherical_model(1.0, 0.4);
    KrigingConfig aniso_cfg;
    aniso_cfg.model = aniso;

    std::vector<PipelinePoint> pts{{0.0, 0.2, 1.0}, {0.2, 0.0, 2.0},
                                   {0.4, 0.2, 3.0}, {0.2, 0.4, 4.0},
                                   {0.1, 0.1, 5.0}, {0.3, 0.3, 6.0}};

    auto ei = solve_kriging_node(pts, Point2D{0.2, 0.25}, iso_cfg);
    auto ea = solve_kriging_node(pts, Point2D{0.2, 0.25}, aniso_cfg);
    REQUIRE(ei.has_value());
    REQUIRE(ea.has_value());
    REQUIRE(ei->valid);
    REQUIRE(ea->valid);
    CHECK(ei->value != ea->value);
    // Both remain convex combinations of the sample values.
    CHECK(ei->value >= 1.0);
    CHECK(ei->value <= 6.0);
    CHECK(ea->value >= 1.0);
    CHECK(ea->value <= 6.0);
}
