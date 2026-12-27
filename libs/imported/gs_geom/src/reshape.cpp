// =============================================================================
//  gs_geom/reshape.cpp — Vertex Reshape engine (Task T-058, Ch. 28 "Reshape"):
//  move / add / delete vertices with degenerate-object handling and Z
//  interpolation on 3D features.
// =============================================================================

#include "reshape.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>
#include <optional>
#include <span>
#include <type_traits>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Result;
using gs::core::Unexpected;

namespace {

template <typename T>
[[nodiscard]] Result<T> invalid(std::string message, std::string detail = {}) {
    return Result<T>(Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

// Generic closest-point helper shared by PolylineFeature (open) and
// PolygonFeature (closed ring).
template <typename Vertices>
[[nodiscard]] Result<ClosestPoint> closest_on_segments(const Vertices& vertices, bool closed,
                                                       double qx, double qy) {
    if (vertices.empty()) {
        return invalid<ClosestPoint>("object has no vertices");
    }
    if (!std::isfinite(qx) || !std::isfinite(qy)) {
        return invalid<ClosestPoint>("query point must be finite");
    }

    ClosestPoint best;
    best.distance = std::numeric_limits<double>::infinity();

    const std::size_t n = vertices.size();
    const std::size_t seg_count = closed ? (n >= 2 ? n : 0) : (n >= 2 ? n - 1 : 0);

    if (seg_count == 0) {
        // Single-vertex object: the vertex itself is the closest point.
        const Vertex& v = vertices[0];
        const double dx = qx - v.x;
        const double dy = qy - v.y;
        best.x = v.x;
        best.y = v.y;
        best.z = v.z;
        best.t = 0.0;
        best.segment = 0;
        best.distance = std::hypot(dx, dy);
        return best;
    }

    for (std::size_t s = 0; s < seg_count; ++s) {
        const Vertex& a = vertices[s];
        const Vertex& b = vertices[(s + 1) % n];
        const double dx = b.x - a.x;
        const double dy = b.y - a.y;
        const double len2 = dx * dx + dy * dy;
        double t = 0.0;
        if (len2 > 0.0) {
            t = ((qx - a.x) * dx + (qy - a.y) * dy) / len2;
            t = std::clamp(t, 0.0, 1.0);
        }
        const double px = a.x + t * dx;
        const double py = a.y + t * dy;
        const double dist = std::hypot(qx - px, qy - py);
        // Strict '<' keeps the earliest segment on ties (deterministic).
        if (dist < best.distance) {
            best.x = px;
            best.y = py;
            best.z = a.z + t * (b.z - a.z);
            best.t = t;
            best.segment = s;
            best.distance = dist;
        }
    }
    return best;
}

template <typename FeatureT>
[[nodiscard]] Result<ReshapeOutcome> apply_moves(FeatureT& feature,
                                                 std::span<const VertexMove> moves) {
    const std::size_t n = feature.vertices.size();
    for (const VertexMove& m : moves) {
        if (m.index >= n) {
            return invalid<ReshapeOutcome>("vertex index out of range",
                                           "index " + std::to_string(m.index));
        }
        if (!std::isfinite(m.x) || !std::isfinite(m.y)) {
            return invalid<ReshapeOutcome>("vertex coordinates must be finite",
                                           "index " + std::to_string(m.index));
        }
        if (feature.has_z && m.z.has_value() && !std::isfinite(*m.z)) {
            return invalid<ReshapeOutcome>("vertex Z must be finite",
                                           "index " + std::to_string(m.index));
        }
    }

    const std::vector<Vertex> original = feature.vertices;
    std::vector<bool> touched(n, false);
    for (const VertexMove& m : moves) {
        Vertex& v = feature.vertices[m.index];
        v.x = m.x;
        v.y = m.y;
        if (feature.has_z) {
            if (m.z.has_value()) {
                v.z = *m.z;
            }
        } else {
            v.z = 0.0;
        }
        touched[m.index] = true;
    }

    std::size_t changed = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!touched[i]) continue;
        const Vertex& a = original[i];
        const Vertex& b = feature.vertices[i];
        const bool differs = a.x != b.x || a.y != b.y || (feature.has_z && a.z != b.z);
        if (differs) ++changed;
    }

    ReshapeOutcome outcome;
    outcome.vertex_count = feature.vertices.size();
    outcome.removed = feature.vertices.empty();
    outcome.changed = changed;
    return outcome;
}

template <typename FeatureT>
[[nodiscard]] Result<ReshapeOutcome> apply_insert(FeatureT& feature, std::size_t index,
                                                  const Vertex& vertex) {
    if (index > feature.vertices.size()) {
        return invalid<ReshapeOutcome>("insert index out of range",
                                       "index " + std::to_string(index));
    }
    if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y)) {
        return invalid<ReshapeOutcome>("vertex coordinates must be finite");
    }
    if (feature.has_z && !std::isfinite(vertex.z)) {
        return invalid<ReshapeOutcome>("vertex Z must be finite");
    }

    Vertex v = vertex;
    if (!feature.has_z) v.z = 0.0;

    feature.vertices.insert(feature.vertices.begin() + static_cast<std::ptrdiff_t>(index), v);

    ReshapeOutcome outcome;
    outcome.vertex_count = feature.vertices.size();
    outcome.removed = false;
    outcome.changed = 1;
    return outcome;
}

