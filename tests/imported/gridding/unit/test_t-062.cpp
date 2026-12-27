// =============================================================================
//  tests/unit/test_t-062.cpp — CGAL Delaunay Triangulation, Voronoi / Thiessen
//  Polygons & Regularized 2D Alpha Shapes (Task T-062).
// =============================================================================

#include "triangulation.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numbers>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <string>

using Catch::Approx;
using namespace gs::geom;
using gs::core::BBox2D;
using gs::core::ErrorCode;
using gs::core::Point2D;

TEST_CASE("T-062 Delaunay empty-circumcircle invariant, adjacency and area", "[t062][delaunay]") {
    // Perturbed 4x4 grid + duplicate point
    std::vector<Point2D> pts;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            pts.push_back(Point2D{
                static_cast<double>(c) * 10.0 + 0.37 * std::sin(static_cast<double>(r * 5 + c)),
                static_cast<double>(r) * 10.0 + 0.41 * std::cos(static_cast<double>(r * 3 + c * 2)),
            });
        }
    }
    pts.push_back(pts[0]);  // duplicate should merge keeping index 0

    auto res = delaunay(pts);
    REQUIRE(res.has_value());
    const Mesh2D& mesh = *res;
    REQUIRE(mesh.vertex_count() == 16);
    REQUIRE(mesh.source_index[0] == 0);
    REQUIRE(mesh.triangle_count() > 0);
    REQUIRE(mesh.area() > 0.0);

    // Verify CCW winding, symmetric adjacency, and strict empty-circumcircle invariant
    for (std::size_t ti = 0; ti < mesh.triangles.size(); ++ti) {
        const Triangle& t = mesh.triangles[ti];
        const Point2D& a = mesh.points[t.a];
        const Point2D& b = mesh.points[t.b];
        const Point2D& c = mesh.points[t.c];
        const double cross = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        REQUIRE(cross > 0.0);

        // Circumcenter equidistant from all 3 vertices
        REQUIRE(std::hypot(t.circumcenter.x - a.x, t.circumcenter.y - a.y) ==
                Approx(t.circumradius).epsilon(1e-9));
        REQUIRE(std::hypot(t.circumcenter.x - b.x, t.circumcenter.y - b.y) ==
                Approx(t.circumradius).epsilon(1e-9));
        REQUIRE(std::hypot(t.circumcenter.x - c.x, t.circumcenter.y - c.y) ==
                Approx(t.circumradius).epsilon(1e-9));

        // Empty circumcircle: no other vertex strictly inside
        for (std::size_t pi = 0; pi < mesh.points.size(); ++pi) {
            if (pi == t.a || pi == t.b || pi == t.c) continue;
            const double d = std::hypot(mesh.points[pi].x - t.circumcenter.x,
                                        mesh.points[pi].y - t.circumcenter.y);
            REQUIRE(d >= t.circumradius - 1e-9);
        }

        // Symmetric adjacency
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t nb = t.adjacent[static_cast<std::size_t>(e)];
            if (nb != kNoTriangle) {
                REQUIRE(nb < mesh.triangles.size());
                const Triangle& nt = mesh.triangles[nb];
                const bool back_link =
                    (nt.adjacent[0] == ti) || (nt.adjacent[1] == ti) || (nt.adjacent[2] == ti);
                REQUIRE(back_link);
            }
        }
    }

    // triangulation_polygons matches triangle count
    auto polys = triangulation_polygons(mesh);
    REQUIRE(polys.size() == mesh.triangle_count());
    REQUIRE(polys[0].id == "Polygon");
    REQUIRE(polys[0].vertices.size() == 3);

    // Collinear points -> valid empty mesh
    const std::vector<Point2D> col = {{0, 0}, {1, 1}, {2, 2}, {3, 3}};
    auto rcol = delaunay(col);
    REQUIRE(rcol.has_value());
    REQUIRE(rcol->empty());

    // < 3 distinct points or NaN -> InvalidArgument
    const std::vector<Point2D> two = {{0, 0}, {1, 0}, {0, 0}};
    REQUIRE_FALSE(delaunay(two).has_value());
    const std::vector<Point2D> bad = {{0, 0}, {1, 0}, {std::numeric_limits<double>::quiet_NaN(), 1}};
    REQUIRE_FALSE(delaunay(bad).has_value());
}

