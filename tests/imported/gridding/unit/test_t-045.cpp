// =============================================================================
//  tests/unit/test_t-045.cpp — T-045: Nearest Neighbor, Polynomial Regression,
//  Local Polynomial, Moving Average & Data Metrics (20 stats)
//
//  Wave 2 / WS-04, Spec Ch. 4, Doc 03 §3.5 and §6 (Oracle G-02).
// =============================================================================

#include "../../libs/gs_gridding/src/grid_metrics.hpp"
#include "../../libs/gs_gridding/src/grid_nn_ma_poly.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <vector>
#include <string>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::is_nodata;
using gs::core::JobContext;
using gs::core::kNoDataValue;
using gs::core::Point2D;

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

double poly2(double x, double y) {
    return 2.0 + 3.0 * x - 4.0 * y + 0.5 * x * x - x * y + 2.0 * y * y;
}

// Deterministic Halton sequence (matches the G-02 oracle).
double halton(std::size_t i, int base) {
    double f = 1.0, r = 0.0;
    std::size_t idx = i + 1;
    while (idx > 0) {
        f /= static_cast<double>(base);
        r += f * static_cast<double>(idx % static_cast<std::size_t>(base));
        idx /= static_cast<std::size_t>(base);
    }
    return r;
}

std::vector<PipelinePoint> halton_samples(std::size_t n, double xmin, double xmax,
                                          double ymin, double ymax) {
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = xmin + (xmax - xmin) * halton(i, 2);
        const double y = ymin + (ymax - ymin) * halton(i, 3);
        pts.push_back(PipelinePoint{x, y, poly2(x, y)});
    }
    return pts;
}

GridGeometry g02_geom() {
    GridGeometry g;
    g.rows = 21;
    g.cols = 21;
    g.xmin = -5.0;
    g.xmax = 5.0;
    g.ymin = -4.0;
    g.ymax = 4.0;
    return g;
}

} // namespace

// -----------------------------------------------------------------------------
//  Oracle G-02: polynomial drift
// -----------------------------------------------------------------------------
TEST_CASE("T-045 G-02 global polynomial regression reproduces degree-2 drift < 1e-10",
          "[t045][g02][poly]") {
    auto samples = halton_samples(40, -5.0, 5.0, -4.0, 4.0);
    PolynomialConfig cfg;
    cfg.degree = 2;

    auto terms = polynomial_terms(cfg);
    REQUIRE(terms.has_value());
    REQUIRE(terms->size() == 6);
    // [1, x, y, x^2, xy, y^2]
    CHECK((*terms)[0].a == 0);
    CHECK((*terms)[0].b == 0);
    CHECK((*terms)[1].a == 1);
    CHECK((*terms)[1].b == 0);
    CHECK((*terms)[2].a == 0);
    CHECK((*terms)[2].b == 1);
    CHECK((*terms)[3].a == 2);
    CHECK((*terms)[3].b == 0);
    CHECK((*terms)[4].a == 1);
    CHECK((*terms)[4].b == 1);
    CHECK((*terms)[5].a == 0);
    CHECK((*terms)[5].b == 2);

    auto model = fit_polynomial_regression(samples, cfg);
    REQUIRE(model.has_value());
    REQUIRE(model->coefficients.size() == 6);
    CHECK(model->rms_residual < 1e-12);

    // Coefficients in the scaled basis are the same polynomial: check values.
    const GridGeometry geom = g02_geom();
    JobContext job;
    auto grid = grid_polynomial_regression(samples, geom, cfg, &job);
    REQUIRE(grid.has_value());
    REQUIRE(grid->has_consistent_size());
    double max_err = 0.0;
    for (uint64_t r = 0; r < geom.rows; ++r) {
        for (uint64_t c = 0; c < geom.cols; ++c) {
            const double want = poly2(geom.x_at(c), geom.y_at(r));
            const double got = grid->at(r, c);
            REQUIRE(!is_nodata(got));
            max_err = std::max(max_err, std::abs(got - want));
        }
    }
    CHECK(max_err < 1e-10);

    // Independent least-squares check of the coefficients through evaluate().
    for (double x : {-5.0, -2.5, 0.0, 1.7, 5.0}) {
        for (double y : {-4.0, -1.0, 0.3, 4.0}) {
            CHECK(std::abs(model->evaluate(x, y) - poly2(x, y)) < 1e-10);
        }
    }
}

