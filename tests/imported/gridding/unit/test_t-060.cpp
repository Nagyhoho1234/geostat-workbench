// =============================================================================
//  tests/unit/test_t-060.cpp — Connect Polylines, Break Polyline, Break at
//  Intersections, Intersection Points (Task T-060, Spec Ch. 28)
// =============================================================================

#include "../../libs/gs_geom/src/line_ops.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>
#include <cstddef>

using Catch::Approx;
using namespace gs::geom;
using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Point3D;

TEST_CASE("T-060 Connect Polylines: 2D/3D merge vs gap, Z interpolation & name/attr rules", "[t060][geom]") {
    // 1. 3D polylines whose endpoints meet within merge_tolerance -> Z interpolated at join!
    auto p1 = make_polyline3d(std::vector<Point3D>{{0, 0, 10}, {10, 0, 20}}).value();
    p1.id = "Fault_A";
    REQUIRE(set_attribute(p1, "Layer", AttributeValue::text_value("Geology")).has_value());
    auto p2 = make_polyline3d(std::vector<Point3D>{{20, 0, 60}, {10, 0, 40}}).value();  // reversed order!

    std::vector<PolylineFeature> inputs{p1, p2};
    auto joined = connect_polylines(inputs, ConnectOptions{1e-9});
    REQUIRE(joined.has_value());
    REQUIRE(joined->has_z);
    REQUIRE_FALSE(joined->is_spline);
    REQUIRE(joined->id == "Fault_A");  // custom name from first input preserved
    REQUIRE(joined->attributes.contains("Layer"));
    REQUIRE(joined->vertices.size() == 3);  // merged join vertex!
    REQUIRE(joined->vertices[0].x == Approx(0.0));
    REQUIRE(joined->vertices[1].x == Approx(10.0));
    REQUIRE(joined->vertices[1].z == Approx(30.0).margin(1e-12));  // mean of 20 and 40
    REQUIRE(joined->vertices[2].x == Approx(20.0));
    REQUIRE(joined->vertices[2].z == Approx(60.0));

    // 2. 3D polylines separated beyond merge_tolerance -> straight connector keeps original end Z!
    auto g1 = make_polyline3d(std::vector<Point3D>{{0, 0, 10}, {5, 0, 20}}).value();
    auto g2 = make_polyline3d(std::vector<Point3D>{{8, 0, 50}, {12, 0, 60}}).value();
    std::vector<PolylineFeature> gap_in{g1, g2};
    auto gap_out = connect_polylines(gap_in, ConnectOptions{1e-6});
    REQUIRE(gap_out.has_value());
    REQUIRE(gap_out->id == "3D Polyline");
    REQUIRE(gap_out->vertices.size() == 4);
    REQUIRE(gap_out->vertices[1].z == Approx(20.0));
    REQUIRE(gap_out->vertices[2].z == Approx(50.0));

    // 3. Reject 2D + 3D mixing and < 2 inputs
    auto p2d = make_polyline(std::vector<Point2D>{{0, 0}, {5, 0}}).value();
    std::vector<PolylineFeature> mixed{p1, p2d};
    auto bad_mix = connect_polylines(mixed);
    REQUIRE_FALSE(bad_mix.has_value());
    REQUIRE(bad_mix.error().code == ErrorCode::InvalidArgument);

    std::vector<PolylineFeature> single{p1};
    REQUIRE_FALSE(connect_polylines(single).has_value());
}

TEST_CASE("T-060 Break Polyline: interior segment Z interpolation, vertex break & endpoints", "[t060][geom]") {
    auto pl = make_polyline3d(std::vector<Point3D>{{0, 0, 100}, {10, 0, 200}, {10, 10, 400}}).value();
    pl.id = "Traverse";
    REQUIRE(set_attribute(pl, "Crew", AttributeValue::text_value("Alpha")).has_value());

    // Break at midpoint of first segment (5, 0) from slightly off-line click (5, 2)
    auto pieces = break_polyline(pl, Point2D{5.0, 2.0});
    REQUIRE(pieces.has_value());
    REQUIRE(pieces->size() == 2);
    REQUIRE((*pieces)[0].id == "Traverse");
    REQUIRE((*pieces)[1].id == "Traverse");
    REQUIRE((*pieces)[0].attributes.contains("Crew"));
    REQUIRE((*pieces)[0].vertices.back().x == Approx(5.0).margin(1e-12));
    REQUIRE((*pieces)[0].vertices.back().y == Approx(0.0).margin(1e-12));
    REQUIRE((*pieces)[0].vertices.back().z == Approx(150.0).margin(1e-12));
    REQUIRE((*pieces)[1].vertices.front().z == Approx(150.0).margin(1e-12));
    REQUIRE((*pieces)[1].vertices.back().z == Approx(400.0).margin(1e-12));

    // Break at existing interior vertex 1
    auto vp = break_polyline_at_vertex(pl, 1);
    REQUIRE(vp.has_value());
    REQUIRE(vp->size() == 2);
    REQUIRE((*vp)[0].vertices.size() == 2);
    REQUIRE((*vp)[1].vertices.size() == 2);
    REQUIRE((*vp)[0].vertices[1].z == Approx(200.0));
    REQUIRE((*vp)[1].vertices[0].z == Approx(200.0));

    // Break at first or last vertex yields 1 unchanged copy
    auto end_p = break_polyline_at_vertex(pl, 0);
    REQUIRE(end_p.has_value());
    REQUIRE(end_p->size() == 1);
    REQUIRE((*end_p)[0].vertices.size() == 3);
}

