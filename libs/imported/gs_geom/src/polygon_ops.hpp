#pragma once
// =============================================================================
//  gs_geom/polygon_ops.hpp — Polygon Booleans, Buffer and Split/Combine
//  Islands & Lakes (Task T-061, Ch. 28 / Doc 02 §3 "gs_geom").
//
//  GEOS-backed planar polygon operations. Every polygon input is a
//  `PolygonFeature` (T-057) whose ring is implicitly closed; a complex polygon
//  (islands / lakes) is represented by `ComplexPolygon` = one outer shell (the
//  island) plus zero or more interior rings (the lakes / holes).
//
//  ---------------------------------------------------------------------------
//  Ch. 28 semantics implemented here:
//
//   * Union of Polygons      — new polygon from the union of the selection.
//                              Contiguous objects become ONE solid region and
//                              intersecting areas are part of the polygon;
//                              disjoint objects form one complex polygon with
//                              several islands. Verified invariant:
//                                  Union(overlap)   -> solid (no hole)
//                                  Combine(overlap) -> hole (the overlap is
//                                                      cut out of the shape).
//   * Intersect Polygons     — the overlapping area common to ALL inputs
//                              ("must include portions of each selected
//                              object"). Disjoint inputs -> empty result.
//                              Overlap in more than one place -> complex
//                              polygon.
//   * Difference of Polygons — new polygons without the overlapping portions
//                              of the selection. Every portion of a selected
//                              polygon overlapped by any other selected polygon
//                              is removed; for two polygons this is the
//                              symmetric difference, and disjoint inputs are
//                              duplicated unchanged (Ch. 28: "creates new
//                              polygons that do not contain overlapping
//                              portions of the selected objects").
//   * Buffer                 — a polygon at a specified distance around
//                              (positive distance) or within (negative
//                              distance) the selected object(s). Number of
//                              buffers >= 1: the first buffer is created at the
//                              distance from the object, every subsequent
//                              buffer at the distance from the previous buffer
//                              polygon. A negative buffer is not created for
//                              points or polylines. With
//                              `combine_overlapping` the buffer polygons are
//                              combined as with Union Polygons (overlapping
//                              buffers merge to one solid polygon, disjoint
//                              buffers form a complex polygon); without it each
//                              object yields its own buffer polygon(s).
//   * Split Islands/Lakes    — break a complex polygon into one simple polygon
//                              per island and per lake (each hole becomes a
//                              new polygon). The original line/fill properties
//                              (here: id and attribute table) are retained.
//   * Combine Islands/Lakes  — combine multiple polygons into a single complex
//                              polygon. Touching / separate polygons become
//                              islands; a polygon completely contained inside
//                              another becomes a lake (hole). Intersecting
//                              portions of the selection are treated as lakes
//                              (holes). The original polygons keep their
//                              geometry; the combined polygon uses the id and
//                              attributes of the lowest (first in z-order)
//                              selected polygon.
//
//  ---------------------------------------------------------------------------
//  Conventions:
//    * Coordinates must be finite (InvalidArgument otherwise).
//    * Output rings are CCW for shells and CW for holes, with no repeated
//      closing vertex (same convention as PolygonFeature). GEOS is normalised
//      before extraction so the output is deterministic.
//    * Polygon sets are flat: a complex polygon (shell + holes) is packed as
//      its shell `PolygonFeature`s, followed by its holes; a collection of
//      complex polygons is `std::vector<ComplexPolygon>`.
//    * Empty result is representable: a zero-area / disjoint operation yields
//      an empty complex polygon (no islands) instead of an error.
// =============================================================================

#include "primitives.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <cstdint>

namespace gs::geom {

// -----------------------------------------------------------------------------
//  Types
// -----------------------------------------------------------------------------

// Boolean operation selector (Doc 02 §3 `boolean_op(BoolOp, ...)`).
enum class BoolOp : std::uint8_t {
    Union = 0,
    Intersect = 1,
    Difference = 2,
};

// A complex polygon: one outer shell plus zero or more holes (lakes). A lake
// may itself contain an island in a general polygon, but this simple
// representation keeps one shell + its immediately contained holes; nested
// islands are represented as additional ComplexPolygon entries.
struct ComplexPolygon {
    PolygonFeature shell{};
    std::vector<PolygonFeature> holes{};

    [[nodiscard]] bool empty() const noexcept { return shell.vertices.empty(); }
    [[nodiscard]] std::size_t ring_count() const noexcept { return holes.size() + (empty() ? 0U : 1U); }
    // Net area = shell area - sum(hole areas), always >= 0.
    [[nodiscard]] double area() const noexcept;
};

// A set of complex polygons (islands with optional lakes).
struct PolygonSet {
    std::vector<ComplexPolygon> polygons{};

