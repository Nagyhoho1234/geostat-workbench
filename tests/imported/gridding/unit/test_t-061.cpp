// =============================================================================
//  tests/unit/test_t-061.cpp — Polygon Booleans (Union / Intersect /
//  Difference), Buffer (+/-) and Split/Combine Islands & Lakes
//  (Task T-061, Ch. 28).
//
//  Verification gate:
//    * GEOS-backed booleans: Union, Intersect, Difference;
//    * Combine overlap -> hole vs Union overlap -> solid invariant;
//    * Buffer +/- and concentric rings (number of buffers, distance);
//    * Split / Combine islands & lakes round-trips.
// =============================================================================

#include "../../libs/gs_geom/src/polygon_ops.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <vector>
#include <utility>

using namespace gs::geom;
using gs::core::ErrorCode;
using gs::core::Point2D;

namespace {

constexpr double kTol = 1e-9;

[[nodiscard]] bool near(double a, double b, double tol = kTol) {
    return std::abs(a - b) <= tol * std::max(1.0, std::max(std::abs(a), std::abs(b)));
}

[[nodiscard]] PolygonFeature rect(double x0, double y0, double x1, double y1) {
    std::vector<Point2D> pts = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    auto p = make_polygon(pts);
    REQUIRE(p.has_value());
    return *p;
}

// Removed: unused helper.

[[nodiscard]] double total_area(const PolygonSet& s) { return s.area(); }

[[nodiscard]] PolygonSet set_of(const PolygonFeature& p) {
    PolygonSet s;
    ComplexPolygon cp;
    cp.shell = p;
    s.polygons.push_back(std::move(cp));
    return s;
}

}  // namespace

// =============================================================================
//  Union / Intersect / Difference
// =============================================================================

TEST_CASE("T-061 Union of two overlapping squares is solid - no hole", "[t061][boolean]") {
    // 10x10 squares at (0,0)-(10,10) and (5,0)-(15,10): overlap 5x10 area 50.
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(5, 0, 15, 10);
    const PolygonFeature both[2] = {a, b};
    auto u = union_polygons(both);
    REQUIRE(u.has_value());
    REQUIRE(u->polygons.size() == 1);
    const ComplexPolygon& cp = u->polygons[0];
    REQUIRE(cp.holes.empty());
    REQUIRE(cp.ring_count() == 1);
    REQUIRE(near(cp.area(), 150.0, 1e-12));
    REQUIRE(near(total_area(*u), 150.0));
    REQUIRE(near(cp.shell.perimeter(), 50.0));  // union is 0..15 x 0..10 => 2*(15+10)

    // Two-argument boolean_op overloads agree.
    auto u2 = boolean_op(BoolOp::Union, set_of(a), set_of(b));
    REQUIRE(u2.has_value());
    REQUIRE(near(u2->area(), 150.0));
    REQUIRE(u2->hole_count() == 0);

    auto u3 = polygon_union(a, b);
    REQUIRE(u3.has_value());
    REQUIRE(u3->polygons.size() == 1);
    REQUIRE(u3->polygons[0].holes.empty());
    REQUIRE(near(u3->area(), 150.0));
}

TEST_CASE("T-061 Union of disjoint squares gives a complex polygon with two islands",
          "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(20, 0, 30, 10);
    const PolygonFeature both[2] = {a, b};
    auto u = union_polygons(both);
    REQUIRE(u.has_value());
    REQUIRE(u->island_count() == 2);
    REQUIRE(u->hole_count() == 0);
    REQUIRE(near(u->area(), 200.0));

    // Ch. 28: non-touching selection => complex polygon when combined; islands
    // survive the split individually.
    auto split = split_islands_lakes(*u);
    REQUIRE(split.has_value());
    REQUIRE(split->size() == 2);
    for (const PolygonFeature& p : *split) {
        REQUIRE(near(p.area(), 100.0));
        REQUIRE(is_ccw_ring(p));
    }
}

TEST_CASE("T-061 Intersect of two overlapping squares is the overlap rectangle",
          "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(5, 0, 15, 10);
    auto i = polygon_intersect(a, b);
    REQUIRE(i.has_value());
    REQUIRE(i->polygons.size() == 1);
    REQUIRE(near(i->area(), 50.0));
    REQUIRE(i->hole_count() == 0);
    const ComplexPolygon& cp = i->polygons[0];
    REQUIRE(cp.shell.vertex_count() >= 4);

    // Disjoint => empty result (not an error).
    const PolygonFeature c = rect(100, 100, 110, 110);
    auto none = polygon_intersect(a, c);
    REQUIRE(none.has_value());
    REQUIRE(none->empty());

    // Diagonal overlap 5x5 => 25.
    const PolygonFeature d = rect(5, 5, 15, 15);
    auto cross = polygon_intersect(a, d);
    REQUIRE(cross.has_value());
    REQUIRE(near(cross->area(), 25.0));
}

