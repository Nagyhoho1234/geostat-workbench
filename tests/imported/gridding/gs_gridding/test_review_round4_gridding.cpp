// =============================================================================
//  tests/gs_gridding/test_review_round4_gridding.cpp — regression tests for
//  the fourth review round of the gridding engine:
//    A. max_neighbors (> 0) below min_neighbors is a validation error for
//       every method with a neighbour-count search (kriging, indicator
//       kriging, moving average), not an all-NoData grid with a warning
//    B. IDW with faults and a neighbour cap: the k nearest VISIBLE samples
//       come from a growing KD-tree candidate list; the result is identical
//       to the exhaustive scan it replaces
// =============================================================================

#include "grid_cokriging.hpp"
#include "grid_idw.hpp"
#include "grid_indicator.hpp"
#include "grid_kriging.hpp"
#include "grid_metrics.hpp"
#include "grid_nn_ma_poly.hpp"
#include "gridding.hpp"
#include "pipeline_core.hpp"
#include "variogram_models.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::Point2D;

namespace {

VariogramModel spherical(double scale, double range) {
    VariogramModel m;
    VariogramComponent c;
    c.type = VariogramModelType::Spherical;
    c.scale = scale;
    c.range = range;
    m.components.push_back(c);
    return m;
}

std::vector<PipelinePoint> scattered(std::size_t n) {
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = std::fmod(0.7548776662466927 * static_cast<double>(i + 1), 1.0);
        const double y = std::fmod(0.5698402909980532 * static_cast<double>(i + 1), 1.0);
        pts.push_back(PipelinePoint{x, y, std::sin(6.0 * x) + std::cos(5.0 * y) + 0.3 * x * y});
    }
    return pts;
}

GridGeometry unit_grid(std::uint64_t n) {
    GridGeometry g;
    g.rows = n;
    g.cols = n;
    g.xmin = 0.0;
    g.xmax = 1.0;
    g.ymin = 0.0;
    g.ymax = 1.0;
    return g;
}

bool contains(const std::string& s, std::string_view needle) {
    return s.find(needle) != std::string::npos;
}

template <typename R>
void require_neighbor_error(const R& r, std::string_view max_text, std::string_view min_text) {
    REQUIRE_FALSE(r.has_value());
    INFO(r.error().message);
    CHECK(r.error().code == ErrorCode::InvalidArgument);
    CHECK(contains(r.error().message, max_text));
    CHECK(contains(r.error().message, min_text));
    CHECK(contains(r.error().message, "smaller than"));
}

}  // namespace

// =============================================================================
//  A. max_neighbors < min_neighbors is rejected
// =============================================================================
TEST_CASE("Round4 A: validate_neighbor_limits names both values",
          "[review4][neighbors]") {
    CHECK(validate_neighbor_limits(1, 0).has_value());    // no cap
    CHECK(validate_neighbor_limits(8, 0).has_value());    // no cap, any minimum
    CHECK(validate_neighbor_limits(8, 8).has_value());    // cap == minimum
    CHECK(validate_neighbor_limits(8, 64).has_value());
    CHECK(validate_neighbor_limits(0, 3).has_value());

    const auto bad = validate_neighbor_limits(8, 4);
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == ErrorCode::InvalidArgument);
    CHECK(bad.error().message == "max_neighbors (4) is smaller than min_neighbors (8)");
    CHECK_FALSE(bad.error().detail.empty());

    const auto named = validate_neighbor_limits(3, 2, "Moving Average");
    REQUIRE_FALSE(named.has_value());
    CHECK(named.error().message ==
          "Moving Average: max_neighbors (2) is smaller than min_neighbors (3)");
}