    [[nodiscard]] bool empty() const noexcept { return polygons.empty(); }
    [[nodiscard]] std::size_t island_count() const noexcept { return polygons.size(); }
    [[nodiscard]] std::size_t hole_count() const noexcept;
    // Total net area of all polygons.
    [[nodiscard]] double area() const noexcept;
};

// Result of a Buffer operation: one entry per buffer ring / per object.
struct BufferResult {
    // Buffer polygons in creation order. When `combine_overlapping` was set
    // the overlapping buffers were dissolved and this holds the combined
    // polygons; otherwise each object contributes its own buffers.
    std::vector<ComplexPolygon> polygons{};
    // Number of buffers requested per object (>= 1).
    int buffer_count{1};
    double distance{0.0};

    [[nodiscard]] bool empty() const noexcept { return polygons.empty(); }
    // Sum of the net areas of all produced buffer polygons.
    [[nodiscard]] double area() const noexcept;
};

// Direction / style options for buffer construction.
enum class BufferCapStyle : std::uint8_t {
    Round = 0,
    Flat = 1,
    Square = 2,
};

enum class BufferJoinStyle : std::uint8_t {
    Round = 0,
    Mitre = 1,
    Bevel = 2,
};

struct BufferOptions {
    // Distance per buffer ring (same units as the coordinates). Positive =>
    // expand, negative => contract (not created for points or polylines).
    double distance{0.0};
    // Number of concentric buffer rings, >= 1. Ring k is at k * distance
    // from the original object (each built from the previous ring).
    int buffer_count{1};
    // Ch. 28 "Combine overlapping buffer polygons": dissolve overlapping
    // buffers as with Union Polygons.
    bool combine_overlapping{false};
    // Resolution: number of segments per quarter circle (>= 1).
    int quadrant_segments{16};
    BufferCapStyle cap_style{BufferCapStyle::Round};
    BufferJoinStyle join_style{BufferJoinStyle::Round};
    double mitre_limit{5.0};
    // For polygons: keep holes of the buffered polygon (default) or dissolve
    // holes away into a solid shape.
    bool keep_holes{true};
};

// -----------------------------------------------------------------------------
//  Core boolean operations (GEOS-backed)
// -----------------------------------------------------------------------------

// Generic entry point (Doc 02 §3): Boolean operation between two polygon
// sets. Solver errors are reported as ErrorCode::InvalidArgument.
[[nodiscard]] gs::core::Result<PolygonSet> boolean_op(BoolOp op, const PolygonSet& a,
                                                      const PolygonSet& b);

// Convenience overloads on single polygons.
[[nodiscard]] gs::core::Result<PolygonSet> polygon_union(const PolygonFeature& a,
                                                         const PolygonFeature& b);
[[nodiscard]] gs::core::Result<PolygonSet> polygon_intersect(const PolygonFeature& a,
                                                             const PolygonFeature& b);
[[nodiscard]] gs::core::Result<PolygonSet> polygon_difference(const PolygonFeature& a,
                                                              const PolygonFeature& b);

// Union of an arbitrary selection of polygons (Ch. 28 "Union of Polygons"):
// contiguous objects become one solid region; intersecting areas are part of
// the polygon; non-touching objects form one complex polygon with several
// islands. Empty selection => empty PolygonSet.
[[nodiscard]] gs::core::Result<PolygonSet> union_polygons(
    std::span<const PolygonFeature> polygons);

// Intersection of an arbitrary selection: the area common to ALL polygons.
// Fewer than two inputs => InvalidArgument. Disjoint inputs => empty result.
[[nodiscard]] gs::core::Result<PolygonSet> intersect_polygons(
    std::span<const PolygonFeature> polygons);

// Difference of an arbitrary selection (Ch. 28 "Difference of Polygons").
// Every portion of a selected polygon that overlaps any other selected polygon
// is removed, and the surviving pieces are returned together. For two polygons
// this is the symmetric difference; disjoint polygons are duplicated.
// Fewer than two inputs => InvalidArgument.
[[nodiscard]] gs::core::Result<PolygonSet> difference_polygons(
    std::span<const PolygonFeature> polygons);

// -----------------------------------------------------------------------------
//  Buffer (+ / -)
// -----------------------------------------------------------------------------

// Single-object buffer of a polygon. Positive distance expands, negative
// contracts. Returns one ComplexPolygon (possibly empty when a negative
// distance collapses it). `options.buffer_count` > 1 returns the outermost
// (last) ring as the single result; use buffer_polygon_rings for all rings.
[[nodiscard]] gs::core::Result<ComplexPolygon> buffer_polygon(const PolygonFeature& polygon,
                                                              double distance,
                                                              int quadrant_segments = 16);

// Full buffer of a polygon honouring all BufferOptions.
[[nodiscard]] gs::core::Result<BufferResult> buffer_polygon(const PolygonFeature& polygon,
                                                            const BufferOptions& options);

// Buffer of a complex polygon (shell + lakes): the lakes are preserved (and
// offset by the same distance) unless options.keep_holes is false.
[[nodiscard]] gs::core::Result<BufferResult> buffer_polygon(const ComplexPolygon& polygon,
                                                            const BufferOptions& options);

// Multiple concentric buffers of one polygon: entry k (0-based) is at
// (k + 1) * options.distance. A negative distance that collapses the polygon
// stops the sequence (no later rings are produced). Points/polylines are not
// accepted here.
[[nodiscard]] gs::core::Result<BufferResult> buffer_polygon_rings(
    const PolygonFeature& polygon, const BufferOptions& options);

// Buffer of a point (positive distance only -> circle polygon). Negative or
// zero distance => InvalidArgument.
[[nodiscard]] gs::core::Result<BufferResult> buffer_point(gs::core::Point2D point,
                                                          const BufferOptions& options);

// Buffer of a polyline. Positive distance expands; negative distance yields no
// buffer for a polyline (empty result, per Ch. 28), not an error.
[[nodiscard]] gs::core::Result<BufferResult> buffer_polyline(const PolylineFeature& polyline,
                                                             const BufferOptions& options);

// Buffer of a selection of polygons with optional dissolve of overlaps
// (`options.combine_overlapping`). Without combine, each polygon produces its
// own buffer rings in order. With combine, overlapping buffers are united and
// disjoint buffers become islands of a complex polygon.
[[nodiscard]] gs::core::Result<BufferResult> buffer_polygons(
    std::span<const PolygonFeature> polygons, const BufferOptions& options);

// -----------------------------------------------------------------------------
//  Split / Combine Islands & Lakes
// -----------------------------------------------------------------------------

// Split a complex polygon into one simple polygon per island and per lake:
// entry 0 is the shell, entries 1..n are the holes (lakes), each as a plain
// PolygonFeature retaining `complex`'s id and attribute table. Empty input =>
// empty result. Holes are oriented CCW like every other PolygonFeature.
[[nodiscard]] gs::core::Result<std::vector<PolygonFeature>> split_islands_lakes(
    const ComplexPolygon& complex);

// Split every complex polygon of a set into single-ring polygons (flattened).
[[nodiscard]] gs::core::Result<std::vector<PolygonFeature>> split_islands_lakes(
    const PolygonSet& set);

// Combine polygons into a single complex polygon (Ch. 28 "Combine
// Islands/Lakes"):
//   * touching or separate polygons => separate islands (one ComplexPolygon
//     per island);
//   * polygons contained completely inside another => lakes (holes) of the
//     containing island;
//   * intersecting portions of the selection => holes in the complex polygon;
//     i.e. the overlap is cut out ("treated as lakes") — the complement of
//     the verified Union overlap -> solid invariant.
// The original polygons keep their geometry. The result is a PolygonSet of the
// islands; its id/attributes are taken from the first (lowest) selected
// polygon. Empty selection => empty set.
[[nodiscard]] gs::core::Result<PolygonSet> combine_islands_lakes(
    std::span<const PolygonFeature> polygons);

// Combine an explicit shell + holes into a ComplexPolygon after validating
// the rings with GEOS (holes must lie inside the shell; invalid nesting is
// rejected with InvalidArgument).
// Convenience for callers that already hold ring geometry.
[[nodiscard]] gs::core::Result<ComplexPolygon> make_complex_polygon(
    const PolygonFeature& shell, std::span<const PolygonFeature> holes);

// -----------------------------------------------------------------------------
//  Introspection helpers
// -----------------------------------------------------------------------------

// GEOS geometry validity check of a single polygon ring set.
// Returns true when GEOS considers the geometry valid.
[[nodiscard]] bool is_valid_polygon(const PolygonFeature& polygon) noexcept;

// Signed orientation helpers (CCW => true).
[[nodiscard]] bool is_ccw_ring(const PolygonFeature& polygon) noexcept;

}  // namespace gs::geom
