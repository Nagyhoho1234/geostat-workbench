// =============================================================================
//  tests/unit/test_t-005.cpp — gs_core 4-tier MapCoordinatePipeline and
//  PageTransform2D (T-005, Doc 02 §2.4, Ch. 22, Ch. 30).
//
//  Verification gate: exact Scale -> Shear -> Rotate -> Translate matrix order
//  and planar-2D guard tests.
// =============================================================================

#include <gs/core/coords.hpp>
#include <gs/core/types.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

using namespace gs::core;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kTol = 1e-12;

bool near(double a, double b, double tol = 1e-12) { return std::abs(a - b) <= tol; }

bool near_pt(const Point2D& a, const Point2D& b, double tol = 1e-12) {
    return near(a.x, b.x, tol) && near(a.y, b.y, tol);
}

// Hand-computed reference implementation of the page transform, written out
// step by step in the documented order to catch composition-order mistakes.
Point2D reference_page_transform(const PageTransform2D& t, const Point2D& p) {
    // 1. Scale
    double x = p.x * t.x_scale;
    double y = p.y * t.y_scale;
    // 2. Shear: X += shear * Y (Y already scaled)
    x = x + t.shear_dx_dy * y;
    // 3. Rotate CCW by rotation_deg
    const double r = t.rotation_deg * kPi / 180.0;
    const double xr = x * std::cos(r) - y * std::sin(r);
    const double yr = x * std::sin(r) + y * std::cos(r);
    // 4. Translate
    return Point2D{xr + t.x_offset_in, yr + t.y_offset_in};
}

} // namespace

// --- Contract defaults -------------------------------------------------------

TEST_CASE("MapViewParams and MapScaleParams have contract defaults", "[t005][coords]") {
    MapViewParams v;
    REQUIRE(v.projection == ProjectionMode::Orthographic);
    REQUIRE(v.rotation_deg == 0.0);
    REQUIRE(v.tilt_deg == 90.0);
    REQUIRE(v.fov_deg == 45.0);

    MapScaleParams s;
    REQUIRE(s.proportional_xy);
    REQUIRE(s.x_units_per_page_unit == 1.0);
    REQUIRE(s.y_units_per_page_unit == 1.0);
    REQUIRE(s.z_units_per_page_unit == 1.0);

    PageTransform2D p;
    REQUIRE(p.x_offset_in == 0.0);
    REQUIRE(p.y_offset_in == 0.0);
    REQUIRE(p.x_scale == 1.0);
    REQUIRE(p.y_scale == 1.0);
    REQUIRE(p.rotation_deg == 0.0);
    REQUIRE(p.shear_dx_dy == 0.0);
    REQUIRE(p.is_identity());
}

TEST_CASE("default pipeline is planar-2D-tool safe", "[t005][coords][guard]") {
    MapCoordinatePipeline pipe;
    REQUIRE(pipe.is_planar_2d_tool_safe());
    // Zero-size default limits are not valid until real limits are assigned.
    REQUIRE_FALSE(pipe.validate().has_value());
    pipe.limits = BBox2D{-10.0, 10.0, -10.0, 10.0};
    REQUIRE(pipe.validate().has_value());
}

// --- PageTransform2D stage matrices and order --------------------------------

TEST_CASE("PageTransform2D identity matrix maps points unchanged", "[t005][page]") {
    const PageTransform2D t;
    const PageMatrix2D m = t.matrix();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            REQUIRE(m(r, c) == (r == c ? 1.0 : 0.0));
        }
    }
    REQUIRE(near_pt(t.apply({3.5, -2.25}), {3.5, -2.25}));
}

