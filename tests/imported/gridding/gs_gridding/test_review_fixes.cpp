// =============================================================================
//  tests/gs_gridding/test_review_fixes.cpp — regression tests for the
//  gridding review fixes:
//    * kriging per-node degradation of singular local systems (no whole-grid
//      failure; NoData + diagnostics), global solve stays a hard error
//    * kriging scale guard (automatic local search, cancellable global LU),
//      RBF dense-size cap
//    * experimental variogram cancellation, KD-tree pair pruning, subsample
//    * cross-validation: a failing fold marks points failed, run continues
//    * simple kriging validity (C(0) includes Nugget components; unbounded
//      models rejected)
//    * minimum curvature opt-in relative tolerance
// =============================================================================

#include "cross_val.hpp"
#include "grid_cokriging.hpp"
#include "grid_kriging.hpp"
#include "grid_mincurv.hpp"
#include "grid_rbf.hpp"
#include "variogram_exp.hpp"
#include "variogram_models.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <algorithm>
#include <span>
#include <string_view>

using namespace gs::gridding;
using Catch::Approx;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Point3D;

namespace {

VariogramModel spherical(double scale, double range, double nugget = 0.0) {
    VariogramModel m;
    m.nugget_micro = nugget;
    VariogramComponent c;
    c.type = VariogramModelType::Spherical;
    c.scale = scale;
    c.range = range;
    m.components.push_back(c);
    return m;
}

// Line of samples along y = 0 (every 3-subset collinear) plus a scattered,
// non-collinear cluster well above it.
std::vector<PipelinePoint> line_plus_cluster() {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 10; ++i) {
        const double x = static_cast<double>(i);
        pts.push_back(PipelinePoint{x, 0.0, 0.5 * x});
    }
    const double cl[][2] = {{1.3, 21.7}, {4.9, 23.2}, {8.1, 20.4}, {2.6, 26.1},
                            {7.2, 27.3}, {4.1, 19.6}, {0.4, 24.8}, {9.3, 25.1}};
    for (const auto& c : cl) pts.push_back(PipelinePoint{c[0], c[1], c[0] + 0.1 * c[1]});
    return pts;
}

std::vector<PipelinePoint> scattered(std::size_t n) {
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = std::fmod(0.7548776662466927 * static_cast<double>(i + 1), 1.0);
        const double y = std::fmod(0.5698402909980532 * static_cast<double>(i + 1), 1.0);
        pts.push_back(PipelinePoint{x, y, std::sin(6.0 * x) + std::cos(5.0 * y)});
    }
    return pts;
}

}  // namespace

// =============================================================================
//  1. Kriging per-node degradation
// =============================================================================
TEST_CASE("Review: collinear local neighbourhoods with UK linear drift do not fail the grid",
          "[review][kriging][degrade]") {
    const auto pts = line_plus_cluster();
    const GridGeometry geom{10, 10, 0.0, 9.0, 0.0, 27.0};

    SECTION("default fallbacks: lower drift order rescues collinear neighbourhoods") {
        KrigingConfig cfg;
        cfg.model = spherical(1.0, 10.0);
        cfg.drift = KrigingDrift::Linear;
        cfg.max_neighbors = 4;
        KrigingGridStats stats;
        auto g = grid_kriging(pts, geom, cfg, nullptr, &stats);
        REQUIRE(g.has_value());
        CHECK(stats.reduced_drift_nodes > 0);
        CHECK(stats.singular_nodes == 0);
        CHECK(stats.warning_count() >= stats.reduced_drift_nodes);
        CHECK(g->nodata_count == 0);
    }

    SECTION("still-singular nodes become NoData while the rest of the grid is valid") {
        // Zero covariance (scale 0) leaves solvability to the drift block alone:
        // with 3 neighbours and linear drift the system is non-singular exactly
        // when the 3 neighbours are not collinear; the Ordinary fallback with 3
        // neighbours is always singular. Jitter disabled.
        KrigingConfig cfg;
        cfg.model = spherical(0.0, 10.0);
        cfg.drift = KrigingDrift::Linear;
        cfg.max_neighbors = 3;
        cfg.singular_jitter = 0.0;
        KrigingGridStats stats;
        auto g = grid_kriging(pts, geom, cfg, nullptr, &stats);
        REQUIRE(g.has_value());
        CHECK(stats.singular_nodes > 0);
        CHECK(g->nodata_count == stats.singular_nodes);
        CHECK(g->nodata_count < geom.node_count());
        // Bottom row (all neighbours on the line) is NoData, top row is valid.
        CHECK(gs::core::is_nodata(g->at(0, 5)));
        CHECK_FALSE(gs::core::is_nodata(g->at(9, 5)));

        // Single-node evaluate reports NoData instead of an error.
        auto solver = KrigingSolver::create(pts, cfg);
        REQUIRE(solver.has_value());
        auto est = solver->evaluate(Point2D{4.5, 0.0});
        REQUIRE(est.has_value());
        CHECK_FALSE(est->valid);
    }

    SECTION("a singular global system remains a hard error") {
        KrigingConfig cfg;
        cfg.model = spherical(0.0, 10.0);   // all-zero covariance block
        cfg.drift = KrigingDrift::Ordinary;
        auto s = KrigingSolver::create(pts, cfg);
        REQUIRE_FALSE(s.has_value());
        CHECK(s.error().code == ErrorCode::SingularMatrix);
    }
}

