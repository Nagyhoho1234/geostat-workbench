// =============================================================================
//  tests/unit/test_t-063.cpp — Layout engine (Task T-063, Ch. 30).
//
//  Verification gate:
//    * Exact containment vs intersection block select;
//    * `Size Both` uses the front-most reference object.
//
//  Also covers: 6-parameter Page Transform (via gs::core::PageTransform2D,
//  centred page origin, matrix round-trip), page sizes / orientation /
//  margins, align + distribute (selection box and margins), z-order, hit-test.
// =============================================================================

#include "../../libs/gs_geom/src/layout.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

using namespace gs::geom;
using gs::core::BBox2D;
using gs::core::ErrorCode;
using gs::core::PageTransform2D;
using gs::core::Point2D;

namespace {

constexpr double kTol = 1e-12;

[[nodiscard]] bool near(double a, double b, double tol = 1e-9) {
    return std::abs(a - b) <= tol * std::max(1.0, std::max(std::abs(a), std::abs(b)));
}

[[nodiscard]] bool near_box(const BBox2D& a, const BBox2D& b, double tol = 1e-9) {
    return near(a.xmin, b.xmin, tol) && near(a.xmax, b.xmax, tol) &&
           near(a.ymin, b.ymin, tol) && near(a.ymax, b.ymax, tol);
}

[[nodiscard]] BBox2D box_around(Point2D centre, double w, double h) {
    return BBox2D{centre.x - 0.5 * w, centre.x + 0.5 * w,
                  centre.y - 0.5 * h, centre.y + 0.5 * h};
}

// Object with untransformed bounds of w x h centred on the page centre via the
// given offsets.
[[nodiscard]] LayoutObject make_obj(std::uint64_t id, double cx, double cy, double w, double h) {
    LayoutObject o;
    o.id = id;
    o.name = "obj" + std::to_string(id);
    o.local_bounds = box_around(Point2D{0.0, 0.0}, w, h);
    o.transform.x_offset_in = cx;
    o.transform.y_offset_in = cy;
    return o;
}

}  // namespace

// =============================================================================
//  VERIFICATION GATE 1 — Exact containment vs intersection block select
// =============================================================================

TEST_CASE("BlockSelect: exact containment selects only fully surrounded objects",
          "[t063][block_select][gate]") {
    // Selection rectangle: (0,0) .. (10,10) in page units.
    const BBox2D rect{0.0, 10.0, 0.0, 10.0};

    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, 5.0, 5.0, 2.0, 2.0));    // fully inside
    objs.push_back(make_obj(2, 5.0, 5.0, 10.0, 10.0));  // exactly equal to rect -> contained
    objs.push_back(make_obj(3, 5.0, 5.0, 12.0, 2.0));   // crosses left & right -> not contained
    objs.push_back(make_obj(4, 0.0, 0.0, 2.0, 2.0));    // partially inside at lower-left corner
    objs.push_back(make_obj(5, 20.0, 5.0, 2.0, 2.0));   // completely outside
    objs.push_back(make_obj(6, 2.0, 5.0, 2.0, 2.0));    // touches left edge, inside
    objs.push_back(make_obj(7, -0.5, 5.0, 2.0, 2.0));   // sticks out 0.5 to the left
    objs.push_back(make_obj(8, 5.0, 5.0, 2.0, 10.0));   // equal height, contained vertically

    const auto exact = block_select(objs, rect, BlockSelectMode::ExactContainment);
    // Ids 1, 2 (exact fit), 6 (touching left edge counts as contained), 8.
    std::vector<std::size_t> expected_exact{0, 1, 5, 7};
    REQUIRE(exact == expected_exact);

    // Intersection: anything that overlaps or touches the rect.
    const auto inter = block_select(objs, rect, BlockSelectMode::Intersection);
    std::vector<std::size_t> expected_inter{0, 1, 2, 3, 5, 6, 7};  // all but id 5 (outside)
    REQUIRE(inter == expected_inter);

    // The two modes differ exactly on the partial-overlap objects.
    for (std::size_t idx : inter) {
        const bool in_exact = std::find(exact.begin(), exact.end(), idx) != exact.end();
        if (idx == 2 || idx == 3) REQUIRE_FALSE(in_exact);
    }
}

TEST_CASE("BlockSelect: touching edges and corners count as intersection, not containment",
          "[t063][block_select][gate]") {
    const BBox2D rect{0.0, 5.0, 0.0, 5.0};
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(10, 5.5, 2.5, 1.0, 1.0));  // touches right edge (x=5.0)
    objs.push_back(make_obj(11, 5.5, 5.5, 1.0, 1.0));  // touches corner (5,5)
    objs.push_back(make_obj(12, 6.01, 2.5, 1.0, 1.0)); // gap of 0.51 -> disjoint
    objs.push_back(make_obj(13, 2.5, -0.5, 1.0, 1.0)); // touches bottom edge (y=0)
    objs.push_back(make_obj(14, 2.5, 2.5, 1.0, 1.0));  // strictly inside

    REQUIRE(block_select(objs, rect, BlockSelectMode::ExactContainment) ==
            std::vector<std::size_t>{4});

    const auto inter = block_select(objs, rect, BlockSelectMode::Intersection);
    REQUIRE(inter == std::vector<std::size_t>{0, 1, 3, 4});  // id 12 excluded
}

TEST_CASE("BlockSelect: reversed-drag rectangle is normalized; invisible objects are skipped",
          "[t063][block_select]") {
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, 5.0, 5.0, 2.0, 2.0));
    objs.push_back(make_obj(2, 5.0, 5.0, 2.0, 2.0));
    objs[1].visible = false;  // hidden duplicate inside the same area

    const BBox2D dragged_top_right_first{20.0, 5.0, 20.0, 5.0};
    // Normalizes to (5,5)..(20,20): object 1 at centre (5,5) only touches the
    // corner (6,6) is outside -> not intersected because the object spans
    // (4,4)..(6,6) and the rect starts at (5,5): they overlap at (5..6, 5..6).
    REQUIRE(block_select(objs, dragged_top_right_first, BlockSelectMode::Intersection) ==
            std::vector<std::size_t>{0});
    // But it is not fully contained in the rect.
    REQUIRE(block_select(objs, dragged_top_right_first, BlockSelectMode::ExactContainment)
                .empty());

    // A rect that clearly surrounds both: only the visible one is selected.
    const BBox2D big{4.0, 6.0, 4.0, 6.0};
    const auto contained = block_select(objs, big, BlockSelectMode::ExactContainment);
    REQUIRE(contained == std::vector<std::size_t>{0});
}

TEST_CASE("BlockSelect: non-finite rect selects nothing; empty input is fine",
          "[t063][block_select]") {
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, 0.0, 0.0, 1.0, 1.0));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(block_select(objs, BBox2D{nan, 1.0, 0.0, 1.0}, BlockSelectMode::Intersection).empty());
    REQUIRE(block_select(objs, BBox2D{0.0, 1.0, 0.0, 1.0}, BlockSelectMode::Intersection)
                .size() == 1);
    REQUIRE(block_select(std::span<const LayoutObject>{}, BBox2D{0, 1, 0, 1},
                         BlockSelectMode::Intersection)
                .empty());
}

TEST_CASE("BlockSelect: transformed objects use their page-space bounding box",
          "[t063][block_select]") {
    // Object 1: 2x2 local, scaled x3 -> 6x6 at the centre, rotated 45° would
    // grow the AABB; keep it simple: scale only.
    LayoutObject scaled = make_obj(1, 0.0, 0.0, 2.0, 2.0);
    scaled.transform.x_scale = 3.0;
    scaled.transform.y_scale = 3.0;
    REQUIRE(near_box(object_page_bounds(scaled), BBox2D{-3.0, 3.0, -3.0, 3.0}));

    // Local 2x2 would fit a 4x4 window, scaled 6x6 does not.
    std::vector<LayoutObject> objs{scaled};
    REQUIRE(block_select(objs, BBox2D{-2.0, 2.0, -2.0, 2.0}, BlockSelectMode::ExactContainment)
                .empty());
    REQUIRE(block_select(objs, BBox2D{-2.0, 2.0, -2.0, 2.0}, BlockSelectMode::Intersection) ==
            std::vector<std::size_t>{0});
    REQUIRE(block_select(objs, BBox2D{-3.0, 3.0, -3.0, 3.0}, BlockSelectMode::ExactContainment) ==
            std::vector<std::size_t>{0});
}

