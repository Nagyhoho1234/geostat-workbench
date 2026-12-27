// =============================================================================
//  tests/unit/test_t-059.cpp — Line Thinning (Nth, Avg, Douglas-Peucker) &
//  Renka TSPACK Hyperbolic Tension Spline Smoothing (Task T-059, Ch. 28)
// =============================================================================

#include "../../libs/gs_geom/src/thin.hpp"
#include "../../libs/gs_geom/src/tspack.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>
#include <cstddef>

using Catch::Approx;
using namespace gs::geom;
using gs::core::Point2D;
using gs::core::Point3D;

TEST_CASE("T-059 Line & Polygon Thinning: KeepEveryNth, AveragePoints, Douglas-Peucker", "[t059][geom]") {
    // Build a 11-vertex polyline along y = 0 with a single spike at x = 5, y = 2
    std::vector<Point3D> pts;
    for (int i = 0; i <= 10; ++i) {
        const double y = (i == 5) ? 2.0 : 0.0;
        pts.push_back(Point3D{static_cast<double>(i), y, static_cast<double>(i * 10)});
    }
    auto pl = make_polyline3d(pts).value();

    // 1. KeepEveryNth (n=3): keeps indices 0, 3, 6, 9, 10 (always preserves final endpoint)
    auto nth = thin_polyline(pl, ThinOptions{ThinMethod::KeepEveryNth, 3, 2, 0.0});
    REQUIRE(nth.has_value());
    REQUIRE(nth->vertices.size() == 5);
    REQUIRE(nth->vertices[0].x == Approx(0.0));
    REQUIRE(nth->vertices[1].x == Approx(3.0));
    REQUIRE(nth->vertices[2].x == Approx(6.0));
    REQUIRE(nth->vertices[3].x == Approx(9.0));
    REQUIRE(nth->vertices[4].x == Approx(10.0));

    // 2. AveragePoints (group=3): keeps start(0), averages (1,2,3)->2, (4,5,6)->5, (7,8,9)->8, end(10)
    auto avg = thin_polyline(pl, ThinOptions{ThinMethod::AveragePoints, 2, 3, 0.0});
    REQUIRE(avg.has_value());
    REQUIRE(avg->vertices.size() == 5);
    REQUIRE(avg->vertices[0].x == Approx(0.0));
    REQUIRE(avg->vertices[1].x == Approx(2.0));
    REQUIRE(avg->vertices[2].x == Approx(5.0));
    REQUIRE(avg->vertices[2].y == Approx(2.0 / 3.0).margin(1e-12));
    REQUIRE(avg->vertices[2].z == Approx(50.0).margin(1e-12));
    REQUIRE(avg->vertices[4].x == Approx(10.0));

    // 3. Douglas-Peucker (tol=0.1): drops all 6 collinear interior points,
    //    keeping exact 5 corners (0,0), (4,0), (5,2), (6,0), (10,0)
    auto dp = thin_polyline(pl, ThinOptions{ThinMethod::DouglasPeucker, 2, 2, 0.1});
    REQUIRE(dp.has_value());
    REQUIRE(dp->vertices.size() == 5);
    REQUIRE(dp->vertices[0].x == Approx(0.0));
    REQUIRE(dp->vertices[1].x == Approx(4.0));
    REQUIRE(dp->vertices[2].x == Approx(5.0));
    REQUIRE(dp->vertices[2].y == Approx(2.0));
    REQUIRE(dp->vertices[3].x == Approx(6.0));
    REQUIRE(dp->vertices[4].x == Approx(10.0));

    // And a pure V-shape polyline (0,0)->(5,2)->(10,0) sampled at 11 points collapses to 3 vertices!
    std::vector<Point2D> vpts;
    for (int i = 0; i <= 10; ++i) {
        vpts.push_back(Point2D{static_cast<double>(i), 2.0 - 0.4 * std::fabs(static_cast<double>(i - 5))});
    }
    auto vpl = make_polyline(vpts).value();
    auto vdp = thin_polyline(vpl, ThinOptions{ThinMethod::DouglasPeucker, 2, 2, 1e-6});
    REQUIRE(vdp.has_value());
    REQUIRE(vdp->vertices.size() == 3);
    REQUIRE(vdp->vertices[1].x == Approx(5.0));
    REQUIRE(vdp->vertices[1].y == Approx(2.0));

    // 4. Polygon thinning preserves closed >= 3 vertices
    auto circle = make_ellipse(Point2D{0, 0}, Point2D{10, 10}, EllipseOptions{false, true, 64}).value();
    auto thinned_poly = thin_polygon(circle, ThinOptions{ThinMethod::DouglasPeucker, 2, 2, 0.2});
    REQUIRE(thinned_poly.has_value());
    REQUIRE(thinned_poly->vertices.size() >= 3);
    REQUIRE(thinned_poly->vertices.size() < 64);
}