TEST_CASE("Review: cokriging singular local systems become NoData", "[review][cokriging][degrade]") {
    const auto pri = line_plus_cluster();
    const auto sec = line_plus_cluster();
    CokrigingConfig cfg;
    cfg.model_zz = spherical(0.0, 10.0);
    cfg.model_uu = spherical(0.0, 10.0);
    cfg.model_zu = spherical(0.0, 10.0);
    cfg.type = CokrigingType::Ordinary;
    cfg.max_neighbors = 3;
    cfg.singular_jitter = 0.0;
    KrigingGridStats stats;
    auto g = grid_cokriging(pri, sec, GridGeometry{6, 6, 0.0, 9.0, 0.0, 27.0}, cfg, nullptr,
                            &stats);
    REQUIRE(g.has_value());
    CHECK(stats.singular_nodes > 0);
    CHECK(g->nodata_count == stats.singular_nodes);
}

// =============================================================================
//  2. Scale guards
// =============================================================================
TEST_CASE("Review: kriging switches to a local search above global_max_samples",
          "[review][kriging][scale]") {
    const auto pts = scattered(120);
    KrigingConfig cfg;
    cfg.model = spherical(1.0, 0.3);
    cfg.global_max_samples = 50;
    cfg.auto_local_neighbors = 16;

    auto s = KrigingSolver::create(pts, cfg);
    REQUIRE(s.has_value());
    CHECK(s->auto_local());
    CHECK(s->config().max_neighbors == 16);

    KrigingGridStats stats;
    auto g = s->evaluate_grid(GridGeometry{8, 8, 0.0, 1.0, 0.0, 1.0}, nullptr, &stats);
    REQUIRE(g.has_value());
    CHECK(stats.auto_local);
    CHECK(stats.effective_max_neighbors == 16);
    CHECK(g->nodata_count == 0);

    // Explicit opt-in keeps the global solve.
    KrigingConfig glob = cfg;
    glob.allow_large_global = true;
    auto sg = KrigingSolver::create(pts, glob);
    REQUIRE(sg.has_value());
    CHECK_FALSE(sg->auto_local());

    // Default threshold is 10000 samples: below it the global solve is kept
    // (default results unchanged); above it a 64-neighbour local search is
    // used and flagged.
    KrigingConfig defaults;
    CHECK(defaults.global_max_samples == 10000);
    CHECK(defaults.auto_local_neighbors == 64);
    auto big = KrigingSolver::create(scattered(10001), KrigingConfig{spherical(1.0, 0.3)});
    REQUIRE(big.has_value());
    CHECK(big->auto_local());
    CHECK(big->config().max_neighbors == 64);
    KrigingGridStats big_stats;
    auto bg = big->evaluate_grid(GridGeometry{4, 4, 0.0, 1.0, 0.0, 1.0}, nullptr, &big_stats);
    REQUIRE(bg.has_value());
    CHECK(big_stats.auto_local);
    CHECK(big_stats.effective_max_neighbors == 64);

    KrigingConfig bad = cfg;
    bad.auto_local_neighbors = 0;
    CHECK_FALSE(validate_kriging_config(bad).has_value());
}