TEST_CASE("PageTransform2D shear is X += shear * Y and leaves Y unchanged",
          "[t005][page][shear]") {
    PageTransform2D t;
    t.shear_dx_dy = 0.5;
    REQUIRE(near_pt(t.apply({2.0, 4.0}), {4.0, 4.0}));
    REQUIRE(near_pt(t.apply({2.0, -4.0}), {0.0, -4.0}));

    // Ch. 30: shear 1.0 shifts X one inch right per inch up.
    t.shear_dx_dy = 1.0;
    REQUIRE(near_pt(t.apply({0.0, 1.0}), {1.0, 1.0}));
    REQUIRE(near_pt(t.apply({0.0, 0.0}), {0.0, 0.0}));

    const PageMatrix2D m = t.shear_matrix();
    REQUIRE(m(0, 0) == 1.0);
    REQUIRE(m(0, 1) == 1.0);
    REQUIRE(m(1, 0) == 0.0);
    REQUIRE(m(1, 1) == 1.0);
    REQUIRE(near(determinant(m), 1.0));
}

TEST_CASE("PageTransform2D rotation is counterclockwise in degrees", "[t005][page][rotate]") {
    PageTransform2D t;
    t.rotation_deg = 90.0;
    // (1, 0) -> (0, 1) counterclockwise.
    REQUIRE(near_pt(t.apply({1.0, 0.0}), {0.0, 1.0}));
    REQUIRE(near_pt(t.apply({0.0, 1.0}), {-1.0, 0.0}));

    t.rotation_deg = 180.0;
    REQUIRE(near_pt(t.apply({2.0, -3.0}), {-2.0, 3.0}));

    t.rotation_deg = -90.0;  // clockwise
    REQUIRE(near_pt(t.apply({1.0, 0.0}), {0.0, -1.0}));
}

TEST_CASE("PageTransform2D translation offsets in page units", "[t005][page][translate]") {
    PageTransform2D t;
    t.x_offset_in = 1.25;
    t.y_offset_in = -0.75;
    REQUIRE(near_pt(t.apply({0.0, 0.0}), {1.25, -0.75}));
    REQUIRE(near_pt(t.apply({10.0, 20.0}), {11.25, 19.25}));
}

TEST_CASE("PageTransform2D composes in STRICT Scale -> Shear -> Rotate -> Translate order",
          "[t005][page][order]") {
    PageTransform2D t;
    t.x_scale = 2.0;
    t.y_scale = 3.0;
    t.shear_dx_dy = 0.5;
    t.rotation_deg = 30.0;
    t.x_offset_in = 10.0;
    t.y_offset_in = -4.0;

    const Point2D p{1.5, -2.0};

    // Exact matrix product M = T * R * Sh * S.
    const PageMatrix2D expected =
        t.translation_matrix() * t.rotation_matrix() * t.shear_matrix() * t.scale_matrix();
    const PageMatrix2D actual = t.matrix();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            REQUIRE(near(actual(r, c), expected(r, c), kTol));
        }
    }

    // Equals the step-by-step hand reference.
    REQUIRE(near_pt(t.apply(p), reference_page_transform(t, p), 1e-12));

    // Concrete numbers: S(1.5,-2) = (3,-6); Sh -> (3 + 0.5*-6, -6) = (0,-6);
    // R30 -> (0*cos30 - (-6)*sin30, 0*sin30 + (-6)*cos30) = (3, -3*sqrt(3));
    // T -> (13, -4 - 3*sqrt(3)).
    const Point2D out = t.apply(p);
    REQUIRE(near(out.x, 13.0, 1e-12));
    REQUIRE(near(out.y, -4.0 - 3.0 * std::sqrt(3.0), 1e-12));

    // Order matters: a wrong order (e.g. Translate before Rotate) must differ.
    const PageMatrix2D wrong = t.rotation_matrix() * t.translation_matrix() *
                               t.shear_matrix() * t.scale_matrix();
    REQUIRE_FALSE(near(actual(0, 2), wrong(0, 2), 1e-6));
    REQUIRE_FALSE(near(actual(1, 2), wrong(1, 2), 1e-6));

    // Shear must be applied to the already-scaled Y: a common bug is shearing
    // before scaling, which would give X += shear * (y * y_scale) * ... check
    // explicitly that scale precedes shear by comparing against the wrong form.
    PageTransform2D only_shear_scale;
    only_shear_scale.x_scale = 2.0;
    only_shear_scale.y_scale = 3.0;
    only_shear_scale.shear_dx_dy = 0.5;
    // Scale first: x = 2*1 + 0.5*(3*1) = 3.5 ; wrong (shear first) = (1 + 0.5*1)*2 = 3.0
    REQUIRE(near(only_shear_scale.apply({1.0, 1.0}).x, 3.5, 1e-12));
}