TEST_CASE("T-062 Voronoi / Thiessen polygons partition clip rectangle & copy attributes",
          "[t062][voronoi]") {
    // 5 sites: 4 corners + center (center cell is bounded, 4 corners are unbounded)
    std::vector<PointFeature> feats(5);
    const Point2D coords[5] = {{0, 0}, {10, 0}, {10, 10}, {0, 10}, {5, 5}};
    for (int i = 0; i < 5; ++i) {
        feats[static_cast<std::size_t>(i)].id = "Site_" + std::to_string(i);
        feats[static_cast<std::size_t>(i)].position = coords[i];
        feats[static_cast<std::size_t>(i)].attributes.set(
            "WELL", AttributeValue::text_value("W" + std::to_string(i)));
    }

    VoronoiOptions opts;
    opts.bounds = BBox2D{-2.0, 12.0, -2.0, 12.0};
    auto res = voronoi(feats, opts);
    REQUIRE(res.has_value());
    REQUIRE(res->cells.size() == 5);

    // Center site (index 4) is bounded; 4 corner sites are unbounded
    REQUIRE_FALSE(res->cells[4].unbounded);
    for (std::size_t i = 0; i < 4; ++i) {
        REQUIRE(res->cells[i].unbounded);
    }

    // Total clipped Voronoi cell area equals clip rectangle area (14 * 14 = 196)
    double total_area = 0.0;
    for (std::size_t i = 0; i < 5; ++i) {
        const auto& cell = res->cells[i];
        REQUIRE(cell.polygon.id == "Polygon");
        REQUIRE(cell.polygon.attributes.find("WELL") != nullptr);
        REQUIRE(cell.polygon.attributes.find("WELL")->text == "W" + std::to_string(i));
        REQUIRE(cell.polygon.vertices.size() >= 3);

        // Signed area must be positive (CCW)
        double sa = 0.0;
        const auto& v = cell.polygon.vertices;
        for (std::size_t k = 0; k < v.size(); ++k) {
            const auto& p = v[k];
            const auto& q = v[(k + 1) % v.size()];
            sa += p.x * q.y - q.x * p.y;
        }
        sa *= 0.5;
        REQUIRE(sa > 0.0);
        total_area += sa;
    }
    REQUIRE(total_area == Approx(196.0).epsilon(1e-9));
    // Center diamond of {(0,0),(10,0),(10,10),(0,10),(5,5)} has exact area 50.0
    double center_area = 0.0;
    {
        const auto& v = res->cells[4].polygon.vertices;
        for (std::size_t k = 0; k < v.size(); ++k) {
            center_area += v[k].x * v[(k + 1) % v.size()].y -
                           v[(k + 1) % v.size()].x * v[k].y;
        }
        center_area *= 0.5;
    }
    REQUIRE(center_area == Approx(50.0).epsilon(1e-9));
}