TEST_CASE("T-045 G-02 local polynomial reproduces degree-2 drift < 1e-10", "[t045][g02][local]") {
    auto samples = halton_samples(40, -5.0, 5.0, -4.0, 4.0);
    LocalPolynomialConfig cfg;
    cfg.order = 2;
    cfg.search_radius = 0.75 * 10.0;  // 0.75 * max(ptp(x), ptp(y))
    cfg.weight_power = 2.0;

    auto interp = LocalPolynomialInterpolator::create(samples, cfg);
    REQUIRE(interp.has_value());
    REQUIRE(interp->sample_count() == 40);

    GridGeometry geom = g02_geom();
    JobContext job;
    auto grid = interp->grid(geom, &job);
    REQUIRE(grid.has_value());
    REQUIRE(grid->z.size() == geom.node_count());

    double max_err = 0.0;
    std::size_t checked = 0;
    for (int i = 0; i < 21; i += 5) {
        for (int j = 0; j < 21; j += 5) {
            const double x = geom.x_at(static_cast<uint64_t>(j));
            const double y = geom.y_at(static_cast<uint64_t>(i));
            auto val = interp->evaluate(Point2D{x, y});
            REQUIRE(val.has_value());
            CHECK(!is_nodata(*val));
            max_err = std::max(max_err, std::abs(*val - poly2(x, y)));
            ++checked;
        }
    }
    CHECK(checked == 25);
    CHECK(max_err < 1e-10);
}

TEST_CASE("T-045 local polynomial orders 1/3 use 3 and 10 terms and are exact on matching data",
          "[t045][local]") {
    // Order 1 exact on a plane.
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            const double x = static_cast<double>(i);
            const double y = static_cast<double>(j);
            pts.push_back(PipelinePoint{x, y, 1.0 + 2.0 * x - 3.0 * y});
        }
    }
    LocalPolynomialConfig c1;
    c1.order = 1;
    c1.search_radius = 10.0;
    auto m1 = LocalPolynomialInterpolator::create(pts, c1);
    REQUIRE(m1.has_value());
    auto v1 = m1->evaluate(Point2D{1.5, 2.25});
    REQUIRE(v1.has_value());
    CHECK(std::abs(*v1 - (1.0 + 2.0 * 1.5 - 3.0 * 2.25)) < 1e-11);

    // Order 3 exact on a cubic.
    auto cubic = [](double x, double y) {
        return 1.0 + x + 2.0 * y + 0.5 * x * x - x * y + y * y + 0.25 * x * x * x -
               0.5 * x * x * y + 0.75 * x * y * y - 0.125 * y * y * y;
    };
    std::vector<PipelinePoint> p3;
    for (int i = 0; i < 13; ++i) {
        for (int j = 0; j < 13; ++j) {
            const double x = -1.5 + 0.25 * i;
            const double y = -1.5 + 0.25 * j;
            p3.push_back(PipelinePoint{x, y, cubic(x, y)});
        }
    }
    LocalPolynomialConfig c3;
    c3.order = 3;
    c3.search_radius = 0.6;
    auto m3 = LocalPolynomialInterpolator::create(p3, c3);
    REQUIRE(m3.has_value());
    auto v3 = m3->evaluate(Point2D{0.1, -0.2});
    REQUIRE(v3.has_value());
    CHECK(std::abs(*v3 - cubic(0.1, -0.2)) < 1e-9);

    // Invalid order rejected.
    LocalPolynomialConfig bad;
    bad.order = 4;
    auto bad_res = LocalPolynomialInterpolator::create(p3, bad);
    REQUIRE_FALSE(bad_res.has_value());
    CHECK(bad_res.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-045 polynomial config validation and rank deficiency", "[t045][poly]") {
    PolynomialConfig bad;
    bad.degree = 0;
    auto res = fit_polynomial_regression(std::vector<PipelinePoint>{{0, 0, 1}}, bad);
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == ErrorCode::InvalidArgument);

    // Too few samples.
    PolynomialConfig cfg;
    cfg.degree = 2;
    std::vector<PipelinePoint> few{{0, 0, 1}, {1, 0, 2}, {0, 1, 3}};
    auto r2 = fit_polynomial_regression(few, cfg);
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().code == ErrorCode::InvalidArgument);

    // Rank deficient: all samples on a line.
    std::vector<PipelinePoint> line;
    for (int i = 0; i < 10; ++i) line.push_back(PipelinePoint{static_cast<double>(i), 2.0 * i, 1.0});
    auto r3 = fit_polynomial_regression(line, cfg);
    REQUIRE_FALSE(r3.has_value());
    CHECK(r3.error().code == ErrorCode::SingularMatrix);

    // Asymmetric exponents: px = 2, py = 1, pt = 3 -> terms with a <= 2, b <= 1, a+b <= 3.
    PolynomialConfig asym;
    asym.px = 2;
    asym.py = 1;
    asym.pt = 3;
    auto terms = polynomial_terms(asym);
    REQUIRE(terms.has_value());
    for (const PolyTerm& t : *terms) {
        CHECK(t.a <= 2);
        CHECK(t.b <= 1);
        CHECK(t.a + t.b <= 3);
    }
    // (0,0),(1,0),(0,1),(2,0),(1,1),(0,2>1 skip),(3,0>2 skip),(2,1),(1,2 skip),(0,3 skip)
    CHECK(terms->size() == 6);
}