TEST_CASE("T-060 Intersection Points & Break at Intersections (< 1e-9 accuracy)", "[t060][geom]") {
    // Crossing X-shape at exact (1/3, 1/3) with 3D Z interpolation
    auto a = make_polyline3d(std::vector<Point3D>{{0, 0, 0}, {1, 1, 30}}).value();
    auto b = make_polyline3d(std::vector<Point3D>{{0, 2.0 / 3.0, 10}, {1, -1.0 / 3.0, 40}}).value();
    // Exact crossing: x = y, y = 2/3 - x => x = 1/3, y = 1/3.
    // On a: t_a = 1/3 => z_a = 10. On b: t_b = 1/3 => z_b = 20. Mean Z = 15!

    std::vector<PolylineFeature> lines{a, b};
    auto pts = intersection_points(lines);
    REQUIRE(pts.has_value());
    REQUIRE(pts->size() == 1);
    REQUIRE((*pts)[0].is_3d());
    REQUIRE((*pts)[0].position.x == Approx(1.0 / 3.0).margin(1e-12));
    REQUIRE((*pts)[0].position.y == Approx(1.0 / 3.0).margin(1e-12));
    REQUIRE(*(*pts)[0].z == Approx(15.0).margin(1e-12));
    REQUIRE((*pts)[0].attributes.numeric("ZLEVEL").value() == Approx(15.0).margin(1e-12));

    // Break a 3D target polyline against a closed polygon box [2, 8] x [-5, 5]
    auto target = make_polyline3d(std::vector<Point3D>{{0, 0, 0}, {10, 0, 100}}).value();
    auto box = make_rectangle(Point2D{2, -5}, Point2D{8, 5}).value();
    std::vector<PolylineFeature> no_cross_lines;
    std::vector<PolygonFeature> cross_polys{box};
    auto broken = break_polyline_at_intersections(target, no_cross_lines, cross_polys);
    REQUIRE(broken.has_value());
    REQUIRE(broken->size() == 3);  // [0..2], [2..8], [8..10]
    REQUIRE((*broken)[0].vertices.back().x == Approx(2.0).margin(1e-12));
    REQUIRE((*broken)[0].vertices.back().z == Approx(20.0).margin(1e-12));
    REQUIRE((*broken)[1].vertices.front().x == Approx(2.0).margin(1e-12));
    REQUIRE((*broken)[1].vertices.back().x == Approx(8.0).margin(1e-12));
    REQUIRE((*broken)[1].vertices.back().z == Approx(80.0).margin(1e-12));
    REQUIRE((*broken)[2].vertices.front().x == Approx(8.0).margin(1e-12));
    REQUIRE((*broken)[2].vertices.back().x == Approx(10.0).margin(1e-12));

    // Deduplication: 3 lines concurrent at (5, 5) yield a SINGLE intersection point
    auto l1 = make_polyline(std::vector<Point2D>{{0, 5}, {10, 5}}).value();
    auto l2 = make_polyline(std::vector<Point2D>{{5, 0}, {5, 10}}).value();
    auto l3 = make_polyline(std::vector<Point2D>{{0, 0}, {10, 10}}).value();
    std::vector<PolylineFeature> conc{l1, l2, l3};
    auto cpts = intersection_points(conc);
    REQUIRE(cpts.has_value());
    REQUIRE(cpts->size() == 1);
    REQUIRE((*cpts)[0].position.x == Approx(5.0).margin(1e-12));
    REQUIRE((*cpts)[0].position.y == Approx(5.0).margin(1e-12));
}

TEST_CASE("F-31 Spatial-filtered curve intersection preserves exact deterministic crossings",
          "[t060][f31][geom]") {
    // Two large zig-zag polylines (> 256 segment pairs) crossing at known locations.
    std::vector<Point2D> a_pts;
    std::vector<Point2D> b_pts;
    for (int i = 0; i <= 40; ++i) {
        a_pts.push_back(Point2D{static_cast<double>(i), (i % 2 == 0) ? 0.0 : 10.0});
    }
    for (int i = 0; i <= 40; ++i) {
        b_pts.push_back(Point2D{static_cast<double>(i), 5.0});
    }
    auto pa = make_polyline(a_pts).value();
    auto pb = make_polyline(b_pts).value();
    std::vector<PolylineFeature> lines{pa, pb};
    auto pts = intersection_points(lines);
    REQUIRE(pts.has_value());
    REQUIRE(pts->size() == 40);
    for (std::size_t i = 0; i < pts->size(); ++i) {
        REQUIRE((*pts)[i].position.x == Approx(static_cast<double>(i) + 0.5).margin(1e-9));
        REQUIRE((*pts)[i].position.y == Approx(5.0).margin(1e-9));
    }
}
