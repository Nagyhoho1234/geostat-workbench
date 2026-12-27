// =============================================================================
//  tests/unit/test_t-057.cpp — 2D/3D CAD primitives (Task T-057, Ch. 28 / 26).
//
//  Verification gate:
//    * Exact RangeRing concentric circle/square geometry (radii k*r, 1..100
//      rings, paint order largest->smallest, square radius = half side length,
//      exact corner arithmetic, analytic area/perimeter);
//    * Attribute / ZLEVEL rules: Point Z <-> numeric ZLEVEL linked both ways,
//      text ZLEVEL never changes Z, 3D polyline/polygon vertex Z never linked;
//    * Point / Polyline / 3D Polyline / Polygon / 3D Polygon / Spline /
//      Rect / RoundedRect / Ellipse construction + validation.
// =============================================================================

#include "../../libs/gs_geom/src/primitives.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <vector>
#include <cstddef>

using namespace gs::geom;
using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Point3D;

namespace {

constexpr double kTol = 1e-12;

[[nodiscard]] bool near(double a, double b, double tol = kTol) {
    return std::abs(a - b) <= tol * std::max(1.0, std::max(std::abs(a), std::abs(b)));
}

}  // namespace

// =============================================================================
//  Range Ring — verification gate core
// =============================================================================

TEST_CASE("RangeRing: circles are exact concentric k*radius rings", "[t057][rangering]") {
    RangeRingSpec spec;
    spec.center = Point2D{10.0, -5.0};
    spec.radius = 2.5;
    spec.ring_count = 4;
    spec.rings_as_squares = false;
    spec.circle_segments = 64;

    auto result = make_range_ring(spec);
    REQUIRE(result.has_value());
    const RangeRingGeometry& g = *result;

    REQUIRE(g.id == "Range Ring");
    REQUIRE(g.ring_count == 4);
    REQUIRE(g.radius == 2.5);
    REQUIRE(g.show_center);
    REQUIRE(g.rings.size() == 4);

    // Bottom -> top: largest first, smallest last.
    for (int i = 0; i < 4; ++i) {
        const RangeRing& ring = g.rings[static_cast<std::size_t>(i)];
        const int expected_number = 4 - i;
        const double expected_radius = expected_number * 2.5;
        REQUIRE(ring.number == expected_number);
        REQUIRE(ring.radius == expected_radius);
        REQUIRE_FALSE(ring.as_square);
        REQUIRE(ring.vertices.size() == 64);

        // Every vertex lies exactly on radius == expected_radius.
        for (const Point2D& v : ring.vertices) {
            const double d = std::hypot(v.x - 10.0, v.y + 5.0);
            REQUIRE(near(d, expected_radius, 1e-12));
        }
        // First vertex is at angle 0 (+X direction).
        REQUIRE(near(ring.vertices[0].x, 10.0 + expected_radius));
        REQUIRE(near(ring.vertices[0].y, -5.0));
        // Ring is CCW: vertex 1 is at +step angle.
        REQUIRE(near(ring.vertices[1].x, 10.0 + expected_radius * std::cos(2.0 * std::numbers::pi / 64.0)));
        REQUIRE(ring.vertices[1].y > -5.0);

        // Analytic area and perimeter.
        REQUIRE(near(ring.area(), std::numbers::pi * expected_radius * expected_radius));
        REQUIRE(near(ring.perimeter(), 2.0 * std::numbers::pi * expected_radius));
    }
}

TEST_CASE("RangeRing: squares use radius as HALF the side length", "[t057][rangering]") {
    RangeRingSpec spec;
    spec.center = Point2D{0.0, 0.0};
    spec.radius = 3.0;
    spec.ring_count = 3;
    spec.rings_as_squares = true;

    auto result = make_range_ring(spec);
    REQUIRE(result.has_value());
    const RangeRingGeometry& g = *result;
    REQUIRE(g.rings.size() == 3);

    const double expected_numbers[3] = {3.0, 2.0, 1.0};
    for (int i = 0; i < 3; ++i) {
        const RangeRing& ring = g.rings[static_cast<std::size_t>(i)];
        const double r = expected_numbers[i] * 3.0;
        REQUIRE(ring.as_square);
        REQUIRE(ring.number == 3 - i);
        REQUIRE(ring.radius == r);
        REQUIRE(ring.vertices.size() == 4);

        // Exact corners: centre +/- r (no trig, bit-exact).
        REQUIRE(ring.vertices[0].x == -r);
        REQUIRE(ring.vertices[0].y == -r);
        REQUIRE(ring.vertices[1].x == r);
        REQUIRE(ring.vertices[1].y == -r);
        REQUIRE(ring.vertices[2].x == r);
        REQUIRE(ring.vertices[2].y == r);
        REQUIRE(ring.vertices[3].x == -r);
        REQUIRE(ring.vertices[3].y == r);

        // Side length is 2r; area 4r^2; perimeter 8r; centre-to-edge = r.
        REQUIRE(near(ring.vertices[1].x - ring.vertices[0].x, 2.0 * r));
        REQUIRE(near(ring.area(), 4.0 * r * r));
        REQUIRE(near(ring.perimeter(), 8.0 * r));
    }
    // Square covers more area than a circle of the same radius (opposite of the
    // inscribed-square radius/sqrt(2) case noted in Ch. 28).
    REQUIRE(g.rings[0].area() > std::numbers::pi * 9.0 * 9.0);
}

