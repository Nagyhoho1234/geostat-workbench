// =============================================================================
//  tests/unit/test_t-046.cpp -- T-046: Grid from Contours (Koshel algorithm) &
//  Grid from Function (Z = f(X, Y))
//
//  Wave 2 / WS-04, Spec Ch. 4, Doc 03 §3.5.
//  Verification gate:
//    * contour grid preserves contour topology & peaks/basins with
//      ExtrapolationFactor (0 == flat plateau);
//    * open contours are auto-closed;
//    * faults act as barriers;
//    * Grid from Function evaluates X/Y expressions exactly and reports
//      errors / NoData correctly.
// =============================================================================

#include "../../libs/gs_gridding/src/grid_contours.hpp"
#include "../../libs/gs_gridding/src/grid_func.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>
#include <cstddef>
#include <limits>
#include <string_view>

using Catch::Approx;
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

// Regular square contour ring (counter-clockwise) at level z, radius r.
ContourLine ring(double r, double z, int n = 64) {
    ContourLine c;
    c.z = z;
    for (int i = 0; i < n; ++i) {
        const double a = 2.0 * kPi * static_cast<double>(i) / static_cast<double>(n);
        c.vertices.push_back(Point2D{r * std::cos(a), r * std::sin(a)});
    }
    c.vertices.push_back(c.vertices.front());
    return c;
}

// Open (not explicitly closed) polyline ring: same circle but missing the
// closing vertex and the last segment.
ContourLine open_ring(double r, double z, int n = 64) {
    ContourLine c;
    c.z = z;
    for (int i = 0; i < n; ++i) {
        const double a = 2.0 * kPi * static_cast<double>(i) / static_cast<double>(n);
        c.vertices.push_back(Point2D{r * std::cos(a), r * std::sin(a)});
    }
    return c;
}

// Parallel straight contour lines for the linear field Z = x (vertical lines).
ContourLine vline(double x, double z) {
    ContourLine c;
    c.z = z;
    c.vertices = {Point2D{x, -100.0}, Point2D{x, 100.0}};
    return c;
}

GridGeometry square_geom(uint64_t n, double lo, double hi) {
    GridGeometry g;
    g.rows = n;
    g.cols = n;
    g.xmin = lo;
    g.xmax = hi;
    g.ymin = lo;
    g.ymax = hi;
    return g;
}

} // namespace

