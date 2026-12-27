// =============================================================================
//  tests/unit/test_t-058.cpp — Vertex Reshape & Feature Conversions (T-058)
// =============================================================================

#include "convert.hpp"
#include "primitives.hpp"
#include "reshape.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>
#include <cstddef>
#include <optional>

using Catch::Approx;
using namespace gs::geom;
using gs::core::ErrorCode;

namespace {

PolylineFeature make_square_polyline(bool has_z = false, bool closed = false) {
    PolylineFeature pl;
    pl.id = has_z ? "3D Polyline" : "Polyline";
    pl.has_z = has_z;
    pl.vertices = {
        {0.0, 0.0, has_z ? 10.0 : 0.0},
        {10.0, 0.0, has_z ? 20.0 : 0.0},
        {10.0, 10.0, has_z ? 30.0 : 0.0},
        {0.0, 10.0, has_z ? 40.0 : 0.0},
    };
    if (closed) pl.vertices.push_back(pl.vertices.front());
    return pl;
}

PolygonFeature make_square_polygon(bool has_z = false) {
    PolygonFeature pg;
    pg.id = has_z ? "3D Polygon" : "Polygon";
    pg.has_z = has_z;
    pg.vertices = {
        {0.0, 0.0, has_z ? 5.0 : 0.0},
        {10.0, 0.0, has_z ? 15.0 : 0.0},
        {10.0, 10.0, has_z ? 25.0 : 0.0},
        {0.0, 10.0, has_z ? 35.0 : 0.0},
    };
    return pg;
}

}  // namespace

TEST_CASE("T-058 reshape move_vertex and batch move_vertices", "[t058][reshape]") {
    auto pl = make_square_polyline(true);

    // Move single vertex keeping Z when omitted
    auto r1 = move_vertex(pl, 1, 12.0, -1.0);
    REQUIRE(r1.has_value());
    REQUIRE(r1->vertex_count == 4);
    REQUIRE(r1->changed == 1);
    REQUIRE_FALSE(r1->removed);
    REQUIRE(pl.vertices[1].x == Approx(12.0));
    REQUIRE(pl.vertices[1].y == Approx(-1.0));
    REQUIRE(pl.vertices[1].z == Approx(20.0));

    // Explicit Z update on 3D polyline
    auto r2 = move_vertex(pl, 1, 12.0, -1.0, 25.5);
    REQUIRE(r2.has_value());
    REQUIRE(r2->changed == 1);
    REQUIRE(pl.vertices[1].z == Approx(25.5));

    // Duplicate index in batch: last wins, counted once
    const std::vector<VertexMove> batch = {
        {0, 1.0, 1.0, 11.0},
        {0, 2.0, 3.0, 12.0},
        {2, 9.0, 8.0, std::nullopt},
    };
    auto r3 = move_vertices(pl, batch);
    REQUIRE(r3.has_value());
    REQUIRE(r3->changed == 2);
    REQUIRE(pl.vertices[0].x == Approx(2.0));
    REQUIRE(pl.vertices[0].y == Approx(3.0));
    REQUIRE(pl.vertices[0].z == Approx(12.0));
    REQUIRE(pl.vertices[2].z == Approx(30.0));

    // Atomic rollback on invalid index or NaN
    const auto snapshot = pl.vertices;
    const std::vector<VertexMove> bad_idx = {{0, 99.0, 99.0, 99.0}, {99, 1.0, 1.0, 1.0}};
    auto r_err = move_vertices(pl, bad_idx);
    REQUIRE_FALSE(r_err.has_value());
    REQUIRE(r_err.error().code == ErrorCode::InvalidArgument);
    REQUIRE(pl.vertices[0].x == Approx(snapshot[0].x));

    auto r_nan = move_vertex(pl, 0, std::numeric_limits<double>::quiet_NaN(), 0.0);
    REQUIRE_FALSE(r_nan.has_value());
    REQUIRE(pl.vertices[0].x == Approx(snapshot[0].x));

    // 2D polygon ignores explicit Z
    auto pg2d = make_square_polygon(false);
    auto rpg = move_vertex(pg2d, 2, 11.0, 11.0, 999.0);
    REQUIRE(rpg.has_value());
    REQUIRE(pg2d.vertices[2].x == Approx(11.0));
    REQUIRE(pg2d.vertices[2].z == Approx(0.0));
}