TEST_CASE("Round4 A: kriging rejects max_neighbors below min_neighbors",
          "[review4][kriging][neighbors]") {
    const auto pts = scattered(120);
    const GridGeometry geom = unit_grid(6);

    KrigingConfig bad;
    bad.model = spherical(1.0, 0.4);
    bad.max_neighbors = 4;
    bad.min_neighbors = 8;

    require_neighbor_error(validate_kriging_config(bad), "max_neighbors (4)",
                           "min_neighbors (8)");
    require_neighbor_error(KrigingSolver::create(pts, bad), "max_neighbors (4)",
                           "min_neighbors (8)");
    KrigingGridStats stats;
    require_neighbor_error(grid_kriging(pts, geom, bad, nullptr, &stats), "max_neighbors (4)",
                           "min_neighbors (8)");
    // The same through the method-agnostic entry point, with diagnostics.
    GriddingOptions opts;
    opts.method = GriddingMethod::Kriging;
    opts.kriging = bad;
    GriddingDiagnostics diag;
    require_neighbor_error(grid_data(pts, geom, opts, nullptr, &diag), "max_neighbors (4)",
                           "min_neighbors (8)");

    // It is the configuration that is rejected, whatever the sample count:
    // even when the cap exceeds the number of samples (a global solve).
    const auto few = scattered(3);
    require_neighbor_error(KrigingSolver::create(few, bad), "max_neighbors (4)",
                           "min_neighbors (8)");

    SECTION("the boundary and the unlimited cap stay valid") {
        KrigingConfig ok = bad;
        ok.max_neighbors = 8;  // == min_neighbors
        auto g = grid_kriging(pts, geom, ok, nullptr, &stats);
        REQUIRE(g.has_value());
        CHECK(stats.insufficient_neighbor_nodes == 0);
        CHECK(stats.effective_max_neighbors == 8);
        CHECK(kriging_stats_warnings(stats).empty());

        ok.max_neighbors = 0;  // no cap: global solve, min_neighbors is met
        auto global = grid_kriging(pts, geom, ok, nullptr, &stats);
        REQUIRE(global.has_value());
        CHECK(stats.effective_max_neighbors == 0);
        CHECK(stats.insufficient_neighbor_nodes == 0);
    }
    SECTION("the default minimum never conflicts with a cap") {
        KrigingConfig ok;
        ok.model = spherical(1.0, 0.4);
        ok.max_neighbors = 1;
        ok.drift = KrigingDrift::Ordinary;
        CHECK(validate_kriging_config(ok).has_value());
    }
}

TEST_CASE("Round4 A: indicator kriging rejects max_neighbors below min_neighbors",
          "[review4][indicator][neighbors]") {
    const auto pts = scattered(120);
    const GridGeometry geom = unit_grid(6);

    IndicatorKrigingConfig bad;
    bad.default_model = spherical(0.25, 0.4);
    bad.cutoffs = {1.0};
    bad.max_neighbors = 5;
    bad.min_neighbors = 12;

    require_neighbor_error(validate_indicator_kriging_config(bad), "max_neighbors (5)",
                           "min_neighbors (12)");
    require_neighbor_error(grid_indicator_kriging_full(pts, geom, bad), "max_neighbors (5)",
                           "min_neighbors (12)");
    GriddingOptions opts;
    opts.method = GriddingMethod::IndicatorKriging;
    opts.indicator = bad;
    GriddingDiagnostics diag;
    require_neighbor_error(grid_data(pts, geom, opts, nullptr, &diag), "max_neighbors (5)",
                           "min_neighbors (12)");

    IndicatorKrigingConfig ok = bad;
    ok.max_neighbors = 12;
    CHECK(validate_indicator_kriging_config(ok).has_value());
    auto full = grid_indicator_kriging_full(pts, geom, ok);
    REQUIRE(full.has_value());
    CHECK(full->stats.insufficient_neighbor_nodes == 0);
}