TEST_CASE("T-061 Intersect of three polygons requires the area common to all",
          "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(4, 0, 14, 10);
    const PolygonFeature c = rect(6, 0, 12, 10);
    const PolygonFeature all[3] = {a, b, c};
    auto i = intersect_polygons(all);
    REQUIRE(i.has_value());
    // Common x-range: [6, 10] => 4x10 = 40.
    REQUIRE(near(i->area(), 40.0));

    const PolygonFeature far_away = rect(50, 50, 60, 60);
    const PolygonFeature with_far[2] = {a, far_away};
    auto none = intersect_polygons(with_far);
    REQUIRE(none.has_value());
    REQUIRE(none->empty());

    // A single polygon is not an intersection candidate.
    auto one = intersect_polygons(std::span<const PolygonFeature>(&a, 1));
    REQUIRE_FALSE(one.has_value());
    REQUIRE(one.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-061 Difference of two overlapping squares removes the overlap from both",
          "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(5, 0, 15, 10);

    // Ch. 28: Difference of Polygons on two objects => two polygons without the
    // intersecting area.
    const PolygonFeature both[2] = {a, b};
    auto d = difference_polygons(both);
    REQUIRE(d.has_value());
    REQUIRE(d->island_count() == 2);
    REQUIRE(near(d->area(), 100.0, 1e-9));  // 200 - 2 * 50
    for (const ComplexPolygon& cp : d->polygons) {
        REQUIRE(cp.holes.empty());
        REQUIRE(near(cp.area(), 50.0));
    }

    // Directed set difference: A \ B => 5x10 = 50, one island.
    auto directed = polygon_difference(a, b);
    REQUIRE(directed.has_value());
    REQUIRE(directed->island_count() == 1);
    REQUIRE(near(directed->area(), 50.0));
    auto directed2 = boolean_op(BoolOp::Difference, set_of(a), set_of(b));
    REQUIRE(directed2.has_value());
    REQUIRE(near(directed2->area(), 50.0));

    // A contained in B: A \ B is empty.
    const PolygonFeature inner = rect(2, 2, 4, 4);
    auto gone = polygon_difference(inner, a);
    REQUIRE(gone.has_value());
    REQUIRE(gone->empty());

    // Disjoint: created polygons duplicate the selected objects.
    const PolygonFeature c = rect(50, 0, 60, 10);
    const PolygonFeature disjoint[2] = {a, c};
    auto copy = difference_polygons(disjoint);
    REQUIRE(copy.has_value());
    REQUIRE(copy->island_count() == 2);
    REQUIRE(near(copy->area(), 200.0));
}

TEST_CASE("T-061 Difference of a polygon minus an interior hole creates a lake",
          "[t061][boolean]") {
    // 10x10 square minus centred 2x2 square => complex polygon with one hole.
    const PolygonFeature outer = rect(0, 0, 10, 10);
    const PolygonFeature inner = rect(4, 4, 6, 6);
    const PolygonFeature both[2] = {outer, inner};
    auto d = difference_polygons(both);
    // Symmetric difference: the inner polygon is fully covered by the outer,
    // so it disappears and the result is the 10x10 square with a 2x2 lake.
    REQUIRE(d.has_value());
    REQUIRE(d->island_count() == 1);
    REQUIRE(d->hole_count() == 1);
    REQUIRE(near(d->area(), 96.0));
    const ComplexPolygon* holed = nullptr;
    for (const ComplexPolygon& cp : d->polygons) {
        if (!cp.holes.empty()) holed = &cp;
    }
    REQUIRE(holed != nullptr);
    REQUIRE(holed->holes.size() == 1);
    REQUIRE(near(holed->holes[0].area(), 4.0));
    REQUIRE(near(holed->area(), 96.0));
    // Hole ring is CW (negative area).
    REQUIRE(holed->holes[0].signed_area() < 0.0);
    REQUIRE(is_ccw_ring(holed->shell));
}

TEST_CASE("T-061 Difference with three selected polygons removes overlaps from each",
          "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(4, 0, 14, 10);
    const PolygonFeature c = rect(8, 0, 18, 10);
    const PolygonFeature all[3] = {a, b, c};
    auto d = difference_polygons(all);
    REQUIRE(d.has_value());
    // A\B = 4x10; C\B = 4x10; B minus (A union C) = [4,8] U [10,14]? No:
    // B = [4,14]; A covers [4,10]; C covers [8,14] => B fully covered => none.
    // Result area = 40 + 40 = 80.
    REQUIRE(near(d->area(), 80.0));
    REQUIRE(d->hole_count() == 0);
}

// =============================================================================
//  Verification gate: Combine overlap -> hole vs Union overlap -> solid
// =============================================================================

TEST_CASE("T-061 GATE: Combine overlap->hole vs Union overlap->solid invariant",
          "[t061][gate][combine]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(5, 0, 15, 10);
    const PolygonFeature both[2] = {a, b};

    auto united = union_polygons(both);
    REQUIRE(united.has_value());
    auto combined = combine_islands_lakes(both);
    REQUIRE(combined.has_value());

    // Union: solid, single island, no holes, area = 100 + 100 - 50 = 150.
    REQUIRE(united->island_count() == 1);
    REQUIRE(united->hole_count() == 0);
    REQUIRE(near(united->area(), 150.0));
    REQUIRE(united->polygons[0].holes.empty());

    // Combine: same outer boundary, but the 5x10 overlap is a hole (lake).
    REQUIRE(combined->island_count() == 1);
    REQUIRE(combined->hole_count() == 1);
    const ComplexPolygon& cp = combined->polygons[0];
    REQUIRE(cp.holes.size() == 1);
    REQUIRE(near(cp.holes[0].area(), 50.0));
    // Net area = union area - overlap area = 150 - 50 = 100.
    REQUIRE(near(combined->area(), 100.0));
    // Outer boundary perimeter matches the union shell.
    REQUIRE(near(cp.shell.area(), 150.0));
    // Hole ring is CW.
    REQUIRE(cp.holes[0].signed_area() < 0.0);

    // Invariant restated: combined area + overlap == union area.
    REQUIRE(near(combined->area() + cp.holes[0].area(), united->area()));
}

TEST_CASE("T-061 Combine of contained polygons forms a lake", "[t061][combine]") {
    // A 10x10 square containing a 2x2 square: the inner becomes a lake.
    const PolygonFeature outer = rect(0, 0, 10, 10);
    const PolygonFeature inner = rect(4, 4, 6, 6);
    const PolygonFeature selection[2] = {outer, inner};
    auto combined = combine_islands_lakes(selection);
    REQUIRE(combined.has_value());
    REQUIRE(combined->island_count() == 1);
    REQUIRE(combined->hole_count() == 1);
    const ComplexPolygon& cp = combined->polygons[0];
    REQUIRE(near(cp.shell.area(), 100.0));
    REQUIRE(near(cp.holes[0].area(), 4.0));
    REQUIRE(near(cp.area(), 96.0));

    // Union of the same selection is solid (100), no hole.
    auto united = union_polygons(selection);
    REQUIRE(united.has_value());
    REQUIRE(united->hole_count() == 0);
    REQUIRE(near(united->area(), 100.0));
}

TEST_CASE("T-061 Combine of separate polygons creates islands; touching merges",
          "[t061][combine]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(20, 0, 30, 10);
    const PolygonFeature c = rect(10, 0, 20, 10);  // touches a and b edge-to-edge
    const PolygonFeature separate[2] = {a, b};
    auto comb = combine_islands_lakes(separate);
    REQUIRE(comb.has_value());
    REQUIRE(comb->island_count() == 2);
    REQUIRE(comb->hole_count() == 0);
    REQUIRE(near(comb->area(), 200.0));

    // Touching (shared edge, zero-area overlap) creates no lake.
    const PolygonFeature touching[2] = {a, c};
    auto tc = combine_islands_lakes(touching);
    REQUIRE(tc.has_value());
    REQUIRE(tc->hole_count() == 0);
    REQUIRE(near(tc->area(), 200.0));

    // Identical polygons: the overlap covers the whole shape -> stays solid.
    const PolygonFeature same[2] = {a, a};
    auto id = combine_islands_lakes(same);
    REQUIRE(id.has_value());
    REQUIRE(id->hole_count() == 0);
    REQUIRE(near(id->area(), 100.0));
}

TEST_CASE("T-061 Combine retains the lowest selected polygon's id and attributes",
          "[t061][combine]") {
    PolygonFeature low = rect(0, 0, 10, 10);
    low.id = "Island Group";
    low.attributes.set("Name", AttributeValue::text_value("Lowest"));
    PolygonFeature high = rect(20, 0, 30, 10);
    high.id = "Other";
    const PolygonFeature selection[2] = {low, high};
    auto combined = combine_islands_lakes(selection);
    REQUIRE(combined.has_value());
    REQUIRE(combined->island_count() == 2);
    for (const ComplexPolygon& cp : combined->polygons) {
        REQUIRE(cp.shell.id == "Island Group");
        REQUIRE(cp.shell.attributes.contains("Name"));
    }
    const PolygonFeature only[1] = {low};
    auto single = combine_islands_lakes(only);
    REQUIRE(single.has_value());
    REQUIRE(single->island_count() == 1);
    REQUIRE(single->polygons[0].shell.id == "Island Group");
}

TEST_CASE("T-061 Split Islands & Lakes breaks a complex polygon into simple polygons",
          "[t061][split]") {
    // Build: outer 10x10 with 2x2 lake, plus an island 30..34 at (30,0)-(34,4).
    const PolygonFeature outer = rect(0, 0, 10, 10);
    const PolygonFeature lake = rect(4, 4, 6, 6);
    PolygonFeature island = rect(30, 0, 34, 4);
    PolygonSet complex;
    ComplexPolygon cp;
    cp.shell = outer;
    cp.shell.id = "Complex";
    cp.shell.attributes.set("tag", AttributeValue::numeric(7.0));
    const PolygonFeature holes[1] = {lake};
    auto made = make_complex_polygon(outer, holes);
    REQUIRE(made.has_value());
    cp = *made;
    cp.shell.id = "Complex";
    cp.shell.attributes.set("tag", AttributeValue::numeric(7.0));
    complex.polygons.push_back(cp);
    ComplexPolygon cp2;
    cp2.shell = island;
    cp2.shell.id = "Complex";
    cp2.shell.attributes.set("tag", AttributeValue::numeric(7.0));
    complex.polygons.push_back(cp2);

    REQUIRE(complex.island_count() == 2);
    REQUIRE(complex.hole_count() == 1);

    auto split = split_islands_lakes(complex);
    REQUIRE(split.has_value());
    REQUIRE(split->size() == 3);  // outer + lake + island

    // Every result is a simple CCW polygon.
    for (const PolygonFeature& p : *split) {
        REQUIRE(is_ccw_ring(p));
        REQUIRE(p.vertex_count() == 4);
        REQUIRE(p.id == "Complex");  // name retained from the complex polygon
        REQUIRE(p.attributes.numeric("tag").has_value());
        REQUIRE(near(*p.attributes.numeric("tag"), 7.0));
    }
    // Areas: 100 (shell), 4 (lake), 16 (island).
    std::vector<double> areas;
    for (const PolygonFeature& p : *split) areas.push_back(p.area());
    std::sort(areas.begin(), areas.end());
    REQUIRE(near(areas[0], 4.0));
    REQUIRE(near(areas[1], 16.0));
    REQUIRE(near(areas[2], 100.0));

    // Splitting the single complex polygon gives its shell + lake.
    auto single_split = split_islands_lakes(complex.polygons[0]);
    REQUIRE(single_split.has_value());
    REQUIRE(single_split->size() == 2);
    REQUIRE(near((*single_split)[0].area(), 100.0));
    REQUIRE(near((*single_split)[1].area(), 4.0));

    // Empty complex polygon -> empty result.
    auto none = split_islands_lakes(ComplexPolygon{});
    REQUIRE(none.has_value());
    REQUIRE(none->empty());
}

TEST_CASE("T-061 Split then Combine round-trips to the original complex polygon",
          "[t061][split][combine]") {
    // Two separate squares combined -> two islands -> split -> same islands.
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(40, 0, 46, 8);
    const PolygonFeature selection[2] = {a, b};
    auto combined = combine_islands_lakes(selection);
    REQUIRE(combined.has_value());
    REQUIRE(combined->island_count() == 2);

    auto split = split_islands_lakes(*combined);
    REQUIRE(split.has_value());
    REQUIRE(split->size() == 2);
    REQUIRE(near((*split)[0].area() + (*split)[1].area(), 148.0));

    // Re-combining the split polygons yields the same islands, no holes.
    auto recombined = combine_islands_lakes(*split);
    REQUIRE(recombined.has_value());
    REQUIRE(recombined->island_count() == 2);
    REQUIRE(recombined->hole_count() == 0);
    REQUIRE(near(recombined->area(), 148.0));
}

// =============================================================================
//  Buffer (+ / -)
// =============================================================================

TEST_CASE("T-061 Buffer positive expands a square with rounded corners",
          "[t061][buffer]") {
    const PolygonFeature sq = rect(0, 0, 10, 10);
    auto b = buffer_polygon(sq, 2.0, 32);
    REQUIRE(b.has_value());
    REQUIRE_FALSE(b->empty());
    REQUIRE(b->holes.empty());

    // Analytic area: square + 4 strips (10*2 each) + 4 quarter circles (r=2).
    const double expected = 100.0 + 4.0 * (10.0 * 2.0) + std::numbers::pi * 4.0;
    REQUIRE(near(b->area(), expected, 1e-4));
    // Bounding box grows by the buffer distance on every side.
    double xmin = 1e30, xmax = -1e30, ymin = 1e30, ymax = -1e30;
    for (const Vertex& v : b->shell.vertices) {
        xmin = std::min(xmin, v.x);
        xmax = std::max(xmax, v.x);
        ymin = std::min(ymin, v.y);
        ymax = std::max(ymax, v.y);
    }
    REQUIRE(near(xmin, -2.0, 1e-6));
    REQUIRE(near(xmax, 12.0, 1e-6));
    REQUIRE(near(ymin, -2.0, 1e-6));
    REQUIRE(near(ymax, 12.0, 1e-6));

    // Flat cap / mitre join (square with mitred corners) => exact 14x14 = 196.
    BufferOptions opts;
    opts.distance = 2.0;
    opts.join_style = BufferJoinStyle::Mitre;
    auto m = buffer_polygon(sq, opts);
    REQUIRE(m.has_value());
    REQUIRE(m->polygons.size() == 1);
    REQUIRE(near(m->polygons[0].area(), 196.0, 1e-6));
}

TEST_CASE("T-061 Buffer negative contracts a square; collapses when larger than half-size",
          "[t061][buffer]") {
    const PolygonFeature sq = rect(0, 0, 10, 10);
    auto shrink = buffer_polygon(sq, -2.0, 32);
    REQUIRE(shrink.has_value());
    REQUIRE_FALSE(shrink->empty());
    // GEOS's default (round) join offsets each edge of a square inward by the
    // distance, so the contracted square has exactly 6x6 = 36 area.
    REQUIRE(near(shrink->area(), 36.0, 1e-6));

    BufferOptions opts;
    opts.distance = -2.0;
    opts.join_style = BufferJoinStyle::Mitre;
    auto mitre = buffer_polygon(sq, opts);
    REQUIRE(mitre.has_value());
    REQUIRE(mitre->polygons.size() == 1);
    REQUIRE(near(mitre->polygons[0].area(), 36.0, 1e-6));

    // Over-contraction collapses to nothing (not an error).
    auto gone = buffer_polygon(sq, -6.0, 32);
    REQUIRE(gone.has_value());
    REQUIRE(gone->empty());

    // Buffer of a 10x10 square with a 2x2 lake, expanded by 1: the lake shrinks
    // to nothing (2x2 minus 2 in each direction), leaving a solid rounded shape.
    // Contracting by 1 instead grows the lake to 4x4 inside an 8x8 shell.
    const PolygonFeature outer = rect(0, 0, 10, 10);
    const PolygonFeature hole = rect(4, 4, 6, 6);
    const PolygonFeature holes_ring[1] = {hole};
    auto complex = make_complex_polygon(outer, holes_ring);
    REQUIRE(complex.has_value());
    {
        BufferOptions grow;
        grow.distance = 1.0;
        grow.join_style = BufferJoinStyle::Mitre;
        auto grown = buffer_polygon(*complex, grow);
        REQUIRE(grown.has_value());
        REQUIRE(grown->polygons.size() == 1);
        REQUIRE(grown->polygons[0].holes.empty());
        REQUIRE(near(grown->area(), 144.0, 1e-6));  // 12x12 solid
    }
    {
        BufferOptions shrink_opts;
        shrink_opts.distance = -1.0;
        shrink_opts.join_style = BufferJoinStyle::Mitre;
        auto shrunk = buffer_polygon(*complex, shrink_opts);
        REQUIRE(shrunk.has_value());
        REQUIRE(shrunk->polygons.size() == 1);
        REQUIRE(shrunk->polygons[0].holes.size() == 1);
        REQUIRE(near(shrunk->area(), 64.0 - 16.0, 1e-6));  // 8x8 shell - 4x4 lake
    }
    {
        // keep_holes = false dissolves the lake on the positive buffer.
        BufferOptions dissolve;
        dissolve.distance = 1.0;
        dissolve.keep_holes = false;
        dissolve.join_style = BufferJoinStyle::Mitre;
        auto solid = buffer_polygon(*complex, dissolve);
        REQUIRE(solid.has_value());
        REQUIRE(solid->polygons[0].holes.empty());
    }

    // The same complex polygon arises from (outer - hole) as a boolean: verify
    // the hole-preserving difference contract is consistent with the ring input.
    auto sum = boolean_op(BoolOp::Difference, set_of(outer), set_of(hole));
    REQUIRE(sum.has_value());
    const ComplexPolygon* holed = nullptr;
    for (const ComplexPolygon& cp : sum->polygons) {
        if (!cp.holes.empty()) holed = &cp;
    }
    REQUIRE(holed != nullptr);
    REQUIRE(near(holed->area(), 96.0));
}

TEST_CASE("T-061 Buffer number of buffers builds concentric rings at k * distance",
          "[t061][buffer]") {
    const PolygonFeature sq = rect(0, 0, 10, 10);
    BufferOptions opts;
    opts.distance = 1.0;
    opts.buffer_count = 3;
    opts.join_style = BufferJoinStyle::Mitre;

    auto res = buffer_polygon_rings(sq, opts);
    REQUIRE(res.has_value());
    REQUIRE(res->buffer_count == 3);
    REQUIRE(near(res->distance, 1.0));
    REQUIRE(res->polygons.size() == 3);

    // Mitred square buffers: 12x12, 14x14, 16x16 => 144, 196, 256.
    REQUIRE(near(res->polygons[0].area(), 144.0, 1e-6));
    REQUIRE(near(res->polygons[1].area(), 196.0, 1e-6));
    REQUIRE(near(res->polygons[2].area(), 256.0, 1e-6));

    // Default round joins: radii at distance 1, 2, 3 from the square.
    BufferOptions round;
    round.distance = 1.0;
    round.buffer_count = 2;
    round.quadrant_segments = 32;
    auto rr = buffer_polygon_rings(sq, round);
    REQUIRE(rr.has_value());
    REQUIRE(rr->polygons.size() == 2);
    const double a1 = 100.0 + 4.0 * 10.0 + std::numbers::pi * 1.0 * 1.0;
    const double a2 = 100.0 + 4.0 * 20.0 + std::numbers::pi * 2.0 * 2.0;
    REQUIRE(near(rr->polygons[0].area(), a1, 1e-4));
    REQUIRE(near(rr->polygons[1].area(), a2, 1e-4));
    REQUIRE(rr->polygons[1].area() > rr->polygons[0].area());

    // Invalid counts rejected.
    BufferOptions bad = opts;
    bad.buffer_count = 0;
    auto err = buffer_polygon_rings(sq, bad);
    REQUIRE_FALSE(err.has_value());
    REQUIRE(err.error().code == ErrorCode::InvalidArgument);

    // Non-finite distance rejected.
    BufferOptions nan_opts;
    nan_opts.distance = std::numeric_limits<double>::quiet_NaN();
    auto err2 = buffer_polygon(sq, nan_opts);
    REQUIRE_FALSE(err2.has_value());
    REQUIRE(err2.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-061 Buffer of points and polylines", "[t061][buffer]") {
    BufferOptions opts;
    opts.distance = 5.0;
    opts.quadrant_segments = 64;
    auto circle = buffer_point(Point2D{1.0, 2.0}, opts);
    REQUIRE(circle.has_value());
    REQUIRE(circle->polygons.size() == 1);
    REQUIRE(near(circle->polygons[0].area(), std::numbers::pi * 25.0, 1e-3));  // r = 5
    // Every vertex lies at distance 5 from the centre.
    for (const Vertex& v : circle->polygons[0].shell.vertices) {
        REQUIRE(near(std::hypot(v.x - 1.0, v.y - 2.0), 5.0, 1e-9));
    }

    // Negative distance for a point is invalid.
    BufferOptions neg = opts;
    neg.distance = -1.0;
    auto bad = buffer_point(Point2D{0.0, 0.0}, neg);
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::InvalidArgument);

    // Polyline (0,0)-(10,0): round caps => stadium area = 10*2r + pi r^2.
    std::vector<Point2D> line_pts = {{0.0, 0.0}, {10.0, 0.0}};
    auto line = make_polyline(line_pts);
    REQUIRE(line.has_value());
    BufferOptions lo;
    lo.distance = 2.0;
    lo.quadrant_segments = 64;
    auto stadium = buffer_polyline(*line, lo);
    REQUIRE(stadium.has_value());
    REQUIRE(stadium->polygons.size() == 1);
    REQUIRE(near(stadium->polygons[0].area(), 10.0 * 4.0 + std::numbers::pi * 4.0, 1e-4));

    // Ch. 28: no negative buffer polygon for a polyline -> empty, not an error.
    BufferOptions lneg;
    lneg.distance = -1.0;
    auto none = buffer_polyline(*line, lneg);
    REQUIRE(none.has_value());
    REQUIRE(none->empty());

    // Flat caps: exact 10x4 = 40 rectangle for a horizontal 10-long line r=2.
    BufferOptions flat = lo;
    flat.cap_style = BufferCapStyle::Flat;
    auto rect641 = buffer_polyline(*line, flat);
    REQUIRE(rect641.has_value());
    REQUIRE(rect641->polygons.size() == 1);
    REQUIRE(near(rect641->polygons[0].area(), 40.0, 1e-6));

    // Square caps: extend by r at both ends => 14x4 = 56.
    BufferOptions sq_cap = lo;
    sq_cap.cap_style = BufferCapStyle::Square;
    auto rect_sq = buffer_polyline(*line, sq_cap);
    REQUIRE(rect_sq.has_value());
    REQUIRE(rect_sq->polygons.size() == 1);
    REQUIRE(near(rect_sq->polygons[0].area(), 56.0, 1e-6));
}

TEST_CASE("T-061 Buffer multiple polygons: separate per object vs combine overlapping",
          "[t061][buffer]") {
    // Two squares 10x10 whose 2-wide buffers overlap.
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(14, 0, 24, 10);
    const PolygonFeature both[2] = {a, b};

    BufferOptions opts;
    opts.distance = 2.0;
    opts.quadrant_segments = 32;
    opts.join_style = BufferJoinStyle::Mitre;  // exact square buffers 14x14?

    // Mitre for a square: 2 offset => 14x14 = 196 each.
    auto separate = buffer_polygons(both, opts);
    REQUIRE(separate.has_value());
    REQUIRE(separate->polygons.size() == 2);
    REQUIRE(near(separate->polygons[0].area(), 196.0, 1e-6));
    REQUIRE(near(separate->polygons[1].area(), 196.0, 1e-6));

    // A's buffer covers x in [-2,12]; B's covers x in [12,26] -> they touch at
    // x=12 only. Use distance 3 so they genuinely overlap: A -> [-3,13],
    // B -> [11,27], overlap 2x16 = 32. Union area = 2*256 - 32 = 480.
    opts.distance = 3.0;
    opts.combine_overlapping = true;
    auto combined = buffer_polygons(both, opts);
    REQUIRE(combined.has_value());
    REQUIRE(combined->polygons.size() == 1);
    REQUIRE(combined->polygons[0].holes.empty());
    REQUIRE(near(combined->area(), 480.0, 1e-6));

    // Without combine => two separate buffer polygons of 256 each.
    opts.combine_overlapping = false;
    auto apart = buffer_polygons(both, opts);
    REQUIRE(apart.has_value());
    REQUIRE(apart->polygons.size() == 2);
    REQUIRE(near(apart->area(), 512.0, 1e-6));

    // Disjoint buffers with combine => two islands, no holes.
    const PolygonFeature c = rect(100, 0, 110, 10);
    const PolygonFeature far_pair[2] = {a, c};
    opts.combine_overlapping = true;
    auto islands = buffer_polygons(far_pair, opts);
    REQUIRE(islands.has_value());
    REQUIRE(islands->polygons.size() == 2);
    REQUIRE(islands->polygons[0].holes.empty());
    REQUIRE(near(islands->area(), 512.0, 1e-6));
}

// =============================================================================
//  Validation and edge cases
// =============================================================================

TEST_CASE("T-061 make_complex_polygon validates hole nesting and area", "[t061][complex]") {
    const PolygonFeature outer = rect(0, 0, 10, 10);
    const PolygonFeature hole = rect(4, 4, 6, 6);
    const PolygonFeature holes[1] = {hole};
    auto ok = make_complex_polygon(outer, holes);
    REQUIRE(ok.has_value());
    REQUIRE(ok->holes.size() == 1);
    REQUIRE(near(ok->area(), 96.0));
    REQUIRE(ok->holes[0].signed_area() < 0.0);  // CW hole ring

    // A "hole" that does not lie inside the shell is rejected.
    const PolygonFeature outside = rect(20, 20, 30, 30);
    const PolygonFeature bad_holes[1] = {outside};
    auto bad = make_complex_polygon(outer, bad_holes);
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::InvalidArgument);

    // Split turns the complex polygon into shell + lake (both CCW simple rings).
    auto split = split_islands_lakes(*ok);
    REQUIRE(split.has_value());
    REQUIRE(split->size() == 2);
    REQUIRE(is_ccw_ring((*split)[0]));
    REQUIRE(is_ccw_ring((*split)[1]));
    REQUIRE(near((*split)[0].area(), 100.0));
    REQUIRE(near((*split)[1].area(), 4.0));
}

