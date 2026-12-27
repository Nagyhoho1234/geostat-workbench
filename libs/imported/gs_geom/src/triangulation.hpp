#pragma once
// =============================================================================
//  gs_geom/triangulation.hpp — CGAL-backed Delaunay Triangulation, Voronoi /
//  Thiessen Polygons and Alpha Shapes (Task T-062, Ch. 4 / Ch. 28).
//
//  Matches the feature commands described in Ch. 28:
//
//    * Triangulation      — Delaunay triangulation of a set of points (the
//                           circumcircle of every triangle contains no input
//                           point in its interior: the empty-circumcircle
//                           invariant). Ch. 28: "The triangles can be polylines
//                           or polygons. None of the triangles are intersected
//                           by other triangles."
//    * Thiessen Polygons  — Voronoi diagram: "a region is drawn around each
//                           point so that for each point every position in the
//                           region around that point is closer to that point
//                           than to any of the other points." When polygons
//                           are produced, any input point attributes are
//                           assigned to the resultant Thiessen polygons.
//    * Alpha Shape        — polygon boundary around a set of three or more
//                           points; a subset of the Delaunay triangulation.
//                           The alpha value is the radius (in layer units) of
//                           the circles rolled over the triangulation: a
//                           triangle belongs to the shape when its circumcircle
//                           radius <= alpha. Larger alpha values give a more
//                           convex boundary, smaller values give a tighter,
//                           concave boundary that can break into several
//                           components and can leave holes where there is no
//                           data ("Holes will be created within the alpha shape
//                           where there is no data").
//
//  ---------------------------------------------------------------------------
//  Common input rules (all entry points):
//    * Non-finite coordinates are rejected with ErrorCode::InvalidArgument.
//    * Duplicated coordinates are merged; the FIRST occurrence wins (its list
//      index is reported, and for Voronoi its attributes are transferred).
//    * At least 3 distinct points are required (InvalidArgument otherwise).
//
//  Delaunay rules:
//    * Collinear input has no 2D triangulation: it returns a valid Mesh2D with
//      zero triangles (not an error).
//    * Triangle vertices a, b, c are in counterclockwise order and index into
//      Mesh2D::points. Mesh2D::source_index[i] is the index of the input point
//      that produced Mesh2D::points[i].
//    * Triangle::adjacent[e] is the index of the triangle sharing edge e:
//      e = 0 -> edge (a,b), e = 1 -> edge (b,c), e = 2 -> edge (c,a);
//      kNoTriangle marks a convex-hull boundary edge. Adjacency is symmetric.
//    * Triangle::circumcenter / circumradius describe the triangle's
//      circumcircle.
//
//  Voronoi / Thiessen rules:
//    * Each cell is the intersection of the half-planes closer to its own
//      site than to any Delaunay neighbour, clipped to a bounding rectangle
//      (VoronoiOptions::bounds, or the site bounding box expanded by
//      margin_fraction * max(width, height)).
//    * VoronoiCell::polygon is CCW, implicitly closed, id "Polygon"; with
//      PointFeature input its attribute table is copied from the generating
//      point feature. A site completely outside explicit bounds yields an
//      empty polygon (no vertices).
//    * VoronoiCell::unbounded is true when the true (unclipped) Voronoi cell
//      is unbounded, i.e. the site lies on the convex hull of the sites.
//    * VoronoiCell::point_index / neighbor_sites are indices into the caller's
//      input list (first occurrence for duplicates).
//
//  Alpha Shape rules:
//    * alpha must be finite and > 0 (InvalidArgument otherwise).
//    * Regularized 2D alpha shape: a triangle is part of the shape iff its
//      circumradius <= alpha. Its boundary edges are chained into closed rings.
//    * AlphaShapeRegion::outer is CCW; every hole ring is CW. Holes are
//      assigned to the smallest-area outer ring that contains them.
//    * AlphaShape::boundary_count() is the number of "Boundaries created"
//      shown by the Alpha Shape preview: outer boundaries + holes.
//    * Alpha too small (no triangle qualifies) or collinear input yields a
//      valid empty result (zero regions), not an error.
// =============================================================================

#include "primitives.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace gs::geom {

// Adjacency sentinel: the edge lies on the convex hull (no neighbouring triangle).
inline constexpr std::uint32_t kNoTriangle = (std::numeric_limits<std::uint32_t>::max)();

// Sentinel source_index for Steiner vertices introduced by crossing constraints.
inline constexpr std::size_t kInvalidSourceIndex = (std::numeric_limits<std::size_t>::max)();

// Undirected constraint edge referencing 0-based indices into the input points span.
struct ConstraintEdge {
    std::size_t a{0};
    std::size_t b{0};
};

// --- Delaunay triangulation --------------------------------------------------
struct Triangle {
    std::uint32_t a{0};  // CCW vertex indices into Mesh2D::points
    std::uint32_t b{0};
    std::uint32_t c{0};
    // adjacent[0] across (a,b), adjacent[1] across (b,c), adjacent[2] across (c,a)
    std::array<std::uint32_t, 3> adjacent{kNoTriangle, kNoTriangle, kNoTriangle};
    gs::core::Point2D circumcenter{};
    double circumradius{0.0};
};