TEST_CASE("Round4 A: moving average rejects max_neighbors below min_neighbors",
          "[review4][moving_average][neighbors]") {
    const auto pts = scattered(60);
    const GridGeometry geom = unit_grid(5);

    MovingAverageConfig bad;
    bad.max_neighbors = 2;
    bad.min_neighbors = 3;

    const auto v = validate_moving_average_config(bad);
    require_neighbor_error(v, "max_neighbors (2)", "min_neighbors (3)");
    CHECK(contains(v.error().message, "Moving Average"));
    require_neighbor_error(MovingAverageInterpolator::create(pts, bad), "max_neighbors (2)",
                           "min_neighbors (3)");
    require_neighbor_error(grid_moving_average(pts, geom, bad), "max_neighbors (2)",
                           "min_neighbors (3)");
    GriddingOptions opts;
    opts.method = GriddingMethod::MovingAverage;
    opts.moving_average = bad;
    require_neighbor_error(grid_data(pts, geom, opts, nullptr, nullptr), "max_neighbors (2)",
                           "min_neighbors (3)");

    MovingAverageConfig ok = bad;
    ok.max_neighbors = 3;
    auto g = grid_moving_average(pts, geom, ok);
    REQUIRE(g.has_value());
    CHECK(g->nodata_count == 0);
    ok.max_neighbors = 0;  // no cap
    CHECK(grid_moving_average(pts, geom, ok).has_value());
}

TEST_CASE("Round4 A: methods without a minimum keep accepting any neighbour cap",
          "[review4][neighbors]") {
    const auto pts = scattered(60);
    const GridGeometry geom = unit_grid(5);

    IdwConfig idw;
    idw.max_neighbors = 1;
    CHECK(grid_idw(pts, geom, idw).has_value());

    LocalPolynomialConfig lp;
    lp.order = 1;
    lp.max_neighbors = 6;
    CHECK(validate_local_polynomial_config(lp).has_value());

    DataMetricsConfig dm;
    dm.max_neighbors = 1;
    GriddingOptions opts;
    opts.method = GriddingMethod::DataMetrics;
    opts.data_metrics = dm;
    CHECK(grid_data(pts, geom, opts, nullptr, nullptr).has_value());
}

