#pragma once
// =============================================================================
//  gs_geom/primitives.hpp — 2D/3D CAD primitives (Task T-057, Ch. 28).
//
//  Vector feature constructors and the invariants they own:
//
//    * Point (2D/3D)            — Z coordinate <-> ZLEVEL attribute linkage
//    * Polyline / 3D Polyline  — >= 2 vertices, optional per-vertex Z
//    * Polygon / 3D Polygon    — >= 3 vertices, implicitly closed ring
//    * Spline Polyline         — smooth interpolating spline through anchors
//    * Range Ring              — 1..100 concentric rings (circles or squares)
//    * Rectangle / Rounded Rect— PolygonFeature with object id "Rectangle"
//    * Ellipse / Circle        — PolygonFeature with object id "Ellipse"
//
//  ---------------------------------------------------------------------------
//  Range Ring rules (Ch. 28 "Range Ring General Properties"):
//    * ring_count is in [1, 100]; ring k (1-based) has radius k * radius.
//    * circles: ring k is a circle of radius k * radius around `center`.
//    * rings_as_squares: `radius` is HALF the square side length, i.e. the
//      minimum centre-to-edge distance, so ring k has vertices at
//      centre +/- k * radius (side length 2 * k * radius, area 4 * (k*r)^2).
//    * show_center toggles the centre symbol only (default true).
//    * rings are painted largest first: `rings[0]` is ring_count (bottom),
//      `rings.back()` is ring 1 (top) — "largest ring on the bottom and the
//      smallest ring on the top", so semi-transparent fills stack additively.
//
//  ---------------------------------------------------------------------------
//  Attribute / ZLEVEL rules (Ch. 26 "ZLEVEL", Ch. 29 "Z Values"):
//    * Attribute names are matched exactly; the linked attribute is "ZLEVEL".
//    * Point features: the point Z coordinate and the NUMERIC attribute
//      ZLEVEL are linked in both directions.
//        - set_point_z()/set_zlevel() write numeric ZLEVEL (creating the
//          attribute when absent) and update the point Z.
//        - set_attribute(point, "ZLEVEL", numeric) updates the point Z.
//        - Creating a 3D point (make_point3d) creates numeric ZLEVEL.
//        - "Only numeric values in the ZLEVEL field are recognized": a TEXT
//          ZLEVEL attribute is stored but never changes the point Z.
//    * 3D Polyline / 3D Polygon vertices carry their own Z and are NEVER
//      linked to ZLEVEL: set_vertex_z() leaves attributes untouched, and
//      set_attribute(..., "ZLEVEL", ...) never touches any vertex Z.
//
//  Attribute values are typed (Text | Numeric); numeric values must be finite.
//  All constructors reject non-finite coordinates with ErrorCode::InvalidArgument.
// =============================================================================

#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gs::geom {

// --- Shared constants --------------------------------------------------------
inline constexpr int kRangeRingMinRings = 1;
inline constexpr int kRangeRingMaxRings = 100;
inline constexpr int kRangeRingDefaultCircleSegments = 128;

inline constexpr int kEllipseDefaultSegments = 128;
inline constexpr int kDefaultCornerArcSegments = 8;
inline constexpr int kDefaultSplineSamplesPerSegment = 16;

// Upper bound for any polygonization segment/addition count (OOM guard).
inline constexpr int kMaxPrimitiveSegments = 1'000'000;

// Name of the attribute linked to the Z coordinate of Point features.
inline constexpr std::string_view kZLevelAttributeName = "ZLEVEL";

// --- Typed attributes --------------------------------------------------------
enum class AttributeType : std::uint8_t { Text = 0, Numeric = 1 };

struct AttributeValue {
    AttributeType type{AttributeType::Text};
    double number{0.0};   // valid when type == Numeric
    std::string text;     // valid when type == Text