// -----------------------------------------------------------------------------
//  Nearest Neighbor
// -----------------------------------------------------------------------------
TEST_CASE("T-045 nearest neighbor reproduces samples and respects radius/faults",
          "[t045][nn]") {
    std::vector<PipelinePoint> pts{{0.0, 0.0, 10.0}, {2.0, 0.0, 20.0}, {0.0, 2.0, 30.0},
                                   {5.0, 5.0, 40.0}};
    NearestNeighborConfig cfg;
    auto interp = NearestNeighborInterpolator::create(pts, cfg);
    REQUIRE(interp.has_value());

    // Exact at samples (G-01).
    for (const PipelinePoint& p : pts) {
        auto v = interp->evaluate(Point2D{p.x, p.y});
        REQUIRE(v.has_value());
        CHECK(*v == p.z);
    }

    // Nearest by anisotropic lag: (0.9, 0.9) nearer to (0,0) than (2,0)/(0,2).
    auto v = interp->evaluate(Point2D{0.9, 0.9});
    REQUIRE(v.has_value());
    CHECK(*v == 10.0);

    // Radius restricts; outside -> NoData.
    cfg.search_radius = 1.0;
    auto lim = NearestNeighborInterpolator::create(pts, cfg);
    REQUIRE(lim.has_value());
    auto out = lim->evaluate(Point2D{1.5, 1.5});
    REQUIRE(out.has_value());
    CHECK(*out == kNoDataValue);

    // Fault barrier: a vertical fault between the query and nearest sample.
    NearestNeighborConfig fc;
    ConstraintLine fault;
    fault.vertices = {{1.0, -10.0}, {1.0, 10.0}};
    fault.is_fault = true;
    fc.constraints.push_back(fault);
    auto fi = NearestNeighborInterpolator::create(pts, fc);
    REQUIRE(fi.has_value());
    // Query at (1.2, 0.0): (2,0) is visible at distance 0.8; (0,0) blocked.
    auto fv = fi->evaluate(Point2D{1.2, 0.0});
    REQUIRE(fv.has_value());
    CHECK(*fv == 20.0);
    // Query at (1.0, 0.0) sits on the fault: both sides blocked except exact hits.
    // Query at (0.8, 0.0): (0,0) visible -> 10.
    auto fv2 = fi->evaluate(Point2D{0.8, 0.0});
    REQUIRE(fv2.has_value());
    CHECK(*fv2 == 10.0);

    // Anisotropic ratio 2 along X: (2,0) is closer in working space than (0,2).
    NearestNeighborConfig ac;
    ac.anisotropy.ratio = 2.0;
    auto ai = NearestNeighborInterpolator::create(
        std::vector<PipelinePoint>{{2.0, 0.0, 1.0}, {0.0, 2.0, 2.0}}, ac);
    REQUIRE(ai.has_value());
    auto av = ai->evaluate(Point2D{1.9, 0.0});
    REQUIRE(av.has_value());
    CHECK(*av == 1.0);

    // Batch + grid.
    const GridGeometry geom{5, 5, 0.0, 4.0, 0.0, 4.0};
    JobContext job;
    auto g = interp->grid(geom, &job);
    REQUIRE(g.has_value());
    REQUIRE(g->has_consistent_size());
    // Node (0,0) is a sample.
    CHECK(g->at(0, 0) == 10.0);
    // Node at (4,4) nearest sample is (5,5) -> 40.
    CHECK(g->at(4, 4) == 40.0);
}