TEST_CASE("T-061 Identity and symmetry algebra of booleans", "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(5, 0, 15, 10);

    // A union A == A; A intersect A == A; A difference A == empty (on sets).
    const PolygonFeature same[2] = {a, a};
    auto u = union_polygons(same);
    REQUIRE(u.has_value());
    REQUIRE(near(u->area(), 100.0));
    auto i = intersect_polygons(same);
    REQUIRE(i.has_value());
    REQUIRE(near(i->area(), 100.0));
    auto d = difference_polygons(same);
    REQUIRE(d.has_value());
    REQUIRE(d->empty());

    // Commutativity of union and intersect; area additivity identity:
    // area(A) + area(B) == area(A union B) + area(A intersect B).
    auto ab = polygon_union(a, b);
    auto ba = polygon_union(b, a);
    REQUIRE(ab.has_value());
    REQUIRE(ba.has_value());
    REQUIRE(near(ab->area(), ba->area()));

    auto ab_i = polygon_intersect(a, b);
    auto ba_i = polygon_intersect(b, a);
    REQUIRE(ab_i.has_value());
    REQUIRE(ba_i.has_value());
    REQUIRE(near(ab_i->area(), ba_i->area()));

    REQUIRE(near(a.area() + b.area(), ab->area() + ab_i->area()));

    // Difference is not commutative: A\B (50) != B\A (50 here, same area but
    // different locations). Verify corner locations distinguish them.
    auto a_minus_b = polygon_difference(a, b);
    auto b_minus_a = polygon_difference(b, a);
    REQUIRE(a_minus_b.has_value());
    REQUIRE(b_minus_a.has_value());
    REQUIRE(near(a_minus_b->area(), 50.0));
    REQUIRE(near(b_minus_a->area(), 50.0));
    double ax_max = -1e30;
    for (const Vertex& v : a_minus_b->polygons[0].shell.vertices) ax_max = std::max(ax_max, v.x);
    double bx_min = 1e30;
    for (const Vertex& v : b_minus_a->polygons[0].shell.vertices) bx_min = std::min(bx_min, v.x);
    REQUIRE(near(ax_max, 5.0, 1e-9));   // A\B lies in x <= 5
    REQUIRE(near(bx_min, 10.0, 1e-9));  // B\A lies in x >= 10
}

