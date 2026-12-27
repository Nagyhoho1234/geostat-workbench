#pragma once
// =============================================================================
//  gs_geom/convert.hpp — Feature conversion engine (Task T-058, Ch. 28).
//
//  All Polyline <-> Polygon <-> Points and 2D <-> 3D conversions defined in
//  Ch. 28 "Converting to 3D Objects" / "Editing Objects":
//
//    * Polyline (or Spline Polyline) -> Polygon   closes the ring implicitly
//    * Polygon -> Polyline                        closed polyline: the first
//                                                 vertex is repeated at the end
//    * Polyline -> Points                         one point per vertex
//    * Points -> Polyline / Points -> 3D Polyline  ordered by list order or
//                                                 sorted attribute values
//    * Polyline -> 3D Polyline / 3D Polyline -> Polyline
//    * Polygon  -> 3D Polygon  / 3D Polygon  -> Polygon
//    * Point    -> 3D Point    / 3D Point    -> Point
//
//  ---------------------------------------------------------------------------
//  Object names (Ch. 28): a default name is replaced by the target default
//  name; a user-assigned (custom) name is always retained.
//
//      Polyline / Spline Polyline  -> Polygon       "Polygon"   ("3D Polygon" if 3D)
//      Polygon                     -> Polyline      "Polyline"  ("3D Polyline" if 3D)
//      Polyline / Spline / 3D      -> Points        "Point"
//      Point                       -> (3D) Polyline "Polyline" / "3D Polyline"
//      Polyline / Spline Polyline  -> 3D Polyline   "3D Polyline"
//      3D Polyline                 -> Polyline      "Polyline"
//      Polygon                     -> 3D Polygon    "3D Polygon"
//      3D Polygon                  -> Polygon       "Polygon"
//
//  Attributes: Polyline<->Polygon, Polyline->Points and Points->Polyline copy
//  the source attribute table. Points->Polyline keeps the attributes (and the
//  custom name) of the LAST point in the resulting connection order.
//
//  Z transfer rules:
//    * Polyline<->Polygon and Polygon/Polyline -> 3D preserve vertex Z.
//    * 3D -> 2D drops the Z column (has_z = false, all vertex z = 0).
//    * 2D -> 3D takes vertex Z from the named numeric attribute when present
//      (Ch. 28 "Copy attribute to Z coordinates"), otherwise from `default_z`.
//    * Polyline -> Points: 3D polyline vertices become 3D points whose
//      Z coordinate AND numeric ZLEVEL attribute equal the vertex Z. Text
//      ZLEVEL attributes are never treated as Z.
//    * Points -> 3D Polyline: Z is copied from the named numeric attribute
//      ("Copy attribute to Z coordinates"), falling back to the point's own
//      Z coordinate when the point is 3D, then to 0.
//
//  Degenerate vertex handling:
//    * Consecutive duplicate vertices are collapsed (full XYZ comparison for
//      3D features, XY for 2D features).
//    * Polyline -> Polygon drops a trailing duplicate of the first vertex, then
//      requires at least 3 distinct vertices after cleanup.
//    * Polygon -> Polyline drops a trailing duplicate of the first vertex, then
//      requires at least 2 distinct vertices after cleanup.
//    * Non-finite coordinates are rejected with ErrorCode::InvalidArgument.
// =============================================================================

#include "primitives.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::geom {

// --- Points -> Polyline sorting (Ch. 28 "Connect Points By") -----------------
enum class PointOrder : std::uint8_t {
    ListOrder = 0,        // draw / list order (bottom -> top)
    SortedAttribute = 1,  // sort by the named attribute values
};

struct PointsToLineOptions {
    PointOrder order{PointOrder::ListOrder};
    // Attribute used when order == SortedAttribute. All-numeric values sort
    // numerically ascending; otherwise values sort alphabetically ascending.
    std::string attribute{};
    // Points -> 3D Polyline: "Copy attribute to Z coordinates".
    bool copy_attribute_to_z{false};
    // Attribute copied to the vertex Z coordinates when copy_attribute_to_z.
    std::string z_attribute{};
};