// =============================================================================
//  B. IDW: neighbour cap + faults == exhaustive scan
// =============================================================================
namespace {

constexpr double kDegToRadRef = 3.141592653589793238462643383279502884 / 180.0;

// The exhaustive scan that IdwInterpolator used for "max_neighbors with
// faults" before the KD-tree candidate search, kept verbatim as the reference:
// every sample is tested (radius pre-filter, lag, fault), the k smallest
// (d, index) survive, and the weighted mean is accumulated in input order.
double reference_idw(const std::vector<PipelinePoint>& pts, const IdwConfig& cfg,
                     const std::vector<ConstraintLine>& faults, Point2D query) {
    const double sigma = cfg.smooth;
    const double sigma2 = sigma * sigma;
    const double power = cfg.power;
    const double radius = cfg.search_radius;
    const double radius2 = radius * radius;
    const double rho = cfg.anisotropy.ratio;
    const double theta = cfg.anisotropy.angle_degrees * kDegToRadRef;
    const double ct = std::cos(theta);
    const double st = std::sin(theta);
    const double ox = pts.front().x;
    const double oy = pts.front().y;

    struct Candidate {
        double d;
        double z;
        std::size_t idx;
    };
    const std::size_t n = pts.size();
    std::vector<Candidate> cands;
    const bool limit_k = cfg.max_neighbors > 0 && cfg.max_neighbors < n;

    const double qx = query.x - ox;
    const double qy = query.y - oy;
    const double qu = ct * qx + st * qy;
    const double qv = -rho * st * qx + rho * ct * qy;

    for (std::size_t i = 0; i < n; ++i) {
        // SpatialIndex2D::query_radius pre-filter of the original code.
        if (radius > 0.0 && !(std::hypot(pts[i].x - query.x, pts[i].y - query.y) <= radius)) {
            continue;
        }
        const double x = pts[i].x - ox;
        const double y = pts[i].y - oy;
        const double ux = ct * x + st * y;
        const double vy = -rho * st * x + rho * ct * y;
        const double du = ux - qu;
        const double dv = vy - qv;
        const double h2 = du * du + dv * dv;
        if (radius > 0.0 && h2 > radius2) continue;

        const Point2D sp{pts[i].x, pts[i].y};
        if (h2 > 0.0 && !faults.empty() && crossed_by_fault(query, sp, faults)) continue;

        const double d = std::sqrt(h2 + sigma2);
        if (sigma == 0.0 && h2 == 0.0) return pts[i].z;

        cands.push_back(Candidate{d, pts[i].z, i});
        if (limit_k && cands.size() > cfg.max_neighbors) {
            std::size_t worst = 0;
            for (std::size_t k = 1; k < cands.size(); ++k) {
                if (cands[k].d > cands[worst].d ||
                    (cands[k].d == cands[worst].d && cands[k].idx > cands[worst].idx)) {
                    worst = k;
                }
            }
            cands.erase(cands.begin() + static_cast<std::ptrdiff_t>(worst));
        }
    }
    if (cands.empty()) return gs::core::kNoDataValue;

    double d_min = std::numeric_limits<double>::infinity();
    for (const Candidate& c : cands) {
        if (c.d < d_min) d_min = c.d;
    }
    if (!(d_min > 0.0) || !std::isfinite(d_min)) {
        for (const Candidate& c : cands) {
            if (c.d == d_min) return c.z;
        }
        return gs::core::kNoDataValue;
    }
    double sum_w = 0.0;
    double sum_wz = 0.0;
    double kahan_c = 0.0;
    for (const Candidate& c : cands) {
        const double ratio = d_min / c.d;
        const double w = (power == 2.0) ? (ratio * ratio) : std::pow(ratio, power);
        sum_w += w;
        const double term = w * c.z;
        const double t = sum_wz + term;
        if (std::abs(sum_wz) >= std::abs(term)) {
            kahan_c += (sum_wz - t) + term;
        } else {
            kahan_c += (term - t) + sum_wz;
        }
        sum_wz = t;
    }
    sum_wz += kahan_c;
    if (!(sum_w > 0.0) || !std::isfinite(sum_w)) return gs::core::kNoDataValue;
    const double result = sum_wz / sum_w;
    if (!std::isfinite(result)) return gs::core::kNoDataValue;
    return result;
}

ConstraintLine fault_line(std::vector<Point2D> v, bool closed = false) {
    ConstraintLine f;
    f.vertices = std::move(v);
    f.closed = closed;
    f.is_fault = true;
    return f;
}

struct Mismatch {
    std::size_t compared{0};
    std::size_t not_identical{0};   // bit pattern differs
    std::size_t not_close{0};       // differs by more than rounding
    std::size_t nodata{0};
};

// Compares the interpolator with the exhaustive reference at `queries`.
void compare_with_reference(const std::vector<PipelinePoint>& samples, const IdwConfig& cfg,
                            const std::vector<Point2D>& queries, Mismatch& mm) {
    auto prepared = idw_prepare_samples(samples, cfg);
    REQUIRE(prepared.has_value());
    std::vector<ConstraintLine> faults;
    for (const ConstraintLine& line : cfg.constraints) {
        if (line.is_fault && line.vertices.size() >= 2) faults.push_back(line);
    }
    auto interp = IdwInterpolator::create(samples, cfg);
    REQUIRE(interp.has_value());
    for (const Point2D& q : queries) {
        const double expected = reference_idw(*prepared, cfg, faults, q);
        auto got = interp->evaluate(q);
        REQUIRE(got.has_value());
        ++mm.compared;
        if (gs::core::is_nodata(expected)) ++mm.nodata;
        if (*got != expected) {
            ++mm.not_identical;
            const double tol = 1e-12 * std::max(1.0, std::abs(expected));
            if (gs::core::is_nodata(expected) != gs::core::is_nodata(*got) ||
                !(std::abs(*got - expected) <= tol)) {
                ++mm.not_close;
                UNSCOPED_INFO("query (" << q.x << ", " << q.y << "): got " << *got
                                        << ", exhaustive scan " << expected);
            }
        }
    }
}

void check_identical(const Mismatch& mm) {
    CHECK(mm.compared > 0);
    // A different neighbour set (or a tie decided differently) changes the
    // value far beyond rounding.
    CHECK(mm.not_close == 0);
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__FMA__)
    // Same arithmetic, same order: bit-identical where the compiler cannot
    // contract a*b+c differently in the library and in the reference above.
    CHECK(mm.not_identical == 0);
#endif
}

}  // namespace