    [[nodiscard]] static AttributeValue numeric(double v) {
        AttributeValue a;
        a.type = AttributeType::Numeric;
        a.number = v;
        return a;
    }
    [[nodiscard]] static AttributeValue text_value(std::string s) {
        AttributeValue a;
        a.type = AttributeType::Text;
        a.text = std::move(s);
        return a;
    }
    [[nodiscard]] bool is_numeric() const noexcept { return type == AttributeType::Numeric; }
};

struct NamedAttribute {
    std::string name;
    AttributeValue value;
};

// Ordered attribute map (insertion order preserved; setting an existing name
// updates the value in place). Name lookup is exact and case-sensitive.
class AttributeTable {
public:
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

    [[nodiscard]] const std::vector<NamedAttribute>& entries() const noexcept { return entries_; }

    [[nodiscard]] bool contains(std::string_view name) const noexcept {
        return find(name) != nullptr;
    }
    [[nodiscard]] const AttributeValue* find(std::string_view name) const noexcept;
    [[nodiscard]] AttributeValue* find(std::string_view name) noexcept;

    // Numeric value of `name`, or nullopt when absent or not Numeric.
    [[nodiscard]] std::optional<double> numeric(std::string_view name) const noexcept;

    // Insert or update in place. Callers are responsible for validating that
    // Numeric values are finite (the feature setters below do so).
    void set(std::string_view name, AttributeValue value);

    // Returns true when the attribute existed and was removed.
    bool remove(std::string_view name);

    void clear() noexcept { entries_.clear(); }

private:
    std::vector<NamedAttribute> entries_;
};

// --- Vertex ------------------------------------------------------------------
struct Vertex {
    double x{0.0};
    double y{0.0};
    double z{0.0};
};

// --- Point (2D or 3D) --------------------------------------------------------
struct PointFeature {
    std::string id{"Point"};
    gs::core::Point2D position{};
    std::optional<double> z{};  // engaged => 3D point
    AttributeTable attributes{};

    [[nodiscard]] bool is_3d() const noexcept { return z.has_value(); }
    [[nodiscard]] std::optional<gs::core::Point3D> position3d() const noexcept {
        if (!z) return std::nullopt;
        return gs::core::Point3D{position.x, position.y, *z};
    }
};

// --- Polyline / 3D Polyline / Spline Polyline --------------------------------
struct PolylineFeature {
    std::string id{"Polyline"};
    std::vector<Vertex> vertices{};
    bool has_z{false};       // true => 3D polyline: vertex.z is meaningful
    bool is_spline{false};   // true => spline polyline
    AttributeTable attributes{};

    [[nodiscard]] std::size_t vertex_count() const noexcept { return vertices.size(); }
    [[nodiscard]] std::size_t segment_count() const noexcept {
        return vertices.size() >= 2 ? vertices.size() - 1 : 0;
    }
    // Sum of the 2D segment lengths (open polyline).
    [[nodiscard]] double length() const noexcept;
};

// --- Polygon / 3D Polygon ----------------------------------------------------
// `vertices` is the ring in order; the ring is implicitly closed (the closing
// edge last->first is implied and is NOT stored as a duplicate vertex).
struct PolygonFeature {
    std::string id{"Polygon"};
    std::vector<Vertex> vertices{};
    bool has_z{false};       // true => 3D polygon: vertex.z is meaningful
    AttributeTable attributes{};

    [[nodiscard]] std::size_t vertex_count() const noexcept { return vertices.size(); }
    [[nodiscard]] std::size_t edge_count() const noexcept { return vertices.size(); }
    // Shoelace signed area of the closed ring (x,y); positive == CCW.
    [[nodiscard]] double signed_area() const noexcept;
    [[nodiscard]] double area() const noexcept;
    // Closed-ring 2D perimeter (includes the closing edge).
    [[nodiscard]] double perimeter() const noexcept;
    [[nodiscard]] bool is_ccw() const noexcept { return signed_area() > 0.0; }
};

// --- Point constructors & ZLEVEL linkage -------------------------------------
// 2D point: no Z coordinate, no ZLEVEL attribute.
[[nodiscard]] gs::core::Result<PointFeature> make_point(gs::core::Point2D position);
// 3D point: Z coordinate set and numeric ZLEVEL attribute created.
[[nodiscard]] gs::core::Result<PointFeature> make_point3d(gs::core::Point3D position);