// -----------------------------------------------------------------------------
//  Moving Average
// -----------------------------------------------------------------------------
TEST_CASE("T-045 moving average arithmetic mean, ellipse and min/max neighbours",
          "[t045][ma]") {
    std::vector<PipelinePoint> pts{{0.0, 0.0, 1.0}, {1.0, 0.0, 2.0},
                                   {0.0, 1.0, 3.0}, {1.0, 1.0, 4.0}};
    MovingAverageConfig cfg;
    cfg.search_radius = 10.0;
    auto ma = MovingAverageInterpolator::create(pts, cfg);
    REQUIRE(ma.has_value());

    auto v = ma->evaluate(Point2D{0.5, 0.5});
    REQUIRE(v.has_value());
    CHECK(std::abs(*v - 2.5) < 1e-13);

    // max_neighbors = 2 -> the two nearest are (0,0)=1 and (1,0)/(0,1)=2/3.
    // All four are equidistant from (0.5,0.5) -> tie break by index -> 10.0? no:
    // (0,0) index 0, dist^2 = 0.5; (1,0) index 1, 0.5; (0,1) index 2, 0.5.
    cfg.max_neighbors = 2;
    auto ma2 = MovingAverageInterpolator::create(pts, cfg);
    REQUIRE(ma2.has_value());
    auto v2 = ma2->evaluate(Point2D{0.5, 0.5});
    REQUIRE(v2.has_value());
    CHECK(std::abs(*v2 - 1.5) < 1e-13);

    // min_neighbors = 3 with radius 0.5 -> only (0,0) inside -> NoData.
    cfg.max_neighbors = 0;
    cfg.min_neighbors = 3;
    cfg.search_radius = 0.5;
    auto ma3 = MovingAverageInterpolator::create(pts, cfg);
    REQUIRE(ma3.has_value());
    auto v3 = ma3->evaluate(Point2D{0.1, 0.1});
    REQUIRE(v3.has_value());
    CHECK(*v3 == kNoDataValue);

    // Ellipse: R1=2 (x), R2=0.5 (y) -> only (0,0) and (1,0) inside query (0.5,0.1).
    MovingAverageConfig ec;
    ec.search_radius = 2.0;
    ec.radius_minor = 0.5;
    auto ma4 = MovingAverageInterpolator::create(pts, ec);
    REQUIRE(ma4.has_value());
    auto v4 = ma4->evaluate(Point2D{0.5, 0.1});
    REQUIRE(v4.has_value());
    CHECK(std::abs(*v4 - 1.5) < 1e-13);

    // Units check on the pure mean of a symmetric set.
    MovingAverageConfig uc;
    uc.search_radius = 0.2;
    auto ma5 = MovingAverageInterpolator::create(
        std::vector<PipelinePoint>{{0, 0, 5}, {1, 0, 7}}, uc);
    REQUIRE(ma5.has_value());
    auto v5 = ma5->evaluate(Point2D{0.0, 0.0});
    REQUIRE(v5.has_value());
    CHECK(*v5 == 5.0);
}