TEST_CASE("T-061 Validation: invalid inputs are rejected with InvalidArgument",
          "[t061][validation]") {
    // Non-finite coordinates.
    PolygonFeature bad;
    bad.vertices = {{0, 0, 0}, {1, std::numeric_limits<double>::infinity(), 0}, {1, 1, 0}};
    auto r = union_polygons(std::span<const PolygonFeature>(&bad, 1));
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::InvalidArgument);

    // Fewer than 3 vertices.
    PolygonFeature too_small;
    too_small.vertices = {{0, 0, 0}, {1, 1, 0}};
    auto r2 = union_polygons(std::span<const PolygonFeature>(&too_small, 1));
    REQUIRE_FALSE(r2.has_value());
    REQUIRE(r2.error().code == ErrorCode::InvalidArgument);

    // Intersect / Difference require at least two polygons.
    const PolygonFeature good = rect(0, 0, 10, 10);
    auto i1 = intersect_polygons(std::span<const PolygonFeature>(&good, 1));
    REQUIRE_FALSE(i1.has_value());
    auto d1 = difference_polygons(std::span<const PolygonFeature>(&good, 1));
    REQUIRE_FALSE(d1.has_value());

    // Empty selections are valid and produce empty sets.
    auto u0 = union_polygons(std::span<const PolygonFeature>());
    REQUIRE(u0.has_value());
    REQUIRE(u0->empty());
    auto c0 = combine_islands_lakes(std::span<const PolygonFeature>());
    REQUIRE(c0.has_value());
    REQUIRE(c0->empty());
    auto b0 = buffer_polygons(std::span<const PolygonFeature>(), BufferOptions{});
    REQUIRE(b0.has_value());
    REQUIRE(b0->empty());

    // Empty polygon set in boolean_op behaves as identity / annihilator.
    const PolygonSet empty_set;
    auto u = boolean_op(BoolOp::Union, empty_set, set_of(good));
    REQUIRE(u.has_value());
    REQUIRE(near(u->area(), 100.0));
    auto inter = boolean_op(BoolOp::Intersect, empty_set, set_of(good));
    REQUIRE(inter.has_value());
    REQUIRE(inter->empty());
    auto diff = boolean_op(BoolOp::Difference, set_of(good), empty_set);
    REQUIRE(diff.has_value());
    REQUIRE(near(diff->area(), 100.0));
    auto diff2 = boolean_op(BoolOp::Difference, empty_set, set_of(good));
    REQUIRE(diff2.has_value());
    REQUIRE(diff2->empty());
}