TEST_CASE("RangeRing: concentric ring radii scale linearly and share centre", "[t057][rangering]") {
    RangeRingSpec spec;
    spec.center = Point2D{-123.5, 456.25};
    spec.radius = 1.0;
    spec.ring_count = 100;  // maximum allowed
    spec.circle_segments = 8;

    auto result = make_range_ring(spec);
    REQUIRE(result.has_value());
    const RangeRingGeometry& g = *result;
    REQUIRE(g.rings.size() == 100);
    REQUIRE(g.rings.front().number == 100);
    REQUIRE(g.rings.back().number == 1);
    REQUIRE(g.rings.front().radius == 100.0);
    REQUIRE(g.rings.back().radius == 1.0);

    // Consecutive rings differ by exactly the base radius.
    for (std::size_t i = 1; i < g.rings.size(); ++i) {
        REQUIRE(near(g.rings[i - 1].radius - g.rings[i].radius, spec.radius, 0.0));
    }
    // All rings share the same centre within tolerance.
    for (const RangeRing& ring : g.rings) {
        double sx = 0.0, sy = 0.0;
        for (const Point2D& v : ring.vertices) {
            sx += v.x;
            sy += v.y;
        }
        REQUIRE(near(sx / static_cast<double>(ring.vertices.size()), spec.center.x, 1e-12));
        REQUIRE(near(sy / static_cast<double>(ring.vertices.size()), spec.center.y, 1e-12));
    }
}

TEST_CASE("RangeRing: defaults and validation", "[t057][rangering]") {
    RangeRingSpec spec;  // defaults: 1 ring, radius 1, circle, show center
    auto ok = make_range_ring(spec);
    REQUIRE(ok.has_value());
    REQUIRE(ok->rings.size() == 1);
    REQUIRE(ok->rings[0].number == 1);
    REQUIRE(ok->rings[0].radius == 1.0);
    REQUIRE(ok->rings[0].vertices.size() == static_cast<std::size_t>(kRangeRingDefaultCircleSegments));
    REQUIRE(ok->show_center);

    // show_center=false is preserved (geometry unchanged, center hidden).
    spec.show_center = false;
    auto hidden = make_range_ring(spec);
    REQUIRE(hidden.has_value());
    REQUIRE_FALSE(hidden->show_center);

    // ring_count bounds.
    spec.ring_count = 0;
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);
    spec.ring_count = 101;
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);

    // radius must be > 0 and finite.
    spec.ring_count = 1;
    spec.radius = 0.0;
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);
    spec.radius = -1.0;
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);
    spec.radius = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);
    spec.radius = 1.0;

    // centre must be finite.
    spec.center = Point2D{std::numeric_limits<double>::infinity(), 0.0};
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);
    spec.center = Point2D{0.0, 0.0};

    // circle segment count bounds (squares ignore circle segments).
    spec.circle_segments = 2;
    REQUIRE(make_range_ring(spec).error().code == ErrorCode::InvalidArgument);
    spec.rings_as_squares = true;
    REQUIRE(make_range_ring(spec).has_value());  // squares need 4 vertices only
    spec.rings_as_squares = false;
    spec.circle_segments = 3;
    REQUIRE(make_range_ring(spec).has_value());
}

// =============================================================================
//  Point + ZLEVEL attribute linkage
// =============================================================================

TEST_CASE("Point: 2D point has no Z and no ZLEVEL; 3D point creates numeric ZLEVEL",
          "[t057][zlevel]") {
    auto p = make_point(Point2D{1.0, 2.0});
    REQUIRE(p.has_value());
    REQUIRE_FALSE(p->is_3d());
    REQUIRE_FALSE(p->position3d().has_value());
    REQUIRE(p->attributes.empty());
    REQUIRE_FALSE(p->attributes.contains("ZLEVEL"));

    auto p3 = make_point3d(Point3D{1.0, 2.0, 50.0});
    REQUIRE(p3.has_value());
    REQUIRE(p3->is_3d());
    REQUIRE(p3->z.has_value());
    REQUIRE(*p3->z == 50.0);
    REQUIRE(p3->position3d()->z == 50.0);
    REQUIRE(p3->attributes.size() == 1);
    REQUIRE(p3->attributes.numeric("ZLEVEL").has_value());
    REQUIRE(*p3->attributes.numeric("ZLEVEL") == 50.0);
    REQUIRE(p3->attributes.find("ZLEVEL")->is_numeric());
}