TEST_CASE("T-058 reshape insert_vertex and CTRL+click closest point with 3D Z interp",
          "[t058][reshape]") {
    auto pl = make_square_polyline(true);

    // Closest point on segment 0 (0,0,10)->(10,0,20) at midpoint (5,2)
    auto cp = closest_point(pl, 5.0, 2.0);
    REQUIRE(cp.has_value());
    REQUIRE(cp->segment == 0);
    REQUIRE(cp->x == Approx(5.0));
    REQUIRE(cp->y == Approx(0.0));
    REQUIRE(cp->z == Approx(15.0));
    REQUIRE(cp->t == Approx(0.5));
    REQUIRE(cp->distance == Approx(2.0));

    std::size_t inserted_idx = 999;
    auto ri = insert_vertex_at_closest(pl, 5.0, 2.0, &inserted_idx);
    REQUIRE(ri.has_value());
    REQUIRE(inserted_idx == 1);
    REQUIRE(pl.vertices.size() == 5);
    REQUIRE(pl.vertices[1].x == Approx(5.0));
    REQUIRE(pl.vertices[1].y == Approx(0.0));
    REQUIRE(pl.vertices[1].z == Approx(15.0));

    // Polygon closing edge (3->0): (0,10,35)->(0,0,5), query at (-1, 5) => midpoint (0,5,20)
    auto pg = make_square_polygon(true);
    std::size_t pg_idx = 0;
    auto rpg = insert_vertex_at_closest(pg, -1.0, 5.0, &pg_idx);
    REQUIRE(rpg.has_value());
    REQUIRE(pg_idx == 4);
    REQUIRE(pg.vertices.size() == 5);
    REQUIRE(pg.vertices[4].x == Approx(0.0));
    REQUIRE(pg.vertices[4].y == Approx(5.0));
    REQUIRE(pg.vertices[4].z == Approx(20.0));

    // Explicit insert out of range fails
    auto rbad = insert_vertex(pg, 99, {1.0, 1.0, 1.0});
    REQUIRE_FALSE(rbad.has_value());
    REQUIRE(rbad.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-058 reshape remove_vertices and degenerate object rules", "[t058][reshape]") {
    // Polyline: 1-point degenerate allowed; 0-point sets removed=true
    auto pl = make_square_polyline(false);
    const std::size_t drop3[] = {3, 1, 2, 1};  // unordered + duplicate
    auto r1 = remove_vertices(pl, drop3);
    REQUIRE(r1.has_value());
    REQUIRE(r1->vertex_count == 1);
    REQUIRE(r1->changed == 3);
    REQUIRE_FALSE(r1->removed);

    const std::size_t drop_last[] = {0};
    auto r2 = remove_vertices(pl, drop_last);
    REQUIRE(r2.has_value());
    REQUIRE(r2->vertex_count == 0);
    REQUIRE(r2->removed);

    // Polygon: 2-point and 1-point degenerate allowed; 0-point sets removed=true
    auto pg = make_square_polygon(false);
    const std::size_t drop2[] = {0, 2};
    auto rp1 = remove_vertices(pg, drop2);
    REQUIRE(rp1.has_value());
    REQUIRE(rp1->vertex_count == 2);
    REQUIRE_FALSE(rp1->removed);

    const std::size_t drop1[] = {1};
    auto rp2 = remove_vertices(pg, drop1);
    REQUIRE(rp2.has_value());
    REQUIRE(rp2->vertex_count == 1);
    REQUIRE_FALSE(rp2->removed);

    const std::size_t drop0[] = {0};
    auto rp3 = remove_vertices(pg, drop0);
    REQUIRE(rp3.has_value());
    REQUIRE(rp3->removed);

    // Spline polyline: deleted when fewer than 2 knot vertices remain
    PolylineFeature spline = make_square_polyline(false);
    spline.id = "Spline Polyline";
    spline.is_spline = true;
    const std::size_t drop_spline[] = {0, 1, 2};
    auto rs = remove_vertices(spline, drop_spline);
    REQUIRE(rs.has_value());
    REQUIRE(rs->removed);
    REQUIRE(rs->vertex_count == 0);
    REQUIRE(spline.vertices.empty());
}

TEST_CASE("T-058 Polyline <-> Polygon roundtrip, cleanup, names and attributes", "[t058][convert]") {
    auto pl = make_square_polyline(true, /*closed=*/true);
    pl.vertices.insert(pl.vertices.begin() + 2, pl.vertices[1]);  // consecutive dup
    pl.attributes.set("CODE", AttributeValue::text_value("FAULT"));

    auto pg = polyline_to_polygon(pl);
    REQUIRE(pg.has_value());
    REQUIRE(pg->id == "3D Polygon");
    REQUIRE(pg->has_z);
    REQUIRE(pg->vertices.size() == 4);
    REQUIRE(pg->attributes.find("CODE") != nullptr);
    REQUIRE(pg->attributes.find("CODE")->text == "FAULT");

    // Custom name preserved
    pg->id = "Survey Boundary";
    auto back = polygon_to_polyline(*pg);
    REQUIRE(back.has_value());
    REQUIRE(back->id == "Survey Boundary");
    REQUIRE(back->has_z);
    REQUIRE(back->vertices.size() == 5);  // closed polyline repeats first vertex
    REQUIRE(back->vertices.front().x == Approx(back->vertices.back().x));
    REQUIRE(back->vertices.front().y == Approx(back->vertices.back().y));
    REQUIRE(back->vertices.front().z == Approx(back->vertices.back().z));

    // Too few distinct vertices for polygon
    PolylineFeature two_pt;
    two_pt.vertices = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    REQUIRE_FALSE(polyline_to_polygon(two_pt).has_value());

    // Batch conversions
    std::vector<PolylineFeature> pls = {make_square_polyline(false), make_square_polyline(true)};
    auto pgs = polylines_to_polygons(pls);
    REQUIRE(pgs.has_value());
    REQUIRE(pgs->size() == 2);
    REQUIRE((*pgs)[0].id == "Polygon");
    REQUIRE((*pgs)[1].id == "3D Polygon");

    auto back_pls = polygons_to_polylines(*pgs);
    REQUIRE(back_pls.has_value());
    REQUIRE(back_pls->size() == 2);
    REQUIRE((*back_pls)[0].id == "Polyline");
    REQUIRE((*back_pls)[1].id == "3D Polyline");
}

TEST_CASE("T-058 Polyline <-> Points with attribute sorting and ZLEVEL", "[t058][convert]") {
    auto pl3d = make_square_polyline(true);
    pl3d.attributes.set("GROUP", AttributeValue::text_value("A"));

    auto pts = polyline_to_points(pl3d);
    REQUIRE(pts.has_value());
    REQUIRE(pts->size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        REQUIRE((*pts)[i].id == "Point");
        REQUIRE((*pts)[i].z.has_value());
        REQUIRE(*(*pts)[i].z == Approx(pl3d.vertices[i].z));
        auto zl = (*pts)[i].attributes.numeric(kZLevelAttributeName);
        REQUIRE(zl.has_value());
        REQUIRE(*zl == Approx(pl3d.vertices[i].z));
        REQUIRE((*pts)[i].attributes.find("GROUP")->text == "A");
    }

    // Points -> Polyline sorted numerically ascending by ORDER attribute
    std::vector<PointFeature> in_pts(3);
    in_pts[0].id = "P10";
    in_pts[0].position = {10.0, 0.0};
    in_pts[0].attributes.set("ORDER", AttributeValue::numeric(10.0));
    in_pts[0].attributes.set("ELEV", AttributeValue::numeric(100.0));

    in_pts[1].id = "P2";
    in_pts[1].position = {2.0, 0.0};
    in_pts[1].attributes.set("ORDER", AttributeValue::numeric(2.0));
    in_pts[1].attributes.set("ELEV", AttributeValue::numeric(20.0));

    in_pts[2].id = "P5";
    in_pts[2].position = {5.0, 0.0};
    in_pts[2].attributes.set("ORDER", AttributeValue::numeric(5.0));
    in_pts[2].attributes.set("ELEV", AttributeValue::numeric(50.0));

    PointsToLineOptions opts;
    opts.order = PointOrder::SortedAttribute;
    opts.attribute = "ORDER";
    opts.copy_attribute_to_z = true;
    opts.z_attribute = "ELEV";

    auto pl_num = points_to_polyline3d(in_pts, opts);
    REQUIRE(pl_num.has_value());
    REQUIRE(pl_num->has_z);
    // Numeric sort: 2 -> 5 -> 10 (NOT lexicographic 10 -> 2 -> 5)
    REQUIRE(pl_num->vertices[0].x == Approx(2.0));
    REQUIRE(pl_num->vertices[0].z == Approx(20.0));
    REQUIRE(pl_num->vertices[1].x == Approx(5.0));
    REQUIRE(pl_num->vertices[1].z == Approx(50.0));
    REQUIRE(pl_num->vertices[2].x == Approx(10.0));
    REQUIRE(pl_num->vertices[2].z == Approx(100.0));
    // Custom name & attributes come from LAST point in connection order (P10)
    REQUIRE(pl_num->id == "P10");

    // Alphabetical sort when text attribute
    in_pts[0].attributes.set("TAG", AttributeValue::text_value("charlie"));
    in_pts[1].attributes.set("TAG", AttributeValue::text_value("alpha"));
    in_pts[2].attributes.set("TAG", AttributeValue::text_value("bravo"));
    PointsToLineOptions alpha_opts;
    alpha_opts.order = PointOrder::SortedAttribute;
    alpha_opts.attribute = "TAG";
    auto pl_alpha = points_to_polyline(in_pts, alpha_opts);
    REQUIRE(pl_alpha.has_value());
    REQUIRE_FALSE(pl_alpha->has_z);
    REQUIRE(pl_alpha->vertices[0].x == Approx(2.0));
    REQUIRE(pl_alpha->vertices[1].x == Approx(5.0));
    REQUIRE(pl_alpha->vertices[2].x == Approx(10.0));
}

TEST_CASE("T-058 2D <-> 3D conversions for Polyline, Polygon and Point", "[t058][convert]") {
    auto pl2d = make_square_polyline(false);
    pl2d.attributes.set("ZVAL", AttributeValue::numeric(42.5));

    // Polyline 2D -> 3D using numeric attribute
    auto pl3d = polyline_to_3d(pl2d, LineTo3DOptions{"ZVAL", -1.0});
    REQUIRE(pl3d.has_value());
    REQUIRE(pl3d->id == "3D Polyline");
    REQUIRE(pl3d->has_z);
    for (const auto& v : pl3d->vertices) REQUIRE(v.z == Approx(42.5));

    // Polyline 3D -> 2D drops Z
    auto pl_back = polyline_to_2d(*pl3d);
    REQUIRE(pl_back.has_value());
    REQUIRE(pl_back->id == "Polyline");
    REQUIRE_FALSE(pl_back->has_z);
    for (const auto& v : pl_back->vertices) REQUIRE(v.z == Approx(0.0));

    // Polygon 2D -> 3D with default_z fallback when attribute is text
    auto pg2d = make_square_polygon(false);
    pg2d.attributes.set("ZVAL", AttributeValue::text_value("not-a-number"));
    auto pg3d = polygon_to_3d(pg2d, LineTo3DOptions{"ZVAL", 17.25});
    REQUIRE(pg3d.has_value());
    REQUIRE(pg3d->id == "3D Polygon");
    REQUIRE(pg3d->has_z);
    for (const auto& v : pg3d->vertices) REQUIRE(v.z == Approx(17.25));

    auto pg_back = polygon_to_2d(*pg3d);
    REQUIRE(pg_back.has_value());
    REQUIRE(pg_back->id == "Polygon");
    REQUIRE_FALSE(pg_back->has_z);

    // Point 2D <-> 3D preserves ZLEVEL on 3D->2D
    PointFeature pt;
    pt.id = "Well-1";
    pt.position = {3.0, 4.0};
    auto pt3d = point_to_3d(pt, 123.4);
    REQUIRE(pt3d.has_value());
    REQUIRE(pt3d->z.has_value());
    REQUIRE(*pt3d->z == Approx(123.4));
    REQUIRE(pt3d->attributes.numeric(kZLevelAttributeName).value() == Approx(123.4));

    auto pt2d = point_to_2d(*pt3d);
    REQUIRE(pt2d.has_value());
    REQUIRE_FALSE(pt2d->z.has_value());
    REQUIRE(pt2d->attributes.numeric(kZLevelAttributeName).value() == Approx(123.4));
}