template <typename FeatureT>
[[nodiscard]] Result<ReshapeOutcome> apply_remove(FeatureT& feature,
                                                  std::span<const std::size_t> indices) {
    const std::size_t n = feature.vertices.size();
    std::vector<bool> drop(n, false);
    for (std::size_t idx : indices) {
        if (idx >= n) {
            return invalid<ReshapeOutcome>("vertex index out of range",
                                           "index " + std::to_string(idx));
        }
        drop[idx] = true;
    }

    std::size_t before = feature.vertices.size();
    std::vector<Vertex> kept;
    kept.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!drop[i]) kept.push_back(feature.vertices[i]);
    }
    feature.vertices = std::move(kept);

    // Ch. 28: spline polylines are deleted when fewer than two knot vertices remain.
    if constexpr (std::is_same_v<FeatureT, PolylineFeature>) {
        if (feature.is_spline && feature.vertices.size() < 2) {
            feature.vertices.clear();
        }
    }

    ReshapeOutcome outcome;
    outcome.vertex_count = feature.vertices.size();
    // Ch. 28: removing all vertices deletes the object.
    outcome.removed = feature.vertices.empty();
    outcome.changed = before - feature.vertices.size();
    return outcome;
}

template <typename FeatureT>
[[nodiscard]] Result<ReshapeOutcome> apply_insert_at_closest(FeatureT& feature, bool closed,
                                                             double x, double y,
                                                             std::size_t* inserted_index) {
    auto closest = closest_on_segments(feature.vertices, closed, x, y);
    if (!closest) {
        return invalid<ReshapeOutcome>(closest.error().message, closest.error().detail);
    }
    // Insert AFTER the hit segment's start vertex (index segment + 1). For a
    // closed ring the closing segment (last -> first) inserts at the end.
    const std::size_t insert_at = closest->segment + 1;
    const Vertex v{closest->x, closest->y, feature.has_z ? closest->z : 0.0};
    auto outcome = apply_insert(feature, insert_at, v);
    if (!outcome) return outcome;
    if (inserted_index != nullptr) *inserted_index = insert_at;
    return outcome;
}

}  // namespace

// =============================================================================
//  Move
// =============================================================================

Result<ReshapeOutcome> move_vertex(PolylineFeature& polyline, std::size_t index, double x,
                                   double y, std::optional<double> z) {
    const VertexMove move{index, x, y, z};
    const VertexMove moves[1] = {move};
    return apply_moves(polyline, moves);
}

Result<ReshapeOutcome> move_vertex(PolygonFeature& polygon, std::size_t index, double x,
                                   double y, std::optional<double> z) {
    const VertexMove move{index, x, y, z};
    const VertexMove moves[1] = {move};
    return apply_moves(polygon, moves);
}

Result<ReshapeOutcome> move_vertices(PolylineFeature& polyline,
                                     std::span<const VertexMove> moves) {
    return apply_moves(polyline, moves);
}

Result<ReshapeOutcome> move_vertices(PolygonFeature& polygon,
                                     std::span<const VertexMove> moves) {
    return apply_moves(polygon, moves);
}

// =============================================================================
//  Insert
// =============================================================================

Result<ReshapeOutcome> insert_vertex(PolylineFeature& polyline, std::size_t index,
                                     const Vertex& vertex) {
    return apply_insert(polyline, index, vertex);
}

Result<ReshapeOutcome> insert_vertex(PolygonFeature& polygon, std::size_t index,
                                     const Vertex& vertex) {
    return apply_insert(polygon, index, vertex);
}

Result<ReshapeOutcome> insert_vertex_at_closest(PolylineFeature& polyline, double x, double y,
                                                std::size_t* inserted_index) {
    return apply_insert_at_closest(polyline, /*closed=*/false, x, y, inserted_index);
}

Result<ReshapeOutcome> insert_vertex_at_closest(PolygonFeature& polygon, double x, double y,
                                                std::size_t* inserted_index) {
    return apply_insert_at_closest(polygon, /*closed=*/true, x, y, inserted_index);
}

// =============================================================================
//  Remove
// =============================================================================

Result<ReshapeOutcome> remove_vertices(PolylineFeature& polyline,
                                       std::span<const std::size_t> indices) {
    return apply_remove(polyline, indices);
}

Result<ReshapeOutcome> remove_vertices(PolygonFeature& polygon,
                                       std::span<const std::size_t> indices) {
    return apply_remove(polygon, indices);
}

// =============================================================================
//  Closest point
// =============================================================================

Result<ClosestPoint> closest_point(const PolylineFeature& polyline, double x, double y) {
    return closest_on_segments(polyline.vertices, /*closed=*/false, x, y);
}

Result<ClosestPoint> closest_point(const PolygonFeature& polygon, double x, double y) {
    return closest_on_segments(polygon.vertices, /*closed=*/true, x, y);
}

}  // namespace gs::geom