TEST_CASE("Point: Z and numeric ZLEVEL stay linked in both directions", "[t057][zlevel]") {
    PointFeature p = *make_point(Point2D{0.0, 0.0});
    REQUIRE_FALSE(p.attributes.contains("ZLEVEL"));

    // Setting Z adds a numeric ZLEVEL attribute.
    REQUIRE(set_point_z(p, 12.5).has_value());
    REQUIRE(p.is_3d());
    REQUIRE(*p.z == 12.5);
    REQUIRE(p.attributes.numeric("ZLEVEL").has_value());
    REQUIRE(*p.attributes.numeric("ZLEVEL") == 12.5);

    // Changing Z updates the existing ZLEVEL in place.
    REQUIRE(set_point_z(p, -7.25).has_value());
    REQUIRE(*p.z == -7.25);
    REQUIRE(*p.attributes.numeric("ZLEVEL") == -7.25);
    REQUIRE(p.attributes.size() == 1);  // no duplicate attribute created

    // Changing ZLEVEL through the attribute table updates the Z coordinate.
    REQUIRE(set_attribute(p, "ZLEVEL", AttributeValue::numeric(99.0)).has_value());
    REQUIRE(p.is_3d());
    REQUIRE(*p.z == 99.0);
    REQUIRE(*p.attributes.numeric("ZLEVEL") == 99.0);

    // set_zlevel is the Z-coordinate-side entry point.
    REQUIRE(set_zlevel(p, 3.0).has_value());
    REQUIRE(*p.z == 3.0);
    REQUIRE(*p.attributes.numeric("ZLEVEL") == 3.0);

    // A 2D point given a numeric ZLEVEL becomes 3D.
    PointFeature q = *make_point(Point2D{0.0, 0.0});
    REQUIRE(set_attribute(q, "ZLEVEL", AttributeValue::numeric(5.5)).has_value());
    REQUIRE(q.is_3d());
    REQUIRE(*q.z == 5.5);

    // Non-finite Z is rejected and leaves state untouched.
    PointFeature r = *make_point3d(Point3D{0.0, 0.0, 1.0});
    REQUIRE(set_point_z(r, std::numeric_limits<double>::infinity()).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(*r.z == 1.0);
    REQUIRE(*r.attributes.numeric("ZLEVEL") == 1.0);
}

TEST_CASE("Point: TEXT ZLEVEL is stored but never linked to Z", "[t057][zlevel]") {
    PointFeature p = *make_point3d(Point3D{0.0, 0.0, 20.0});

    REQUIRE(set_attribute(p, "ZLEVEL", AttributeValue::text_value("abc")).has_value());
    // The attribute is Text now, but the point Z coordinate is unchanged.
    REQUIRE(*p.z == 20.0);
    REQUIRE_FALSE(p.attributes.find("ZLEVEL")->is_numeric());
    REQUIRE_FALSE(p.attributes.numeric("ZLEVEL").has_value());
    REQUIRE(p.attributes.find("ZLEVEL")->text == "abc");

    // Setting z again restores a numeric ZLEVEL.
    REQUIRE(set_point_z(p, 21.0).has_value());
    REQUIRE(*p.z == 21.0);
    REQUIRE(p.attributes.numeric("ZLEVEL").has_value());
    REQUIRE(*p.attributes.numeric("ZLEVEL") == 21.0);
}

TEST_CASE("Point: ZLEVEL attribute name is matched exactly", "[t057][zlevel]") {
    PointFeature p = *make_point(Point2D{0.0, 0.0});
    REQUIRE(set_attribute(p, "zlevel", AttributeValue::numeric(5.0)).has_value());
    REQUIRE_FALSE(p.is_3d());
    REQUIRE(p.attributes.contains("zlevel"));
    REQUIRE_FALSE(p.attributes.contains("ZLEVEL"));

    REQUIRE(set_attribute(p, "ZLEVEL ", AttributeValue::numeric(6.0)).has_value());
    REQUIRE_FALSE(p.is_3d());

    REQUIRE(set_attribute(p, "ZLEVEL", AttributeValue::numeric(7.0)).has_value());
    REQUIRE(p.is_3d());
    REQUIRE(*p.z == 7.0);

    // Other attributes never affect Z.
    REQUIRE(set_attribute(p, "Elevation", AttributeValue::numeric(100.0)).has_value());
    REQUIRE(*p.z == 7.0);
    REQUIRE(p.attributes.size() == 4);

    // Removing ZLEVEL does not remove the Z coordinate.
    REQUIRE(p.attributes.remove("ZLEVEL"));
    REQUIRE_FALSE(p.attributes.contains("ZLEVEL"));
    REQUIRE(*p.z == 7.0);
}

TEST_CASE("Point: clearing Z keeps attributes untouched", "[t057][zlevel]") {
    PointFeature p = *make_point3d(Point3D{1.0, 1.0, 8.0});
    REQUIRE(clear_point_z(p).has_value());
    REQUIRE_FALSE(p.is_3d());
    REQUIRE_FALSE(p.position3d().has_value());
    REQUIRE(p.attributes.contains("ZLEVEL"));
    REQUIRE(*p.attributes.numeric("ZLEVEL") == 8.0);
}

// =============================================================================
//  Polyline / 3D Polyline / Polygon / 3D Polygon + no ZLEVEL linkage
// =============================================================================

TEST_CASE("Polyline: 2D and 3D construction, lengths, validation", "[t057][polyline]") {
    const Point2D pts2[3] = {{0.0, 0.0}, {3.0, 4.0}, {3.0, 0.0}};
    auto pl = make_polyline(pts2);
    REQUIRE(pl.has_value());
    REQUIRE(pl->id == "Polyline");
    REQUIRE_FALSE(pl->has_z);
    REQUIRE_FALSE(pl->is_spline);
    REQUIRE(pl->vertex_count() == 3);
    REQUIRE(pl->segment_count() == 2);
    REQUIRE(near(pl->length(), 5.0 + 4.0));

    // Z is not settable on a 2D polyline.
    REQUIRE(set_vertex_z(*pl, 0, 1.0).error().code == ErrorCode::InvalidArgument);

    const Point3D pts3[3] = {{0.0, 0.0, 10.0}, {1.0, 0.0, 20.0}, {2.0, 0.0, 30.0}};
    auto pl3 = make_polyline3d(pts3);
    REQUIRE(pl3.has_value());
    REQUIRE(pl3->id == "3D Polyline");
    REQUIRE(pl3->has_z);
    REQUIRE(pl3->vertices[0].z == 10.0);
    REQUIRE(pl3->vertices[2].z == 30.0);

    // Setting a vertex Z changes only that vertex.
    REQUIRE(set_vertex_z(*pl3, 1, 25.0).has_value());
    REQUIRE(pl3->vertices[1].z == 25.0);
    REQUIRE(pl3->vertices[0].z == 10.0);
    REQUIRE(set_vertex_z(*pl3, 3, 1.0).error().code == ErrorCode::InvalidArgument);
    REQUIRE(set_vertex_z(*pl3, 0, std::numeric_limits<double>::quiet_NaN()).error().code ==
            ErrorCode::InvalidArgument);

    // Minimum 2 vertices.
    const Point2D one[1] = {{0.0, 0.0}};
    REQUIRE(make_polyline(one).error().code == ErrorCode::InvalidArgument);
    const Point3D one3[1] = {{0.0, 0.0, 0.0}};
    REQUIRE(make_polyline3d(one3).error().code == ErrorCode::InvalidArgument);

    // Non-finite vertex rejected.
    const Point2D bad[2] = {{0.0, 0.0}, {std::numeric_limits<double>::infinity(), 0.0}};
    REQUIRE(make_polyline(bad).error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("Polyline/Polygon: ZLEVEL attribute never touches vertex Z", "[t057][zlevel]") {
    const Point3D pts[3] = {{0.0, 0.0, 1.0}, {1.0, 0.0, 2.0}, {1.0, 1.0, 3.0}};
    PolylineFeature pl = *make_polyline3d(pts);
    REQUIRE(set_attribute(pl, "ZLEVEL", AttributeValue::numeric(99.0)).has_value());
    REQUIRE(pl.vertices[0].z == 1.0);
    REQUIRE(pl.vertices[1].z == 2.0);
    REQUIRE(pl.vertices[2].z == 3.0);
    REQUIRE(*pl.attributes.numeric("ZLEVEL") == 99.0);

    REQUIRE(set_vertex_z(pl, 0, 50.0).has_value());
    REQUIRE(pl.vertices[0].z == 50.0);
    REQUIRE(*pl.attributes.numeric("ZLEVEL") == 99.0);  // not linked

    PolygonFeature pg = *make_polygon3d(pts);
    REQUIRE(pg.id == "3D Polygon");
    REQUIRE(pg.has_z);
    REQUIRE(pg.vertices[2].z == 3.0);
    REQUIRE(set_attribute(pg, "ZLEVEL", AttributeValue::numeric(77.0)).has_value());
    REQUIRE(pg.vertices[0].z == 1.0);
    REQUIRE(pg.vertices[1].z == 2.0);
    REQUIRE(pg.vertices[2].z == 3.0);
    REQUIRE(set_vertex_z(pg, 1, 8.0).has_value());
    REQUIRE(pg.vertices[1].z == 8.0);
    REQUIRE(*pg.attributes.numeric("ZLEVEL") == 77.0);  // not linked

    // 2D polygon cannot take vertex Z.
    const Point2D p2[3] = {{0.0, 0.0}, {2.0, 0.0}, {2.0, 2.0}};
    PolygonFeature pg2 = *make_polygon(p2);
    REQUIRE(set_vertex_z(pg2, 0, 1.0).error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("Polygon: area, perimeter, implicit closing, validation", "[t057][polygon]") {
    const Point2D sq[4] = {{0.0, 0.0}, {2.0, 0.0}, {2.0, 3.0}, {0.0, 3.0}};
    auto pg = make_polygon(sq);
    REQUIRE(pg.has_value());
    REQUIRE(pg->id == "Polygon");
    REQUIRE_FALSE(pg->has_z);
    REQUIRE(pg->vertex_count() == 4);
    REQUIRE(pg->edge_count() == 4);
    REQUIRE(near(pg->signed_area(), 6.0));
    REQUIRE(pg->is_ccw());
    REQUIRE(near(pg->area(), 6.0));
    REQUIRE(near(pg->perimeter(), 10.0));

    // A supplied closing duplicate is dropped.
    const Point2D sq_closed[5] = {{0.0, 0.0}, {2.0, 0.0}, {2.0, 3.0}, {0.0, 3.0}, {0.0, 0.0}};
    auto pg_closed = make_polygon(sq_closed);
    REQUIRE(pg_closed.has_value());
    REQUIRE(pg_closed->vertex_count() == 4);
    REQUIRE(near(pg_closed->area(), 6.0));

    // CW ring has negative signed area but positive area.
    const Point2D cw[4] = {{0.0, 0.0}, {0.0, 3.0}, {2.0, 3.0}, {2.0, 0.0}};
    auto pg_cw = make_polygon(cw);
    REQUIRE(pg_cw.has_value());
    REQUIRE(near(pg_cw->signed_area(), -6.0));
    REQUIRE(near(pg_cw->area(), 6.0));
    REQUIRE_FALSE(pg_cw->is_ccw());

    // Minimum 3 vertices (2 rejected, closed 2-point ring rejected).
    const Point2D two[2] = {{0.0, 0.0}, {1.0, 0.0}};
    REQUIRE(make_polygon(two).error().code == ErrorCode::InvalidArgument);
    const Point2D closed_two[3] = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 0.0}};
    REQUIRE(make_polygon(closed_two).error().code == ErrorCode::InvalidArgument);
    const Point3D two3[2] = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}};
    REQUIRE(make_polygon3d(two3).error().code == ErrorCode::InvalidArgument);

    // 3D polygon closing duplicate (only when XYZ all match).
    const Point3D tri[4] = {{0, 0, 1}, {1, 0, 2}, {0, 1, 3}, {0, 0, 1}};
    auto pg3 = make_polygon3d(tri);
    REQUIRE(pg3.has_value());
    REQUIRE(pg3->vertex_count() == 3);
    REQUIRE(pg3->has_z);
    REQUIRE(pg3->vertices[1].z == 2.0);
}

// =============================================================================
//  Spline
// =============================================================================

TEST_CASE("Spline: passes through every anchor and honours options", "[t057][spline]") {
    const Point2D anchors[4] = {{0.0, 0.0}, {1.0, 2.0}, {3.0, 2.0}, {4.0, 0.0}};
    SplineOptions opt;
    opt.samples_per_segment = 8;

    auto sp = make_spline(anchors, opt);
    REQUIRE(sp.has_value());
    REQUIRE(sp->id == "Spline Polyline");
    REQUIRE(sp->is_spline);
    REQUIRE_FALSE(sp->has_z);
    REQUIRE(sp->vertex_count() == 3 * 8 + 1);
    REQUIRE(sp->segment_count() == 3 * 8);

    // First vertex is anchor 0; every 8th vertex is the corresponding anchor.
    REQUIRE(near(sp->vertices[0].x, 0.0));
    REQUIRE(near(sp->vertices[0].y, 0.0));
    for (int a = 0; a < 4; ++a) {
        const Vertex& v = sp->vertices[static_cast<std::size_t>(a * 8)];
        REQUIRE(near(v.x, anchors[a].x));
        REQUIRE(near(v.y, anchors[a].y));
    }
    // Last vertex exactly equals the final anchor.
    REQUIRE(sp->vertices.back().x == 4.0);
    REQUIRE(sp->vertices.back().y == 0.0);
    // Spline is longer than the straight chord path.
    const Point2D straight[4] = {{0.0, 0.0}, {1.0, 2.0}, {3.0, 2.0}, {4.0, 0.0}};
    auto chord = make_polyline(straight);
    REQUIRE(sp->length() > chord->length());

    // Two anchors: with 1 sample per segment yields anchor0, anchor1.
    SplineOptions opt1;
    opt1.samples_per_segment = 1;
    const Point2D two[2] = {{1.0, 1.0}, {5.0, 5.0}};
    auto sp2 = make_spline(two, opt1);
    REQUIRE(sp2.has_value());
    REQUIRE(sp2->vertex_count() == 2);
    REQUIRE(near(sp2->vertices[0].x, 1.0));
    REQUIRE(near(sp2->vertices[1].x, 5.0));

    // Validation.
    const Point2D one[1] = {{0.0, 0.0}};
    REQUIRE(make_spline(one).error().code == ErrorCode::InvalidArgument);
    SplineOptions bad;
    bad.samples_per_segment = 0;
    REQUIRE(make_spline(anchors, bad).error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  Rectangle / Rounded rectangle
// =============================================================================

TEST_CASE("Rectangle: corner-to-corner, square and from-centre", "[t057][rect]") {
    auto r = make_rectangle(Point2D{1.0, 2.0}, Point2D{5.0, 4.0});
    REQUIRE(r.has_value());
    REQUIRE(r->id == "Rectangle");
    REQUIRE(r->vertex_count() == 4);
    REQUIRE(near(r->signed_area(), 8.0));  // 4 x 2, CCW
    REQUIRE(near(r->perimeter(), 12.0));
    // CCW starting at lower-left.
    REQUIRE(r->vertices[0].x == 1.0);
    REQUIRE(r->vertices[0].y == 2.0);
    REQUIRE(r->vertices[1].x == 5.0);
    REQUIRE(r->vertices[1].y == 2.0);
    REQUIRE(r->vertices[2].x == 5.0);
    REQUIRE(r->vertices[2].y == 4.0);
    REQUIRE(r->vertices[3].x == 1.0);
    REQUIRE(r->vertices[3].y == 4.0);

    // Dragged in the opposite direction yields the same box.
    auto r_rev = make_rectangle(Point2D{5.0, 4.0}, Point2D{1.0, 2.0});
    REQUIRE(r_rev.has_value());
    REQUIRE(near(r_rev->area(), 8.0));
    REQUIRE(r_rev->vertices[0].x == 1.0);
    REQUIRE(r_rev->vertices[0].y == 2.0);

    // Square: side = max(|dx|, |dy|) = 4, anchored at the first corner.
    RectOptions sq_opt;
    sq_opt.square = true;
    auto sq = make_rectangle(Point2D{1.0, 2.0}, Point2D{5.0, 4.0}, sq_opt);
    REQUIRE(sq.has_value());
    REQUIRE(sq->vertex_count() == 4);
    REQUIRE(near(sq->area(), 16.0));
    REQUIRE(sq->vertices[0].x == 1.0);
    REQUIRE(sq->vertices[0].y == 2.0);
    REQUIRE(sq->vertices[2].x == 5.0);
    REQUIRE(sq->vertices[2].y == 6.0);

    // From centre: corner_a is the centre, half extents 2 x 1.
    RectOptions c_opt;
    c_opt.from_center = true;
    auto c = make_rectangle(Point2D{0.0, 0.0}, Point2D{2.0, 1.0}, c_opt);
    REQUIRE(c.has_value());
    REQUIRE(near(c->area(), 8.0));
    REQUIRE(c->vertices[0].x == -2.0);
    REQUIRE(c->vertices[0].y == -1.0);
    REQUIRE(c->vertices[2].x == 2.0);
    REQUIRE(c->vertices[2].y == 1.0);

    // From centre + square: half extents forced equal to max(2,1) = 2.
    RectOptions cs_opt;
    cs_opt.from_center = true;
    cs_opt.square = true;
    auto cs = make_rectangle(Point2D{0.0, 0.0}, Point2D{2.0, 1.0}, cs_opt);
    REQUIRE(cs.has_value());
    REQUIRE(near(cs->area(), 16.0));
    REQUIRE(cs->vertices[0].x == -2.0);
    REQUIRE(cs->vertices[0].y == -2.0);
    REQUIRE(cs->vertices[2].x == 2.0);
    REQUIRE(cs->vertices[2].y == 2.0);

    // Degenerate and non-finite input rejected.
    REQUIRE(make_rectangle(Point2D{1.0, 1.0}, Point2D{1.0, 3.0}).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(make_rectangle(Point2D{1.0, 1.0}, Point2D{3.0, 1.0}).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(make_rectangle(Point2D{0.0, 0.0},
                           Point2D{std::numeric_limits<double>::quiet_NaN(), 1.0})
                .error()
                .code == ErrorCode::InvalidArgument);
}

TEST_CASE("Rounded rectangle: arcs replace corners, radius clamped", "[t057][rect]") {
    auto rr = make_rounded_rectangle(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, 0.5, false, 8);
    REQUIRE(rr.has_value());
    REQUIRE(rr->id == "Rectangle");
    // 4 arcs x 8 segments + 4 straight junction points = 36 vertices.
    REQUIRE(rr->vertex_count() == 36);
    REQUIRE(rr->is_ccw());

    // All vertices are within the bounding box, and corners are cut away.
    for (const Vertex& v : rr->vertices) {
        REQUIRE(v.x >= -1e-12);
        REQUIRE(v.x <= 4.0 + 1e-12);
        REQUIRE(v.y >= -1e-12);
        REQUIRE(v.y <= 2.0 + 1e-12);
    }
    // The rounded corner arc is the closest boundary point to the origin:
    // centre (r, r) at 225 degrees => distance r * (sqrt(2) - 1) from (0,0),
    // and no vertex reaches the sharp original corner.
    double min_corner_dist = 1e9;
    for (const Vertex& v : rr->vertices) {
        min_corner_dist = std::min(min_corner_dist, std::hypot(v.x, v.y));
    }
    REQUIRE(near(min_corner_dist, 0.5 * (std::sqrt(2.0) - 1.0), 1e-9));

    // Area = w*h - (4 - pi) r^2 for r <= min(w,h)/2.
    const double expected = 4.0 * 2.0 - (4.0 - std::numbers::pi) * 0.5 * 0.5;
    REQUIRE(near(rr->area(), expected, 2e-3));

    // Radius larger than half the smaller extents clamps to a stadium: area =
    // w*h - (4 - pi) r^2 with r = 1 (half height here).
    auto clamp = make_rounded_rectangle(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, 10.0, false, 16);
    REQUIRE(clamp.has_value());
    const double stadium = 4.0 * 2.0 - (4.0 - std::numbers::pi) * 1.0;
    REQUIRE(near(clamp->area(), stadium, 2e-3));

    // Square with radius == half side becomes a circle (all vertices on radius r).
    RectOptions circle_opt;
    circle_opt.square = true;
    circle_opt.corner_radius = 1.0;
    circle_opt.corner_arc_segments = 16;
    auto disc = make_rectangle(Point2D{0.0, 0.0}, Point2D{2.0, 2.0}, circle_opt);
    REQUIRE(disc.has_value());
    REQUIRE(near(disc->area(), std::numbers::pi * 1.0, 2e-2));
    for (const Vertex& v : disc->vertices) {
        REQUIRE(near(std::hypot(v.x - 1.0, v.y - 1.0), 1.0, 1e-9));
    }

    // Validation.
    REQUIRE(make_rounded_rectangle(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, 0.0).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(make_rounded_rectangle(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, -1.0).error().code ==
            ErrorCode::InvalidArgument);
    RectOptions bad;
    bad.corner_radius = 0.5;
    bad.corner_arc_segments = 0;
    REQUIRE(make_rectangle(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, bad).error().code ==
            ErrorCode::InvalidArgument);
}

// =============================================================================
//  Ellipse / Circle
// =============================================================================

TEST_CASE("Ellipse: bounding box, circle and from-centre", "[t057][ellipse]") {
    EllipseOptions opt;
    opt.segments = 1000;  // high resolution for area accuracy
    auto e = make_ellipse(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, opt);
    REQUIRE(e.has_value());
    REQUIRE(e->id == "Ellipse");
    REQUIRE(e->vertex_count() == 1000);
    REQUIRE(e->is_ccw());
    REQUIRE(near(e->area(), std::numbers::pi * 2.0 * 1.0, 1e-4));

    // First vertex at the +X extreme of the bounding box: centre (2,1) + (hx=2, 0).
    REQUIRE(near(e->vertices[0].x, 4.0));
    REQUIRE(near(e->vertices[0].y, 1.0));
    for (const Vertex& v : e->vertices) {
        const double nx = (v.x - 2.0) / 2.0;
        const double ny = (v.y - 1.0) / 1.0;
        REQUIRE(near(nx * nx + ny * ny, 1.0, 1e-9));
    }

    // From centre with half axes 3 x 1.5.
    EllipseOptions c_opt;
    c_opt.from_center = true;
    c_opt.segments = 720;
    auto ec = make_ellipse(Point2D{10.0, -2.0}, Point2D{13.0, -0.5}, c_opt);
    REQUIRE(ec.has_value());
    REQUIRE(near(ec->area(), std::numbers::pi * 3.0 * 1.5, 1e-3));
    REQUIRE(near(ec->vertices[0].x, 13.0));
    REQUIRE(near(ec->vertices[0].y, -2.0));

    // Circle: forced equal semi-axes = max half extent.
    EllipseOptions circ_opt;
    circ_opt.circle = true;
    auto circ = make_ellipse(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, circ_opt);
    REQUIRE(circ.has_value());
    const double expected_area = std::numbers::pi * 2.0 * 2.0;
    REQUIRE(near(circ->area(), expected_area, 5e-3));
    REQUIRE(near(circ->perimeter(), 2.0 * std::numbers::pi * 2.0, 5e-2));

    // Degenerate and invalid segments rejected.
    REQUIRE(make_ellipse(Point2D{0.0, 0.0}, Point2D{0.0, 2.0}).error().code ==
            ErrorCode::InvalidArgument);
    EllipseOptions bad;
    bad.segments = 2;
    REQUIRE(make_ellipse(Point2D{0.0, 0.0}, Point2D{4.0, 2.0}, bad).error().code ==
            ErrorCode::InvalidArgument);
}

// =============================================================================
//  AttributeTable
// =============================================================================

TEST_CASE("AttributeTable: insertion order, update in place, removal", "[t057][attributes]") {
    AttributeTable t;
    REQUIRE(t.empty());
    t.set("A", AttributeValue::numeric(1.0));
    t.set("B", AttributeValue::text_value("hello"));
    t.set("C", AttributeValue::numeric(3.0));
    REQUIRE(t.size() == 3);
    REQUIRE(t.entries()[0].name == "A");
    REQUIRE(t.entries()[1].name == "B");
    REQUIRE(t.entries()[2].name == "C");

    // Update keeps position and type.
    t.set("A", AttributeValue::text_value("now text"));
    REQUIRE(t.size() == 3);
    REQUIRE(t.entries()[0].name == "A");
    REQUIRE_FALSE(t.find("A")->is_numeric());
    REQUIRE_FALSE(t.numeric("A").has_value());
    REQUIRE(t.find("B")->text == "hello");

    REQUIRE(t.numeric("C").has_value());
    REQUIRE(*t.numeric("C") == 3.0);
    REQUIRE_FALSE(t.numeric("missing").has_value());

    REQUIRE(t.remove("B"));
    REQUIRE_FALSE(t.remove("B"));
    REQUIRE(t.size() == 2);
    REQUIRE_FALSE(t.contains("B"));
    t.clear();
    REQUIRE(t.empty());
}

TEST_CASE("Attributes: empty name and non-finite numeric values rejected", "[t057][attributes]") {
    PointFeature p = *make_point(Point2D{0.0, 0.0});
    REQUIRE(set_attribute(p, "", AttributeValue::text_value("x")).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(set_attribute(p, "n", AttributeValue::numeric(std::numeric_limits<double>::quiet_NaN()))
                .error()
                .code == ErrorCode::InvalidArgument);
    REQUIRE(set_attribute(p, "n", AttributeValue::numeric(std::numeric_limits<double>::infinity()))
                .error()
                .code == ErrorCode::InvalidArgument);
    REQUIRE(p.attributes.empty());

    const Point2D pl_pts[2] = {{0.0, 0.0}, {1.0, 1.0}};
    PolylineFeature pl = *make_polyline(pl_pts);
    REQUIRE(set_attribute(pl, "", AttributeValue::numeric(1.0)).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(set_attribute(pl, "ZLEVEL", AttributeValue::numeric(std::numeric_limits<double>::infinity()))
                .error()
                .code == ErrorCode::InvalidArgument);
    REQUIRE(pl.attributes.empty());

    const Point2D pg_pts[3] = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    PolygonFeature pg = *make_polygon(pg_pts);
    REQUIRE(set_attribute(pg, "", AttributeValue::numeric(1.0)).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(set_attribute(pg, "x", AttributeValue::numeric(std::numeric_limits<double>::quiet_NaN()))
                .error()
                .code == ErrorCode::InvalidArgument);
    REQUIRE(pg.attributes.empty());
}