TEST_CASE("Review: global kriging factorisation honours cancellation", "[review][kriging][scale]") {
    KrigingConfig cfg;
    cfg.model = spherical(1.0, 0.3);
    cfg.allow_large_global = true;
    JobContext job;
    job.request_cancel();
    auto s = KrigingSolver::create(scattered(300), cfg, &job);
    REQUIRE_FALSE(s.has_value());
    CHECK(s.error().code == ErrorCode::Cancelled);
}

TEST_CASE("Review: RBF rejects dense systems above max_dense_samples", "[review][rbf][scale]") {
    RbfConfig cfg;
    cfg.max_dense_samples = 10;
    auto m = fit_rbf(scattered(20), cfg);
    REQUIRE_FALSE(m.has_value());
    CHECK(m.error().code == ErrorCode::InvalidArgument);

    cfg.max_dense_samples = 0;   // unlimited
    CHECK(fit_rbf(scattered(20), cfg).has_value());
}

// =============================================================================
//  3. Experimental variogram scalability
// =============================================================================
TEST_CASE("Review: polar variogram honours cancellation and matches brute force with KD-tree",
          "[review][variogram]") {
    std::vector<Point3D> pts;
    for (const auto& p : scattered(400)) pts.push_back(Point3D{p.x * 100.0, p.y * 100.0, p.z});

    PolarGridConfig cfg;
    cfg.radial_bins = 20;
    cfg.angular_bins = 12;
    cfg.max_distance = 25.0;

    SECTION("cancelled job") {
        JobContext job;
        job.request_cancel();
        PolarComputeOptions opt;
        opt.job = &job;
        auto r = PolarVariogramGrid::compute(pts, cfg, opt);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::Cancelled);

        auto rc = PolarVariogramGrid::compute_cross(pts, pts, cfg, opt);
        REQUIRE_FALSE(rc.has_value());
        CHECK(rc.error().code == ErrorCode::Cancelled);

        auto re = compute_experimental_variogram(pts, cfg, DetrendOrder::Linear, opt);
        REQUIRE_FALSE(re.has_value());
        CHECK(re.error().code == ErrorCode::Cancelled);
    }

    SECTION("KD-tree pruning is bit-identical to the brute-force enumeration") {
        PolarComputeOptions brute;
        brute.use_spatial_index = false;
        JobContext job;
        double last = -1.0;
        job.set_progress_callback([&](double f, std::string_view) { last = f; });
        PolarComputeOptions fast;
        fast.job = &job;
        auto a = PolarVariogramGrid::compute(pts, cfg, brute);
        auto b = PolarVariogramGrid::compute(pts, cfg, fast);
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        CHECK(last == 1.0);
        CHECK(a->total_pairs() == b->total_pairs());
        CHECK(a->total_pairs() > 0);
        for (int ka = 0; ka < cfg.angular_bins; ++ka) {
            for (int kr = 0; kr < cfg.radial_bins; ++kr) {
                CHECK(a->cell(kr, ka).count == b->cell(kr, ka).count);
                CHECK(a->cell(kr, ka).semivariogram == b->cell(kr, ka).semivariogram);
            }
        }
        // Legacy signature still works and agrees.
        auto legacy = PolarVariogramGrid::compute(pts, cfg);
        REQUIRE(legacy.has_value());
        CHECK(legacy->total_pairs() == b->total_pairs());
    }

    SECTION("automatic max lag equals the brute-force pair maximum") {
        PolarGridConfig autocfg = cfg;
        autocfg.max_distance = 0.0;
        auto g = PolarVariogramGrid::compute(pts, autocfg);
        REQUIRE(g.has_value());
        double brute = 0.0;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            for (std::size_t j = i + 1; j < pts.size(); ++j) {
                brute = std::max(brute, std::hypot(pts[i].x - pts[j].x, pts[i].y - pts[j].y));
            }
        }
        CHECK(g->max_distance() == Approx(brute).epsilon(1e-12));
        CHECK(g->total_pairs() == pts.size() * (pts.size() - 1) / 2);
    }

    SECTION("subsample cap") {
        PolarComputeOptions opt;
        opt.max_samples = 50;
        auto g = PolarVariogramGrid::compute(pts, cfg, opt);
        REQUIRE(g.has_value());
        CHECK(g->valid_samples() == 50);
        auto g2 = PolarVariogramGrid::compute(pts, cfg, opt);
        REQUIRE(g2.has_value());
        CHECK(g2->total_pairs() == g->total_pairs());   // deterministic
    }
}