TEST_CASE("T-059 Renka TSPACK: strict knot interpolation, 0%->cubic, 100%->linear, monotone tension", "[t059][geom][tspack]") {
    // Classic step / corner polyline where cubic spline overshoots and tension suppresses overshoot!
    std::vector<Point3D> knots = {
        {0.0, 0.0, 0.0},
        {1.0, 0.0, 10.0},
        {2.0, 1.0, 20.0},
        {3.0, 1.0, 30.0},
        {4.0, 0.0, 40.0},
    };
    auto pl = make_polyline3d(knots).value();

    constexpr std::size_t kInsert = 7;
    const std::size_t step = kInsert + 1;

    auto s0   = smooth_polyline_tspack(pl, SmoothOptions{kInsert, 0.0});
    auto s25  = smooth_polyline_tspack(pl, SmoothOptions{kInsert, 25.0});
    auto s75  = smooth_polyline_tspack(pl, SmoothOptions{kInsert, 75.0});
    auto s100 = smooth_polyline_tspack(pl, SmoothOptions{kInsert, 100.0});
    REQUIRE(s0.has_value());
    REQUIRE(s25.has_value());
    REQUIRE(s75.has_value());
    REQUIRE(s100.has_value());

    const std::size_t expected_n = (knots.size() - 1) * step + 1;
    REQUIRE(s0->vertices.size() == expected_n);
    REQUIRE(s100->vertices.size() == expected_n);

    // 1. Strict knot interpolation at ALL tension levels
    for (const auto* s : {&(*s0), &(*s25), &(*s75), &(*s100)}) {
        for (std::size_t k = 0; k < knots.size(); ++k) {
            const Vertex& v = s->vertices[k * step];
            REQUIRE(v.x == Approx(knots[k].x).margin(1e-12));
            REQUIRE(v.y == Approx(knots[k].y).margin(1e-12));
            REQUIRE(v.z == Approx(knots[k].z).margin(1e-12));
        }
    }

    // 2. Tension 100% -> EXACT piecewise linear interpolation
    for (std::size_t k = 0; k + 1 < knots.size(); ++k) {
        for (std::size_t j = 1; j < step; ++j) {
            const double u = static_cast<double>(j) / static_cast<double>(step);
            const Vertex& v = s100->vertices[k * step + j];
            REQUIRE(v.x == Approx(knots[k].x * (1.0 - u) + knots[k + 1].x * u).margin(1e-12));
            REQUIRE(v.y == Approx(knots[k].y * (1.0 - u) + knots[k + 1].y * u).margin(1e-12));
        }
    }

    // 3. Tension 0% -> smooth cubic spline deviates smoothly from linear chord,
    //    and increasing tension monotonically pulls curve closer to piecewise linear!
    const auto mid_dev = [&](const PolylineFeature& f) {
        // Midpoint of flat-top segment [2,1] -> [3,1] (index 2*step + 4): linear y = 1.0
        return std::fabs(f.vertices[2 * step + 4].y - 1.0);
    };
    const double d0 = mid_dev(*s0);
    const double d25 = mid_dev(*s25);
    const double d75 = mid_dev(*s75);
    const double d100 = mid_dev(*s100);
    REQUIRE(d0 > 0.05);   // genuine cubic bulge on top of step
    REQUIRE(d25 < d0);    // 25% tension reduces bulge
    REQUIRE(d75 < d25);   // 75% tension reduces further
    REQUIRE(d100 == Approx(0.0).margin(1e-12));

    // 4. Closed polygon periodic TSPACK on a square: 0% rounds corners symmetrically, 100% stays exact square
    auto sq = make_rectangle(Point2D{0, 0}, Point2D{2, 2}).value();
    auto poly0 = smooth_polygon_tspack(sq, SmoothOptions{7, 0.0});
    auto poly100 = smooth_polygon_tspack(sq, SmoothOptions{7, 100.0});
    REQUIRE(poly0.has_value());
    REQUIRE(poly100.has_value());
    REQUIRE(poly0->vertices.size() == 4 * 8);
    // Cubic periodic spline on a 2x2 square bulges outward smoothly (area > 4.0) while passing through all 4 corners!
    REQUIRE(poly0->area() > 4.5);
    REQUIRE(poly100->area() == Approx(4.0).margin(1e-12));
    for (std::size_t k = 0; k < 4; ++k) {
        REQUIRE(poly0->vertices[k * 8].x == Approx(sq.vertices[k].x).margin(1e-12));
        REQUIRE(poly0->vertices[k * 8].y == Approx(sq.vertices[k].y).margin(1e-12));
    }
}

TEST_CASE("F-31 Douglas-Peucker preserves collinear foldback/hairpin spikes", "[t059][f31][geom]") {
    // Hairpin along y = 0: (0,0) -> (10,0) -> (1,0).
    // Point (10,0) is collinear with segment [(0,0),(1,0)] but lies 9 units past endpoint (1,0).
    // Finite-segment distance is 9.0 (> tol 0.5), so the spike MUST be preserved!
    auto hairpin = make_polyline(std::vector<Point2D>{{0.0, 0.0}, {10.0, 0.0}, {1.0, 0.0}}).value();
    auto res = thin_polyline(hairpin, ThinOptions{ThinMethod::DouglasPeucker, 2, 2, 0.5});
    REQUIRE(res.has_value());
    REQUIRE(res->vertices.size() == 3);
    REQUIRE(res->vertices[1].x == Approx(10.0));
    REQUIRE(res->vertices[1].y == Approx(0.0));

    // True interior collinear point (5,0) between (0,0) and (10,0) IS still removed.
    auto straight = make_polyline(std::vector<Point2D>{{0.0, 0.0}, {5.0, 0.0}, {10.0, 0.0}}).value();
    auto res2 = thin_polyline(straight, ThinOptions{ThinMethod::DouglasPeucker, 2, 2, 0.5});
    REQUIRE(res2.has_value());
    REQUIRE(res2->vertices.size() == 2);
}