TEST_CASE("T-045 moving average validation errors", "[t045][ma]") {
    MovingAverageConfig cfg;
    cfg.min_neighbors = 0;
    auto res = MovingAverageInterpolator::create(
        std::vector<PipelinePoint>{{0, 0, 1}}, cfg);
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == ErrorCode::InvalidArgument);

    MovingAverageConfig r;
    r.search_radius = 1.0;
    r.radius_minor = 2.0;
    auto res2 = MovingAverageInterpolator::create(
        std::vector<PipelinePoint>{{0, 0, 1}}, r);
    REQUIRE_FALSE(res2.has_value());
    CHECK(res2.error().code == ErrorCode::InvalidArgument);

    // No valid samples.
    std::vector<PipelinePoint> none{{0, 0, kNoDataValue}};
    MovingAverageConfig ok;
    auto res3 = MovingAverageInterpolator::create(none, ok);
    REQUIRE_FALSE(res3.has_value());
    CHECK(res3.error().code == ErrorCode::InvalidArgument);
}

// -----------------------------------------------------------------------------
//  Data Metrics (all 20)
// -----------------------------------------------------------------------------
TEST_CASE("T-045 all 20 data metrics names and parse round-trip", "[t045][metrics]") {
    CHECK(kDataMetricCount == 20);
    std::vector<std::string> names;
    for (std::size_t i = 0; i < kDataMetricCount; ++i) {
        const DataMetric m = static_cast<DataMetric>(i);
        const std::string name(data_metric_name(m));
        CHECK(!name.empty());
        CHECK(name != "Unknown");
        names.push_back(name);
        DataMetric parsed{};
        REQUIRE(parse_data_metric(name, parsed));
        CHECK(static_cast<std::size_t>(parsed) == i);
    }
    std::sort(names.begin(), names.end());
    for (std::size_t i = 1; i < names.size(); ++i) CHECK(names[i] != names[i - 1]);
    DataMetric dummy{};
    CHECK(parse_data_metric("zmean", dummy));
    CHECK(dummy == DataMetric::ZMean);
    CHECK_FALSE(parse_data_metric("NotAMetric", dummy));
}