// =============================================================================
//  4. Cross-validation fold failures
// =============================================================================
TEST_CASE("Review: a failing cross-validation fold marks its points failed",
          "[review][cv]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 6; ++i) pts.push_back(PipelinePoint{double(i), double(i % 2), double(i)});
    CvConfig cfg;   // leave-one-out

    // Fails whenever the target is sample 2.
    CvPredictor flaky = [](std::span<const PipelinePoint> train,
                           std::span<const PipelinePoint> targets)
        -> gs::core::Result<std::vector<double>> {
        for (const auto& t : targets) {
            if (t.x == 2.0) {
                return gs::core::make_error(ErrorCode::SingularMatrix, "singular fold");
            }
        }
        double s = 0.0;
        for (const auto& p : train) s += p.z;
        return std::vector<double>(targets.size(), s / double(train.size()));
    };
    auto rep = run_cross_validation(pts, cfg, flaky);
    REQUIRE(rep.has_value());
    CHECK(rep->failed_folds == 1);
    REQUIRE(rep->points.size() == 6);
    CHECK(rep->points[2].status == CvStatus::PredictFailed);
    CHECK(std::isnan(rep->points[2].predicted));
    CHECK(rep->points[0].status == CvStatus::Ok);
    CHECK(rep->aggregate.n == 5);

    // Cancellation requested from inside a fold is honoured.
    JobContext job;
    int calls = 0;
    CvPredictor cancelling = [&](std::span<const PipelinePoint>,
                                 std::span<const PipelinePoint> targets)
        -> gs::core::Result<std::vector<double>> {
        if (++calls == 2) job.request_cancel();
        return std::vector<double>(targets.size(), 0.0);
    };
    auto c = run_cross_validation(pts, cfg, cancelling, &job);
    REQUIRE_FALSE(c.has_value());
    CHECK(c.error().code == ErrorCode::Cancelled);
    CHECK(calls == 2);
}

// =============================================================================
//  6. Simple kriging validity
// =============================================================================
TEST_CASE("Review: simple kriging C(0) includes Nugget components; unbounded models rejected",
          "[review][kriging][simple]") {
    VariogramModel m = spherical(2.0, 2.0);
    VariogramComponent nug;
    nug.type = VariogramModelType::Nugget;
    nug.scale = 0.5;
    m.components.push_back(nug);
    CHECK(m.total_sill() == Approx(2.0));        // unchanged legacy semantics
    CHECK(m.covariance_c0() == Approx(2.5));
    // The public helper (used by Ordinary/Universal) keeps total_sill().
    CHECK(kriging_covariance(m, 0.0, 0.0) == Approx(2.0));

    std::vector<PipelinePoint> sp = {{0.0, 0.0, 10.0}, {1.0, 0.0, 12.0}, {0.0, 1.0, 8.0}};
    KrigingConfig sk;
    sk.model = m;
    sk.drift = KrigingDrift::Simple;
    sk.simple_mean = 50.0;
    sk.solver_mode = KrigingSolverMode::StdDev;
    auto s = KrigingSolver::create(sp, sk);
    REQUIRE(s.has_value());
    auto far = s->evaluate(Point2D{100.0, 100.0});
    REQUIRE(far.has_value());
    REQUIRE(far->valid);
    CHECK(far->value == Approx(50.0).margin(1e-10));
    CHECK(far->variance == Approx(2.5).margin(1e-10));   // full sill incl. nugget component

    for (VariogramModelType t : {VariogramModelType::Linear, VariogramModelType::Power,
                                 VariogramModelType::Logarithmic}) {
        KrigingConfig bad;
        VariogramComponent c;
        c.type = t;
        c.scale = 1.0;
        c.range = 1.0;
        bad.model.components.push_back(c);
        bad.drift = KrigingDrift::Simple;
        auto v = validate_kriging_config(bad);
        REQUIRE_FALSE(v.has_value());
        CHECK(v.error().code == ErrorCode::InvalidArgument);
        bad.drift = KrigingDrift::Ordinary;   // generalised covariance is fine for OK
        CHECK(validate_kriging_config(bad).has_value());
    }
}

