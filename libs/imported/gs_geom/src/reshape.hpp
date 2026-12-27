#pragma once
// =============================================================================
//  gs_geom/reshape.hpp — Vertex Reshape engine (Task T-058, Ch. 28 "Reshape").
//
//  Interactive reshape operations on Polylines, 3D Polylines, Spline Polylines,
//  Polygons and 3D Polygons:
//
//    * move_vertex / move_vertices   drag one or several vertices
//    * insert_vertex                 insert a vertex at an explicit position
//    * insert_vertex_at_closest      CTRL+click: add a node at the closest
//                                    point on the existing object
//    * remove_vertices               DELETE: remove the selected vertices
//    * closest_point                 hit-test helper (segment, parameter, Z)
//
//  ---------------------------------------------------------------------------
//  Degenerate vertex handling (Ch. 28 "Remove Vertices"):
//    * Removing vertices may create degenerate objects:
//        - polylines: 1-point polyline allowed (polyline may be empty after
//          removing all vertices => object is deleted);
//        - polygons: 1- or 2-point polygons allowed (removing all vertices
//          deletes the object);
//        - spline polylines: deleted when fewer than two knot vertices remain.
//      `ReshapeOutcome::removed` is true when the object was deleted (vertex
//      list emptied) and the caller must drop it from the document.
//    * Removing every vertex of a spline polyline or a polygon leaves it empty
//      as well (removed == true).
//    * Index sets passed to remove_vertices / move_vertices may be in any
//      order; duplicates are ignored, out-of-range indices are rejected with
//      ErrorCode::InvalidArgument and the feature is left unchanged.
//
//  Z handling:
//    * Polyline/Polygon 2D features ignore Z completely.
//    * 3D features: moving a vertex without an explicit z keeps the existing
//      vertex Z; inserting a vertex interpolates Z linearly along the segment
//      being split (3D reshape "Z coordinates must be changed manually").
//
//  All edits are atomic: on error the feature is unchanged.
// =============================================================================

#include "primitives.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace gs::geom {

// Result of one or more in-place reshape edits.
struct ReshapeOutcome {
    std::size_t vertex_count{0};  // vertices remaining after the edit
    bool removed{false};          // true => the object has no vertices and is deleted
    std::size_t changed{0};       // number of vertices actually added/moved/removed
};

// A single vertex move request. When `z` is engaged on a 3D feature the vertex
// Z is replaced; on a 2D feature `z` is ignored.
struct VertexMove {
    std::size_t index{0};
    double x{0.0};
    double y{0.0};
    std::optional<double> z{};
};

// Closest point on a polyline (open) or polygon (closed ring).
struct ClosestPoint {
    double x{0.0};
    double y{0.0};
    double z{0.0};
    double t{0.0};            // 0..1 parameter along the hit segment
    std::size_t segment{0};   // segment index; for polygons the last segment
                              // closes last -> first
    double distance{0.0};     // 2D distance from the query point
};

// --- Move --------------------------------------------------------------------

// Move one vertex. Out-of-range index / non-finite coordinates =>
// InvalidArgument, feature unchanged.
[[nodiscard]] gs::core::Result<ReshapeOutcome> move_vertex(
    PolylineFeature& polyline, std::size_t index, double x, double y,
    std::optional<double> z = std::nullopt);
[[nodiscard]] gs::core::Result<ReshapeOutcome> move_vertex(
    PolygonFeature& polygon, std::size_t index, double x, double y,
    std::optional<double> z = std::nullopt);

// Move several vertices atomically. Duplicate indices are moved once (last
// request wins). Any invalid index / coordinate rejects the whole batch.
[[nodiscard]] gs::core::Result<ReshapeOutcome> move_vertices(
    PolylineFeature& polyline, std::span<const VertexMove> moves);
[[nodiscard]] gs::core::Result<ReshapeOutcome> move_vertices(
    PolygonFeature& polygon, std::span<const VertexMove> moves);

// --- Insert ------------------------------------------------------------------

// Insert vertex `vertex` at position `index` (index == vertex_count appends).
// For 3D features the Z is taken from `vertex.z`. Inserting into an empty
// polyline/polygon yields a 1-vertex object (allowed by reshape, degenerate).
[[nodiscard]] gs::core::Result<ReshapeOutcome> insert_vertex(
    PolylineFeature& polyline, std::size_t index, const Vertex& vertex);
[[nodiscard]] gs::core::Result<ReshapeOutcome> insert_vertex(
    PolygonFeature& polygon, std::size_t index, const Vertex& vertex);

// CTRL+click: insert a node at the closest point on the object to (x, y).
// The new vertex lies exactly on the segment (Z interpolated on 3D features).
// The inserted index is written to *inserted_index when provided.
// Empty object or non-finite query => InvalidArgument.
[[nodiscard]] gs::core::Result<ReshapeOutcome> insert_vertex_at_closest(
    PolylineFeature& polyline, double x, double y,
    std::size_t* inserted_index = nullptr);
[[nodiscard]] gs::core::Result<ReshapeOutcome> insert_vertex_at_closest(
    PolygonFeature& polygon, double x, double y,
    std::size_t* inserted_index = nullptr);

// --- Remove ------------------------------------------------------------------

// Remove the vertices at `indices`. Result may be degenerate (1-point
// polyline, 1- or 2-point polygon); an empty result sets removed == true.
[[nodiscard]] gs::core::Result<ReshapeOutcome> remove_vertices(
    PolylineFeature& polyline, std::span<const std::size_t> indices);
[[nodiscard]] gs::core::Result<ReshapeOutcome> remove_vertices(
    PolygonFeature& polygon, std::span<const std::size_t> indices);

// --- Closest point queries ---------------------------------------------------

// Closest point on the open polyline to (x, y). Empty polyline / non-finite
// query => InvalidArgument.
[[nodiscard]] gs::core::Result<ClosestPoint> closest_point(
    const PolylineFeature& polyline, double x, double y);

// Closest point on the closed polygon ring to (x, y). Includes the closing
// segment (last -> first). Empty polygon / non-finite query => InvalidArgument.
[[nodiscard]] gs::core::Result<ClosestPoint> closest_point(
    const PolygonFeature& polygon, double x, double y);

}  // namespace gs::geom