TEST_CASE("T-045 data metrics hand-computed on a 4-point neighbourhood", "[t045][metrics]") {
    // Four points inside the search ellipse around the query (0,0), R1 = 1,
    // lying exactly on the plane z = 4x + 12y.
    std::vector<PipelinePoint> pts{{0.25, 0.0, 1.0},
                                   {0.5, 0.0, 2.0},
                                   {0.75, 0.0, 3.0},
                                   {0.25, 0.25, 4.0}};
    DataMetricsConfig cfg;
    cfg.search_radius = 1.0;

    auto res = compute_data_metrics(pts, Point2D{0.0, 0.0}, cfg);
    REQUIRE(res.has_value());
    const DataMetricsResult& r = *res;
    CHECK(r.neighbor_count == 4);

    // Z order
    CHECK(r[DataMetric::ZMin] == 1.0);
    CHECK(r[DataMetric::ZMax] == 4.0);
    CHECK(r[DataMetric::ZRange] == 3.0);
    CHECK(std::abs(r[DataMetric::ZMedian] - 2.5) < 1e-13);
    CHECK(std::abs(r[DataMetric::ZIqr] - 1.5) < 1e-13);
    // Z moments
    CHECK(std::abs(r[DataMetric::ZMean] - 2.5) < 1e-13);
    CHECK(std::abs(r[DataMetric::ZVariance] - 1.25) < 1e-13);
    CHECK(std::abs(r[DataMetric::ZStdDev] - std::sqrt(1.25)) < 1e-13);
    CHECK(std::abs(r[DataMetric::ZSkewness]) < 1e-13);  // symmetric
    // m4 = ((1.5^4 + 0.5^4) * 2) / 4 = (5.0625+0.0625)/2 = 2.5625; var^2 = 1.5625
    CHECK(std::abs(r[DataMetric::ZKurtosis] - 2.5625 / 1.5625) < 1e-12);
    CHECK(std::abs(r[DataMetric::ZCv] - std::sqrt(1.25) / 2.5) < 1e-13);
    // Z other
    CHECK(r[DataMetric::ZCount] == 4.0);
    CHECK(r[DataMetric::ZSum] == 10.0);
    // distances: 0.25, 0.5, 0.75, sqrt(0.125)
    const double d4 = std::sqrt(0.125);
    CHECK(std::abs(r[DataMetric::NearestDistance] - 0.25) < 1e-13);
    CHECK(std::abs(r[DataMetric::MeanDistance] - (0.25 + 0.5 + 0.75 + d4) / 4.0) < 1e-13);
    CHECK(std::abs(r[DataMetric::Density] - 4.0 / kPi) < 1e-12);
    // Offset: centroid (0.4375, 0.0625)
    CHECK(std::abs(r[DataMetric::Offset] - std::sqrt(0.4375 * 0.4375 + 0.0625 * 0.0625)) < 1e-13);
    // Local plane: z = 4x + 12y -> A=4, B=12, C=0 at the query
    CHECK(std::abs(r[DataMetric::PlaneSlope] - std::atan(std::sqrt(16.0 + 144.0))) < 1e-12);
    CHECK(std::abs(r[DataMetric::PlaneAspect] - std::atan2(-4.0, -12.0)) < 1e-12);
    CHECK(std::abs(r[DataMetric::PlaneResidualRms]) < 1e-12);

    // Collinear neighbourhood: the plane fit is rank deficient -> NoData.
    std::vector<PipelinePoint> col{{0.25, 0.0, 1.0}, {0.5, 0.0, 2.0}, {0.75, 0.0, 3.0}};
    auto cres = compute_data_metrics(col, Point2D{0.0, 0.0}, cfg);
    REQUIRE(cres.has_value());
    CHECK((*cres)[DataMetric::PlaneSlope] == kNoDataValue);
    CHECK((*cres)[DataMetric::PlaneAspect] == kNoDataValue);
    CHECK((*cres)[DataMetric::PlaneResidualRms] == kNoDataValue);
    CHECK((*cres)[DataMetric::ZMean] == 2.0);

    // All metric glyph order stable and every value finite or NoData.
    for (double v : r.values) CHECK((std::isfinite(v) || v == kNoDataValue));
}

TEST_CASE("T-045 data metrics plane slope/aspect match analytic tilted plane",
          "[t045][metrics]") {
    // z = A x + B y + C with A = 1, B = -1 -> slope atan(sqrt(2)), aspect atan2(-1, 1)
    std::vector<PipelinePoint> pts;
    for (int i = -3; i <= 3; ++i) {
        for (int j = -3; j <= 3; ++j) {
            const double x = 0.25 * i;
            const double y = 0.25 * j;
            pts.push_back(PipelinePoint{x, y, 1.0 * x - 1.0 * y + 2.0});
        }
    }
    DataMetricsConfig cfg;
    cfg.search_radius = 5.0;
    auto res = compute_data_metrics(pts, Point2D{0.1, 0.1}, cfg);
    REQUIRE(res.has_value());
    CHECK(std::abs((*res)[DataMetric::PlaneSlope] - std::atan(std::sqrt(2.0))) < 1e-10);
    CHECK(std::abs((*res)[DataMetric::PlaneAspect] - std::atan2(-1.0, 1.0)) < 1e-10);
    CHECK(std::abs((*res)[DataMetric::PlaneResidualRms]) < 1e-10);
    CHECK((*res)[DataMetric::ZCount] == 49.0);
}