// =============================================================================
//  VERIFICATION GATE 2 — Size Both uses the front-most reference object
// =============================================================================

TEST_CASE("SizeBoth: reference is the FRONT-MOST selected object (last in z-order)",
          "[t063][size_to_ref][gate]") {
    // z-order bottom -> top: id 1 (back, 1x1), id 2 (middle, 2x2), id 3 (front, 4x3).
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -4.0, 0.0, 1.0, 1.0));
    objs.push_back(make_obj(2, 0.0, 0.0, 2.0, 2.0));
    objs.push_back(make_obj(3, 4.0, 0.0, 4.0, 3.0));

    const auto result = size_to_reference(objs, SizeTarget::Both);
    REQUIRE(result.has_value());
    REQUIRE(result->reference_index == 2);
    REQUIRE(result->reference_id == 3);
    REQUIRE(result->reference_id == objs.back().id);  // front-most
    REQUIRE(result->resized == 2);
    REQUIRE(near_box(result->reference, BBox2D{2.0, 6.0, -1.5, 1.5}));

    // Every object now has the reference size 4x3.
    for (const LayoutObject& o : objs) {
        const BBox2D b = object_page_bounds(o);
        REQUIRE(near(bounds_width(b), 4.0));
        REQUIRE(near(bounds_height(b), 3.0));
    }
    // The reference itself did not move or change.
    REQUIRE(near_box(object_page_bounds(objs[2]), BBox2D{2.0, 6.0, -1.5, 1.5}));

    // Each resized object keeps its own bounding-box centre.
    REQUIRE(near_box(object_page_bounds(objs[0]), box_around(Point2D{-4.0, 0.0}, 4.0, 3.0)));
    REQUIRE(near_box(object_page_bounds(objs[1]), box_around(Point2D{0.0, 0.0}, 4.0, 3.0)));

    // The reference must be the FRONT object, not the widest one: re-order so
    // the smallest object is in front and verify everything takes ITS size.
    std::swap(objs[0], objs[2]);  // front is now id 1 (1x1 originally, still 4x3 now)
    // Make the new front object 0.5 x 0.25 to see clearly.
    objs[2].transform.x_scale = 0.5;
    objs[2].transform.y_scale = 0.25;
    const auto r2 = size_to_reference(objs, SizeTarget::Both);
    REQUIRE(r2.has_value());
    REQUIRE(r2->reference_id == 1);  // front-most = last element
    for (const LayoutObject& o : objs) {
        const BBox2D b = object_page_bounds(o);
        REQUIRE(near(bounds_width(b), 0.5));
        REQUIRE(near(bounds_height(b), 0.25));
    }
}

TEST_CASE("SizeBoth: Width and Height size only the requested dimension",
          "[t063][size_to_ref]") {
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -4.0, 0.0, 1.0, 5.0));
    objs.push_back(make_obj(2, 4.0, 0.0, 4.0, 3.0));  // reference (front)

    auto w = size_to_reference(objs, SizeTarget::Width);
    REQUIRE(w.has_value());
    REQUIRE(w->reference_id == 2);
    REQUIRE(w->resized == 1);
    BBox2D b = object_page_bounds(objs[0]);
    REQUIRE(near(bounds_width(b), 4.0));   // matched reference width
    REQUIRE(near(bounds_height(b), 5.0));  // own height kept
    REQUIRE(near_box(b, box_around(Point2D{-4.0, 0.0}, 4.0, 5.0)));

    // Reset and test Height.
    objs[0] = make_obj(1, -4.0, 0.0, 1.0, 5.0);
    auto h = size_to_reference(objs, SizeTarget::Height);
    REQUIRE(h.has_value());
    REQUIRE(h->resized == 1);
    b = object_page_bounds(objs[0]);
    REQUIRE(near(bounds_width(b), 1.0));   // own width kept
    REQUIRE(near(bounds_height(b), 3.0));  // matched reference height
    REQUIRE(near_box(b, box_around(Point2D{-4.0, 0.0}, 1.0, 3.0)));
}

