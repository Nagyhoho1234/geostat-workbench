// =============================================================================
//  gs_geom/convert.cpp — Feature conversions (Task T-058, Ch. 28):
//  Polyline <-> Polygon <-> Points and 2D <-> 3D, including vertex cleanup,
//  attribute / name transfer and Z transfer rules.
// =============================================================================

#include "convert.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstddef>
#include <iterator>
#include <optional>
#include <span>
#include <system_error>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Point3D;
using gs::core::Result;

namespace {

[[nodiscard]] bool finite(double v) noexcept { return std::isfinite(v); }
[[nodiscard]] bool finite2(double x, double y) noexcept { return finite(x) && finite(y); }

template <typename T>
[[nodiscard]] Result<T> invalid(std::string message, std::string detail = {}) {
    return Result<T>(gs::core::Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

// --- Object names -------------------------------------------------------------
// Ch. 28: a default name is replaced by the target default; a user-assigned
// (custom) name is retained.
[[nodiscard]] bool is_default_polyline_name(std::string_view id) noexcept {
    return id == "Polyline" || id == "3D Polyline" || id == "Spline Polyline";
}
[[nodiscard]] bool is_default_polygon_name(std::string_view id) noexcept {
    return id == "Polygon" || id == "3D Polygon";
}
[[nodiscard]] bool is_default_point_name(std::string_view id) noexcept {
    return id == "Point" || id == "3D Point";
}

// --- Vertex cleanup -----------------------------------------------------------
[[nodiscard]] bool same_vertex(const Vertex& a, const Vertex& b, bool has_z) noexcept {
    if (a.x != b.x || a.y != b.y) return false;
    return !has_z || a.z == b.z;
}

// Collapses consecutive duplicates and drops trailing repeats of the first
// vertex (a ring/polyline that returns to its starting point).
[[nodiscard]] std::vector<Vertex> clean_vertices(const std::vector<Vertex>& in, bool has_z) {
    std::vector<Vertex> out;
    out.reserve(in.size());
    for (const Vertex& v : in) {
        if (!out.empty() && same_vertex(out.back(), v, has_z)) continue;
        out.push_back(v);
    }
    while (out.size() > 1 && same_vertex(out.front(), out.back(), has_z)) {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] bool validate_vertices(const std::vector<Vertex>& vertices, bool has_z) noexcept {
    for (const Vertex& v : vertices) {
        if (!finite2(v.x, v.y) || (has_z && !finite(v.z))) return false;
    }
    return true;
}

// --- Attribute sort key -------------------------------------------------------
// Numeric values format with the shortest round-trip representation, "C"
// locale (no thousands separators, '.' decimal).
[[nodiscard]] std::string number_to_text(double v) {
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec == std::errc{}) return std::string(buf, res.ptr);
    return std::string{};
}

struct SortKey {
    bool numeric{false};
    double number{0.0};
    std::string text{};
};

// Returns the connection order of point indices.
[[nodiscard]] Result<std::vector<std::size_t>> resolve_point_order(
    std::span<const PointFeature> points, const PointsToLineOptions& options) {
    std::vector<std::size_t> order(points.size());
    std::iota(order.begin(), order.end(), std::size_t{0});

    if (options.order == PointOrder::ListOrder) return order;

    if (options.attribute.empty()) {
        return invalid<std::vector<std::size_t>>(
            "sorted attribute order requires an attribute name");
    }

    std::vector<SortKey> keys;
    keys.reserve(points.size());
    bool any_present = false;
    bool all_numeric = true;
    for (const PointFeature& p : points) {
        SortKey key;
        if (const AttributeValue* v = p.attributes.find(options.attribute); v != nullptr) {
            any_present = true;
            if (v->is_numeric()) {
                key.numeric = true;
                key.number = v->number;
            } else {
                key.text = v->text;
                all_numeric = false;
            }
        } else {
            // A missing value is treated as an empty text value (sorting then
            // becomes alphabetical because the values are mixed).
            key.text.clear();
            all_numeric = false;
        }
        keys.push_back(std::move(key));
    }
    if (!any_present) {
        return invalid<std::vector<std::size_t>>("sort attribute not found on any point",
                                                 options.attribute);
    }

    if (all_numeric) {
        for (const SortKey& key : keys) {
            if (!finite(key.number)) {
                return invalid<std::vector<std::size_t>>(
                    "sort attribute contains a non-finite numeric value", options.attribute);
            }
        }
        std::stable_sort(order.begin(), order.end(), [&keys](std::size_t a, std::size_t b) {
            return keys[a].number < keys[b].number;
        });
    } else {
        // Mixed / text values: alphabetical comparison. Numeric values use their
        // canonical text representation.
        std::vector<std::string> texts;
        texts.reserve(keys.size());
        for (const SortKey& key : keys) {
            texts.push_back(key.numeric ? number_to_text(key.number) : key.text);
        }
        std::stable_sort(order.begin(), order.end(), [&texts](std::size_t a, std::size_t b) {
            return texts[a] < texts[b];
        });
    }
    return order;
}

[[nodiscard]] Result<void> validate_points(std::span<const PointFeature> points) {
    for (std::size_t i = 0; i < points.size(); ++i) {
        const PointFeature& p = points[i];
        if (!finite2(p.position.x, p.position.y) || (p.z && !finite(*p.z))) {
            return Result<void>(gs::core::Unexpected<gs::core::Error>{gs::core::make_error(
                ErrorCode::InvalidArgument, "point position must be finite",
                "index " + std::to_string(i))});
        }
    }
    return gs::core::ok_result();
}

}  // namespace

// =============================================================================
//  Polyline <-> Polygon
// =============================================================================

Result<PolygonFeature> polyline_to_polygon(const PolylineFeature& polyline) {
    const bool has_z = polyline.has_z;
    if (!validate_vertices(polyline.vertices, has_z)) {
        return invalid<PolygonFeature>("polyline vertex is not finite");
    }
    std::vector<Vertex> ring = clean_vertices(polyline.vertices, has_z);
    if (ring.size() < 3) {
        return invalid<PolygonFeature>("polyline requires at least 3 distinct vertices to form a "
                                       "polygon",
                                       "distinct vertices: " + std::to_string(ring.size()));
    }
    for (Vertex& v : ring) {
        if (!has_z) v.z = 0.0;
    }

    PolygonFeature out;
    out.id = is_default_polyline_name(polyline.id) ? (has_z ? "3D Polygon" : "Polygon")
                                                   : polyline.id;
    out.has_z = has_z;
    out.vertices = std::move(ring);
    out.attributes = polyline.attributes;
    return out;
}

Result<PolylineFeature> polygon_to_polyline(const PolygonFeature& polygon) {
    const bool has_z = polygon.has_z;
    if (!validate_vertices(polygon.vertices, has_z)) {
        return invalid<PolylineFeature>("polygon vertex is not finite");
    }
    std::vector<Vertex> ring = clean_vertices(polygon.vertices, has_z);
    if (ring.size() < 2) {
        return invalid<PolylineFeature>("polygon requires at least 2 distinct vertices to form a "
                                        "polyline",
                                        "distinct vertices: " + std::to_string(ring.size()));
    }
    // Closed polyline: the first vertex is repeated at the end.
    ring.push_back(ring.front());

    PolylineFeature out;
    out.id = is_default_polygon_name(polygon.id) ? (has_z ? "3D Polyline" : "Polyline")
                                                 : polygon.id;
    out.has_z = has_z;
    out.is_spline = false;
    out.vertices = std::move(ring);
    out.attributes = polygon.attributes;
    return out;
}

Result<std::vector<PolygonFeature>> polylines_to_polygons(
    std::span<const PolylineFeature> polylines) {
    std::vector<PolygonFeature> out;
    out.reserve(polylines.size());
    for (const PolylineFeature& pl : polylines) {
        auto converted = polyline_to_polygon(pl);
        if (!converted) {
            return invalid<std::vector<PolygonFeature>>(converted.error().message,
                                                        converted.error().detail);
        }
        out.push_back(std::move(*converted));
    }
    return out;
}

Result<std::vector<PolylineFeature>> polygons_to_polylines(
    std::span<const PolygonFeature> polygons) {
    std::vector<PolylineFeature> out;
    out.reserve(polygons.size());
    for (const PolygonFeature& pg : polygons) {
        auto converted = polygon_to_polyline(pg);
        if (!converted) {
            return invalid<std::vector<PolylineFeature>>(converted.error().message,
                                                         converted.error().detail);
        }
        out.push_back(std::move(*converted));
    }
    return out;
}

// =============================================================================
//  Polyline <-> Points
// =============================================================================

Result<std::vector<PointFeature>> polyline_to_points(const PolylineFeature& polyline) {
    if (polyline.vertices.empty()) {
        return invalid<std::vector<PointFeature>>("polyline has no vertices to convert");
    }
    const bool has_z = polyline.has_z;
    const std::string target_name =
        is_default_polyline_name(polyline.id) ? "Point" : polyline.id;

    std::vector<PointFeature> out;
    out.reserve(polyline.vertices.size());
    for (std::size_t i = 0; i < polyline.vertices.size(); ++i) {
        const Vertex& v = polyline.vertices[i];
        if (!finite2(v.x, v.y) || (has_z && !finite(v.z))) {
            return invalid<std::vector<PointFeature>>("polyline vertex is not finite",
                                                      "index " + std::to_string(i));
        }
        PointFeature p;
        p.id = target_name;
        p.position = Point2D{v.x, v.y};
        p.attributes = polyline.attributes;
        if (has_z) {
            // 3D point: Z coordinate and numeric ZLEVEL both equal the vertex Z
            // (ZLEVEL from the polyline, if any, is replaced by the vertex Z).
            p.z = v.z;
            p.attributes.set(std::string(kZLevelAttributeName), AttributeValue::numeric(v.z));
        } else if (const auto zlevel = p.attributes.numeric(kZLevelAttributeName);
                   zlevel.has_value()) {
            // Keep the point invariant: a numeric ZLEVEL attribute is linked to
            // the point Z coordinate.
            p.z = *zlevel;
        }
        out.push_back(std::move(p));
    }
    return out;
}

Result<std::vector<PointFeature>> polylines_to_points(std::span<const PolylineFeature> polylines) {
    std::vector<PointFeature> out;
    for (const PolylineFeature& pl : polylines) {
        auto pts = polyline_to_points(pl);
        if (!pts) {
            return invalid<std::vector<PointFeature>>(pts.error().message, pts.error().detail);
        }
        out.insert(out.end(), std::make_move_iterator(pts->begin()),
                   std::make_move_iterator(pts->end()));
    }
    return out;
}

Result<PolylineFeature> points_to_polyline(std::span<const PointFeature> points,
                                           PointsToLineOptions options) {
    if (points.size() < 2) {
        return invalid<PolylineFeature>("at least 2 points are required to form a polyline",
                                        "points: " + std::to_string(points.size()));
    }
    auto check = validate_points(points);
    if (!check) {
        return invalid<PolylineFeature>(check.error().message, check.error().detail);
    }
    auto order = resolve_point_order(points, options);
    if (!order) {
        return invalid<PolylineFeature>(order.error().message, order.error().detail);
    }

    PolylineFeature out;
    out.has_z = false;
    out.is_spline = false;
    out.vertices.reserve(order->size());
    for (std::size_t idx : *order) {
        const PointFeature& p = points[idx];
        out.vertices.push_back(Vertex{p.position.x, p.position.y, 0.0});
    }

    // Name and attributes come from the last point in connection order.
    const PointFeature& last = points[order->back()];
    out.id = is_default_point_name(last.id) ? "Polyline" : last.id;
    out.attributes = last.attributes;
    return out;
}

Result<PolylineFeature> points_to_polyline3d(std::span<const PointFeature> points,
                                             PointsToLineOptions options) {
    if (points.size() < 2) {
        return invalid<PolylineFeature>("at least 2 points are required to form a 3D polyline",
                                        "points: " + std::to_string(points.size()));
    }
    auto check = validate_points(points);
    if (!check) {
        return invalid<PolylineFeature>(check.error().message, check.error().detail);
    }
    auto order = resolve_point_order(points, options);
    if (!order) {
        return invalid<PolylineFeature>(order.error().message, order.error().detail);
    }

    PolylineFeature out;
    out.has_z = true;
    out.is_spline = false;
    out.vertices.reserve(order->size());
    for (std::size_t idx : *order) {
        const PointFeature& p = points[idx];
        double z = 0.0;
        bool have_z = false;
        if (options.copy_attribute_to_z && !options.z_attribute.empty()) {
            // "Copy attribute to Z coordinates": numeric attributes only.
            if (auto attr = p.attributes.numeric(options.z_attribute); attr.has_value()) {
                if (!finite(*attr)) {
                    return invalid<PolylineFeature>(
                        "Z attribute contains a non-finite numeric value", options.z_attribute);
                }
                z = *attr;
                have_z = true;
            }
        }
        if (!have_z && p.z.has_value()) {
            z = *p.z;
        }
        if (!finite(z)) {
            return invalid<PolylineFeature>("point Z coordinate is not finite");
        }
        out.vertices.push_back(Vertex{p.position.x, p.position.y, z});
    }

    const PointFeature& last = points[order->back()];
    out.id = is_default_point_name(last.id) ? "3D Polyline" : last.id;
    out.attributes = last.attributes;
    return out;
}

// =============================================================================
//  2D <-> 3D
// =============================================================================

Result<PolylineFeature> polyline_to_3d(const PolylineFeature& polyline,
                                       LineTo3DOptions options) {
    if (!validate_vertices(polyline.vertices, polyline.has_z)) {
        return invalid<PolylineFeature>("polyline vertex is not finite");
    }

    std::optional<double> attr_z;
    if (options.z_attribute.has_value()) {
        if (auto v = polyline.attributes.numeric(*options.z_attribute); v.has_value()) {
            if (!finite(*v)) {
                return invalid<PolylineFeature>(
                    "Z attribute contains a non-finite numeric value", *options.z_attribute);
            }
            attr_z = *v;
        }
    }
    const bool use_default = !attr_z.has_value() && !polyline.has_z;
    if (use_default && !finite(options.default_z)) {
        return invalid<PolylineFeature>("default Z must be finite");
    }

    PolylineFeature out;
    out.id = is_default_polyline_name(polyline.id) ? "3D Polyline" : polyline.id;
    out.has_z = true;
    out.is_spline = false;
    out.attributes = polyline.attributes;
    out.vertices.reserve(polyline.vertices.size());
    for (const Vertex& v : polyline.vertices) {
        const double z = attr_z.value_or(polyline.has_z ? v.z : options.default_z);
        out.vertices.push_back(Vertex{v.x, v.y, z});
    }
    return out;
}

Result<PolylineFeature> polyline_to_2d(const PolylineFeature& polyline) {
    if (!validate_vertices(polyline.vertices, polyline.has_z)) {
        return invalid<PolylineFeature>("polyline vertex is not finite");
    }
    PolylineFeature out;
    if (polyline.id == "3D Polyline") {
        out.id = "Polyline";
    } else {
        out.id = polyline.id;
    }
    out.has_z = false;
    out.is_spline = polyline.is_spline;
    out.attributes = polyline.attributes;
    out.vertices.reserve(polyline.vertices.size());
    for (const Vertex& v : polyline.vertices) {
        out.vertices.push_back(Vertex{v.x, v.y, 0.0});
    }
    return out;
}

Result<PolygonFeature> polygon_to_3d(const PolygonFeature& polygon, LineTo3DOptions options) {
    if (!validate_vertices(polygon.vertices, polygon.has_z)) {
        return invalid<PolygonFeature>("polygon vertex is not finite");
    }

    std::optional<double> attr_z;
    if (options.z_attribute.has_value()) {
        if (auto v = polygon.attributes.numeric(*options.z_attribute); v.has_value()) {
            if (!finite(*v)) {
                return invalid<PolygonFeature>("Z attribute contains a non-finite numeric value",
                                               *options.z_attribute);
            }
            attr_z = *v;
        }
    }
    const bool use_default = !attr_z.has_value() && !polygon.has_z;
    if (use_default && !finite(options.default_z)) {
        return invalid<PolygonFeature>("default Z must be finite");
    }

    PolygonFeature out;
    out.id = is_default_polygon_name(polygon.id) ? "3D Polygon" : polygon.id;
    out.has_z = true;
    out.attributes = polygon.attributes;
    out.vertices.reserve(polygon.vertices.size());
    for (const Vertex& v : polygon.vertices) {
        const double z = attr_z.value_or(polygon.has_z ? v.z : options.default_z);
        out.vertices.push_back(Vertex{v.x, v.y, z});
    }
    return out;
}

Result<PolygonFeature> polygon_to_2d(const PolygonFeature& polygon) {
    if (!validate_vertices(polygon.vertices, polygon.has_z)) {
        return invalid<PolygonFeature>("polygon vertex is not finite");
    }
    PolygonFeature out;
    if (polygon.id == "3D Polygon") {
        out.id = "Polygon";
    } else {
        out.id = polygon.id;
    }
    out.has_z = false;
    out.attributes = polygon.attributes;
    out.vertices.reserve(polygon.vertices.size());
    for (const Vertex& v : polygon.vertices) {
        out.vertices.push_back(Vertex{v.x, v.y, 0.0});
    }
    return out;
}

Result<PointFeature> point_to_3d(const PointFeature& point, double z) {
    if (!finite2(point.position.x, point.position.y)) {
        return invalid<PointFeature>("point position must be finite");
    }
    if (!finite(z)) {
        return invalid<PointFeature>("point Z coordinate must be finite");
    }
    PointFeature out = point;
    out.z = z;
    out.attributes.set(std::string(kZLevelAttributeName), AttributeValue::numeric(z));
    return out;
}

Result<PointFeature> point_to_2d(const PointFeature& point) {
    if (!finite2(point.position.x, point.position.y)) {
        return invalid<PointFeature>("point position must be finite");
    }
    PointFeature out = point;
    out.z.reset();
    return out;
}

}  // namespace gs::geom