TEST_CASE("PageTransform2D pure rotation/translation matrices multiply correctly",
          "[t005][page][order]") {
    // S = I, Sh = I: R * T must equal T applied after R, i.e. translation is
    // NOT rotated.
    PageTransform2D t;
    t.rotation_deg = 90.0;
    t.x_offset_in = 5.0;
    t.y_offset_in = 0.0;
    // Rotate (1,0)->(0,1), then translate -> (5,1). If translate were applied
    // before rotate the result would be (0,6).
    REQUIRE(near_pt(t.apply({1.0, 0.0}), {5.0, 1.0}));
}

// --- Inverse -----------------------------------------------------------------

TEST_CASE("PageTransform2D inverse round-trips and reports singular scale",
          "[t005][page][inverse]") {
    PageTransform2D t;
    t.x_scale = 1.75;
    t.y_scale = 0.5;
    t.shear_dx_dy = 0.3;
    t.rotation_deg = 17.0;
    t.x_offset_in = -2.5;
    t.y_offset_in = 3.25;

    for (const Point2D p : {Point2D{0.0, 0.0}, Point2D{1.0, 2.0}, Point2D{-4.0, 6.5}}) {
        const Point2D q = t.apply(p);
        const auto back = t.apply_inverse(q);
        REQUIRE(back.has_value());
        REQUIRE(near_pt(*back, p, 1e-11));
    }

    const auto inv = t.inverted_matrix();
    REQUIRE(inv.has_value());
    const PageMatrix2D prod = (*inv) * t.matrix();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            REQUIRE(near(prod(r, c), r == c ? 1.0 : 0.0, 1e-11));
        }
    }

    PageTransform2D singular;
    singular.x_scale = 0.0;
    const auto bad = singular.apply_inverse({1.0, 1.0});
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::SingularMatrix);
}

// --- Planar-2D guard ---------------------------------------------------------

TEST_CASE("is_planar_2d_tool_safe rejects every non-planar view/page parameter",
          "[t005][guard]") {
    MapCoordinatePipeline base;
    REQUIRE(base.is_planar_2d_tool_safe());

    MapCoordinatePipeline p = base;
    p.view.projection = ProjectionMode::Perspective;
    REQUIRE_FALSE(p.is_planar_2d_tool_safe());

    p = base;
    p.view.tilt_deg = 30.0;
    REQUIRE_FALSE(p.is_planar_2d_tool_safe());

    p = base;
    p.view.tilt_deg = 89.999;  // outside 1e-6 of 90
    REQUIRE_FALSE(p.is_planar_2d_tool_safe());

    p = base;
    p.view.tilt_deg = 90.0 - 1e-7;  // inside tolerance
    REQUIRE(p.is_planar_2d_tool_safe());

    p = base;
    p.view.rotation_deg = 0.5;
    REQUIRE_FALSE(p.is_planar_2d_tool_safe());

    p = base;
    p.view.rotation_deg = 360.0;  // not equivalent to zero for the guard
    REQUIRE_FALSE(p.is_planar_2d_tool_safe());

    p = base;
    p.page_xform.shear_dx_dy = 1e-6;
    REQUIRE_FALSE(p.is_planar_2d_tool_safe());

    p = base;
    p.page_xform.shear_dx_dy = 1e-10;  // inside 1e-9
    REQUIRE(p.is_planar_2d_tool_safe());

    // Parameters that do not break planarity stay safe.
    p = base;
    p.view.fov_deg = 20.0;
    p.page_xform.x_offset_in = 2.0;
    p.page_xform.y_offset_in = -1.0;
    p.page_xform.x_scale = 1.5;
    p.page_xform.y_scale = 0.75;
    p.page_xform.rotation_deg = 12.0;
    REQUIRE(p.is_planar_2d_tool_safe());
}

// --- Four-tier pipeline ------------------------------------------------------