TEST_CASE("T-061 Boolean output orientation and ring conventions", "[t061][boolean]") {
    const PolygonFeature a = rect(0, 0, 10, 10);
    const PolygonFeature b = rect(5, 0, 15, 10);
    auto u = polygon_union(a, b);
    REQUIRE(u.has_value());
    for (const ComplexPolygon& cp : u->polygons) {
        REQUIRE(is_ccw_ring(cp.shell));
        // No repeated closing vertex: GEOS returns closed rings, we strip it.
        const auto& v = cp.shell.vertices;
        REQUIRE((v.front().x != v.back().x || v.front().y != v.back().y));
    }

    // Point-only intersection (touching at an edge) yields no polygon, no error.
    const PolygonFeature c = rect(10, 0, 20, 10);
    auto touch = polygon_intersect(a, c);
    REQUIRE(touch.has_value());
    REQUIRE(touch->empty());
    auto touch_union = polygon_union(a, c);
    REQUIRE(touch_union.has_value());
    REQUIRE(touch_union->island_count() == 1);
    REQUIRE(near(touch_union->area(), 200.0));

    // is_valid_polygon accepts simple polygons and rejects self-intersecting ones.
    REQUIRE(is_valid_polygon(a));
    PolygonFeature bowtie;
    bowtie.vertices = {{0, 0, 0}, {10, 10, 0}, {10, 0, 0}, {0, 10, 0}};
    REQUIRE_FALSE(is_valid_polygon(bowtie));
}