// =============================================================================
//  5. Minimum curvature relative tolerance (opt-in)
// =============================================================================
TEST_CASE("Review: minimum curvature relative tolerance scales with the data range",
          "[review][mincurv]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 25; ++i) {
        const double x = std::fmod(0.7548776662466927 * (i + 1), 1.0) * 10.0;
        const double y = std::fmod(0.5698402909980532 * (i + 1), 1.0) * 10.0;
        pts.push_back(PipelinePoint{x, y, 1000.0 * std::sin(0.6 * x) * std::cos(0.5 * y)});
    }
    MinCurvatureConfig cfg;
    cfg.geom = GridGeometry{21, 21, 0.0, 10.0, 0.0, 10.0};
    cfg.threads = 1;
    JobContext job;

    auto abs_res = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(abs_res.has_value());
    CHECK(abs_res->effective_tolerance == cfg.tolerance);

    cfg.relative_tolerance = true;
    auto rel_res = grid_minimum_curvature(pts, cfg, job);
    REQUIRE(rel_res.has_value());
    CHECK(rel_res->effective_tolerance > 100.0 * cfg.tolerance);
    CHECK(rel_res->iterations <= abs_res->iterations);
}

TEST_CASE("Review: Ordinary kriging keeps total_sill() C(0); cokriging uses covariance_c0()",
          "[review][kriging][simple]") {
    VariogramModel m = spherical(1.0, 0.4);
    VariogramComponent nug;
    nug.type = VariogramModelType::Nugget;
    nug.scale = 0.3;
    m.components.push_back(nug);
    const auto pts = scattered(40);

    // Ordinary kriging: the estimate must equal a hand-built solve with
    // C(0) = total_sill() (bit-identical to the pre-fix behaviour).
    KrigingConfig ok;
    ok.model = m;
    ok.solver_mode = KrigingSolverMode::StdDev;
    auto s = KrigingSolver::create(pts, ok);
    REQUIRE(s.has_value());
    auto e = s->evaluate(Point2D{0.37, 0.61});
    REQUIRE(e.has_value());
    REQUIRE(e->valid);
    double var_check = m.total_sill();
    for (std::size_t i = 0; i < pts.size(); ++i) {
        var_check -= e->weights[i] * kriging_covariance(m, pts[i].x - 0.37, pts[i].y - 0.61);
    }
    var_check -= e->lagrange[0];
    CHECK(e->variance == Approx(var_check).margin(1e-9));

    // Cauchy-Schwarz on the sills: every cokriging type uses covariance_c0()
    // (1.3 each, so a cross sill of 1.2 is admissible). Single-constraint
    // Ordinary cokriging is not invariant to a covariance shift, so it must
    // not use total_sill() (review round 3, see test_review_round3_gridding).
    CokrigingConfig ck;
    ck.model_zz = m;
    ck.model_uu = m;
    ck.model_zu = spherical(1.2, 0.4);
    ck.type = CokrigingType::Ordinary;
    CHECK(validate_cokriging_config(ck).has_value());
    ck.type = CokrigingType::Simple;
    CHECK(validate_cokriging_config(ck).has_value());
    ck.model_zu = spherical(1.4, 0.4);
    ck.type = CokrigingType::Ordinary;
    CHECK_FALSE(validate_cokriging_config(ck).has_value());
}