TEST_CASE("SizeBoth: no-ops, locked objects, validation", "[t063][size_to_ref]") {
    std::vector<LayoutObject> one;
    one.push_back(make_obj(1, 0.0, 0.0, 1.0, 1.0));
    const auto too_few = size_to_reference(one, SizeTarget::Both);
    REQUIRE_FALSE(too_few.has_value());
    REQUIRE(too_few.error().code == ErrorCode::InvalidArgument);
    REQUIRE(size_to_reference(std::span<LayoutObject>{}, SizeTarget::Both).error().code ==
            ErrorCode::InvalidArgument);

    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -2.0, 0.0, 3.0, 3.0));  // already reference size
    objs.push_back(make_obj(2, 2.0, 0.0, 2.0, 4.0));   // locked, different size
    objs.push_back(make_obj(3, 6.0, 0.0, 3.0, 3.0));   // reference (front)
    objs[1].locked = true;

    const auto r = size_to_reference(objs, SizeTarget::Both);
    REQUIRE(r.has_value());
    REQUIRE(r->reference_id == 3);
    REQUIRE(r->resized == 1);  // the already-equal object is not counted; locked is resized
    REQUIRE(near(bounds_width(object_page_bounds(objs[0])), 3.0));
    // Locked objects can be resized (Ch. 30: locked objects can be resized).
    REQUIRE(near(bounds_width(object_page_bounds(objs[1])), 3.0));
    REQUIRE(near(bounds_height(object_page_bounds(objs[1])), 3.0));
    REQUIRE(near_box(object_page_bounds(objs[1]), box_around(Point2D{2.0, 0.0}, 3.0, 3.0)));

    // Non-finite bounds rejected.
    std::vector<LayoutObject> bad;
    bad.push_back(make_obj(1, 0.0, 0.0, 1.0, 1.0));
    bad.push_back(make_obj(2, 1.0, 0.0, 1.0, 1.0));
    bad[0].local_bounds.xmin = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(size_to_reference(bad, SizeTarget::Both).error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  Page setup: sizes, orientation, margins
// =============================================================================

TEST_CASE("PageSetup: predefined sizes and orientation", "[t063][page]") {
    REQUIRE(page_size_width_in(PageSize::Letter) == 8.5);
    REQUIRE(page_size_height_in(PageSize::Letter) == 11.0);
    REQUIRE(page_size_height_in(PageSize::Legal) == 14.0);
    REQUIRE(page_size_width_in(PageSize::Tabloid) == 11.0);
    REQUIRE(page_size_height_in(PageSize::Tabloid) == 17.0);
    REQUIRE(near(page_size_width_in(PageSize::A4), 210.0 / 25.4));
    REQUIRE(near(page_size_height_in(PageSize::A4), 297.0 / 25.4));

    PageSetup p;
    REQUIRE(p.size == PageSize::Letter);
    REQUIRE(p.orientation == PageOrientation::Portrait);
    REQUIRE(p.width_in() == 8.5);
    REQUIRE(p.height_in() == 11.0);
    REQUIRE(near_box(p.page_bounds(), BBox2D{-4.25, 4.25, -5.5, 5.5}));

    p.orientation = PageOrientation::Landscape;
    REQUIRE(p.width_in() == 11.0);
    REQUIRE(p.height_in() == 8.5);
    REQUIRE(near_box(p.page_bounds(), BBox2D{-5.5, 5.5, -4.25, 4.25}));

    PageSetup custom;
    custom.size = PageSize::Custom;
    custom.custom_width_in = 20.0;
    custom.custom_height_in = 10.0;
    REQUIRE(custom.width_in() == 20.0);
    custom.orientation = PageOrientation::Landscape;
    REQUIRE(custom.width_in() == 10.0);
    REQUIRE(custom.height_in() == 20.0);

    // Validation: zero / negative / non-finite page sizes rejected.
    PageSetup bad;
    bad.size = PageSize::Custom;
    bad.custom_width_in = 0.0;
    REQUIRE(bad.validate().error().code == ErrorCode::InvalidArgument);
    bad.custom_width_in = std::numeric_limits<double>::infinity();
    REQUIRE(bad.validate().error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("Margins: presets and margin box in centred +Y-up coordinates",
          "[t063][page][margins]") {
    const Margins none = Margins::from_preset(MarginPreset::None);
    REQUIRE((none.left == 0.0 && none.right == 0.0 && none.top == 0.0 && none.bottom == 0.0));
    const Margins narrow = Margins::from_preset(MarginPreset::Narrow);
    REQUIRE(narrow.left == 0.25);
    const Margins normal = Margins::from_preset(MarginPreset::Normal);
    REQUIRE((normal.left == 0.5 && normal.bottom == 0.5));
    const Margins wide = Margins::from_preset(MarginPreset::Wide);
    REQUIRE(wide.top == 1.0);

    PageSetup p;  // Letter portrait: [-4.25, 4.25] x [-5.5, 5.5]
    p.margins = Margins{1.0, 0.5, 1.25, 0.75};  // left, right, top, bottom

    // +Y is up: top margin trims ymax, bottom margin trims ymin.
    const BBox2D mb = p.margin_box();
    REQUIRE(near(mb.xmin, -4.25 + 1.0));
    REQUIRE(near(mb.xmax, 4.25 - 0.5));
    REQUIRE(near(mb.ymax, 5.5 - 1.25));
    REQUIRE(near(mb.ymin, -5.5 + 0.75));
    REQUIRE(p.validate().has_value());

    // Landing page: US Letter in landscape: 11 x 8.5, margins 0.25 all round.
    PageSetup land;
    land.orientation = PageOrientation::Landscape;
    land.apply_margin_preset(MarginPreset::Narrow);
    REQUIRE(near(land.margin_box().xmax, 5.5 - 0.25));
    REQUIRE(near(land.margin_box().ymax, 4.25 - 0.25));

    // Invalid margins: negative, non-finite, or larger than the page.
    PageSetup bad = p;
    bad.margins.left = -0.1;
    REQUIRE(bad.validate().error().code == ErrorCode::InvalidArgument);
    bad = p;
    bad.margins.top = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(bad.validate().error().code == ErrorCode::InvalidArgument);
    bad = p;
    bad.margins.left = 3.0;
    bad.margins.right = 3.0;  // 6.0 >= 8.5 -> no drawable width? 8.5-6=2.5 ok
    REQUIRE(bad.validate().has_value());
    bad.margins.right = 4.0;  // 7.0 < 8.5 still ok
    REQUIRE(bad.validate().has_value());
    bad.margins.right = 5.5;  // 8.5 - 8.5 = 0 -> invalid
    REQUIRE(bad.validate().error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  6-parameter Page Transform
// =============================================================================

TEST_CASE("Object page bounds: identity transform centres the object on the page",
          "[t063][transform]") {
    LayoutObject o;
    o.local_bounds = box_around(Point2D{0.0, 0.0}, 2.0, 1.0);
    const BBox2D b = object_page_bounds(o);
    REQUIRE(near_box(b, BBox2D{-1.0, 1.0, -0.5, 0.5}));  // centred on page centre
    REQUIRE(near(bounds_width(b), 2.0));
    REQUIRE(near(bounds_height(b), 1.0));
    REQUIRE(near(bounds_center(b).x, 0.0));
    REQUIRE(near(bounds_center(b).y, 0.0));
}

TEST_CASE("Object page bounds follow the STRICT Scale -> Shear -> Rotate -> Translate order",
          "[t063][transform]") {
    // Local rectangle 0..2 x 0..4 (NOT centred) so order mistakes show up.
    LayoutObject o;
    o.local_bounds = BBox2D{0.0, 2.0, 0.0, 4.0};
    o.transform.x_scale = 2.0;
    o.transform.y_scale = 3.0;
    o.transform.shear_dx_dy = 0.5;
    o.transform.rotation_deg = 30.0;
    o.transform.x_offset_in = 10.0;
    o.transform.y_offset_in = -4.0;

    // Hand reference (matches test_t-005): S -> Sh -> R(30) -> T.
    auto ref = [](const PageTransform2D& t, Point2D p) {
        const double x1 = p.x * t.x_scale;
        const double y1 = p.y * t.y_scale;
        const double x2 = x1 + t.shear_dx_dy * y1;
        const double r = t.rotation_deg * std::numbers::pi / 180.0;
        const double xr = x2 * std::cos(r) - y1 * std::sin(r);
        const double yr = x2 * std::sin(r) + y1 * std::cos(r);
        return Point2D{xr + t.x_offset_in, yr + t.y_offset_in};
    };
    const Point2D c0 = ref(o.transform, {0.0, 0.0});
    const Point2D c1 = ref(o.transform, {2.0, 0.0});
    const Point2D c2 = ref(o.transform, {2.0, 4.0});
    const Point2D c3 = ref(o.transform, {0.0, 4.0});
    BBox2D expected{c0.x, c0.x, c0.y, c0.y};
    for (const Point2D& c : {c1, c2, c3}) {
        expected.xmin = std::min(expected.xmin, c.x);
        expected.xmax = std::max(expected.xmax, c.x);
        expected.ymin = std::min(expected.ymin, c.y);
        expected.ymax = std::max(expected.ymax, c.y);
    }
    const BBox2D actual = object_page_bounds(o);
    REQUIRE(near_box(actual, expected, 1e-11));

    // Shear alone: X shifts right by shear * Y, Y unchanged.
    LayoutObject s;
    s.local_bounds = BBox2D{0.0, 0.0, 0.0, 2.0};
    s.transform.shear_dx_dy = 1.0;
    REQUIRE(near_box(object_page_bounds(s), BBox2D{0.0, 2.0, 0.0, 2.0}));
    LayoutObject s2;
    s2.local_bounds = BBox2D{0.0, 1.0, 0.0, 1.0};
    s2.transform.shear_dx_dy = 1.0;
    REQUIRE(near_box(object_page_bounds(s2), BBox2D{0.0, 2.0, 0.0, 1.0}));
}

TEST_CASE("set_page_transform validates finite parameters and non-zero scale",
          "[t063][transform]") {
    LayoutObject o;
    o.local_bounds = box_around(Point2D{0, 0}, 1.0, 1.0);

    PageTransform2D t;
    t.x_offset_in = 1.0;
    t.y_offset_in = -2.0;
    t.x_scale = 2.0;
    t.y_scale = 0.5;
    t.rotation_deg = 45.0;
    t.shear_dx_dy = 0.25;
    REQUIRE(validate_page_transform(t).has_value());
    REQUIRE(set_page_transform(o, t).has_value());
    REQUIRE(near(o.transform.rotation_deg, 45.0));

    PageTransform2D bad = t;
    bad.x_scale = 0.0;
    REQUIRE(validate_page_transform(bad).error().code == ErrorCode::SingularMatrix);
    REQUIRE(set_page_transform(o, bad).error().code == ErrorCode::SingularMatrix);
    REQUIRE(near(o.transform.rotation_deg, 45.0));  // unchanged on error

    bad = t;
    bad.rotation_deg = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(validate_page_transform(bad).error().code == ErrorCode::InvalidArgument);
    REQUIRE(set_page_transform(o, bad).error().code == ErrorCode::InvalidArgument);

    // Clear transform ("Identity"): back to page centre, original size.
    reset_page_transform(o);
    REQUIRE(o.transform.is_identity());
    REQUIRE(near_box(object_page_bounds(o), box_around(Point2D{0, 0}, 1.0, 1.0)));
}

TEST_CASE("page_transform_from_matrix round-trips the 6 parameters", "[t063][transform]") {
    const PageTransform2D inputs[] = {
        PageTransform2D{},
        PageTransform2D{10.0, -4.0, 2.0, 3.0, 30.0, 0.5},
        PageTransform2D{-1.5, 2.5, 0.75, 1.25, 135.0, -0.75},
        PageTransform2D{0.0, 0.0, 1.0, 1.0, 300.0, 0.0},
        PageTransform2D{0.25, -0.25, -2.0, 0.5, 90.0, 1.5},  // negative x_scale
    };
    for (const PageTransform2D& t : inputs) {
        const gs::core::PageMatrix2D m = t.matrix();
        const auto back = page_transform_from_matrix(m);
        REQUIRE(back.has_value());
        // Rebuild the matrix from the recovered parameters: identical mapping.
        const gs::core::PageMatrix2D m2 = back->matrix();
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                REQUIRE(near(m(r, c), m2(r, c), 1e-9));
            }
        }
        REQUIRE(back->rotation_deg >= 0.0);
        REQUIRE(back->rotation_deg < 360.0);
    }

    // Non-affine / zero-scale / non-finite matrices are rejected.
    gs::core::PageMatrix2D proj;
    proj.m[2][0] = 0.1;
    REQUIRE(page_transform_from_matrix(proj).error().code == ErrorCode::InvalidArgument);

    gs::core::PageMatrix2D zero;
    zero.m[0][0] = 0.0;
    zero.m[1][0] = 0.0;
    REQUIRE(page_transform_from_matrix(zero).error().code == ErrorCode::SingularMatrix);

    gs::core::PageMatrix2D nanm;
    nanm.m[0][0] = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(page_transform_from_matrix(nanm).error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("move_object translates page bounds rigidly and honours Lock Position",
          "[t063][transform][lock]") {
    // With scale/shear/rotation the translation stage still shifts by exactly
    // (dx, dy) page inches.
    LayoutObject o = make_obj(1, 1.0, 2.0, 2.0, 1.0);
    o.transform.x_scale = 2.0;
    o.transform.y_scale = 0.5;
    o.transform.shear_dx_dy = 0.3;
    o.transform.rotation_deg = 37.0;
    const BBox2D before = object_page_bounds(o);

    REQUIRE(move_object(o, 0.75, -1.25).has_value());
    const BBox2D after = object_page_bounds(o);
    REQUIRE(near(after.xmin, before.xmin + 0.75, 1e-10));
    REQUIRE(near(after.xmax, before.xmax + 0.75, 1e-10));
    REQUIRE(near(after.ymin, before.ymin - 1.25, 1e-10));
    REQUIRE(near(after.ymax, before.ymax - 1.25, 1e-10));

    REQUIRE(move_object(o, std::numeric_limits<double>::quiet_NaN(), 0.0).error().code ==
            ErrorCode::InvalidArgument);

    // Locked object cannot be moved.
    o.locked = true;
    const BBox2D locked_before = object_page_bounds(o);
    const auto r = move_object(o, 1.0, 1.0);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    REQUIRE(near_box(object_page_bounds(o), locked_before));
}

TEST_CASE("rotate_object rotates CCW about the current bounds centre, even when locked",
          "[t063][transform][rotate]") {
    // 4 x 2 rectangle at (2, 1); rotate 90° CCW -> AABB becomes 2 wide x 4 high,
    // centred on the same point.
    LayoutObject o = make_obj(1, 2.0, 1.0, 4.0, 2.0);
    REQUIRE(rotate_object(o, 90.0).has_value());
    REQUIRE(near(o.transform.rotation_deg, 90.0));
    const BBox2D b = object_page_bounds(o);
    REQUIRE(near(bounds_width(b), 2.0, 1e-10));
    REQUIRE(near(bounds_height(b), 4.0, 1e-10));
    REQUIRE(near(bounds_center(b).x, 2.0, 1e-10));
    REQUIRE(near(bounds_center(b).y, 1.0, 1e-10));

    // Rotating back by -90 returns to the original bounds.
    REQUIRE(rotate_object(o, -90.0).has_value());
    REQUIRE(near_box(object_page_bounds(o), box_around(Point2D{2.0, 1.0}, 4.0, 2.0), 1e-10));

    // Locked objects can still be rotated (Ch. 30 Lock Position).
    o.locked = true;
    const BBox2D before = object_page_bounds(o);
    REQUIRE(rotate_object(o, 180.0).has_value());
    const BBox2D after = object_page_bounds(o);
    REQUIRE(near(bounds_center(after).x, bounds_center(before).x, 1e-10));
    REQUIRE(near(bounds_center(after).y, bounds_center(before).y, 1e-10));

    REQUIRE(rotate_object(o, std::numeric_limits<double>::infinity()).error().code ==
            ErrorCode::InvalidArgument);
}

TEST_CASE("set_object_page_bounds hits the target box exactly for axis-aligned, rotated and "
          "sheared objects",
          "[t063][transform][size]") {
    // Axis-aligned, already translated/scaled.
    {
        LayoutObject o = make_obj(1, 3.0, -2.0, 2.0, 1.0);
        o.transform.x_scale = 1.5;
        o.transform.y_scale = 0.5;
        const BBox2D target{-1.0, 3.0, 0.0, 5.0};  // 4 x 5 at (1, 2.5)
        REQUIRE(set_object_page_bounds(o, target).has_value());
        REQUIRE(near_box(object_page_bounds(o), target, 1e-10));
    }
    // Rotated 30°: exact solve for (x_scale, y_scale).
    {
        LayoutObject o = make_obj(2, 0.0, 0.0, 1.0, 0.5);
        o.transform.rotation_deg = 30.0;
        const BBox2D target{-4.0, 2.0, -3.0, 3.0};  // 6 x 6 at (-1, 0)
        REQUIRE(set_object_page_bounds(o, target).has_value());
        REQUIRE(near(o.transform.rotation_deg, 30.0));
        const BBox2D got = object_page_bounds(o);
        REQUIRE(near(got.xmin, target.xmin, 1e-9));
        REQUIRE(near(got.ymin, target.ymin, 1e-9));
        REQUIRE(near(got.ymax, target.ymax, 1e-9));
    }
    // Sheared object: exact solve too.
    {
        LayoutObject o = make_obj(3, 1.0, 1.0, 2.0, 1.0);
        o.transform.shear_dx_dy = 0.75;
        const BBox2D target{-2.0, 1.0, 0.5, 2.5};  // 3 x 2 at (-0.5, 1.5)
        REQUIRE(set_object_page_bounds(o, target).has_value());
        REQUIRE(near(o.transform.shear_dx_dy, 0.75));
        const BBox2D got = object_page_bounds(o);
        REQUIRE(near(got.xmin, target.xmin, 1e-9));
        REQUIRE(near(got.xmax, target.xmax, 1e-9));
        REQUIRE(near(got.ymin, target.ymin, 1e-9));
        REQUIRE(near(got.ymax, target.ymax, 1e-9));
    }
    // Square at 45°: AABB is always square -> multiplicative fallback still
    // yields the requested width == height and correct centre.
    {
        LayoutObject o = make_obj(4, 0.0, 0.0, 2.0, 2.0);
        o.transform.rotation_deg = 45.0;
        const BBox2D target{0.0, 4.0, 0.0, 4.0};  // 4 x 4 at (2, 2)
        REQUIRE(set_object_page_bounds(o, target).has_value());
        const BBox2D got = object_page_bounds(o);
        REQUIRE(near(bounds_width(got), 4.0, 1e-9));
        REQUIRE(near(bounds_height(got), 4.0, 1e-9));
        REQUIRE(near(bounds_center(got).x, 2.0, 1e-9));
        REQUIRE(near(bounds_center(got).y, 2.0, 1e-9));
    }
    // Validation.
    LayoutObject o = make_obj(5, 0.0, 0.0, 1.0, 1.0);
    REQUIRE(set_object_page_bounds(o, BBox2D{0.0, 0.0, 0.0, 1.0}).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(set_object_page_bounds(o, BBox2D{1.0, 0.0, 0.0, 1.0}).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(set_object_page_bounds(o, BBox2D{0.0, 1.0, 0.0,
                                             std::numeric_limits<double>::quiet_NaN()})
                .error()
                .code == ErrorCode::InvalidArgument);
}

TEST_CASE("Selection bounds and box helpers", "[t063][bbox]") {
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -2.0, 0.0, 2.0, 2.0));  // [-3,-1] x [-1,1]
    objs.push_back(make_obj(2, 3.0, 4.0, 2.0, 2.0));   // [2,4] x [3,5]
    REQUIRE(near_box(selection_bounds(objs), BBox2D{-3.0, 4.0, -1.0, 5.0}));
    REQUIRE(near_box(selection_bounds(std::span<const LayoutObject>{}), BBox2D{}));

    // Containment / intersection edge cases.
    const BBox2D a{0.0, 1.0, 0.0, 1.0};
    REQUIRE(bbox_contains(BBox2D{0, 0, 0, 0}, a) == false);  // point box does not contain a
    REQUIRE(bbox_contains(a, BBox2D{0.25, 0.75, 0.25, 0.75}));
    REQUIRE(bbox_contains(a, a));
    REQUIRE_FALSE(bbox_contains(a, BBox2D{0.5, 1.5, 0.0, 1.0}));
    REQUIRE(bbox_intersects(a, BBox2D{1.0, 2.0, 1.0, 2.0}));   // corner touch
    REQUIRE_FALSE(bbox_intersects(a, BBox2D{1.0001, 2.0, 0.0, 1.0}));
    REQUIRE(bbox_contains_point(a, Point2D{0.0, 1.0}));        // on the border
    REQUIRE_FALSE(bbox_contains_point(a, Point2D{-1e-9, 0.5}));
    REQUIRE(near_box(normalized_bbox(BBox2D{5.0, 1.0, 9.0, 2.0}), BBox2D{1.0, 5.0, 2.0, 9.0}));
}

// =============================================================================
//  Align
// =============================================================================

TEST_CASE("Align: six edges of the selection bounding box", "[t063][align]") {
    auto make_set = [] {
        std::vector<LayoutObject> o;
        o.push_back(make_obj(1, -3.0, 0.0, 2.0, 1.0));  // x [-4,-2], y [-0.5,0.5]
        o.push_back(make_obj(2, 0.0, 2.0, 4.0, 2.0));   // x [-2,2],  y [1,3]
        o.push_back(make_obj(3, 5.0, -1.0, 2.0, 4.0));  // x [4,6],   y [-3,1]
        return o;
    };
    // Union box: x [-4, 6], y [-3, 3], centre (1, 0).

    {
        auto o = make_set();
        auto r = align_objects(o, AlignEdge::Left);
        REQUIRE(r.has_value());
        REQUIRE(r->moved == 2);  // object 1 was already at the left edge
        REQUIRE(near_box(r->reference, BBox2D{-4.0, 6.0, -3.0, 3.0}));
        for (const auto& ob : o) REQUIRE(near(object_page_bounds(ob).xmin, -4.0));
    }
    {
        auto o = make_set();
        REQUIRE(align_objects(o, AlignEdge::Right).has_value());
        for (const auto& ob : o) REQUIRE(near(object_page_bounds(ob).xmax, 6.0));
    }
    {
        auto o = make_set();
        REQUIRE(align_objects(o, AlignEdge::CenterX).has_value());
        for (const auto& ob : o) REQUIRE(near(bounds_center(object_page_bounds(ob)).x, 1.0));
    }
    {
        auto o = make_set();
        REQUIRE(align_objects(o, AlignEdge::Top).has_value());
        for (const auto& ob : o) REQUIRE(near(object_page_bounds(ob).ymax, 3.0));
    }
    {
        auto o = make_set();
        REQUIRE(align_objects(o, AlignEdge::Bottom).has_value());
        for (const auto& ob : o) REQUIRE(near(object_page_bounds(ob).ymin, -3.0));
    }
    {
        auto o = make_set();
        REQUIRE(align_objects(o, AlignEdge::Middle).has_value());
        for (const auto& ob : o) REQUIRE(near(bounds_center(object_page_bounds(ob)).y, 0.0));
    }
}

TEST_CASE("Align: to page margins uses the margin box", "[t063][align][margins]") {
    PageSetup page;  // Letter portrait, centred [-4.25,4.25] x [-5.5,5.5]
    page.margins = Margins{1.0, 0.5, 1.25, 0.75};
    // margin box: x [-3.25, 3.75], y [-4.75, 4.25], centre x = 0.25, centre y = -0.25.
    AlignOptions opt;
    opt.align_to_margins = true;
    opt.page = page;

    // One object is enough in margins mode.
    std::vector<LayoutObject> one;
    one.push_back(make_obj(1, -2.0, 0.0, 1.0, 1.0));
    auto left = align_objects(one, AlignEdge::Left, opt);
    REQUIRE(left.has_value());
    REQUIRE(left->moved == 1);
    REQUIRE(near(object_page_bounds(one[0]).xmin, -3.25));
    REQUIRE(near_box(left->reference, page.margin_box()));

    auto right = align_objects(one, AlignEdge::Right, opt);
    REQUIRE(right.has_value());
    REQUIRE(near(object_page_bounds(one[0]).xmax, 3.75));

    auto top = align_objects(one, AlignEdge::Top, opt);
    REQUIRE(top.has_value());
    REQUIRE(near(object_page_bounds(one[0]).ymax, 4.25));

    auto bottom = align_objects(one, AlignEdge::Bottom, opt);
    REQUIRE(bottom.has_value());
    REQUIRE(near(object_page_bounds(one[0]).ymin, -4.75));

    auto cx = align_objects(one, AlignEdge::CenterX, opt);
    REQUIRE(cx.has_value());
    REQUIRE(near(bounds_center(object_page_bounds(one[0])).x, 0.25));

    auto my = align_objects(one, AlignEdge::Middle, opt);
    REQUIRE(my.has_value());
    REQUIRE(near(bounds_center(object_page_bounds(one[0])).y, -0.25));
}

TEST_CASE("Align: validation, locked objects, empty selection, invalid page",
          "[t063][align][lock]") {
    // Empty selection.
    REQUIRE(align_objects(std::span<LayoutObject>{}, AlignEdge::Left).error().code ==
            ErrorCode::InvalidArgument);
    // Bounding-box mode needs >= 2 objects.
    std::vector<LayoutObject> one;
    one.push_back(make_obj(1, 0.0, 0.0, 1.0, 1.0));
    REQUIRE(align_objects(one, AlignEdge::Top).error().code == ErrorCode::InvalidArgument);

    // Locked object is skipped but stays in the union box.
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -2.0, 0.0, 2.0, 2.0));  // [-3,-1]
    objs.push_back(make_obj(2, 2.0, 0.0, 2.0, 2.0));   // [1,3]  <- locked, rightmost
    objs[1].locked = true;
    const BBox2D locked_before = object_page_bounds(objs[1]);
    const auto r = align_objects(objs, AlignEdge::Right);
    REQUIRE(r.has_value());
    REQUIRE(r->skipped_locked == 1);
    REQUIRE(r->moved == 1);
    REQUIRE(near_box(r->reference, BBox2D{-3.0, 3.0, -1.0, 1.0}));
    REQUIRE(near(object_page_bounds(objs[0]).xmax, 3.0));  // aligned to the locked box
    REQUIRE(near_box(object_page_bounds(objs[1]), locked_before));  // untouched

    // Already aligned objects are not counted as moved.
    const auto again = align_objects(objs, AlignEdge::Right);
    REQUIRE(again.has_value());
    REQUIRE(again->moved == 0);

    // Invalid page setup in margins mode is rejected.
    AlignOptions bad_opt;
    bad_opt.align_to_margins = true;
    bad_opt.page.margins.left = 10.0;
    REQUIRE(align_objects(objs, AlignEdge::Left, bad_opt).error().code ==
            ErrorCode::InvalidArgument);

    // Invalid object transform is rejected with InvalidArgument.
    objs[0].transform.x_scale = 0.0;
    REQUIRE(align_objects(objs, AlignEdge::Left).error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  Distribute
// =============================================================================

TEST_CASE("Distribute: horizontal and vertical equal gaps keep extremes fixed",
          "[t063][distribute]") {
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, -5.0, 0.0, 2.0, 1.0));  // [-6,-4]
    o.push_back(make_obj(2, -2.5, 0.0, 1.0, 1.0));  // [-3,-2] (out of order in the span)
    o.push_back(make_obj(3, 0.0, 0.0, 2.0, 1.0));   // [-1, 1]
    o.push_back(make_obj(4, 5.0, 0.0, 2.0, 1.0));   // [4, 6]
    // Order by centre: 1 (-5), 2 (-2.5), 3 (0), 4 (5).
    // Span [-6, 6], widths 2+1+2+2 = 7, gap = (12-7)/3 = 5/3.
    const double gap = 5.0 / 3.0;

    auto r = distribute_objects(o, DistributeAxis::Horizontal);
    REQUIRE(r.has_value());
    REQUIRE(r->moved == 2);
    REQUIRE(near(r->gap, gap));
    REQUIRE(near(object_page_bounds(o[0]).xmin, -6.0));  // first fixed
    REQUIRE(near(object_page_bounds(o[3]).xmax, 6.0));   // last fixed
    REQUIRE(near(object_page_bounds(o[1]).xmin, -4.0 + gap));
    REQUIRE(near(object_page_bounds(o[2]).xmin, -4.0 + gap + 1.0 + gap));
    // Equal gaps between consecutive objects.
    REQUIRE(near(object_page_bounds(o[1]).xmin - object_page_bounds(o[0]).xmax, gap));
    REQUIRE(near(object_page_bounds(o[2]).xmin - object_page_bounds(o[1]).xmax, gap));
    REQUIRE(near(object_page_bounds(o[3]).xmin - object_page_bounds(o[2]).xmax, gap));

    // Vertical: top/bottom outermost fixed, interior gets equal gaps.
    std::vector<LayoutObject> v;
    v.push_back(make_obj(1, 0.0, -4.0, 1.0, 2.0));  // y [-5,-3]
    v.push_back(make_obj(2, 0.0, 0.0, 1.0, 1.0));   // y [-0.5,0.5]
    v.push_back(make_obj(3, 0.0, 5.0, 1.0, 2.0));   // y [4,6]
    // Span [-5, 6] = 11, widths 5, gap = 3.  Middle: ymin = -3 + 3 = 0.
    auto rv = distribute_objects(v, DistributeAxis::Vertical);
    REQUIRE(rv.has_value());
    REQUIRE(rv->moved == 1);
    REQUIRE(near(rv->gap, 3.0));
    REQUIRE(near(object_page_bounds(v[0]).ymin, -5.0));
    REQUIRE(near(object_page_bounds(v[2]).ymax, 6.0));
    REQUIRE(near(object_page_bounds(v[1]).ymin, 0.0));
    REQUIRE(near(object_page_bounds(v[1]).ymax, 1.0));
}

TEST_CASE("Distribute: objects that do not fit overlap equally (negative gap)",
          "[t063][distribute]") {
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, -1.0, 0.0, 4.0, 1.0));  // [-3, 1]
    o.push_back(make_obj(2, 0.0, 0.0, 4.0, 1.0));   // [-2, 2]
    o.push_back(make_obj(3, 1.0, 0.0, 4.0, 1.0));   // [-1, 3]
    // Span [-3, 3] = 6, total widths 12, gap = (6-12)/2 = -3.
    auto r = distribute_objects(o, DistributeAxis::Horizontal);
    REQUIRE(r.has_value());
    REQUIRE(near(r->gap, -3.0));
    const double g0 = object_page_bounds(o[1]).xmin - object_page_bounds(o[0]).xmax;
    const double g1 = object_page_bounds(o[2]).xmin - object_page_bounds(o[1]).xmax;
    REQUIRE(near(g0, -3.0));
    REQUIRE(near(g1, -3.0));
    REQUIRE(near(object_page_bounds(o[0]).xmin, -3.0));
    REQUIRE(near(object_page_bounds(o[2]).xmax, 3.0));
}

TEST_CASE("Distribute: Align to Margins moves every object between the margins",
          "[t063][distribute][margins]") {
    PageSetup page;  // Letter portrait; margins none -> box [-4.25,4.25] x [-5.5,5.5]
    page.margins = Margins{0.0, 0.0, 0.0, 0.0};
    AlignOptions opt;
    opt.align_to_margins = true;
    opt.page = page;

    // Two objects is enough in margins mode.
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, -2.0, 0.0, 1.0, 1.0));
    o.push_back(make_obj(2, 1.0, 0.0, 1.0, 1.0));
    // Margin width 8.5, total widths 2, gap = 6.5.
    auto r = distribute_objects(o, DistributeAxis::Horizontal, opt);
    REQUIRE(r.has_value());
    REQUIRE(r->moved == 2);
    REQUIRE(near(r->gap, 6.5));
    REQUIRE(near(object_page_bounds(o[0]).xmin, -4.25));
    REQUIRE(near(object_page_bounds(o[1]).xmax, 4.25));

    // One object in margins mode is rejected.
    std::vector<LayoutObject> one;
    one.push_back(make_obj(1, 0.0, 0.0, 1.0, 1.0));
    REQUIRE(distribute_objects(one, DistributeAxis::Horizontal, opt).error().code ==
            ErrorCode::InvalidArgument);
    // Two objects without margins mode is rejected (needs >= 3).
    REQUIRE(distribute_objects(o, DistributeAxis::Horizontal).error().code ==
            ErrorCode::InvalidArgument);
    // Empty selection rejected.
    REQUIRE(distribute_objects(std::span<LayoutObject>{}, DistributeAxis::Vertical)
                .error()
                .code == ErrorCode::InvalidArgument);
}