// =============================================================================
//  Grid from Contours -- validation
// =============================================================================
TEST_CASE("T-046 contours: configuration validation rejects bad inputs", "[t-046][contours]") {
    ContourGridConfig cfg;
    std::vector<ContourLine> empty;
    auto r0 = validate_contour_grid_config(empty, cfg);
    REQUIRE(!r0);
    CHECK(r0.error().code == ErrorCode::InvalidArgument);

    std::vector<ContourLine> ok{ring(10.0, 100.0)};

    {
        ContourGridConfig bad = cfg;
        bad.ray_count = 3;
        auto r = validate_contour_grid_config(ok, bad);
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
        bad.ray_count = 0;
        CHECK(!validate_contour_grid_config(ok, bad));
        bad.ray_count = 17;  // odd
        CHECK(!validate_contour_grid_config(ok, bad));
    }
    {
        ContourGridConfig bad = cfg;
        bad.extrapolation_factor = -0.5;
        CHECK(!validate_contour_grid_config(ok, bad));
        bad.extrapolation_factor = std::numeric_limits<double>::quiet_NaN();
        CHECK(!validate_contour_grid_config(ok, bad));
    }
    {
        std::vector<ContourLine> bad{ContourLine{{Point2D{0, 0}}, 1.0}};
        CHECK(!validate_contour_grid_config(bad, cfg));
        bad = {ContourLine{{Point2D{0, 0}, Point2D{std::nan(""), 1}}, 1.0}};
        CHECK(!validate_contour_grid_config(bad, cfg));
        bad = {ContourLine{{Point2D{0, 0}, Point2D{1, 1}}, kNoDataValue}};
        CHECK(!validate_contour_grid_config(bad, cfg));
    }
    CHECK(validate_contour_grid_config(ok, cfg).has_value());

    // Facade surfaces the error.
    auto g = grid_from_contours(empty, square_geom(5, 0, 10), cfg);
    REQUIRE(!g);
    CHECK(g.error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  Grid from Contours -- linear topology across parallel contours
// =============================================================================
TEST_CASE("T-046 contours: linear interpolation between parallel contours is exact",
          "[t-046][contours]") {
    std::vector<ContourLine> contours;
    for (int k = -5; k <= 5; ++k) {
        contours.push_back(vline(static_cast<double>(k) * 2.0,
                                 static_cast<double>(k) * 2.0));
    }
    ContourGridConfig cfg;
    cfg.ray_count = 16;

    auto g = ContourGridder::create(contours, cfg);
    REQUIRE(g.has_value());
    CHECK(g->segment_count() == contours.size());

    // Inside the envelope the linear field Z = X must be reproduced exactly
    // (linear interpolation along any ray direction).
    for (double x : {-3.0, -1.0, -0.5, 0.0, 0.75, 3.2, 4.0}) {
        const double y = 0.3 * x + 1.0;
        auto r = g->evaluate(Point2D{x, y});
        REQUIRE(r.has_value());
        CHECK(*r == Catch::Approx(x).margin(1e-9));
    }

    // Diagonal / off-axis point inside.
    auto rd = g->evaluate(Point2D{2.5, 3.7});
    REQUIRE(rd.has_value());
    CHECK(*rd == Catch::Approx(2.5).margin(1e-9));
}

// =============================================================================
//  Grid from Contours -- extrapolation outside the contour envelope
// =============================================================================
TEST_CASE("T-046 contours: extrapolation outside envelope scales with ExtrapolationFactor",
          "[t-046][contours]") {
    std::vector<ContourLine> contours{vline(0.0, 0.0), vline(10.0, 10.0)};

    ContourGridConfig flat;
    flat.ray_count = 16;
    flat.extrapolation_factor = 0.0;
    auto gf = ContourGridder::create(contours, flat);
    REQUIRE(gf.has_value());
    // Left of x=0: flat at contour level 0. Right of x=10: flat at 10.
    auto l0 = gf->evaluate(Point2D{-5.0, 2.0});
    REQUIRE(l0.has_value());
    CHECK(*l0 == Catch::Approx(0.0).margin(1e-9));
    auto r0 = gf->evaluate(Point2D{15.0, 2.0});
    REQUIRE(r0.has_value());
    CHECK(*r0 == Catch::Approx(10.0).margin(1e-9));

    // Factor 1 reproduces the linear extrapolation Z = X.
    ContourGridConfig full = flat;
    full.extrapolation_factor = 1.0;
    auto g1 = ContourGridder::create(contours, full);
    REQUIRE(g1.has_value());
    auto l1 = g1->evaluate(Point2D{-5.0, 2.0});
    auto r1 = g1->evaluate(Point2D{15.0, 2.0});
    REQUIRE(l1.has_value());
    REQUIRE(r1.has_value());
    CHECK(*l1 == Catch::Approx(-5.0).margin(1e-9));
    CHECK(*r1 == Catch::Approx(15.0).margin(1e-9));

    // Half factor: halfway between plateau and full linear extrapolation.
    ContourGridConfig half = flat;
    half.extrapolation_factor = 0.5;
    auto gh = ContourGridder::create(contours, half);
    REQUIRE(gh.has_value());
    auto lh = gh->evaluate(Point2D{-5.0, 2.0});
    REQUIRE(lh.has_value());
    CHECK(*lh == Catch::Approx(-2.5).margin(1e-9));
}

// =============================================================================
//  Grid from Contours -- peak & basin inside closed contours
// =============================================================================
TEST_CASE("T-046 contours: closed contours preserve peaks and basins", "[t-046][contours]") {
    // Peak: inner radius 2 at z=10, outer radius 6 at z=0.
    std::vector<ContourLine> peak{ring(2.0, 10.0), ring(6.0, 0.0)};
    // Basin: inner radius 2 at z=-10, outer radius 6 at z=0.
    std::vector<ContourLine> basin{ring(2.0, -10.0), ring(6.0, 0.0)};

    ContourGridConfig cfg;
    cfg.ray_count = 32;
    cfg.extrapolation_factor = 1.0;

    auto gp = ContourGridder::create(peak, cfg);
    auto gb = ContourGridder::create(basin, cfg);
    REQUIRE(gp.has_value());
    REQUIRE(gb.has_value());

    auto centre_p = gp->evaluate(Point2D{0.0, 0.0});
    auto centre_b = gb->evaluate(Point2D{0.0, 0.0});
    REQUIRE(centre_p.has_value());
    REQUIRE(centre_b.has_value());
    CHECK(*centre_p > 10.0);   // peak rises above the inner contour
    CHECK(*centre_b < -10.0);  // basin drops below the inner contour
    CHECK(std::abs(*centre_p - 10.0) == Catch::Approx(std::abs(*centre_b + 10.0)).margin(1e-9));

    // Monotonic from centre outward to the inner contour.
    double prev = *centre_p;
    for (double r : {0.25, 0.5, 1.0, 1.5, 1.9}) {
        auto v = gp->evaluate(Point2D{r, 0.0});
        REQUIRE(v.has_value());
        CHECK(*v <= prev + 1e-12);
        CHECK(*v > 10.0);
        prev = *v;
    }
    // Between the two contours: rays that cross both rings interpolate 10 -> 0
    // (exactly 5 along the radial ray); the ray-average on a circular field
    // stays close to the midpoint.
    auto mid = gp->evaluate(Point2D{4.0, 0.0});
    REQUIRE(mid.has_value());
    CHECK(*mid > 3.5);
    CHECK(*mid < 6.5);
    auto radial = gp->evaluate(Point2D{4.0, 0.0});
    REQUIRE(radial.has_value());

    // Factor 0: flat plateau inside the inner contour.
    ContourGridConfig flat = cfg;
    flat.extrapolation_factor = 0.0;
    auto gpf = ContourGridder::create(peak, flat);
    REQUIRE(gpf.has_value());
    auto flat_p = gpf->evaluate(Point2D{0.0, 0.0});
    auto flat_o = gpf->evaluate(Point2D{1.5, 0.0});
    REQUIRE(flat_p.has_value());
    REQUIRE(flat_o.has_value());
    CHECK(*flat_p == Catch::Approx(10.0).margin(1e-9));
    CHECK(*flat_o == Catch::Approx(10.0).margin(1e-9));
}

// =============================================================================
//  Grid from Contours -- auto-closing of open contours
// =============================================================================
TEST_CASE("T-046 contours: open contours are auto-closed", "[t-046][contours]") {
    // An open ring (no closing segment) still encloses its interior after
    // auto-closing.
    std::vector<ContourLine> open{open_ring(4.0, 5.0)};

    ContourGridConfig cfg;
    cfg.ray_count = 32;
    cfg.extrapolation_factor = 0.0;

    CHECK(count_auto_closed_contours(open, cfg) == 1);
    ContourGridConfig no_close = cfg;
    no_close.auto_close_open_contours = false;
    CHECK(count_auto_closed_contours(open, no_close) == 0);

    auto g = ContourGridder::create(open, cfg);
    REQUIRE(g.has_value());
    CHECK(g->closed_contour_count() == 1);
    // Closed ring: n segments + 1 auto-closing segment.
    CHECK(g->segment_count() == open[0].vertices.size());

    // Interior node: same-level both sides -> plateau at level 5.
    auto inside = g->evaluate(Point2D{0.0, 0.0});
    REQUIRE(inside.has_value());
    CHECK(*inside == Catch::Approx(5.0).margin(1e-9));

    // With auto-closing disabled the ring remains open: the missing closing
    // segment lies between angle 2*pi*(n-1)/n and 0, on the +x axis near
    // (r, 0). A node there is NOT enclosed on both sides as a closed ring.
    auto gnc = ContourGridder::create(open, no_close);
    REQUIRE(gnc.has_value());
    CHECK(gnc->closed_contour_count() == 0);
    CHECK(gnc->segment_count() == open[0].vertices.size() - 1);

    // Fully closed input is not counted as auto-closed.
    std::vector<ContourLine> closed{ring(4.0, 5.0)};
    CHECK(count_auto_closed_contours(closed, cfg) == 0);
}

// =============================================================================
//  Grid from Contours -- faults act as barriers
// =============================================================================
TEST_CASE("T-046 contours: faults block rays to contours behind them", "[t-046][contours]") {
    // Contours at x=0 (z=0) and x=10 (z=10); a vertical fault at x=5 hides the
    // right contour from any node left of the fault.
    std::vector<ContourLine> contours{vline(0.0, 0.0), vline(10.0, 10.0)};
    ContourGridConfig cfg;
    cfg.ray_count = 16;
    cfg.extrapolation_factor = 1.0;
    ConstraintLine fault;
    fault.is_fault = true;
    fault.vertices = {Point2D{5.0, -50.0}, Point2D{5.0, 50.0}};
    cfg.faults.push_back(fault);

    auto g = ContourGridder::create(contours, cfg);
    REQUIRE(g.has_value());

    // At x=2 (left of fault): the right contour (x=10) is hidden. Only x=0 is
    // reachable on the left side, and the fault blocks extrapolation beyond it
    // -- no contour to the right -> flat at 0 for rays pointing right, and
    // the rays pointing left extrapolate the x=0 contour. Any ray whose +u or
    // -u half crosses the fault stops at the fault.
    auto left = g->evaluate(Point2D{2.0, 0.0});
    REQUIRE(left.has_value());
    // Without the fault the exact answer would be 2.0; with the fault the
    // node can only see the x=0 contour, so the value must not be the
    // interpolated 2.0.
    CHECK(std::abs(*left - 2.0) > 1e-6);

    // A node between the fault and the left contour sees the fault on the
    // right and no farther contour: value stays at the x=0 level or below.
    auto near_fault = g->evaluate(Point2D{4.9, 0.0});
    REQUIRE(near_fault.has_value());
    CHECK(*near_fault <= 0.0 + 1e-9);

    // Right of the fault sees x=10 and extrapolates similarly (fault hides
    // the x=0 contour on the left side).
    auto right = g->evaluate(Point2D{7.0, 0.0});
    REQUIRE(right.has_value());
    CHECK(std::abs(*right - 7.0) > 1e-6);

    // No fault: exact linear interpolation.
    ContourGridConfig no_fault = cfg;
    no_fault.faults.clear();
    auto gnf = ContourGridder::create(contours, no_fault);
    REQUIRE(gnf.has_value());
    auto exact = gnf->evaluate(Point2D{2.0, 0.0});
    REQUIRE(exact.has_value());
    CHECK(*exact == Catch::Approx(2.0).margin(1e-9));
}

// =============================================================================
//  Grid from Contours -- grid rasterization & cancellation
// =============================================================================
TEST_CASE("T-046 contours: grid rasterization preserves symmetry and topology",
          "[t-046][contours]") {
    std::vector<ContourLine> peak{ring(2.0, 10.0), ring(6.0, 0.0)};
    ContourGridConfig cfg;
    cfg.ray_count = 32;
    cfg.extrapolation_factor = 1.0;
    cfg.crs_wkt = "EPSG:32633";

    const GridGeometry geom = square_geom(21, -5.0, 5.0);
    JobContext job;
    int progress_calls = 0;
    job.set_progress_callback([&](double, std::string_view) { ++progress_calls; });

    auto r = grid_from_contours(peak, geom, cfg, job);
    REQUIRE(r.has_value());
    const Grid2D& g = *r;
    REQUIRE(g.has_consistent_size());
    CHECK(g.geom.rows == 21);
    CHECK(g.geom.cols == 21);
    CHECK(g.crs_wkt == "EPSG:32633");
    CHECK(g.nodata_count == 0);
    CHECK(progress_calls > 0);

    // Centre node (row 10, col 10) is the global maximum (the peak).
    const double centre = g.at(10, 10);
    CHECK(centre > 10.0);
    double zmax = -1e300;
    uint64_t max_r = 0, max_c = 0;
    for (uint64_t rr = 0; rr < g.geom.rows; ++rr) {
        for (uint64_t cc = 0; cc < g.geom.cols; ++cc) {
            if (g.at(rr, cc) > zmax) {
                zmax = g.at(rr, cc);
                max_r = rr;
                max_c = cc;
            }
        }
    }
    CHECK(max_r == 10);
    CHECK(max_c == 10);

    // Symmetry across x and y axes.
    CHECK(g.at(10, 12) == Catch::Approx(g.at(10, 8)).margin(1e-9));
    CHECK(g.at(12, 10) == Catch::Approx(g.at(8, 10)).margin(1e-9));

    // Monotonic decrease from centre along the row.
    for (uint64_t c = 10; c + 1 <= 20; ++c) {
        CHECK(g.at(10, c) >= g.at(10, c + 1) - 1e-12);
    }

    // Cancellation reports Cancelled and leaves no grid.
    JobContext cancelled;
    cancelled.request_cancel();
    auto rc = grid_from_contours(peak, geom, cfg, cancelled);
    REQUIRE(!rc);
    CHECK(rc.error().code == ErrorCode::Cancelled);

    // Invalid geometry rejected.
    GridGeometry bad_geom{};
    auto rb = grid_from_contours(peak, bad_geom, cfg);
    REQUIRE(!rb);
    CHECK(rb.error().code == ErrorCode::InvalidArgument);

    // Non-finite query -> NoData.
    auto nil = contour_interpolate_point(peak, Point2D{std::nan(""), 0.0}, cfg);
    REQUIRE(nil.has_value());
    CHECK(is_nodata(*nil));
}

// =============================================================================
//  Grid from Function -- validation & errors
// =============================================================================
TEST_CASE("T-046 function: configuration validation and error reporting",
          "[t-046][function]") {
    {
        auto r = FuncGridder::create("");
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        auto r = FuncGridder::create("X + * 2");
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::ParseError);
    }
    {
        // Only X and Y are allowed as variables.
        auto r = FuncGridder::create("X + Z");
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        auto r = FuncGridder::create("A * sin(X)");
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        FuncGridConfig cfg;
        cfg.expression = "X + Y";
        CHECK(validate_func_grid_config(cfg).has_value());
        cfg.expression = "Q + 1";
        auto r = validate_func_grid_config(cfg);
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        auto r = grid_from_function("X + Y", GridGeometry{});
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
    {
        // Empty expression via facade.
        auto r = grid_from_function("", square_geom(3, 0, 1));
        REQUIRE(!r);
        CHECK(r.error().code == ErrorCode::InvalidArgument);
    }
}

// =============================================================================
//  Grid from Function -- exact evaluation on grid nodes
// =============================================================================
TEST_CASE("T-046 function: evaluates Z = f(X, Y) on grid nodes", "[t-046][function]") {
    const GridGeometry geom = square_geom(11, -2.0, 3.0);
    FuncGridConfig cfg;
    cfg.expression = "2 + 3*X - 4*Y + 0.5*X^2 - X*Y + 2*Y^2";
    cfg.crs_wkt = "EPSG:4326";

    JobContext job;
    int progress = 0;
    job.set_progress_callback([&](double, std::string_view) { ++progress; });

    auto r = grid_from_function(cfg, geom, &job);
    REQUIRE(r.has_value());
    const Grid2D& g = *r;
    REQUIRE(g.has_consistent_size());
    CHECK(g.crs_wkt == "EPSG:4326");
    CHECK(g.nodata_count == 0);
    CHECK(progress > 0);

    for (uint64_t rr = 0; rr < geom.rows; ++rr) {
        const double y = geom.y_at(rr);
        for (uint64_t cc = 0; cc < geom.cols; ++cc) {
            const double x = geom.x_at(cc);
            const double expected =
                2.0 + 3.0 * x - 4.0 * y + 0.5 * x * x - x * y + 2.0 * y * y;
            CHECK(g.at(rr, cc) == Catch::Approx(expected).margin(1e-10));
        }
    }

    // Single point evaluation agrees with the grid.
    auto gg = FuncGridder::create("sin(X) * cos(Y) + PI");
    REQUIRE(gg.has_value());
    CHECK(gg->uses_x());
    CHECK(gg->uses_y());
    const double expected = std::sin(-1.25) * std::cos(0.5) + kPi;
    auto v = gg->evaluate(-1.25, 0.5);
    REQUIRE(v.has_value());
    CHECK(*v == Catch::Approx(expected).margin(1e-12));

    // Constants-only expression reports no X/Y usage.
    auto gc = FuncGridder::create("PI / 2");
    REQUIRE(gc.has_value());
    CHECK(!gc->uses_x());
    CHECK(!gc->uses_y());

    // A grid produced with a constant expression is uniform.
    auto cg = grid_from_function("42", geom);
    REQUIRE(cg.has_value());
    for (double z : cg->z) CHECK(z == Catch::Approx(42.0).margin(1e-12));
    CHECK(cg->zmin == Catch::Approx(42.0).margin(1e-12));
    CHECK(cg->zmax == Catch::Approx(42.0).margin(1e-12));
}

// =============================================================================
//  Grid from Function -- NoData, domain errors, batch & cancellation
// =============================================================================
TEST_CASE("T-046 function: NoData, domain errors and batch evaluation",
          "[t-046][function]") {
    // Domain error (sqrt of negative) becomes NoData by default.
    auto g1 = FuncGridder::create("sqrt(X)", true);
    REQUIRE(g1.has_value());
    auto ok = g1->evaluate(4.0, 0.0);
    REQUIRE(ok.has_value());
    CHECK(*ok == Catch::Approx(2.0).margin(1e-12));
    auto nd = g1->evaluate(-4.0, 0.0);
    REQUIRE(nd.has_value());
    CHECK(is_nodata(*nd));

    // With nodata_on_domain_error == false the error is surfaced.
    auto g2 = FuncGridder::create("sqrt(X)", false);
    REQUIRE(g2.has_value());
    auto err = g2->evaluate(-4.0, 0.0);
    REQUIRE(!err);
    CHECK(err.error().code != ErrorCode::Ok);

    // Non-finite input coordinate -> NoData.
    auto nf = g1->evaluate(std::nan(""), 0.0);
    REQUIRE(nf.has_value());
    CHECK(is_nodata(*nf));

    // Grid with a domain-error region: negative X nodes become NoData.
    const GridGeometry geom = square_geom(5, -2.0, 2.0);
    FuncGridConfig cfg;
    cfg.expression = "sqrt(X)";
    auto rg = grid_from_function(cfg, geom);
    REQUIRE(rg.has_value());
    uint64_t expect_nodata = 0;
    for (uint64_t rr = 0; rr < geom.rows; ++rr) {
        for (uint64_t cc = 0; cc < geom.cols; ++cc) {
            const double x = geom.x_at(cc);
            if (x < 0.0) {
                CHECK(is_nodata(rg->at(rr, cc)));
                ++expect_nodata;
            } else {
                CHECK(rg->at(rr, cc) == Catch::Approx(std::sqrt(x)).margin(1e-12));
            }
        }
    }
    CHECK(rg->nodata_count == expect_nodata);
    CHECK(expect_nodata > 0);

    // Batch evaluation matches point evaluation.
    auto gb = FuncGridder::create("X^2 - Y^2");
    REQUIRE(gb.has_value());
    std::vector<Point2D> pts{{1.0, 2.0}, {-3.0, 0.5}, {0.0, 0.0}};
    auto batch = gb->evaluate_batch(pts);
    REQUIRE(batch.has_value());
    REQUIRE(batch->size() == pts.size());
    for (std::size_t i = 0; i < pts.size(); ++i) {
        auto single = gb->evaluate(pts[i].x, pts[i].y);
        REQUIRE(single.has_value());
        CHECK((*batch)[i] == Catch::Approx(*single).margin(1e-12));
    }
    CHECK((*batch)[0] == Catch::Approx(-3.0).margin(1e-12));
    CHECK((*batch)[1] == Catch::Approx(8.75).margin(1e-12));

    // Cancellation.
    JobContext cancelled;
    cancelled.request_cancel();
    auto rc = gb->grid(geom, &cancelled);
    REQUIRE(!rc);
    CHECK(rc.error().code == ErrorCode::Cancelled);
    auto rb = gb->evaluate_batch(pts, &cancelled);
    REQUIRE(!rb);
    CHECK(rb.error().code == ErrorCode::Cancelled);

    // Uninitialised gridder reports an error instead of crashing.
    FuncGridder empty;
    CHECK(!empty.ready());
    auto ru = empty.evaluate(0.0, 0.0);
    REQUIRE(!ru);
    CHECK(ru.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-046 contours: fault behind a ray does not block forward contour hits",
          "[t046][contours][f02]") {
    // Contours at x=0 (z=0) and x=4 (z=4); fault at x=5 lies strictly to the
    // right of both contours.
    std::vector<ContourLine> contours{vline(0.0, 0.0), vline(4.0, 4.0)};
    ContourGridConfig cfg;
    cfg.ray_count = 16;
    cfg.extrapolation_factor = 1.0;
    ConstraintLine fault;
    fault.is_fault = true;
    fault.vertices = {Point2D{5.0, -100.0}, Point2D{5.0, 100.0}};
    cfg.faults.push_back(fault);

    auto g = ContourGridder::create(contours, cfg);
    REQUIRE(g.has_value());

    // At x=3.5, the fault is at t=-1.5 behind leftward rays toward x=0 (t=+3.5).
    // It must NOT block x=0, so interpolation between x=0 and x=4 stays exact.
    auto mid = g->evaluate(Point2D{3.5, 0.0});
    REQUIRE(mid.has_value());
    CHECK(*mid == Catch::Approx(3.5).margin(1e-9));

    // Extrapolation just left of the fault (x=4.9) with contours at x=0 and x=2:
    // the fault is 0.1 behind leftward rays and must not mask either contour.
    std::vector<ContourLine> left_contours{vline(0.0, 0.0), vline(2.0, 2.0)};
    auto g2 = ContourGridder::create(left_contours, cfg);
    REQUIRE(g2.has_value());
    auto near_fault = g2->evaluate(Point2D{4.9, 0.0});
    REQUIRE(near_fault.has_value());
    CHECK(*near_fault == Catch::Approx(4.9).margin(1e-9));
}