TEST_CASE("T-061 Intersect overlapping in two places yields a multi-island complex polygon",
          "[t061][boolean]") {
    // An L/U-shaped polygon overlapping a bar in two separate arms.
    // Build U-shape as big square minus middle notch via difference of polygons.
    const PolygonFeature big = rect(0, 0, 10, 10);
    const PolygonFeature notch = rect(2, 4, 8, 10);
    auto u_shape = polygon_difference(big, notch);
    REQUIRE(u_shape.has_value());
    REQUIRE(u_shape->polygons.size() == 1);

    // Intersect with a horizontal bar crossing both legs below the notch.
    const PolygonFeature hbar = rect(0, 1, 10, 3);
    auto inter = boolean_op(BoolOp::Intersect, *u_shape, set_of(hbar));
    REQUIRE(inter.has_value());
    REQUIRE(near(inter->area(), 20.0, 1e-9));

    // Intersect the U-shape with a bar that crosses the notch gap: the bar
    // overlaps the two legs only => two islands.
    const PolygonFeature hbar2 = rect(0, 4, 10, 5);
    auto inter2 = boolean_op(BoolOp::Intersect, *u_shape, set_of(hbar2));
    REQUIRE(inter2.has_value());
    REQUIRE(inter2->island_count() == 2);
    REQUIRE(near(inter2->area(), 4.0, 1e-9));
}