TEST_CASE("Round4 B: IDW k-NN behind faults equals the exhaustive scan (random data)",
          "[review4][idw][faults]") {
    std::mt19937_64 rng(20261226u);
    std::uniform_real_distribution<double> xy(0.0, 100.0);
    std::uniform_real_distribution<double> zv(-10.0, 10.0);

    std::vector<PipelinePoint> samples;
    for (int i = 0; i < 400; ++i) samples.push_back(PipelinePoint{xy(rng), xy(rng), zv(rng)});
    // Coincident samples with different Z (IDW keeps duplicates): an exact
    // interpolator returns the first one in input order.
    samples.push_back(PipelinePoint{samples[17].x, samples[17].y, 123.0});
    samples.push_back(PipelinePoint{samples[5].x, samples[5].y, -77.0});

    std::vector<ConstraintLine> faults;
    faults.push_back(fault_line({{10.0, 5.0}, {35.0, 40.0}, {30.0, 80.0}, {55.0, 95.0}}));
    faults.push_back(fault_line({{60.0, 0.0}, {60.0, 55.0}}));
    faults.push_back(fault_line({{70.0, 60.0}, {90.0, 60.0}, {90.0, 85.0}, {70.0, 85.0}}, true));
    faults.push_back(fault_line({{0.0, 50.0}, {25.0, 52.0}}));

    std::vector<Point2D> queries;
    for (int i = 0; i < 160; ++i) queries.push_back(Point2D{xy(rng), xy(rng)});
    for (std::size_t i : {std::size_t{0}, std::size_t{5}, std::size_t{17}, std::size_t{200},
                          std::size_t{400}, std::size_t{401}}) {
        queries.push_back(Point2D{samples[i].x, samples[i].y});  // nodes on samples
    }
    queries.push_back(Point2D{80.0, 72.0});    // inside the closed fault
    queries.push_back(Point2D{60.0, 20.0});    // on a fault
    queries.push_back(Point2D{-40.0, 130.0});  // far outside the data

    Mismatch mm;
    for (std::size_t k : {std::size_t{1}, std::size_t{3}, std::size_t{8}, std::size_t{24}}) {
        for (double sigma : {0.0, 0.75}) {
            for (double radius : {0.0, 12.0, 45.0}) {
                for (int aniso = 0; aniso < 2; ++aniso) {
                    IdwConfig cfg;
                    cfg.power = (k == 3) ? 3.3 : 2.0;
                    cfg.smooth = sigma;
                    cfg.search_radius = radius;
                    cfg.max_neighbors = k;
                    if (aniso == 1) {
                        cfg.anisotropy.ratio = 2.5;
                        cfg.anisotropy.angle_degrees = 33.0;
                    }
                    cfg.constraints = faults;
                    compare_with_reference(samples, cfg, queries, mm);
                }
            }
        }
    }
    INFO("compared " << mm.compared << " nodes, " << mm.nodata << " NoData");
    check_identical(mm);
    CHECK(mm.nodata > 0);              // some nodes see no sample at all
    CHECK(mm.nodata < mm.compared);
}

