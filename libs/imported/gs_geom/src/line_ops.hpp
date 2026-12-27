#pragma once
// =============================================================================
//  gs_geom/line_ops.hpp — Polyline connect / break / intersection operations
//  (Task T-060, Ch. 28 "Connect Polylines", "Break Polyline", "Break Polyline
//  at Intersections", "Intersection Points").
//
//  Four commands over polylines, 3D polylines, spline polylines and linear
//  polygon geometry (polygons / rectangles / rounded rectangles / ellipses are
//  all closed rings and therefore represented by the same `Curve`):
//
//    1. connect_polylines
//         Connects two or more polylines at their closest endpoints into one
//         polyline.
//           * 3D polylines can only be connected to 3D polylines; mixing 3D
//             and 2D polylines (2D polyline / spline polyline) is rejected
//             with ErrorCode::InvalidArgument. A 3D object flagged as spline is
//             likewise rejected.
//           * The closest endpoint pair among all chains is merged first, and
//             the merge repeats until a single chain remains (greedy closest
//             endpoint connection).
//           * Endpoints whose 2D distance is <= ConnectOptions::merge_tolerance
//             are merged into ONE join vertex at the midpoint of the two
//             endpoints. For 3D polylines the join Z is linearly interpolated
//             between the two endpoint Z values (t = 0.5, i.e. the mean) —
//             "The Z value for the connection point is interpolated based on
//             the merged vertices from the original 3D polylines".
//           * Farther endpoints are NOT merged: both endpoints keep their own
//             Z and a straight connector segment joins them — "The Z values
//             for the ends of new 3D polyline remain the same as the original
//             3D polylines".
//           * The result is always a plain polyline (is_spline = false).
//           * Properties, including the object name and the attribute table,
//             are taken from the FIRST input polyline (bottom of the Contents
//             window). A default name ("Polyline", "3D Polyline",
//             "Spline Polyline") becomes "Polyline" — or "3D Polyline" for a
//             3D result; a custom (user-assigned) name is retained.
//
//    2. break_polyline / break_polyline_at_vertex
//         Breaks a single polyline, 3D polyline or spline polyline into
//         polylines at a point (closest point on the polyline to a click
//         location) or at an existing vertex.
//           * The break point becomes an end vertex of both neighbouring
//             pieces. When it falls inside a segment a vertex is inserted at
//             that exact position; for 3D polylines its Z is linearly
//             interpolated from the two vertices on either side of the break
//             ("The Z value for the new end nodes will be interpolated from
//             the nodes on either side of the break point").
//           * Breaking at the very first or very last vertex does not split:
//             a single unchanged copy of the source polyline is returned.
//           * Every piece keeps the source attributes; a default name becomes
//             "Polyline" ("3D Polyline" when the source is 3D), a custom name
//             is retained for every piece. A broken spline polyline yields
//             regular polylines (is_spline = false). 3D polylines stay 3D.
//
//    3. compute_intersections / intersection_points
//         Exact 2D segment-segment intersections between two or more objects
//         (open polylines / closed polygon rings). Intersections are computed
//         in extended precision (long double) and are accurate far below the
//         required 1e-9 (typically ~1e-15 relative to the coordinate scale).
//           * A non-parallel crossing yields one point.
//           * Collinear overlapping segments yield the one or two endpoints of
//             the overlap region.
//           * Touching endpoints / shared vertices yield a single point that is
//             deduplicated across all segment pairs, so concurrent curves,
//             shared vertices and crossings at existing object vertices produce
//             exactly one intersection point (dedupe tolerance 1e-12 relative
//             to the coordinate scale, by 2D position).
//           * Z: each 3D curve interpolates Z linearly at the crossing
//             parameter; when both curves are 3D the two interpolated Z values
//             are averaged; a crossing of 2D curves has has_z == false / z = 0.
//           * Points are reported in deterministic order: curve pair (i < j),
//             then segment order; the first occurrence of a duplicated point wins.
//           * Self-intersections within one object are not computed.
//           * intersection_points() turns the crossings into PointFeature
//             objects (3D crossings => 3D point with linked numeric ZLEVEL),
//             leaving the input objects unmodified.
//
//    4. break_at_intersections / break_polyline_at_intersections
//         Breaks one or more target polylines at every intersection with a set
//         of crossing objects (polylines, spline polylines, polygons,
//         rectangles, rounded rectangles, ellipses). The crossing objects are
//         not modified.
//           * Same naming, attribute, spline and Z rules as break_polyline:
//             each piece is a plain polyline, inserted break vertices carry
//             linearly interpolated Z on 3D targets, 2D targets stay 2D.
//           * Break points at the target's own first/last vertex do not
//             create empty pieces; an intersection at an interior vertex splits
//             there without duplicating the vertex.
//           * A target without any interior intersection yields one unchanged
//             copy of itself.
//
//  All functions validate their input and return ErrorCode::InvalidArgument for
//  empty / degenerate polylines (fewer than 2 vertices), non-finite
//  coordinates, out-of-range indices and invalid options. Inputs are never
//  modified.
// =============================================================================

#include "primitives.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace gs::geom {

// --- Connect options ---------------------------------------------------------
struct ConnectOptions {
    // Absolute 2D distance at or below which the two matched endpoints of the
    // polylines being joined are merged into a single join vertex. Endpoints
    // farther apart stay separate and a straight connector segment joins them.
    double merge_tolerance{1e-12};
};

// --- Curve: an open polyline or a closed polygon ring -------------------------
// Common geometry view used by the intersection / break-at-intersections
// operations. Vertices are 2D with an optional Z column (has_z).
struct Curve {
    std::vector<Vertex> vertices{};
    bool closed{false};  // true => the closing edge last -> first is part of the curve
    bool has_z{false};   // true => vertex.z is meaningful