TEST_CASE("MapCoordinatePipeline maps limit centre to page centre with default params",
          "[t005][pipeline]") {
    MapCoordinatePipeline pipe;
    pipe.limits = BBox2D{0.0, 100.0, 50.0, 150.0};

    const auto centre = pipe.data_to_page({50.0, 100.0});
    REQUIRE(centre.has_value());
    REQUIRE(near_pt(*centre, {0.0, 0.0}));

    // Identity scale: 1 map unit == 1 page unit around the centre.
    const auto corner = pipe.data_to_page({60.0, 110.0});
    REQUIRE(corner.has_value());
    REQUIRE(near_pt(*corner, {10.0, 10.0}));
}

TEST_CASE("MapCoordinatePipeline applies limits -> view -> scale -> page in order",
          "[t005][pipeline][order]") {
    MapCoordinatePipeline pipe;
    pipe.limits = BBox2D{0.0, 200.0, 0.0, 100.0};         // centre (100, 50)
    pipe.view.tilt_deg = 90.0;
    pipe.view.rotation_deg = 90.0;                        // CCW quarter turn
    pipe.scale.proportional_xy = false;
    pipe.scale.x_units_per_page_unit = 10.0;              // 10 map units per inch
    pipe.scale.y_units_per_page_unit = 4.0;
    pipe.page_xform.x_scale = 2.0;
    pipe.page_xform.y_scale = 0.5;
    pipe.page_xform.shear_dx_dy = 0.25;
    pipe.page_xform.rotation_deg = 45.0;
    pipe.page_xform.x_offset_in = 1.0;
    pipe.page_xform.y_offset_in = -2.0;

    const Point2D data{130.0, 70.0};
    // Tier 1: (30, 20)
    // Tier 2: rotate 90 CCW -> (-20, 30)
    // Tier 3: (/10, /4) -> (-2.0, 7.5)
    // Tier 4: PageTransform2D
    const Point2D staged{-2.0, 7.5};
    const Point2D expected = reference_page_transform(pipe.page_xform, staged);

    const auto actual = pipe.data_to_page(data);
    REQUIRE(actual.has_value());
    REQUIRE(near_pt(*actual, expected, 1e-12));

    // Round trip back to data coordinates.
    const auto back = pipe.page_to_data(*actual);
    REQUIRE(back.has_value());
    REQUIRE(near_pt(*back, data, 1e-10));
}

TEST_CASE("MapCoordinatePipeline tilt foreshortens Y by sin(tilt) before rotation",
          "[t005][pipeline][view]") {
    MapCoordinatePipeline pipe;
    pipe.limits = BBox2D{-10.0, 10.0, -10.0, 10.0};
    pipe.view.tilt_deg = 30.0;
    pipe.view.rotation_deg = 0.0;

    const auto p = pipe.data_to_page({0.0, 10.0});
    REQUIRE(p.has_value());
    REQUIRE(near(p->x, 0.0, 1e-12));
    REQUIRE(near(p->y, 10.0 * std::sin(30.0 * kPi / 180.0), 1e-12));  // == 5.0

    // Tilt is not invertible at 0 degrees.
    pipe.view.tilt_deg = 0.0;
    const auto forward = pipe.data_to_page({0.0, 5.0});
    REQUIRE(forward.has_value());
    const auto back = pipe.page_to_data(*forward);
    REQUIRE_FALSE(back.has_value());
    REQUIRE(back.error().code == ErrorCode::SingularMatrix);
}

TEST_CASE("MapCoordinatePipeline proportional_xy makes Y follow X scale",
          "[t005][pipeline][scale]") {
    MapCoordinatePipeline pipe;
    pipe.limits = BBox2D{-10.0, 10.0, -10.0, 10.0};
    pipe.scale.proportional_xy = true;
    pipe.scale.x_units_per_page_unit = 5.0;
    pipe.scale.y_units_per_page_unit = 99.0;  // ignored while proportional

    const auto p = pipe.data_to_page({10.0, 5.0});
    REQUIRE(p.has_value());
    REQUIRE(near(p->x, 2.0, 1e-12));
    REQUIRE(near(p->y, 1.0, 1e-12));
}