TEST_CASE("T-061 Boolean ops repair self-intersecting input with MakeValid", "[t061][boolean][repair]") {
    // Bow-tie: two 25-unit triangles meeting at (5, 5). Previously GEOS threw a
    // TopologyException; now the input is repaired before the overlay.
    PolygonFeature bowtie;
    bowtie.vertices = {{0, 0, 0}, {10, 10, 0}, {10, 0, 0}, {0, 10, 0}};
    const PolygonFeature far_rect = rect(20, 0, 30, 10);

    auto u = polygon_union(bowtie, far_rect);
    REQUIRE(u.has_value());
    CHECK(near(u->area(), 150.0));

    const std::vector<PolygonFeature> both = {bowtie, far_rect};
    auto u2 = union_polygons(both);
    REQUIRE(u2.has_value());
    CHECK(near(u2->area(), 150.0));

    auto inter = polygon_intersect(bowtie, rect(0, 0, 10, 10));
    REQUIRE(inter.has_value());
    CHECK(near(inter->area(), 50.0));
}

TEST_CASE("T-061 Combine islands/lakes repairs a bow-tie input", "[t061][combine][repair]") {
    PolygonFeature bowtie;
    bowtie.vertices = {{0, 0, 0}, {10, 10, 0}, {10, 0, 0}, {0, 10, 0}};
    const std::vector<PolygonFeature> sel = {bowtie, rect(20, 0, 30, 10)};
    auto combined = combine_islands_lakes(sel);
    REQUIRE(combined.has_value());
    CHECK(near(combined->area(), 150.0));
}
