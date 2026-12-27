// =============================================================================
//  gs_geom/primitives.cpp — 2D/3D CAD primitive constructors and the linked
//  ZLEVEL attribute rules (Task T-057, Ch. 28 / Ch. 26 / Ch. 29).
// =============================================================================

#include "primitives.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Point3D;
using gs::core::Result;

namespace {

[[nodiscard]] bool finite(double v) noexcept { return std::isfinite(v); }

[[nodiscard]] bool finite2(const Point2D& p) noexcept { return finite(p.x) && finite(p.y); }

[[nodiscard]] Result<void> invalid(std::string message, std::string detail = {}) {
    return gs::core::Result<void>(
        gs::core::Unexpected<gs::core::Error>{gs::core::make_error(
            ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

template <typename T>
[[nodiscard]] Result<T> invalid_value(std::string message, std::string detail = {}) {
    return Result<T>(gs::core::Unexpected<gs::core::Error>{gs::core::make_error(
        ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

[[nodiscard]] Result<void> validate_attribute_value(const AttributeValue& value,
                                                    std::string_view name) {
    if (value.is_numeric() && !finite(value.number)) {
        return invalid("attribute value must be finite", std::string(name));
    }
    return gs::core::ok_result();
}

// Validates an incoming attribute value for non-point features and stores it.
template <typename Feature>
[[nodiscard]] Result<void> set_feature_attribute(Feature& feature, std::string_view name,
                                                 AttributeValue value) {
    if (name.empty()) return invalid("attribute name must not be empty");
    auto check = validate_attribute_value(value, name);
    if (!check) return check;
    feature.attributes.set(name, std::move(value));
    return gs::core::ok_result();
}

}  // namespace

// =============================================================================
//  AttributeTable
// =============================================================================

const AttributeValue* AttributeTable::find(std::string_view name) const noexcept {
    for (const auto& entry : entries_) {
        if (entry.name == name) return &entry.value;
    }
    return nullptr;
}

AttributeValue* AttributeTable::find(std::string_view name) noexcept {
    for (auto& entry : entries_) {
        if (entry.name == name) return &entry.value;
    }
    return nullptr;
}

std::optional<double> AttributeTable::numeric(std::string_view name) const noexcept {
    const AttributeValue* v = find(name);
    if (v == nullptr || !v->is_numeric()) return std::nullopt;
    return v->number;
}

void AttributeTable::set(std::string_view name, AttributeValue value) {
    if (AttributeValue* existing = find(name); existing != nullptr) {
        *existing = std::move(value);
        return;
    }
    entries_.push_back(NamedAttribute{std::string(name), std::move(value)});
}

bool AttributeTable::remove(std::string_view name) {
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->name == name) {
            entries_.erase(it);
            return true;
        }
    }
    return false;
}

// =============================================================================
//  PolylineFeature / PolygonFeature measurements
// =============================================================================

double PolylineFeature::length() const noexcept {
    double total = 0.0;
    for (std::size_t i = 1; i < vertices.size(); ++i) {
        const double dx = vertices[i].x - vertices[i - 1].x;
        const double dy = vertices[i].y - vertices[i - 1].y;
        total += std::hypot(dx, dy);
    }
    return total;
}

double PolygonFeature::signed_area() const noexcept {
    const std::size_t n = vertices.size();
    if (n < 3) return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vertex& a = vertices[i];
        const Vertex& b = vertices[(i + 1) % n];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

double PolygonFeature::area() const noexcept { return std::abs(signed_area()); }

double PolygonFeature::perimeter() const noexcept {
    const std::size_t n = vertices.size();
    if (n < 2) return 0.0;
    double total = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vertex& a = vertices[i];
        const Vertex& b = vertices[(i + 1) % n];
        total += std::hypot(b.x - a.x, b.y - a.y);
    }
    return total;
}

// =============================================================================
//  Point features + ZLEVEL linkage
// =============================================================================

Result<PointFeature> make_point(Point2D position) {
    if (!finite2(position)) return invalid_value<PointFeature>("point position must be finite");
    PointFeature p;
    p.position = position;
    return p;
}

Result<PointFeature> make_point3d(Point3D position) {
    if (!finite2(Point2D{position.x, position.y}) || !finite(position.z)) {
        return invalid_value<PointFeature>("point position must be finite");
    }
    PointFeature p;
    p.position = Point2D{position.x, position.y};
    p.z = position.z;
    p.attributes.set(std::string(kZLevelAttributeName), AttributeValue::numeric(position.z));
    return p;
}

Result<void> set_point_z(PointFeature& point, double z) {
    if (!finite(z)) return invalid("point Z coordinate must be finite");
    point.z = z;
    point.attributes.set(std::string(kZLevelAttributeName), AttributeValue::numeric(z));
    return gs::core::ok_result();
}

Result<void> clear_point_z(PointFeature& point) {
    point.z.reset();
    return gs::core::ok_result();
}

Result<void> set_zlevel(PointFeature& point, double z) {
    return set_point_z(point, z);
}

Result<void> set_attribute(PointFeature& point, std::string_view name, AttributeValue value) {
    if (name.empty()) return invalid("attribute name must not be empty");
    auto check = validate_attribute_value(value, name);
    if (!check) return check;

    const bool is_zlevel = name == kZLevelAttributeName;
    point.attributes.set(name, value);
    // Only numeric ZLEVEL values are recognized as the linked Z coordinate.
    if (is_zlevel && value.is_numeric()) {
        point.z = value.number;
    }
    return gs::core::ok_result();
}

// =============================================================================
//  Polyline / 3D Polyline / Spline
// =============================================================================

Result<PolylineFeature> make_polyline(std::span<const Point2D> vertices) {
    if (vertices.size() < 2) {
        return invalid_value<PolylineFeature>("polyline requires at least 2 vertices");
    }
    PolylineFeature out;
    out.id = "Polyline";
    out.has_z = false;
    out.is_spline = false;
    out.vertices.reserve(vertices.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        if (!finite2(vertices[i])) {
            return invalid_value<PolylineFeature>("polyline vertex is not finite",
                                                  "index " + std::to_string(i));
        }
        out.vertices.push_back(Vertex{vertices[i].x, vertices[i].y, 0.0});
    }
    return out;
}

Result<PolylineFeature> make_polyline3d(std::span<const Point3D> vertices) {
    if (vertices.size() < 2) {
        return invalid_value<PolylineFeature>("3D polyline requires at least 2 vertices");
    }
    PolylineFeature out;
    out.id = "3D Polyline";
    out.has_z = true;
    out.is_spline = false;
    out.vertices.reserve(vertices.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const Point3D& v = vertices[i];
        if (!finite2(Point2D{v.x, v.y}) || !finite(v.z)) {
            return invalid_value<PolylineFeature>("3D polyline vertex is not finite",
                                                  "index " + std::to_string(i));
        }
        out.vertices.push_back(Vertex{v.x, v.y, v.z});
    }
    return out;
}

Result<PolylineFeature> make_spline(std::span<const Point2D> anchors, SplineOptions options) {
    if (anchors.size() < 2) {
        return invalid_value<PolylineFeature>("spline requires at least 2 anchor points");
    }
    if (options.samples_per_segment < 1 || options.samples_per_segment > kMaxPrimitiveSegments) {
        return invalid_value<PolylineFeature>("spline samples_per_segment is out of range");
    }
    for (std::size_t i = 0; i < anchors.size(); ++i) {
        if (!finite2(anchors[i])) {
            return invalid_value<PolylineFeature>("spline anchor is not finite",
                                                  "index " + std::to_string(i));
        }
    }

    const std::size_t segments = anchors.size() - 1;
    const auto samples = static_cast<std::size_t>(options.samples_per_segment);
    // Total output vertices = segments * samples + 1. Guard against overflow and
    // pathological memory use before reserving.
    if (segments > static_cast<std::size_t>(kMaxPrimitiveSegments) / samples) {
        return invalid_value<PolylineFeature>("spline vertex count exceeds the primitive limit");
    }
    const std::size_t total = segments * samples + 1;

    PolylineFeature out;
    out.id = "Spline Polyline";
    out.has_z = false;
    out.is_spline = true;
    out.vertices.reserve(total);

    const std::size_t n = anchors.size();
    auto at = [&anchors](std::ptrdiff_t i) -> Point2D {
        return anchors[static_cast<std::size_t>(i)];
    };

    for (std::size_t seg = 0; seg < segments; ++seg) {
        const auto i = static_cast<std::ptrdiff_t>(seg);
        // Reflected phantom anchors at both ends keep the end tangents smooth.
        const Point2D p0 = (i == 0) ? Point2D{2.0 * at(0).x - at(1).x, 2.0 * at(0).y - at(1).y}
                                    : at(i - 1);
        const Point2D p1 = at(i);
        const Point2D p2 = at(i + 1);
        const Point2D p3 = (i + 2 >= static_cast<std::ptrdiff_t>(n))
                               ? Point2D{2.0 * at(i + 1).x - at(i).x, 2.0 * at(i + 1).y - at(i).y}
                               : at(i + 2);

        for (std::size_t s = 0; s < samples; ++s) {
            const double t = static_cast<double>(s) / static_cast<double>(samples);
            const double t2 = t * t;
            const double t3 = t2 * t;
            // Uniform Catmull-Rom: passes through p1 (t=0) and p2 (t=1).
            const double x = 0.5 * ((2.0 * p1.x) + (-p0.x + p2.x) * t +
                                    (2.0 * p0.x - 5.0 * p1.x + 4.0 * p2.x - p3.x) * t2 +
                                    (-p0.x + 3.0 * p1.x - 3.0 * p2.x + p3.x) * t3);
            const double y = 0.5 * ((2.0 * p1.y) + (-p0.y + p2.y) * t +
                                    (2.0 * p0.y - 5.0 * p1.y + 4.0 * p2.y - p3.y) * t2 +
                                    (-p0.y + 3.0 * p1.y - 3.0 * p2.y + p3.y) * t3);
            if (!finite(x) || !finite(y)) {
                return invalid_value<PolylineFeature>("spline interpolation produced a non-finite "
                                                      "coordinate");
            }
            out.vertices.push_back(Vertex{x, y, 0.0});
        }
    }
    // Final anchor closed out exactly (t = 1 of the last segment).
    out.vertices.push_back(Vertex{anchors.back().x, anchors.back().y, 0.0});
    return out;
}

Result<void> set_vertex_z(PolylineFeature& polyline, std::size_t vertex_index, double z) {
    if (!polyline.has_z) {
        return invalid("cannot set vertex Z on a 2D polyline", "object id: " + polyline.id);
    }
    if (vertex_index >= polyline.vertices.size()) {
        return invalid("polyline vertex index out of range",
                       "index " + std::to_string(vertex_index));
    }
    if (!finite(z)) return invalid("vertex Z must be finite");
    polyline.vertices[vertex_index].z = z;
    return gs::core::ok_result();
}

Result<void> set_attribute(PolylineFeature& polyline, std::string_view name, AttributeValue value) {
    return set_feature_attribute(polyline, name, std::move(value));
}

// =============================================================================
//  Polygon / 3D Polygon
// =============================================================================

Result<PolygonFeature> make_polygon(std::span<const Point2D> vertices) {
    if (vertices.size() < 3) {
        return invalid_value<PolygonFeature>("polygon requires at least 3 vertices");
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        if (!finite2(vertices[i])) {
            return invalid_value<PolygonFeature>("polygon vertex is not finite",
                                                 "index " + std::to_string(i));
        }
    }

    PolygonFeature out;
    out.id = "Polygon";
    out.has_z = false;
    out.vertices.reserve(vertices.size());

    const std::size_t n = vertices.size();
    // Rings are implicitly closed: drop a supplied duplicate of the first vertex.
    const bool closes_ring = n >= 2 && vertices.front().x == vertices.back().x &&
                             vertices.front().y == vertices.back().y;
    const std::size_t count = closes_ring ? n - 1 : n;
    for (std::size_t i = 0; i < count; ++i) {
        out.vertices.push_back(Vertex{vertices[i].x, vertices[i].y, 0.0});
    }
    if (out.vertices.size() < 3) {
        return invalid_value<PolygonFeature>("polygon requires at least 3 distinct vertices");
    }
    return out;
}

Result<PolygonFeature> make_polygon3d(std::span<const Point3D> vertices) {
    if (vertices.size() < 3) {
        return invalid_value<PolygonFeature>("3D polygon requires at least 3 vertices");
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const Point3D& v = vertices[i];
        if (!finite2(Point2D{v.x, v.y}) || !finite(v.z)) {
            return invalid_value<PolygonFeature>("3D polygon vertex is not finite",
                                                 "index " + std::to_string(i));
        }
    }

    PolygonFeature out;
    out.id = "3D Polygon";
    out.has_z = true;
    out.vertices.reserve(vertices.size());

    const std::size_t n = vertices.size();
    const bool closes_ring = n >= 2 && vertices.front().x == vertices.back().x &&
                             vertices.front().y == vertices.back().y &&
                             vertices.front().z == vertices.back().z;
    const std::size_t count = closes_ring ? n - 1 : n;
    for (std::size_t i = 0; i < count; ++i) {
        out.vertices.push_back(Vertex{vertices[i].x, vertices[i].y, vertices[i].z});
    }
    if (out.vertices.size() < 3) {
        return invalid_value<PolygonFeature>("3D polygon requires at least 3 distinct vertices");
    }
    return out;
}

Result<void> set_vertex_z(PolygonFeature& polygon, std::size_t vertex_index, double z) {
    if (!polygon.has_z) {
        return invalid("cannot set vertex Z on a 2D polygon", "object id: " + polygon.id);
    }
    if (vertex_index >= polygon.vertices.size()) {
        return invalid("polygon vertex index out of range",
                       "index " + std::to_string(vertex_index));
    }
    if (!finite(z)) return invalid("vertex Z must be finite");
    polygon.vertices[vertex_index].z = z;
    return gs::core::ok_result();
}

Result<void> set_attribute(PolygonFeature& polygon, std::string_view name, AttributeValue value) {
    return set_feature_attribute(polygon, name, std::move(value));
}

// =============================================================================
//  Rectangle / Rounded rectangle
// =============================================================================

namespace {

struct Bounds {
    double x0{0.0}, y0{0.0}, x1{0.0}, y1{0.0};
};

// Resolves the [positive-extent] box described by two drag points.
[[nodiscard]] Result<Bounds> resolve_bounds(Point2D a, Point2D b, bool from_center,
                                            bool square, const char* what) {
    if (!finite2(a) || !finite2(b)) {
        return invalid_value<Bounds>(std::string(what) + " coordinates must be finite");
    }

    double x0 = 0.0, x1 = 0.0, y0 = 0.0, y1 = 0.0;
    if (from_center) {
        double hx = std::abs(b.x - a.x);
        double hy = std::abs(b.y - a.y);
        if (square) {
            const double h = std::max(hx, hy);
            hx = h;
            hy = h;
        }
        x0 = a.x - hx;
        x1 = a.x + hx;
        y0 = a.y - hy;
        y1 = a.y + hy;
    } else {
        x0 = std::min(a.x, b.x);
        x1 = std::max(a.x, b.x);
        y0 = std::min(a.y, b.y);
        y1 = std::max(a.y, b.y);
        if (square) {
            const double side = std::max(x1 - x0, y1 - y0);
            // Keep the fixed corner at `a` and extend in the drag direction.
            x1 = a.x + (b.x >= a.x ? side : -side);
            y1 = a.y + (b.y >= a.y ? side : -side);
            x0 = std::min(a.x, x1);
            y0 = std::min(a.y, y1);
        }
        if (x1 < x0) std::swap(x0, x1);
        if (y1 < y0) std::swap(y0, y1);
    }
    if (!(x1 > x0) || !(y1 > y0)) {
        return invalid_value<Bounds>(std::string(what) + " has zero width or height");
    }
    return Bounds{x0, y0, x1, y1};
}

void push_unique(std::vector<Vertex>& out, double x, double y) {
    if (!out.empty()) {
        const Vertex& last = out.back();
        if (last.x == x && last.y == y) return;
    }
    out.push_back(Vertex{x, y, 0.0});
}

}  // namespace

Result<PolygonFeature> make_rectangle(Point2D corner_a, Point2D corner_b, RectOptions options) {
    auto bounds = resolve_bounds(corner_a, corner_b, options.from_center, options.square,
                                 "rectangle");
    if (!bounds) return invalid_value<PolygonFeature>(bounds.error().message, bounds.error().detail);
    if (!finite(options.corner_radius) || options.corner_radius < 0.0) {
        return invalid_value<PolygonFeature>("rectangle corner radius must be finite and >= 0");
    }

    const double x0 = bounds->x0, y0 = bounds->y0, x1 = bounds->x1, y1 = bounds->y1;

    std::vector<Vertex> ring;
    if (options.corner_radius == 0.0) {
        ring = {Vertex{x0, y0, 0.0}, Vertex{x1, y0, 0.0}, Vertex{x1, y1, 0.0},
                Vertex{x0, y1, 0.0}};
    } else {
        if (options.corner_arc_segments < 1 ||
            options.corner_arc_segments > kMaxPrimitiveSegments / 4) {
            return invalid_value<PolygonFeature>("corner_arc_segments is out of range");
        }
        const double half_w = 0.5 * (x1 - x0);
        const double half_h = 0.5 * (y1 - y0);
        const double r = std::min(options.corner_radius, std::min(half_w, half_h));
        const int seg = options.corner_arc_segments;
        const double step = (0.5 * std::numbers::pi) / static_cast<double>(seg);

        ring.reserve(static_cast<std::size_t>(4 * seg + 4));

        auto arc = [&ring, seg, step, r](double cx, double cy, double start_angle) {
            for (int i = 0; i <= seg; ++i) {
                const double ang = start_angle + step * static_cast<double>(i);
                push_unique(ring, cx + r * std::cos(ang), cy + r * std::sin(ang));
            }
        };

        // CCW from the bottom-left arc start: bottom-left -> bottom-right ->
        // top-right -> top-left -> back to the start.
        // Angles: BL 180..270, BR 270..360, TR 0..90, TL 90..180.
        arc(x0 + r, y0 + r, std::numbers::pi);       // bottom-left corner
        arc(x1 - r, y0 + r, 1.5 * std::numbers::pi); // bottom-right corner
        arc(x1 - r, y1 - r, 0.0);                    // top-right corner
        arc(x0 + r, y1 - r, 0.5 * std::numbers::pi); // top-left corner
        // Drop a closing duplicate of the very first point.
        if (ring.size() > 1 && ring.front().x == ring.back().x && ring.front().y == ring.back().y) {
            ring.pop_back();
        }
        if (ring.size() < 3) {
            return invalid_value<PolygonFeature>("rounded rectangle produced a degenerate ring");
        }
    }

    PolygonFeature out;
    out.id = "Rectangle";
    out.has_z = false;
    out.vertices = std::move(ring);
    return out;
}

Result<PolygonFeature> make_rounded_rectangle(Point2D corner_a, Point2D corner_b,
                                              double corner_radius, bool from_center,
                                              int corner_arc_segments) {
    if (!finite(corner_radius) || corner_radius <= 0.0) {
        return invalid_value<PolygonFeature>("rounded rectangle radius must be finite and > 0");
    }
    RectOptions options;
    options.from_center = from_center;
    options.square = false;
    options.corner_radius = corner_radius;
    options.corner_arc_segments = corner_arc_segments;
    return make_rectangle(corner_a, corner_b, options);
}

// =============================================================================
//  Ellipse / Circle
// =============================================================================

Result<PolygonFeature> make_ellipse(Point2D corner_a, Point2D corner_b, EllipseOptions options) {
    if (options.segments < 3 || options.segments > kMaxPrimitiveSegments) {
        return invalid_value<PolygonFeature>("ellipse segment count is out of range");
    }
    if (!finite2(corner_a) || !finite2(corner_b)) {
        return invalid_value<PolygonFeature>("ellipse coordinates must be finite");
    }

    double cx = 0.0, cy = 0.0, hx = 0.0, hy = 0.0;
    if (options.from_center) {
        cx = corner_a.x;
        cy = corner_a.y;
        hx = std::abs(corner_b.x - corner_a.x);
        hy = std::abs(corner_b.y - corner_a.y);
    } else {
        cx = 0.5 * (corner_a.x + corner_b.x);
        cy = 0.5 * (corner_a.y + corner_b.y);
        hx = 0.5 * std::abs(corner_b.x - corner_a.x);
        hy = 0.5 * std::abs(corner_b.y - corner_a.y);
    }
    if (options.circle) {
        const double h = std::max(hx, hy);
        hx = h;
        hy = h;
    }
    if (!(hx > 0.0) || !(hy > 0.0)) {
        return invalid_value<PolygonFeature>("ellipse has a zero semi-axis");
    }

    const int segments = options.segments;
    const double step = (2.0 * std::numbers::pi) / static_cast<double>(segments);
    std::vector<Vertex> ring;
    ring.reserve(static_cast<std::size_t>(segments));
    for (int i = 0; i < segments; ++i) {
        const double ang = step * static_cast<double>(i);
        ring.push_back(Vertex{cx + hx * std::cos(ang), cy + hy * std::sin(ang), 0.0});
    }

    PolygonFeature out;
    out.id = "Ellipse";
    out.has_z = false;
    out.vertices = std::move(ring);
    return out;
}

// =============================================================================
//  Range Ring
// =============================================================================

double RangeRing::area() const noexcept {
    return as_square ? 4.0 * radius * radius : std::numbers::pi * radius * radius;
}

double RangeRing::perimeter() const noexcept {
    return as_square ? 8.0 * radius : 2.0 * std::numbers::pi * radius;
}

Result<RangeRingGeometry> make_range_ring(const RangeRingSpec& spec) {
    if (!finite2(spec.center)) {
        return invalid_value<RangeRingGeometry>("range ring centre must be finite");
    }
    if (!finite(spec.radius) || !(spec.radius > 0.0)) {
        return invalid_value<RangeRingGeometry>("range ring radius must be finite and > 0");
    }
    if (spec.ring_count < kRangeRingMinRings || spec.ring_count > kRangeRingMaxRings) {
        return invalid_value<RangeRingGeometry>("range ring count must be in [1, 100]",
                                                "ring_count " +
                                                    std::to_string(spec.ring_count));
    }
    if (!spec.rings_as_squares &&
        (spec.circle_segments < 3 || spec.circle_segments > kMaxPrimitiveSegments)) {
        return invalid_value<RangeRingGeometry>("range ring circle segment count is out of range");
    }

    const double cx = spec.center.x;
    const double cy = spec.center.y;
    const int seg = spec.circle_segments;
    const double step = (2.0 * std::numbers::pi) / static_cast<double>(seg);

    RangeRingGeometry out;
    out.id = "Range Ring";
    out.center = spec.center;
    out.radius = spec.radius;
    out.ring_count = spec.ring_count;
    out.rings_as_squares = spec.rings_as_squares;
    out.show_center = spec.show_center;
    out.rings.reserve(static_cast<std::size_t>(spec.ring_count));

    // Bottom -> top: largest ring first (ring_count), smallest ring last (1).
    for (int k = spec.ring_count; k >= 1; --k) {
        const double ring_radius = static_cast<double>(k) * spec.radius;
        if (!finite(ring_radius)) {
            return invalid_value<RangeRingGeometry>("range ring radius overflows");
        }
        RangeRing ring;
        ring.number = k;
        ring.radius = ring_radius;
        ring.as_square = spec.rings_as_squares;

        if (spec.rings_as_squares) {
            // Radius is HALF the side length: corners at centre +/- r, CCW from
            // the lower-left corner. Exact +/- arithmetic, no trigonometry.
            ring.vertices.reserve(4);
            ring.vertices.push_back(Point2D{cx - ring_radius, cy - ring_radius});
            ring.vertices.push_back(Point2D{cx + ring_radius, cy - ring_radius});
            ring.vertices.push_back(Point2D{cx + ring_radius, cy + ring_radius});
            ring.vertices.push_back(Point2D{cx - ring_radius, cy + ring_radius});
        } else {
            ring.vertices.reserve(static_cast<std::size_t>(seg));
            for (int i = 0; i < seg; ++i) {
                const double ang = step * static_cast<double>(i);
                ring.vertices.push_back(
                    Point2D{cx + ring_radius * std::cos(ang), cy + ring_radius * std::sin(ang)});
            }
        }
        out.rings.push_back(std::move(ring));
    }
    return out;
}

}  // namespace gs::geom