TEST_CASE("Distribute: locked interior object is skipped but still counts in the span",
          "[t063][distribute][lock]") {
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, -5.0, 0.0, 2.0, 1.0));  // [-6,-4]
    o.push_back(make_obj(2, 0.0, 0.0, 1.0, 1.0));   // [-0.5,0.5] locked
    o.push_back(make_obj(3, 0.0, 0.0, 1.0, 1.0));   // [-0.5,0.5]
    o.push_back(make_obj(4, 5.0, 0.0, 2.0, 1.0));   // [4,6]
    o[1].locked = true;
    const BBox2D locked_before = object_page_bounds(o[1]);
    auto r = distribute_objects(o, DistributeAxis::Horizontal);
    REQUIRE(r.has_value());
    REQUIRE(r->skipped_locked == 1);
    REQUIRE(r->moved == 1);
    // Span [-6,6]=12, widths 6, gap = 2. Interior slots: [-4+2, -1+2] -> [-1, 0].
    REQUIRE(near(r->gap, 2.0));
    REQUIRE(near_box(object_page_bounds(o[1]), locked_before));  // locked untouched
    REQUIRE(near(object_page_bounds(o[2]).xmin, 1.0));           // third slot [-4+2+1+2]
}

// =============================================================================
//  Z-order
// =============================================================================