TEST_CASE("Round4 B: IDW k-NN behind faults decides distance ties like the exhaustive scan",
          "[review4][idw][faults]") {
    // Samples on an integer lattice and nodes on lattice points and cell
    // centres: many samples are exactly equidistant, so the k-th neighbour is
    // decided by the input-index tie-break. The input order is shuffled to
    // make that order unrelated to the geometry.
    std::vector<PipelinePoint> samples;
    for (int j = 0; j < 14; ++j) {
        for (int i = 0; i < 14; ++i) {
            samples.push_back(PipelinePoint{double(i), double(j),
                                            std::sin(0.9 * i) * 3.0 + std::cos(1.7 * j) + 0.01 * i * j});
        }
    }
    std::mt19937_64 rng(4242u);
    std::shuffle(samples.begin(), samples.end(), rng);

    std::vector<ConstraintLine> faults;
    faults.push_back(fault_line({{4.5, -1.0}, {4.5, 7.25}}));
    faults.push_back(fault_line({{8.25, 3.5}, {14.0, 3.5}}));
    faults.push_back(fault_line({{9.5, 9.5}, {11.5, 9.5}, {11.5, 11.5}, {9.5, 11.5}}, true));

    std::vector<Point2D> queries;
    for (int j = 0; j <= 26; ++j) {
        for (int i = 0; i <= 26; ++i) queries.push_back(Point2D{0.5 * i, 0.5 * j});
    }

    Mismatch mm;
    for (std::size_t k : {std::size_t{2}, std::size_t{4}, std::size_t{7}, std::size_t{12}}) {
        // A huge smoothing factor makes every kernel distance sqrt(h^2 +
        // sigma^2) round to the same value: the scan then keeps the k lowest
        // input indices, which only a complete candidate list reproduces.
        for (double sigma : {0.0, 0.5, 1.0e9}) {
            for (double radius : {0.0, 3.0}) {
                IdwConfig cfg;
                cfg.smooth = sigma;
                cfg.search_radius = radius;
                cfg.max_neighbors = k;
                cfg.constraints = faults;
                compare_with_reference(samples, cfg, queries, mm);
            }
        }
    }
    INFO("compared " << mm.compared << " nodes");
    check_identical(mm);
}

TEST_CASE("Round4 B: IDW k-NN behind faults with large coordinates and enclosed nodes",
          "[review4][idw][faults]") {
    // UTM-like coordinates: the working-space lag loses absolute precision,
    // which the candidate search has to allow for.
    const double x0 = 512345.25;
    const double y0 = 5234567.5;
    std::mt19937_64 rng(77u);
    std::uniform_real_distribution<double> off(0.0, 2000.0);
    std::uniform_real_distribution<double> tiny(-1e-9, 1e-9);
    std::uniform_real_distribution<double> zv(100.0, 300.0);

    std::vector<PipelinePoint> samples;
    for (int i = 0; i < 300; ++i) {
        samples.push_back(PipelinePoint{x0 + off(rng), y0 + off(rng), zv(rng)});
    }
    // A cluster of samples within rounding distance of one location.
    for (int i = 0; i < 40; ++i) {
        samples.push_back(PipelinePoint{x0 + 700.0 + tiny(rng), y0 + 900.0 + tiny(rng), zv(rng)});
    }

    std::vector<ConstraintLine> faults;
    faults.push_back(fault_line({{x0 + 400.0, y0 - 100.0}, {x0 + 900.0, y0 + 2100.0}}));
    // A closed fault around (1500, 500) with no sample inside sight of the
    // enclosed nodes except those inside the ring.
    faults.push_back(fault_line({{x0 + 1400.0, y0 + 400.0},
                                 {x0 + 1600.0, y0 + 400.0},
                                 {x0 + 1600.0, y0 + 600.0},
                                 {x0 + 1400.0, y0 + 600.0}},
                                true));

    std::vector<Point2D> queries;
    for (int i = 0; i < 120; ++i) queries.push_back(Point2D{x0 + off(rng), y0 + off(rng)});
    queries.push_back(Point2D{x0 + 700.0, y0 + 900.0});    // in the cluster
    queries.push_back(Point2D{x0 + 1500.0, y0 + 500.0});   // enclosed
    queries.push_back(Point2D{x0 + 1450.0, y0 + 590.0});   // enclosed

    Mismatch mm;
    for (std::size_t k : {std::size_t{1}, std::size_t{6}, std::size_t{16}}) {
        for (double sigma : {0.0, 2.0}) {
            for (double radius : {0.0, 250.0}) {
                for (double ratio : {1.0, 3.0}) {
                    IdwConfig cfg;
                    cfg.smooth = sigma;
                    cfg.search_radius = radius;
                    cfg.max_neighbors = k;
                    cfg.anisotropy.ratio = ratio;
                    cfg.anisotropy.angle_degrees = -20.0;
                    cfg.constraints = faults;
                    compare_with_reference(samples, cfg, queries, mm);
                }
            }
        }
    }
    INFO("compared " << mm.compared << " nodes");
    check_identical(mm);
}