// 2D -> 3D conversions: Z coordinate source.
struct LineTo3DOptions {
    // Numeric attribute copied to every vertex Z coordinate ("Copy attribute
    // to Z coordinates"). Absent / non-numeric => `default_z` is used (or the
    // source vertex Z when the source is already 3D).
    std::optional<std::string> z_attribute{};
    double default_z{0.0};
};

// --- Polyline <-> Polygon ----------------------------------------------------

// Polyline (2D or 3D) -> Polygon. The ring is closed implicitly.
[[nodiscard]] gs::core::Result<PolygonFeature> polyline_to_polygon(
    const PolylineFeature& polyline);

// Polygon (2D or 3D) -> closed Polyline (first vertex repeated at the end).
[[nodiscard]] gs::core::Result<PolylineFeature> polygon_to_polyline(
    const PolygonFeature& polygon);

// Batch variants: each input feature becomes one output feature, in order.
// Any invalid input fails the whole batch.
[[nodiscard]] gs::core::Result<std::vector<PolygonFeature>> polylines_to_polygons(
    std::span<const PolylineFeature> polylines);
[[nodiscard]] gs::core::Result<std::vector<PolylineFeature>> polygons_to_polylines(
    std::span<const PolygonFeature> polygons);

// --- Polyline <-> Points -----------------------------------------------------

// One point per vertex, in vertex order. 3D polylines yield 3D points (Z and
// numeric ZLEVEL set to the vertex Z). Point attributes are a copy of the
// polyline attributes.
[[nodiscard]] gs::core::Result<std::vector<PointFeature>> polyline_to_points(
    const PolylineFeature& polyline);

// Batch variant: points of all polylines concatenated in input order.
[[nodiscard]] gs::core::Result<std::vector<PointFeature>> polylines_to_points(
    std::span<const PolylineFeature> polylines);

// Two or more points -> single 2D polyline, ordered by `options.order`.
// Result id "Polyline" (or the last point's custom name); attributes from the
// last point in connection order.
[[nodiscard]] gs::core::Result<PolylineFeature> points_to_polyline(
    std::span<const PointFeature> points, PointsToLineOptions options = {});

// Two or more points -> single 3D polyline. Point names are ordered by
// `options.order`; Z is taken from options.z_attribute when
// copy_attribute_to_z, else from the point Z coordinate (2D points => 0).
[[nodiscard]] gs::core::Result<PolylineFeature> points_to_polyline3d(
    std::span<const PointFeature> points, PointsToLineOptions options = {});

// --- 2D <-> 3D ---------------------------------------------------------------

// Polyline -> 3D Polyline. Vertex Z comes from options.z_attribute when the
// attribute is numeric, else from the source vertex Z when the source is
// already 3D, else options.default_z.
[[nodiscard]] gs::core::Result<PolylineFeature> polyline_to_3d(
    const PolylineFeature& polyline, LineTo3DOptions options = {});

// 3D Polyline -> Polyline (Z column removed).
[[nodiscard]] gs::core::Result<PolylineFeature> polyline_to_2d(
    const PolylineFeature& polyline);

// Polygon -> 3D Polygon (same Z rules as polyline_to_3d).
[[nodiscard]] gs::core::Result<PolygonFeature> polygon_to_3d(
    const PolygonFeature& polygon, LineTo3DOptions options = {});

// 3D Polygon -> Polygon (Z column removed).
[[nodiscard]] gs::core::Result<PolygonFeature> polygon_to_2d(
    const PolygonFeature& polygon);

// Point -> 3D Point with Z coordinate `z`; numeric ZLEVEL is set to `z`.
[[nodiscard]] gs::core::Result<PointFeature> point_to_3d(const PointFeature& point,
                                                          double z);

// 3D Point -> 2D Point. The attribute table (including ZLEVEL) is untouched.
[[nodiscard]] gs::core::Result<PointFeature> point_to_2d(const PointFeature& point);

}  // namespace gs::geom