struct Mesh2D {
    std::vector<gs::core::Point2D> points{};  // unique input points
    std::vector<std::size_t> source_index{};  // points[i] == input[source_index[i]]
    std::vector<Triangle> triangles{};

    [[nodiscard]] std::size_t vertex_count() const noexcept { return points.size(); }
    [[nodiscard]] std::size_t triangle_count() const noexcept { return triangles.size(); }
    [[nodiscard]] std::size_t edge_count() const noexcept;  // unique undirected edges
    [[nodiscard]] bool empty() const noexcept { return triangles.empty(); }
    // Sum of the (positive) triangle areas; equals the convex-hull area when
    // at least one triangle exists.
    [[nodiscard]] double area() const noexcept;
};

// Unsigned area of one triangle of `mesh` (0 for an invalid index).
[[nodiscard]] double triangle_area(const Mesh2D& mesh, const Triangle& triangle) noexcept;

// Delaunay triangulation of `points` (CGAL Delaunay_triangulation_2 with the
// exact-predicates / exact-constructions-filtered kernel).
[[nodiscard]] gs::core::Result<Mesh2D> delaunay(std::span<const gs::core::Point2D> points);

// Constrained Delaunay triangulation (CGAL Constrained_Delaunay_triangulation_2)
// preserving fault/breakline constraint edges specified as index pairs into `points`.
[[nodiscard]] gs::core::Result<Mesh2D> triangulate_constrained(
    std::span<const gs::core::Point2D> points,
    std::span<const ConstraintEdge> constraints);

// Constrained Delaunay triangulation with fault/breakline polylines whose
// vertices and segments are inserted as constraint edges alongside `points`.
[[nodiscard]] gs::core::Result<Mesh2D> triangulate_constrained(
    std::span<const gs::core::Point2D> points,
    std::span<const PolylineFeature> breaklines);

// One CCW PolygonFeature (id "Polygon", no attributes) per triangle, in
// Mesh2D::triangles order.
[[nodiscard]] std::vector<PolygonFeature> triangulation_polygons(const Mesh2D& mesh);

// --- Voronoi / Thiessen polygons ---------------------------------------------
struct VoronoiOptions {
    // Explicit clip rectangle. Must be finite with xmax > xmin, ymax > ymin.
    // When absent, the site bounding box expanded by margin_fraction is used.
    std::optional<gs::core::BBox2D> bounds{};
    // Fraction of max(width, height) of the site bounding box added on every
    // side of the default clip rectangle. Must be finite and >= 0.
    double margin_fraction{0.25};
};

struct VoronoiCell {
    std::size_t point_index{0};                 // index into the input point list
    PolygonFeature polygon{};                   // clipped cell, CCW; attrs from point
    bool unbounded{false};                      // true => unclipped cell is unbounded
    std::vector<std::size_t> neighbor_sites{};  // input indices of Delaunay neighbours
};

struct VoronoiDiagram {
    std::vector<gs::core::Point2D> sites{};  // unique sites; cells[k] belongs to sites[k]
    std::vector<VoronoiCell> cells{};        // one cell per unique site
    gs::core::BBox2D bounds{};               // clip rectangle actually used
};

// Thiessen polygons from point features. Each cell polygon inherits the
// attribute table of its generating point feature.
[[nodiscard]] gs::core::Result<VoronoiDiagram> voronoi(
    std::span<const PointFeature> points, VoronoiOptions options = {});

// Thiessen polygons from bare coordinates (no attributes are transferred).
[[nodiscard]] gs::core::Result<VoronoiDiagram> voronoi(
    std::span<const gs::core::Point2D> points, VoronoiOptions options = {});

// --- Alpha shape -------------------------------------------------------------
struct AlphaShapeRegion {
    std::vector<gs::core::Point2D> outer{};               // CCW outer ring
    std::vector<std::vector<gs::core::Point2D>> holes{};  // CW hole rings

    [[nodiscard]] double outer_area() const noexcept;  // positive
    [[nodiscard]] double hole_area() const noexcept;   // positive sum of hole areas
    [[nodiscard]] double area() const noexcept;        // outer_area() - hole_area()
    [[nodiscard]] bool has_holes() const noexcept { return !holes.empty(); }
};

struct AlphaShape {
    double alpha{0.0};
    std::vector<gs::core::Point2D> points{};     // unique input points
    std::vector<AlphaShapeRegion> regions{};     // connected solid components

    [[nodiscard]] bool empty() const noexcept { return regions.empty(); }
    [[nodiscard]] std::size_t hole_count() const noexcept;      // total holes
    [[nodiscard]] std::size_t boundary_count() const noexcept;  // regions + holes
    [[nodiscard]] double area() const noexcept;                 // sum of region areas
};

// Regularized 2D alpha shape of `points` for circle radius `alpha` (> 0).
[[nodiscard]] gs::core::Result<AlphaShape> alpha_shape(
    std::span<const gs::core::Point2D> points, double alpha);

}  // namespace gs::geom