// Set the point Z coordinate (creates the Z coordinate if absent) and write
// the linked numeric ZLEVEL attribute. Non-finite z => InvalidArgument.
[[nodiscard]] gs::core::Result<void> set_point_z(PointFeature& point, double z);

// Remove the Z coordinate (the point becomes 2D). The attribute table is left
// untouched (ZLEVEL, if present, is not removed).
[[nodiscard]] gs::core::Result<void> clear_point_z(PointFeature& point);

// Generic attribute setter for a Point feature. With name == "ZLEVEL" and a
// Numeric value, the point Z coordinate is updated to the same value (and the
// point becomes 3D). With a Text ZLEVEL value the attribute is stored but the
// point Z is NOT changed. Numeric values must be finite.
[[nodiscard]] gs::core::Result<void> set_attribute(PointFeature& point, std::string_view name,
                                                   AttributeValue value);

// Convenience: set numeric ZLEVEL and the linked point Z.
[[nodiscard]] gs::core::Result<void> set_zlevel(PointFeature& point, double z);

// --- Polyline / 3D Polyline / Spline constructors ---------------------------
// 2D polyline: >= 2 vertices, has_z = false, id "Polyline".
[[nodiscard]] gs::core::Result<PolylineFeature> make_polyline(
    std::span<const gs::core::Point2D> vertices);

// 3D polyline: >= 2 vertices, has_z = true, id "3D Polyline".
[[nodiscard]] gs::core::Result<PolylineFeature> make_polyline3d(
    std::span<const gs::core::Point3D> vertices);

struct SplineOptions {
    // Number of samples generated per anchor-to-anchor segment (>= 1).
    int samples_per_segment{kDefaultSplineSamplesPerSegment};
};

// Spline polyline: uniform Catmull-Rom interpolation passing through every
// anchor exactly (end tangents use reflected phantom anchors). The result has
// (anchors - 1) * samples_per_segment + 1 vertices; >= 2 anchors required.
// id "Spline Polyline", is_spline = true, has_z = false.
[[nodiscard]] gs::core::Result<PolylineFeature> make_spline(
    std::span<const gs::core::Point2D> anchors, SplineOptions options = {});

// Set vertex Z on a 3D polyline. Never touches the attribute table (ZLEVEL is
// not linked to polyline vertices). Errors: not 3D, bad index, non-finite z.
[[nodiscard]] gs::core::Result<void> set_vertex_z(PolylineFeature& polyline,
                                                  std::size_t vertex_index, double z);

// Generic attribute setter for polylines. NEVER touches vertex Z values,
// including when name == "ZLEVEL".
[[nodiscard]] gs::core::Result<void> set_attribute(PolylineFeature& polyline,
                                                   std::string_view name, AttributeValue value);

// --- Polygon / 3D Polygon constructors ---------------------------------------
// 2D polygon: >= 3 vertices, has_z = false, id "Polygon". A supplied trailing
// duplicate of the first vertex is dropped (ring is implicitly closed).
[[nodiscard]] gs::core::Result<PolygonFeature> make_polygon(
    std::span<const gs::core::Point2D> vertices);

// 3D polygon: >= 3 vertices, has_z = true, id "3D Polygon".
[[nodiscard]] gs::core::Result<PolygonFeature> make_polygon3d(
    std::span<const gs::core::Point3D> vertices);

// Set vertex Z on a 3D polygon. Never touches the attribute table.
[[nodiscard]] gs::core::Result<void> set_vertex_z(PolygonFeature& polygon,
                                                  std::size_t vertex_index, double z);

// Generic attribute setter for polygons. NEVER touches vertex Z values.
[[nodiscard]] gs::core::Result<void> set_attribute(PolygonFeature& polygon,
                                                   std::string_view name, AttributeValue value);