    [[nodiscard]] static Curve from_polyline(const PolylineFeature& polyline) {
        return Curve{polyline.vertices, false, polyline.has_z};
    }
    [[nodiscard]] static Curve from_polygon(const PolygonFeature& polygon) {
        return Curve{polygon.vertices, true, polygon.has_z};
    }

    // Number of segments: n - 1 for an open curve, n for a closed ring
    // (0 when fewer than 2 vertices are present).
    [[nodiscard]] std::size_t segment_count() const noexcept {
        if (vertices.size() < 2) return 0;
        return closed ? vertices.size() : vertices.size() - 1;
    }
};

// --- 1. Connect Polylines ----------------------------------------------------

// Connects two or more polylines at their closest endpoints into one polyline.
// See the file header for the exact endpoint-merge, Z, name and attribute rules.
// Errors (InvalidArgument): fewer than 2 polylines, a polyline with fewer than
// 2 vertices or non-finite coordinates, 3D/2D mixing, a 3D spline polyline,
// invalid merge_tolerance. The inputs are not modified.
[[nodiscard]] gs::core::Result<PolylineFeature> connect_polylines(
    std::span<const PolylineFeature> polylines, ConnectOptions options = {});

// --- 2. Break Polyline -------------------------------------------------------

// Breaks `polyline` at the point on the polyline closest to (x, y). The piece
// boundary lies exactly on the polyline; 3D Z is linearly interpolated at an
// inserted vertex. Returns the resulting pieces in source order (a single
// unchanged copy when the closest point is the first or last vertex).
// Errors (InvalidArgument): < 2 vertices, non-finite vertex or query point.
[[nodiscard]] gs::core::Result<std::vector<PolylineFeature>> break_polyline(
    const PolylineFeature& polyline, double x, double y);

// Convenience overload of break_polyline for a 2D query position.
[[nodiscard]] gs::core::Result<std::vector<PolylineFeature>> break_polyline(
    const PolylineFeature& polyline, gs::core::Point2D point);

// Breaks `polyline` at the existing vertex `vertex_index`. A vertex at either
// end yields a single unchanged copy. Errors (InvalidArgument): < 2 vertices,
// non-finite vertex, index out of range.
[[nodiscard]] gs::core::Result<std::vector<PolylineFeature>> break_polyline_at_vertex(
    const PolylineFeature& polyline, std::size_t vertex_index);

// --- 3. Intersection Points --------------------------------------------------

// One intersection between two different curves of the input list.
struct IntersectionPoint {
    double x{0.0};
    double y{0.0};
    double z{0.0};            // 0.0 when has_z == false
    bool has_z{false};        // true when at least one of the two curves is 3D
    std::size_t object_a{0};  // index of the first curve in the input span
    std::size_t object_b{0};  // index of the second curve (> object_a)
    std::size_t segment_a{0}; // segment index within curve A (closing edge included)
    std::size_t segment_b{0}; // segment index within curve B (closing edge included)
    double t_a{0.0};          // 0..1 parameter along segment A
    double t_b{0.0};          // 0..1 parameter along segment B
};

// All pairwise intersections between the given curves, deduplicated by 2D
// position. Fewer than two curves yields an empty list.
// Errors (InvalidArgument): a curve with fewer than 2 vertices or non-finite
// coordinates.
[[nodiscard]] gs::core::Result<std::vector<IntersectionPoint>> compute_intersections(
    std::span<const Curve> curves);

// Creates one PointFeature per intersection ("Intersection Points" command).
// 3D crossings yield 3D points whose Z and linked numeric ZLEVEL attribute are
// the interpolated Z; crossings of 2D curves yield 2D points. The original
// objects are not modified.
[[nodiscard]] gs::core::Result<std::vector<PointFeature>> intersection_points(
    std::span<const Curve> curves);

// Convenience overloads that build the Curve views from feature types.
[[nodiscard]] gs::core::Result<std::vector<PointFeature>> intersection_points(
    std::span<const PolylineFeature> polylines);
[[nodiscard]] gs::core::Result<std::vector<PointFeature>> intersection_points(
    std::span<const PolylineFeature> polylines, std::span<const PolygonFeature> polygons);
[[nodiscard]] gs::core::Result<std::vector<PointFeature>> intersection_points(
    std::span<const PolygonFeature> polygons);

// --- 4. Break at Intersections -----------------------------------------------

// Result of breaking one or more target polylines at their intersections.
struct BrokenPolylines {
    std::vector<PolylineFeature> pieces{};
    // Input target index each piece was created from (same length as pieces).
    std::vector<std::size_t> source{};
};

// Breaks every target polyline at every intersection with the crossing
// polylines and crossing polygons (closed rings, closing edge included). The
// crossing objects are not modified; targets with no interior intersection
// yield one unchanged copy.
// Errors (InvalidArgument): a target or crossing object with fewer than 2
// vertices or non-finite coordinates.
[[nodiscard]] gs::core::Result<BrokenPolylines> break_at_intersections(
    std::span<const PolylineFeature> targets,
    std::span<const PolylineFeature> crossing_polylines,
    std::span<const PolygonFeature> crossing_polygons = {});

// Single-target convenience wrapper: returns the pieces of `target`.
[[nodiscard]] gs::core::Result<std::vector<PolylineFeature>> break_polyline_at_intersections(
    const PolylineFeature& target, std::span<const PolylineFeature> crossing_polylines,
    std::span<const PolygonFeature> crossing_polygons = {});

}  // namespace gs::geom