TEST_CASE("Round4 B: IDW grid with faults and a neighbour cap matches the exhaustive scan",
          "[review4][idw][faults]") {
    // Through the grid entry point (threaded evaluation) on a data set large
    // enough that the candidate list is a small fraction of the samples.
    std::mt19937_64 rng(99u);
    std::uniform_real_distribution<double> xy(0.0, 1000.0);
    std::vector<PipelinePoint> samples;
    for (int i = 0; i < 6000; ++i) {
        const double x = xy(rng);
        const double y = xy(rng);
        samples.push_back(PipelinePoint{x, y, 50.0 + 0.02 * x + 10.0 * std::sin(0.01 * y) +
                                                  (x > 500.0 ? 40.0 : 0.0)});
    }
    IdwConfig cfg;
    cfg.max_neighbors = 12;
    cfg.constraints.push_back(fault_line({{500.0, -10.0}, {500.0, 1010.0}}));
    cfg.constraints.push_back(fault_line({{100.0, 300.0}, {420.0, 340.0}, {450.0, 700.0}}));

    GridGeometry geom;
    geom.rows = 24;
    geom.cols = 24;
    geom.xmin = 0.0;
    geom.xmax = 1000.0;
    geom.ymin = 0.0;
    geom.ymax = 1000.0;

    auto grid = grid_idw(samples, geom, cfg);
    REQUIRE(grid.has_value());

    auto prepared = idw_prepare_samples(samples, cfg);
    REQUIRE(prepared.has_value());

    // Node by node on this thread, for a like-for-like timing against the
    // reference below.
    auto interp = IdwInterpolator::create(samples, cfg);
    REQUIRE(interp.has_value());
    double checksum = 0.0;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint64_t r = 0; r < geom.rows; ++r) {
        for (std::uint64_t c = 0; c < geom.cols; ++c) {
            checksum += *interp->evaluate(Point2D{geom.x_at(c), geom.y_at(r)});
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    CHECK(std::isfinite(checksum));
    Mismatch mm;
    double step_across_fault = 0.0;
    const auto t2 = std::chrono::steady_clock::now();
    for (std::uint64_t r = 0; r < geom.rows; ++r) {
        for (std::uint64_t c = 0; c < geom.cols; ++c) {
            const Point2D q{geom.x_at(c), geom.y_at(r)};
            const double expected = reference_idw(*prepared, cfg, cfg.constraints, q);
            const double got = grid->at(r, c);
            ++mm.compared;
            if (got != expected) {
                ++mm.not_identical;
                if (!(std::abs(got - expected) <= 1e-12 * std::max(1.0, std::abs(expected)))) {
                    ++mm.not_close;
                }
            }
        }
        // The fault at x = 500 keeps the +40 step sharp: the nodes left and
        // right of it differ by about the step.
        step_across_fault = std::max(step_across_fault,
                                     std::abs(grid->at(r, 12) - grid->at(r, 11)));
    }
    const auto t3 = std::chrono::steady_clock::now();
    check_identical(mm);
    CHECK(step_across_fault > 30.0);
    // The candidate search must not degenerate into the scan it replaces
    // (expected: well over an order of magnitude apart at this size).
    using Ms = std::chrono::duration<double, std::milli>;
    const double fast_ms = Ms(t1 - t0).count();
    const double scan_ms = Ms(t3 - t2).count();
    INFO("IDW 6000 samples, 576 nodes, k = 12, faults: KD-tree candidate search "
         << fast_ms << " ms, exhaustive scan " << scan_ms << " ms (one thread each)");
    CHECK(fast_ms < scan_ms);
}