// --- Rectangle / Rounded rectangle -------------------------------------------
struct RectOptions {
    bool from_center{false};  // corner_a is the centre; corner_b is a corner offset
    bool square{false};       // force equal width and height (CTRL drag)
    double corner_radius{0.0};        // > 0 => rounded rectangle
    int corner_arc_segments{kDefaultCornerArcSegments};  // segments per 90° corner arc
};

// Rectangle (object id "Rectangle", 2D PolygonFeature, CCW starting at the
// lower-left corner).
//  * corner-to-corner: bounding box of corner_a and corner_b.
//  * square: side = max(|dx|, |dy|), keeping the drag direction.
//  * from_center: corner_a is the centre, half extents = |corner_b - corner_a|;
//    square: half extents = max(|dx|, |dy|).
//  * corner_radius > 0 produces a rounded rectangle (clamped to the smaller
//    half extent, so radius == min(hx,hy) yields a stadium / circle).
[[nodiscard]] gs::core::Result<PolygonFeature> make_rectangle(gs::core::Point2D corner_a,
                                                              gs::core::Point2D corner_b,
                                                              RectOptions options = {});

// Convenience wrapper: make_rectangle with a positive corner radius.
[[nodiscard]] gs::core::Result<PolygonFeature> make_rounded_rectangle(
    gs::core::Point2D corner_a, gs::core::Point2D corner_b, double corner_radius,
    bool from_center = false, int corner_arc_segments = kDefaultCornerArcSegments);

// --- Ellipse / Circle --------------------------------------------------------
struct EllipseOptions {
    bool from_center{false};  // corner_a is the centre; corner_b is a corner offset
    bool circle{false};       // force a circle (CTRL drag)
    int segments{kEllipseDefaultSegments};  // vertices, >= 3
};

// Ellipse (object id "Ellipse", 2D PolygonFeature, CCW starting at the +X
// extreme of the bounding box). corner-to-corner describes the bounding box;
// from_center describes centre + half extents; circle radius = max(|dx|,|dy|).
[[nodiscard]] gs::core::Result<PolygonFeature> make_ellipse(gs::core::Point2D corner_a,
                                                            gs::core::Point2D corner_b,
                                                            EllipseOptions options = {});

// --- Range Ring --------------------------------------------------------------
struct RangeRingSpec {
    gs::core::Point2D center{};
    double radius{1.0};           // first ring radius; for squares: half side length
    int ring_count{1};            // [1, 100]
    bool rings_as_squares{false}; // circles when false, concentric squares when true
    bool show_center{true};       // centre symbol visible
    int circle_segments{kRangeRingDefaultCircleSegments};  // polygonization, >= 3
};

struct RangeRing {
    int number{1};        // 1-based ring number: radius == number * base radius
    double radius{0.0};   // exact ring radius (circle) / half side length (square)
    bool as_square{false};
    // Ring boundary, CCW, no repeated closing vertex. Circles start at angle 0
    // (+X direction); squares start at the lower-left corner (cx-r, cy-r).
    std::vector<gs::core::Point2D> vertices{};

    // Analytic area: pi*r^2 (circle) or (2r)^2 = 4r^2 (square).
    [[nodiscard]] double area() const noexcept;
    // Analytic perimeter: 2*pi*r (circle) or 8r (square).
    [[nodiscard]] double perimeter() const noexcept;
};

struct RangeRingGeometry {
    std::string id{"Range Ring"};
    gs::core::Point2D center{};
    double radius{1.0};           // first (smallest) ring radius
    int ring_count{1};
    bool rings_as_squares{false};
    bool show_center{true};
    // Paint order, bottom -> top: largest ring first (number == ring_count),
    // smallest ring last (number == 1).
    std::vector<RangeRing> rings{};
};

// Build exact concentric range-ring geometry. Validation:
//  * centre finite, radius finite and > 0;
//  * ring_count in [kRangeRingMinRings, kRangeRingMaxRings] (1..100);
//  * circle_segments in [3, kMaxPrimitiveSegments] (only used for circles).
[[nodiscard]] gs::core::Result<RangeRingGeometry> make_range_ring(const RangeRingSpec& spec);

}  // namespace gs::geom