TEST_CASE("T-045 data metrics degenerate neighbourhoods give NoData", "[t045][metrics]") {
    std::vector<PipelinePoint> pts{{5.0, 5.0, 1.0}};
    DataMetricsConfig cfg;
    cfg.search_radius = 0.5;
    auto res = compute_data_metrics(pts, Point2D{0.0, 0.0}, cfg);
    REQUIRE(res.has_value());
    CHECK(res->neighbor_count == 0);
    for (double v : res->values) CHECK(v == kNoDataValue);

    // Single neighbour: skew/kurtosis/plane undefined.
    cfg.search_radius = 10.0;
    auto res2 = compute_data_metrics(pts, Point2D{0.0, 0.0}, cfg);
    REQUIRE(res2.has_value());
    CHECK(res2->neighbor_count == 1);
    CHECK((*res2)[DataMetric::ZMean] == 1.0);
    CHECK((*res2)[DataMetric::ZSkewness] == kNoDataValue);
    CHECK((*res2)[DataMetric::ZKurtosis] == kNoDataValue);
    CHECK((*res2)[DataMetric::PlaneSlope] == kNoDataValue);
    CHECK((*res2)[DataMetric::PlaneAspect] == kNoDataValue);
    CHECK((*res2)[DataMetric::PlaneResidualRms] == kNoDataValue);
}

TEST_CASE("T-045 data metrics grid_all produces 20 grids, grid(metric) matches",
          "[t045][metrics]") {
    auto samples = halton_samples(60, 0.0, 10.0, 0.0, 10.0);
    DataMetricsConfig cfg;
    cfg.search_radius = 3.0;
    auto ev = DataMetricsEvaluator::create(samples, cfg);
    REQUIRE(ev.has_value());

    const GridGeometry geom{6, 5, 0.0, 10.0, 0.0, 10.0};
    JobContext job;
    auto all = ev->grid_all(geom, &job);
    REQUIRE(all.has_value());
    REQUIRE(all->size() == 20);
    for (const Grid2D& g : *all) {
        REQUIRE(g.has_consistent_size());
        CHECK(g.z.size() == 30);
    }
    // ZMean grid matches direct evaluation at a node.
    auto direct = ev->evaluate(Point2D{geom.x_at(2), geom.y_at(3)});
    REQUIRE(direct.has_value());
    CHECK(std::abs((*all)[static_cast<std::size_t>(DataMetric::ZMean)].at(3, 2) -
                   (*direct)[DataMetric::ZMean]) == 0.0);
    CHECK((*all)[static_cast<std::size_t>(DataMetric::ZCount)].at(3, 2) ==
          static_cast<double>(direct->neighbor_count));

    auto one = ev->grid(DataMetric::ZMax, geom, &job);
    REQUIRE(one.has_value());
    CHECK(one->at(3, 2) == (*all)[static_cast<std::size_t>(DataMetric::ZMax)].at(3, 2));
}

TEST_CASE("T-045 data metrics free functions and cancellation", "[t045][metrics]") {
    auto samples = halton_samples(20, 0.0, 1.0, 0.0, 1.0);
    DataMetricsConfig cfg;
    cfg.search_radius = 0.5;
    const GridGeometry geom{4, 4, 0.0, 1.0, 0.0, 1.0};
    JobContext job;
    auto g = grid_data_metric(samples, geom, DataMetric::ZMedian, cfg, job);
    REQUIRE(g.has_value());
    REQUIRE(g->has_consistent_size());

    auto all = grid_all_data_metrics(samples, geom, cfg, job);
    REQUIRE(all.has_value());
    REQUIRE(all->size() == 20);

    JobContext cancelled;
    cancelled.request_cancel();
    auto c = grid_all_data_metrics(samples, geom, cfg, cancelled);
    REQUIRE_FALSE(c.has_value());
    CHECK(c.error().code == ErrorCode::Cancelled);
}