TEST_CASE("MapCoordinatePipeline rejects perspective projection in planar mapping",
          "[t005][pipeline][guard]") {
    MapCoordinatePipeline pipe;
    pipe.limits = BBox2D{0.0, 10.0, 0.0, 10.0};
    pipe.view.projection = ProjectionMode::Perspective;

    const auto p = pipe.data_to_page({5.0, 5.0});
    REQUIRE_FALSE(p.has_value());
    REQUIRE(p.error().code == ErrorCode::UnsupportedFormat);

    const auto b = pipe.page_to_data({0.0, 0.0});
    REQUIRE_FALSE(b.has_value());
    REQUIRE(b.error().code == ErrorCode::UnsupportedFormat);
}

TEST_CASE("MapCoordinatePipeline validates parameter ranges", "[t005][pipeline][validate]") {
    MapCoordinatePipeline pipe;
    pipe.limits = BBox2D{0.0, 10.0, 0.0, 10.0};
    REQUIRE(pipe.validate().has_value());

    auto check_invalid = [](MapCoordinatePipeline p) {
        const auto v = p.validate();
        REQUIRE_FALSE(v.has_value());
        REQUIRE(v.error().code == ErrorCode::InvalidArgument);
    };

    { auto p = pipe; p.limits = BBox2D{10.0, 0.0, 0.0, 10.0}; check_invalid(p); }   // xmin > xmax
    { auto p = pipe; p.limits = BBox2D{0.0, 10.0, 5.0, 5.0}; check_invalid(p); }    // zero height
    { auto p = pipe; p.view.rotation_deg = -1.0; check_invalid(p); }
    { auto p = pipe; p.view.rotation_deg = 360.1; check_invalid(p); }
    { auto p = pipe; p.view.tilt_deg = -0.1; check_invalid(p); }
    { auto p = pipe; p.view.tilt_deg = 90.1; check_invalid(p); }
    { auto p = pipe; p.view.fov_deg = 0.5; check_invalid(p); }
    { auto p = pipe; p.view.fov_deg = 161.0; check_invalid(p); }
    { auto p = pipe; p.scale.x_units_per_page_unit = 0.0; check_invalid(p); }
    { auto p = pipe; p.scale.y_units_per_page_unit = -2.0; check_invalid(p); }
    { auto p = pipe; p.scale.z_units_per_page_unit = 0.0; check_invalid(p); }

    // Boundary values are accepted.
    {
        auto p = pipe;
        p.view.rotation_deg = 360.0;
        p.view.tilt_deg = 0.0;
        p.view.fov_deg = 160.0;
        REQUIRE(p.validate().has_value());
        p.view.rotation_deg = 0.0;
        p.view.tilt_deg = 90.0;
        p.view.fov_deg = 1.0;
        REQUIRE(p.validate().has_value());
    }

    // Non-finite input coordinates are rejected at the mapping call.
    const auto bad = pipe.data_to_page({std::nan(""), 1.0});
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("MapCoordinatePipeline Z scale and default scale match Ch. 22 rules",
          "[t005][pipeline][scale]") {
    MapCoordinatePipeline pipe;
    pipe.scale.z_units_per_page_unit = 25.0;
    REQUIRE(pipe.data_z_to_page(100.0) == 4.0);

    // Ch. 22: 60 x 40 map at default proportional scale -> 6 in longest side
    // -> 10 map units per inch, drawn 6 in x 4 in.
    const double upp = MapCoordinatePipeline::default_units_per_page_unit(
        BBox2D{0.0, 60.0, 0.0, 40.0});
    REQUIRE(near(upp, 10.0));
    REQUIRE(near(60.0 / upp, 6.0));
    REQUIRE(near(40.0 / upp, 4.0));

    // Degenerate/zero limits fall back to 1.0 rather than dividing by zero.
    REQUIRE(MapCoordinatePipeline::default_units_per_page_unit(BBox2D{0, 0, 0, 0}) == 1.0);
    REQUIRE(MapCoordinatePipeline::default_units_per_page_unit(BBox2D{0, 10, 0, 10}, 0.0) == 1.0);
}