TEST_CASE("Z-order: Bring to Front / Forward / Send to Back / Backward", "[t063][zorder]") {
    // Bottom -> top: 1, 2, 3, 4, 5.
    std::vector<LayoutObject> objs;
    for (std::uint64_t id = 1; id <= 5; ++id) objs.push_back(make_obj(id, 0.0, 0.0, 1.0, 1.0));

    auto ids = [&](const std::vector<std::uint64_t>& order) {
        auto r = apply_z_order(objs, order);
        REQUIRE(r.has_value());
        std::vector<std::uint64_t> out;
        for (const auto& o : *r) out.push_back(o.id);
        return out;
    };
    auto reorder = [&](std::vector<std::uint64_t> sel, ZMove m) {
        auto r = reorder_z(objs, sel, m);
        REQUIRE(r.has_value());
        return *r;
    };

    // Bring to Front: selected go to the front, relative order preserved.
    REQUIRE(reorder({2, 4}, ZMove::BringToFront) ==
            std::vector<std::uint64_t>{1, 3, 5, 2, 4});
    // Send to Back: selected go to the back, relative order preserved.
    REQUIRE(reorder({2, 4}, ZMove::SendToBack) ==
            std::vector<std::uint64_t>{2, 4, 1, 3, 5});
    // Bring Forward: single moves one step toward the front.
    REQUIRE(reorder({2}, ZMove::BringForward) == std::vector<std::uint64_t>{1, 3, 2, 4, 5});
    // Selected at the front already stay.
    REQUIRE(reorder({5}, ZMove::BringForward) == std::vector<std::uint64_t>{1, 2, 3, 4, 5});
    // Send Backward: single moves one step toward the back.
    REQUIRE(reorder({3}, ZMove::SendBackward) == std::vector<std::uint64_t>{1, 3, 2, 4, 5});
    // Selected at the back already stay.
    REQUIRE(reorder({1}, ZMove::SendBackward) == std::vector<std::uint64_t>{1, 2, 3, 4, 5});
    // Contiguous selected block moves as a block by one.
    REQUIRE(reorder({2, 3}, ZMove::BringForward) == std::vector<std::uint64_t>{1, 4, 2, 3, 5});
    REQUIRE(reorder({2, 3}, ZMove::SendBackward) == std::vector<std::uint64_t>{2, 3, 1, 4, 5});
    // Non-contiguous selection moves its highest member one step.
    REQUIRE(reorder({2, 4}, ZMove::BringForward) == std::vector<std::uint64_t>{1, 3, 2, 5, 4});
    REQUIRE(reorder({2, 4}, ZMove::SendBackward) == std::vector<std::uint64_t>{2, 1, 4, 3, 5});

    // Duplicate selected ids collapse; empty selection is a no-op.
    REQUIRE(reorder({2, 2}, ZMove::BringToFront) == std::vector<std::uint64_t>{1, 3, 4, 5, 2});
    REQUIRE(reorder({}, ZMove::BringToFront) == std::vector<std::uint64_t>{1, 2, 3, 4, 5});

    // Unknown id rejected.
    REQUIRE(reorder_z(objs, std::vector<std::uint64_t>{42}, ZMove::BringToFront).error().code ==
            ErrorCode::InvalidArgument);

    // apply_z_order reproduces the requested order and would-carry object data.
    const auto applied = ids(std::vector<std::uint64_t>{5, 3, 1, 4, 2});
    REQUIRE(applied == std::vector<std::uint64_t>{5, 3, 1, 4, 2});

    // Invalid orders: wrong length, unknown, duplicate.
    REQUIRE(apply_z_order(objs, std::vector<std::uint64_t>{1, 2, 3}).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(apply_z_order(objs, std::vector<std::uint64_t>{1, 2, 3, 4, 9}).error().code ==
            ErrorCode::InvalidArgument);
    REQUIRE(apply_z_order(objs, std::vector<std::uint64_t>{1, 2, 3, 4, 4}).error().code ==
            ErrorCode::InvalidArgument);
}

TEST_CASE("Z-order: Size Both picks the front-most after Bring to Front", "[t063][zorder][size]") {
    // Back object 1 is 1x1, front object 2 is 5x5. Bring object 1 to the front
    // and it becomes the Size Both reference.
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -2.0, 0.0, 1.0, 1.0));
    objs.push_back(make_obj(2, 2.0, 0.0, 5.0, 5.0));

    auto order = reorder_z(objs, std::vector<std::uint64_t>{1}, ZMove::BringToFront);
    REQUIRE(order.has_value());
    auto reordered = apply_z_order(objs, *order);
    REQUIRE(reordered.has_value());
    REQUIRE(reordered->back().id == 1);  // front now = id 1

    const auto r = size_to_reference(*reordered, SizeTarget::Both);
    REQUIRE(r.has_value());
    REQUIRE(r->reference_id == 1);
    for (const auto& o : *reordered) {
        REQUIRE(near(bounds_width(object_page_bounds(o)), 1.0));
        REQUIRE(near(bounds_height(object_page_bounds(o)), 1.0));
    }
}