TEST_CASE("T-062 Alpha Shape captures concave annulus with interior hole", "[t062][alpha]") {
    // Annulus of points: outer ring R=10 (32 pts) and inner ring R=6 (32 pts), no points inside R<6.
    // Triangles between inner & outer rings have circumradius ~ 2.4; interior hole triangles spanning
    // the R=6 cavity have circumradius == 6.0. So alpha = 3.5 yields 1 outer boundary + 1 hole!
    std::vector<Point2D> pts;
    constexpr int N = 32;
    for (int i = 0; i < N; ++i) {
        const double ang = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(N);
        pts.push_back(Point2D{10.0 * std::cos(ang), 10.0 * std::sin(ang)});
        pts.push_back(Point2D{6.0 * std::cos(ang), 6.0 * std::sin(ang)});
    }

    auto res = alpha_shape(pts, 3.5);
    REQUIRE(res.has_value());
    REQUIRE(res->regions.size() == 1);
    REQUIRE(res->hole_count() == 1);
    REQUIRE(res->boundary_count() == 2);
    REQUIRE(res->regions[0].has_holes());
    // Annulus area ~= pi*(10^2 - 6^2) * polygon_factor (~201 * 0.993 ~= 199.7)
    REQUIRE(res->area() > 185.0);
    REQUIRE(res->area() < 205.0);

    // Very large alpha fills the hole -> convex hull (1 outer, 0 holes)
    auto convex = alpha_shape(pts, 100.0);
    REQUIRE(convex.has_value());
    REQUIRE(convex->regions.size() == 1);
    REQUIRE(convex->hole_count() == 0);
    REQUIRE(convex->area() > 300.0);

    // Very small alpha -> empty result (valid, not error)
    auto tiny = alpha_shape(pts, 0.1);
    REQUIRE(tiny.has_value());
    REQUIRE(tiny->empty());

    // Invalid alpha <= 0 -> InvalidArgument
    REQUIRE_FALSE(alpha_shape(pts, 0.0).has_value());
    REQUIRE_FALSE(alpha_shape(pts, -2.0).has_value());
}

TEST_CASE("F-31 CGAL Constrained Delaunay Triangulation preserves fault/breakline edges",
          "[t062][f31][cdt]") {
    // Elongated rectangle [0,10] x [0,1]: unconstrained Delaunay connects the short
    // middle diagonal (5,0)-(5,1), NEVER the long diagonal (0,0)-(10,1)!
    // Adding a fault constraint edge (0,0)-(10,1) MUST force (0,0)-(10,1) into the mesh!
    const std::vector<Point2D> pts = {
        {0.0, 0.0},   // 0
        {5.0, 0.0},   // 1
        {10.0, 0.0},  // 2
        {10.0, 1.0},  // 3
        {5.0, 1.0},   // 4
        {0.0, 1.0},   // 5
    };

    auto has_edge = [](const Mesh2D& m, std::uint32_t u, std::uint32_t v) {
        for (const Triangle& t : m.triangles) {
            const std::uint32_t e[3][2] = {{t.a, t.b}, {t.b, t.c}, {t.c, t.a}};
            for (const auto& pair : e) {
                if ((pair[0] == u && pair[1] == v) || (pair[0] == v && pair[1] == u)) return true;
            }
        }
        return false;
    };

    auto unc = delaunay(pts);
    REQUIRE(unc.has_value());
    REQUIRE_FALSE(has_edge(*unc, 0, 3));  // unconstrained prefers short vertical (1,4)

    const std::vector<ConstraintEdge> faults = {{0, 3}};
    auto cdt = triangulate_constrained(pts, faults);
    REQUIRE(cdt.has_value());
    REQUIRE(cdt->triangle_count() == 4);
    REQUIRE(cdt->area() == Approx(10.0).epsilon(1e-9));
    REQUIRE(has_edge(*cdt, 0, 3));        // fault edge preserved!
    REQUIRE_FALSE(has_edge(*cdt, 1, 4));  // crossing edge eliminated!

    // Polyline breakline overload
    auto fault_line = make_polyline(std::vector<Point2D>{{0.0, 0.0}, {10.0, 1.0}}).value();
    std::vector<PolylineFeature> breaklines{fault_line};
    auto cdt_pl = triangulate_constrained(pts, breaklines);
    REQUIRE(cdt_pl.has_value());
    REQUIRE(has_edge(*cdt_pl, 0, 3));

    // Out-of-range constraint index rejected
    const std::vector<ConstraintEdge> bad_edges = {{0, 99}};
    auto bad = triangulate_constrained(pts, bad_edges);
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::InvalidArgument);
}