// =============================================================================
//  Hit-test
// =============================================================================

TEST_CASE("Hit-test: front-most visible object and full front-to-back list",
          "[t063][hit_test]") {
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(10, 0.0, 0.0, 4.0, 4.0));  // [-2,2] x [-2,2]  (back)
    objs.push_back(make_obj(11, 1.0, 0.0, 4.0, 4.0));  // [-1,3] x [-2,2]
    objs.push_back(make_obj(12, 1.0, 0.0, 4.0, 4.0));  // hidden duplicate
    objs.push_back(make_obj(13, 0.0, 0.0, 2.0, 2.0));  // [-1,1] x [-1,1]  (front)
    objs[2].visible = false;

    // Centre point: all three visible objects cover (0,0); front-most is index 3.
    const auto all = hit_test_all(objs, Point2D{0.0, 0.0});
    REQUIRE(all == std::vector<std::size_t>{3, 1, 0});  // front -> back, hidden skipped
    const auto top = hit_test(objs, Point2D{0.0, 0.0});
    REQUIRE(top.has_value());
    REQUIRE(*top == 3);
    REQUIRE(objs[*top].id == 13);

    // Point only in the back object: (1.5, 1.5) is outside obj 13 [-1,1]^2 and
    // obj 11 [-1,3]x[-2,2] contains it -> obj 11 is front-most there.
    const auto p2 = hit_test(objs, Point2D{1.5, 1.5});
    REQUIRE(p2.has_value());
    REQUIRE(*p2 == 1);
    REQUIRE(hit_test_all(objs, Point2D{1.5, 1.5}) == std::vector<std::size_t>{1, 0});

    // Point only in the back object: (-1.5, 1.5).
    REQUIRE(hit_test(objs, Point2D{-1.5, 1.5}) == std::optional<std::size_t>{0});

    // Point on the boundary is a hit (inclusive).
    REQUIRE(hit_test(objs, Point2D{1.0, 1.0}) == std::optional<std::size_t>{3});

    // Miss.
    REQUIRE_FALSE(hit_test(objs, Point2D{10.0, 10.0}).has_value());
    REQUIRE(hit_test_all(objs, Point2D{10.0, 10.0}).empty());

    // Non-finite query.
    REQUIRE_FALSE(hit_test(objs, Point2D{std::numeric_limits<double>::quiet_NaN(), 0.0})
                     .has_value());
    REQUIRE(hit_test_all(objs, Point2D{std::numeric_limits<double>::infinity(), 0.0}).empty());

    // Invisible front object is skipped when visible ones exist.
    objs[3].visible = false;
    REQUIRE(hit_test(objs, Point2D{0.0, 0.0}) == std::optional<std::size_t>{1});
    // All invisible -> no hit.
    for (auto& o : objs) o.visible = false;
    REQUIRE_FALSE(hit_test(objs, Point2D{0.0, 0.0}).has_value());
}

TEST_CASE("Hit-test: uses transformed page bounds", "[t063][hit_test]") {
    LayoutObject o = make_obj(1, 0.0, 0.0, 2.0, 2.0);
    o.transform.x_offset_in = 3.0;
    o.transform.y_offset_in = -1.0;
    std::vector<LayoutObject> objs{o};

    REQUIRE(hit_test(objs, Point2D{0.0, 0.0}) == std::nullopt);  // no longer at the origin
    REQUIRE(hit_test(objs, Point2D{3.0, -1.0}) == std::optional<std::size_t>{0});
    REQUIRE(hit_test(objs, Point2D{4.0, 0.0}) == std::optional<std::size_t>{0});  // edge
    REQUIRE(hit_test(objs, Point2D{4.1, 0.0}) == std::nullopt);
}

// =============================================================================
//  Additional edge cases
// =============================================================================

TEST_CASE("SizeBoth: zero-extent reference is rejected in the requested dimension",
          "[t063][size_to_ref][edge]") {
    // Reference (front) is 2 wide x 0 high (degenerate local bounds).
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -2.0, 0.0, 1.0, 1.0));
    LayoutObject flat = make_obj(2, 2.0, 0.0, 2.0, 0.0);
    flat.local_bounds = BBox2D{0.0, 2.0, 0.0, 0.0};
    objs.push_back(flat);

    REQUIRE(size_to_reference(objs, SizeTarget::Both).error().code ==
            ErrorCode::SingularMatrix);
    REQUIRE(size_to_reference(objs, SizeTarget::Height).error().code ==
            ErrorCode::SingularMatrix);
    // Width is still well-defined: the first object takes width 2 and keeps
    // its height 1.
    auto w = size_to_reference(objs, SizeTarget::Width);
    REQUIRE(w.has_value());
    REQUIRE(w->resized == 1);
    REQUIRE(near(bounds_width(object_page_bounds(objs[0])), 2.0));
    REQUIRE(near(bounds_height(object_page_bounds(objs[0])), 1.0));
}

TEST_CASE("SizeBoth: a degenerate non-reference is left untouched and not counted",
          "[t063][size_to_ref][edge]") {
    std::vector<LayoutObject> objs;
    LayoutObject point = make_obj(1, -2.0, 0.0, 0.0, 0.0);
    point.local_bounds = BBox2D{0.0, 0.0, 0.0, 0.0};  // zero width and height
    objs.push_back(point);
    objs.push_back(make_obj(2, 2.0, 0.0, 3.0, 2.0));  // reference

    auto r = size_to_reference(objs, SizeTarget::Both);
    REQUIRE(r.has_value());
    REQUIRE(r->reference_id == 2);
    REQUIRE(r->resized == 0);  // nothing could be resized, no error returned
    REQUIRE(near(object_page_bounds(objs[0]).xmin, -2.0));
}

TEST_CASE("SizeBoth: rotated reference resize preserves rotation and hits the reference AABB",
          "[t063][size_to_ref][edge]") {
    std::vector<LayoutObject> objs;
    objs.push_back(make_obj(1, -3.0, 0.0, 1.0, 1.0));
    LayoutObject ref = make_obj(2, 3.0, 0.0, 2.0, 2.0);
    ref.transform.rotation_deg = 30.0;
    objs.push_back(ref);

    const BBox2D ref_before = object_page_bounds(ref);
    auto r = size_to_reference(objs, SizeTarget::Both);
    REQUIRE(r.has_value());
    REQUIRE(r->reference_id == 2);
    REQUIRE(r->resized == 1);
    // Reference untouched.
    REQUIRE(near_box(object_page_bounds(objs[1]), ref_before, 1e-12));
    // Resized object now has the reference's page-space AABB size, own centre,
    // and its rotation is unchanged (0).
    const BBox2D b = object_page_bounds(objs[0]);
    REQUIRE(near(bounds_width(b), bounds_width(ref_before), 1e-9));
    REQUIRE(near(bounds_height(b), bounds_height(ref_before), 1e-9));
    REQUIRE(near(bounds_center(b).x, -3.0, 1e-9));
    REQUIRE(near(bounds_center(b).y, 0.0, 1e-9));
    REQUIRE(near(objs[0].transform.rotation_deg, 0.0));
}

TEST_CASE("set_object_page_bounds: mirrored object resizes to the exact target box",
          "[t063][transform][edge]") {
    LayoutObject o = make_obj(1, 0.0, 0.0, 2.0, 1.0);
    o.transform.x_scale = -1.0;  // mirrored about the Y axis, 2 x 1 extent unchanged
    REQUIRE(near_box(object_page_bounds(o), BBox2D{-1.0, 1.0, -0.5, 0.5}));
    const BBox2D target{-2.0, 2.0, -1.0, 1.0};  // 4 x 2 at the origin
    REQUIRE(set_object_page_bounds(o, target).has_value());
    // The solver produces positive scales; the target box is hit exactly.
    REQUIRE(near_box(object_page_bounds(o), target, 1e-9));
}

TEST_CASE("Distribute: identical centres keep input order and leave the span intact",
          "[t063][distribute][edge]") {
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, 0.0, 0.0, 1.0, 1.0));
    o.push_back(make_obj(2, 0.0, 0.0, 1.0, 1.0));
    o.push_back(make_obj(3, 0.0, 0.0, 1.0, 1.0));
    // All centres equal: span [-0.5, 0.5] = 1, total widths 3, gap = -1.
    auto r = distribute_objects(o, DistributeAxis::Horizontal);
    REQUIRE(r.has_value());
    REQUIRE(near(r->gap, -1.0));
    REQUIRE(near(object_page_bounds(o[0]).xmin, -0.5));
    REQUIRE(near(object_page_bounds(o[1]).xmin, -0.5 + 0.0));  // cursor = 0.5 + (-1) = -0.5
    REQUIRE(near(object_page_bounds(o[2]).xmax, 0.5));
}

TEST_CASE("Distribute: locked extreme object is reported skipped and never moved",
          "[t063][distribute][edge][lock]") {
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, -5.0, 0.0, 2.0, 1.0));  // locked, left extreme
    o.push_back(make_obj(2, 0.0, 0.0, 1.0, 1.0));
    o.push_back(make_obj(3, 0.0, 0.0, 1.0, 1.0));
    o.push_back(make_obj(4, 5.0, 0.0, 2.0, 1.0));
    o[0].locked = true;
    auto r = distribute_objects(o, DistributeAxis::Horizontal);
    REQUIRE(r.has_value());
    REQUIRE(r->skipped_locked == 1);
    REQUIRE(near(object_page_bounds(o[0]).xmin, -6.0));  // untouched extreme
    REQUIRE(near(object_page_bounds(o[3]).xmax, 6.0));
}

TEST_CASE("Bounds helpers: object_page_bounds ignores inverted local bounds order",
          "[t063][bbox][edge]") {
    LayoutObject o;
    o.local_bounds = BBox2D{2.0, -2.0, 3.0, -3.0};  // xmin > xmax, ymin > ymax
    REQUIRE(near_box(object_page_bounds(o), BBox2D{-2.0, 2.0, -3.0, 3.0}));
}

TEST_CASE("Selection bounds skip objects with an invalid transform",
          "[t063][bbox][edge]") {
    std::vector<LayoutObject> o;
    o.push_back(make_obj(1, -2.0, 0.0, 2.0, 2.0));
    LayoutObject broken = make_obj(2, 9.0, 9.0, 2.0, 2.0);
    broken.transform.x_scale = 0.0;  // singular -> skipped
    o.push_back(broken);
    REQUIRE(near_box(selection_bounds(o), BBox2D{-3.0, -1.0, -1.0, 1.0}));
}
