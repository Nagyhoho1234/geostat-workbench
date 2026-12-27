// =============================================================================
//  gs_geom/layout.cpp â€” Object layout engine (Task T-063, Ch. 30).
//  See layout.hpp for the full behavioural contract.
// =============================================================================

#include "layout.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace gs::geom {

using gs::core::BBox2D;
using gs::core::ErrorCode;
using gs::core::PageMatrix2D;
using gs::core::PageTransform2D;
using gs::core::Point2D;
using gs::core::Result;
using gs::core::Unexpected;

namespace {

constexpr double kEpsDet = 1e-12;
constexpr double kDegToRad = std::numbers::pi / 180.0;
constexpr double kRadToDeg = 180.0 / std::numbers::pi;

[[nodiscard]] bool finite(double v) noexcept { return std::isfinite(v); }

[[nodiscard]] Result<void> invalid(std::string message, std::string detail = {}) {
    return Result<void>(Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

template <typename T>
[[nodiscard]] Result<T> invalid_value(std::string message, std::string detail = {}) {
    return Result<T>(Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

template <typename T>
[[nodiscard]] Result<T> singular_value(std::string message, std::string detail = {}) {
    return Result<T>(Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::SingularMatrix, std::move(message), std::move(detail))});
}

[[nodiscard]] bool approx_equal_scaled(double a, double b, double rel = 1e-9) noexcept {
    return std::abs(a - b) <= rel * std::max({1.0, std::abs(a), std::abs(b)});
}

// Validates a transform: finite parameters, non-zero scales.
[[nodiscard]] Result<void> check_transform(const PageTransform2D& t) {
    if (!finite(t.x_offset_in) || !finite(t.y_offset_in) || !finite(t.x_scale) ||
        !finite(t.y_scale) || !finite(t.rotation_deg) || !finite(t.shear_dx_dy)) {
        return invalid("page transform parameters must be finite");
    }
    if (std::abs(t.x_scale) < kEpsDet || std::abs(t.y_scale) < kEpsDet) {
        return Result<void>(Unexpected<gs::core::Error>{
            gs::core::make_error(ErrorCode::SingularMatrix,
                                 "page transform scale must be non-zero",
                                 "|x_scale| or |y_scale| < 1e-12")});
    }
    return gs::core::ok_result();
}

[[nodiscard]] bool transform_valid(const PageTransform2D& t) noexcept {
    return finite(t.x_offset_in) && finite(t.y_offset_in) && finite(t.x_scale) &&
           finite(t.y_scale) && finite(t.rotation_deg) && finite(t.shear_dx_dy) &&
           std::abs(t.x_scale) >= kEpsDet && std::abs(t.y_scale) >= kEpsDet;
}

// AABB of the four transformed corners of `box`.
[[nodiscard]] BBox2D transformed_bounds(const BBox2D& box, const PageTransform2D& t) noexcept {
    const PageMatrix2D m = t.matrix();
    const Point2D c0{box.xmin, box.ymin};
    const Point2D c1{box.xmax, box.ymin};
    const Point2D c2{box.xmax, box.ymax};
    const Point2D c3{box.xmin, box.ymax};
    const Point2D p0 = gs::core::apply(m, c0);
    BBox2D out{p0.x, p0.x, p0.y, p0.y};
    for (const Point2D& c : {c1, c2, c3}) {
        const Point2D p = gs::core::apply(m, c);
        out.xmin = std::min(out.xmin, p.x);
        out.xmax = std::max(out.xmax, p.x);
        out.ymin = std::min(out.ymin, p.y);
        out.ymax = std::max(out.ymax, p.y);
    }
    return out;
}

// Object with finite local bounds and a usable transform.
[[nodiscard]] bool object_valid(const LayoutObject& o) noexcept {
    return bounds_finite(o.local_bounds) && transform_valid(o.transform);
}

// Translates the object's page offsets by (dx, dy); returns true when changed.
[[nodiscard]] bool translate_by(LayoutObject& o, double dx, double dy) noexcept {
    if (dx == 0.0 && dy == 0.0) return false;
    o.transform.x_offset_in += dx;
    o.transform.y_offset_in += dy;
    return true;
}

// -----------------------------------------------------------------------------
//  Page-bounds solver.
//
//  With a = x_scale, b = y_scale and the linear part
//      A = R(theta) * [[a, s*b], [0, b]]     (s = shear_dx_dy)
//  the AABB extent of local half-extents (hx, hy) is
//      W = 2*(|A00|*a*hx + |A01|*b*hy)
//      H = 2*(|A10|*a*hx + |A11|*b*hy)
//  i.e. (W, H) is linear in (a, b). The 2x2 system is solved explicitly so a
//  target box is hit EXACTLY whenever it is invertible.
// -----------------------------------------------------------------------------
struct LinearParts {
    double a00{}, a01{}, a10{}, a11{};  // A = R(theta) * [[1, s],[0, 1]] (unit scales)
    double hx{}, hy{};                  // local half extents
};

[[nodiscard]] LinearParts linear_parts(const LayoutObject& o) noexcept {
    const PageTransform2D& t = o.transform;
    const double th = t.rotation_deg * kDegToRad;
    const double c = std::cos(th);
    const double sn = std::sin(th);
    const double s = t.shear_dx_dy;
    LinearParts p;
    p.a00 = c;
    p.a01 = c * s - sn;
    p.a10 = sn;
    p.a11 = sn * s + c;
    const BBox2D nb = normalized_bbox(o.local_bounds);
    p.hx = 0.5 * (nb.xmax - nb.xmin);
    p.hy = 0.5 * (nb.ymax - nb.ymin);
    return p;
}

[[nodiscard]] double page_width(const LinearParts& p, double a, double b) noexcept {
    return 2.0 * (std::abs(p.a00 * a) * p.hx + std::abs(p.a01 * b) * p.hy);
}

[[nodiscard]] double page_height(const LinearParts& p, double a, double b) noexcept {
    return 2.0 * (std::abs(p.a10 * a) * p.hx + std::abs(p.a11 * b) * p.hy);
}

// Solves W(a,b) == target_w, H(a,b) == target_h. False when singular.
[[nodiscard]] bool solve_scale_for_size(const LinearParts& p, double target_w, double target_h,
                                        double& a_out, double& b_out) noexcept {
    const double m00 = 2.0 * std::abs(p.a00) * p.hx;
    const double m01 = 2.0 * std::abs(p.a01) * p.hy;
    const double m10 = 2.0 * std::abs(p.a10) * p.hx;
    const double m11 = 2.0 * std::abs(p.a11) * p.hy;
    const double det = m00 * m11 - m01 * m10;
    const double mag = std::max({1.0, std::abs(m00), std::abs(m01), std::abs(m10),
                                 std::abs(m11)});
    if (!finite(det) || std::abs(det) <= 1e-12 * mag * mag) {
        return false;
    }
    const double a = (target_w * m11 - m01 * target_h) / det;
    const double b = (m00 * target_h - target_w * m10) / det;
    if (!finite(a) || !finite(b) || std::abs(a) < kEpsDet || std::abs(b) < kEpsDet) {
        return false;
    }
    a_out = a;
    b_out = b;
    return true;
}

// Fallback (singular system): multiply scales by the requested size ratios.
[[nodiscard]] bool ratio_scale_for_size(const LinearParts& p, const LayoutObject& o,
                                        double target_w, double target_h,
                                        double& a_out, double& b_out) noexcept {
    const double cur_w = page_width(p, o.transform.x_scale, o.transform.y_scale);
    const double cur_h = page_height(p, o.transform.x_scale, o.transform.y_scale);
    if (!(cur_w > kEpsDet) || !(cur_h > kEpsDet)) return false;
    const double a = o.transform.x_scale * (target_w / cur_w);
    const double b = o.transform.y_scale * (target_h / cur_h);
    if (!finite(a) || !finite(b) || std::abs(a) < kEpsDet || std::abs(b) < kEpsDet) {
        return false;
    }
    a_out = a;
    b_out = b;
    return true;
}

// Resizes the object so its page AABB is target_w x target_h, keeping the AABB
// centre at `center` (rotation and shear are preserved).
[[nodiscard]] Result<void> resize_to(const LinearParts& p, LayoutObject& o, Point2D center,
                                     double target_w, double target_h) {
    if (!finite(target_w) || !finite(target_h) || !(target_w > 0.0) || !(target_h > 0.0)) {
        return invalid("target width and height must be finite and positive");
    }
    double a = 0.0, b = 0.0;
    bool solved = solve_scale_for_size(p, target_w, target_h, a, b);
    if (solved) {
        if (!approx_equal_scaled(page_width(p, a, b), target_w) ||
            !approx_equal_scaled(page_height(p, a, b), target_h)) {
            solved = false;
        }
    }
    if (!solved && !ratio_scale_for_size(p, o, target_w, target_h, a, b)) {
        return singular_value<void>("object cannot be resized to the target bounds",
                              "singular scale solution");
    }

    PageTransform2D next = o.transform;
    next.x_scale = a;
    next.y_scale = b;

    // Recompute the AABB centre with the new scale; translation is the last
    // stage so the offsets shift the AABB rigidly by exactly the delta.
    const BBox2D nb = normalized_bbox(o.local_bounds);
    const BBox2D raw = transformed_bounds(nb, [&] {
        PageTransform2D no_offset = next;
        no_offset.x_offset_in = 0.0;
        no_offset.y_offset_in = 0.0;
        return no_offset;
    }());
    const Point2D raw_center = bounds_center(raw);
    next.x_offset_in = center.x - raw_center.x;
    next.y_offset_in = center.y - raw_center.y;
    if (!transform_valid(next)) {
        return singular_value<void>("resized transform is not invertible");
    }
    o.transform = next;
    return gs::core::ok_result();
}

}  // namespace

// =============================================================================
//  Page sizes / margins / setup
// =============================================================================

double page_size_width_in(PageSize size) noexcept {
    switch (size) {
        case PageSize::Letter:  return 8.5;
        case PageSize::Legal:   return 8.5;
        case PageSize::Tabloid: return 11.0;
        case PageSize::A4:      return 210.0 / 25.4;
        case PageSize::Custom:  return 8.5;
    }
    return 8.5;
}

double page_size_height_in(PageSize size) noexcept {
    switch (size) {
        case PageSize::Letter:  return 11.0;
        case PageSize::Legal:   return 14.0;
        case PageSize::Tabloid: return 17.0;
        case PageSize::A4:      return 297.0 / 25.4;
        case PageSize::Custom:  return 11.0;
    }
    return 11.0;
}

Margins Margins::from_preset(MarginPreset preset) noexcept {
    switch (preset) {
        case MarginPreset::None:   return Margins{0.0, 0.0, 0.0, 0.0};
        case MarginPreset::Narrow: return Margins{0.25, 0.25, 0.25, 0.25};
        case MarginPreset::Normal: return Margins{0.5, 0.5, 0.5, 0.5};
        case MarginPreset::Wide:   return Margins{1.0, 1.0, 1.0, 1.0};
    }
    return Margins{0.5, 0.5, 0.5, 0.5};
}

double PageSetup::width_in() const noexcept {
    const double w = (size == PageSize::Custom) ? custom_width_in : page_size_width_in(size);
    const double h = (size == PageSize::Custom) ? custom_height_in : page_size_height_in(size);
    return orientation == PageOrientation::Landscape ? h : w;
}

double PageSetup::height_in() const noexcept {
    const double w = (size == PageSize::Custom) ? custom_width_in : page_size_width_in(size);
    const double h = (size == PageSize::Custom) ? custom_height_in : page_size_height_in(size);
    return orientation == PageOrientation::Landscape ? w : h;
}

BBox2D PageSetup::page_bounds() const noexcept {
    const double hw = 0.5 * width_in();
    const double hh = 0.5 * height_in();
    return BBox2D{-hw, hw, -hh, hh};
}

BBox2D PageSetup::margin_box() const noexcept {
    const double hw = 0.5 * width_in();
    const double hh = 0.5 * height_in();
    return BBox2D{-hw + margins.left, hw - margins.right,
                  -hh + margins.bottom, hh - margins.top};
}

Result<void> PageSetup::validate() const {
    const double w = width_in();
    const double h = height_in();
    if (!finite(w) || !finite(h) || !(w > 0.0) || !(h > 0.0)) {
        return invalid("page width and height must be finite and positive");
    }
    const Margins& m = margins;
    if (!finite(m.left) || !finite(m.right) || !finite(m.top) || !finite(m.bottom)) {
        return invalid("page margins must be finite");
    }
    if (m.left < 0.0 || m.right < 0.0 || m.top < 0.0 || m.bottom < 0.0) {
        return invalid("page margins must be non-negative");
    }
    if (!(m.left + m.right < w) || !(m.top + m.bottom < h)) {
        return invalid("page margins leave no drawable area",
                       "left+right must be < width and top+bottom must be < height");
    }
    return gs::core::ok_result();
}

// =============================================================================
//  Bounding-box helpers
// =============================================================================

double bounds_width(const BBox2D& box) noexcept { return box.xmax - box.xmin; }
double bounds_height(const BBox2D& box) noexcept { return box.ymax - box.ymin; }

Point2D bounds_center(const BBox2D& box) noexcept {
    return Point2D{0.5 * (box.xmin + box.xmax), 0.5 * (box.ymin + box.ymax)};
}

BBox2D bounds_from_center_size(Point2D center, double width, double height) noexcept {
    const double hw = 0.5 * width;
    const double hh = 0.5 * height;
    return BBox2D{center.x - hw, center.x + hw, center.y - hh, center.y + hh};
}

bool bounds_finite(const BBox2D& box) noexcept {
    return finite(box.xmin) && finite(box.xmax) && finite(box.ymin) && finite(box.ymax);
}

BBox2D normalized_bbox(const BBox2D& box) noexcept {
    BBox2D out;
    out.xmin = std::min(box.xmin, box.xmax);
    out.xmax = std::max(box.xmin, box.xmax);
    out.ymin = std::min(box.ymin, box.ymax);
    out.ymax = std::max(box.ymin, box.ymax);
    return out;
}

bool bbox_contains(const BBox2D& outer, const BBox2D& inner) noexcept {
    return outer.xmin <= inner.xmin && inner.xmax <= outer.xmax &&
           outer.ymin <= inner.ymin && inner.ymax <= outer.ymax;
}

bool bbox_intersects(const BBox2D& a, const BBox2D& b) noexcept {
    return a.xmin <= b.xmax && b.xmin <= a.xmax && a.ymin <= b.ymax && b.ymin <= a.ymax;
}

bool bbox_contains_point(const BBox2D& box, Point2D point) noexcept {
    return box.xmin <= point.x && point.x <= box.xmax &&
           box.ymin <= point.y && point.y <= box.ymax;
}

// =============================================================================
//  Objects
// =============================================================================

BBox2D object_page_bounds(const LayoutObject& object) noexcept {
    return transformed_bounds(normalized_bbox(object.local_bounds), object.transform);
}

BBox2D selection_bounds(std::span<const LayoutObject> objects) noexcept {
    if (objects.empty()) return BBox2D{};
    BBox2D out{};
    bool have = false;
    for (const LayoutObject& o : objects) {
        if (!object_valid(o)) continue;
        const BBox2D b = object_page_bounds(o);
        if (!have) {
            out = b;
            have = true;
            continue;
        }
        out.xmin = std::min(out.xmin, b.xmin);
        out.xmax = std::max(out.xmax, b.xmax);
        out.ymin = std::min(out.ymin, b.ymin);
        out.ymax = std::max(out.ymax, b.ymax);
    }
    return out;
}

// =============================================================================
//  6-parameter page transform
// =============================================================================

Result<void> validate_page_transform(const PageTransform2D& transform) {
    return check_transform(transform);
}

Result<PageTransform2D> page_transform_from_matrix(const PageMatrix2D& matrix) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            if (!finite(matrix(r, c))) {
                return invalid_value<PageTransform2D>("matrix entries must be finite");
            }
        }
    }
    if (!approx_equal_scaled(matrix(2, 0), 0.0) || !approx_equal_scaled(matrix(2, 1), 0.0) ||
        !approx_equal_scaled(matrix(2, 2), 1.0)) {
        return invalid_value<PageTransform2D>("matrix is not affine",
                                              "bottom row must be [0, 0, 1]");
    }
    const double l00 = matrix(0, 0);
    const double l01 = matrix(0, 1);
    const double l10 = matrix(1, 0);
    const double l11 = matrix(1, 1);

    const double a = std::hypot(l00, l10);
    if (a < kEpsDet) {
        return singular_value<PageTransform2D>("matrix has zero x scale",
                                               "first column length < 1e-12");
    }
    const double c = l00 / a;
    const double sn = l10 / a;
    const double b = -sn * l01 + c * l11;
    if (std::abs(b) < kEpsDet) {
        return singular_value<PageTransform2D>("matrix has zero y scale",
                                               "|b| < 1e-12");
    }
    const double u = c * l01 + sn * l11;

    double rot_deg = std::atan2(l10, l00) * kRadToDeg;
    rot_deg = std::fmod(rot_deg, 360.0);
    if (rot_deg < 0.0) rot_deg += 360.0;
    if (rot_deg >= 360.0) rot_deg = 0.0;

    PageTransform2D out;
    out.x_offset_in = matrix(0, 2);
    out.y_offset_in = matrix(1, 2);
    out.x_scale = a;
    out.y_scale = b;
    out.rotation_deg = rot_deg;
    out.shear_dx_dy = u / b;
    return out;
}

Result<void> set_page_transform(LayoutObject& object, const PageTransform2D& transform) {
    if (auto v = check_transform(transform); !v.has_value()) {
        return v;
    }
    if (!bounds_finite(object.local_bounds)) {
        return invalid("object local bounds must be finite");
    }
    object.transform = transform;
    return gs::core::ok_result();
}

void reset_page_transform(LayoutObject& object) noexcept {
    object.transform = PageTransform2D{};
}

Result<void> move_object(LayoutObject& object, double dx_in, double dy_in) {
    if (!finite(dx_in) || !finite(dy_in)) {
        return invalid("move delta must be finite");
    }
    if (object.locked) {
        return invalid("object position is locked", "unlock the object before moving it");
    }
    if (auto v = check_transform(object.transform); !v.has_value()) {
        return v;
    }
    if (!bounds_finite(object.local_bounds)) {
        return invalid("object local bounds must be finite");
    }
    const PageTransform2D next = [&] {
        PageTransform2D t = object.transform;
        t.x_offset_in += dx_in;
        t.y_offset_in += dy_in;
        return t;
    }();
    if (!transform_valid(next)) {
        return invalid("move produces a non-finite transform");
    }
    object.transform = next;
    return gs::core::ok_result();
}

Result<void> rotate_object(LayoutObject& object, double degrees_ccw) {
    if (!finite(degrees_ccw)) {
        return invalid("rotation angle must be finite");
    }
    if (!bounds_finite(object.local_bounds)) {
        return invalid("object local bounds must be finite");
    }
    if (!object_valid(object)) {
        return invalid("object transform is not valid");
    }
    const Point2D pivot = bounds_center(object_page_bounds(object));
    PageTransform2D next = object.transform;
    next.rotation_deg += degrees_ccw;
    if (!transform_valid(next)) {
        return invalid("rotation produces a non-finite transform");
    }
    // Keep the page-space bounds centre fixed: translation is the last stage
    // of the page transform, so shifting the offsets moves the AABB rigidly.
    const BBox2D after = transformed_bounds(normalized_bbox(object.local_bounds), next);
    const Point2D after_center = bounds_center(after);
    next.x_offset_in += pivot.x - after_center.x;
    next.y_offset_in += pivot.y - after_center.y;
    if (!transform_valid(next)) {
        return invalid("rotation produces a non-finite transform");
    }
    object.transform = next;
    return gs::core::ok_result();
}

Result<void> set_object_page_bounds(LayoutObject& object, const BBox2D& target) {
    if (!bounds_finite(target)) {
        return invalid("target bounds must be finite");
    }
    const double w = bounds_width(target);
    const double h = bounds_height(target);
    if (!(w > 0.0) || !(h > 0.0)) {
        return invalid("target bounds must have positive width and height");
    }
    if (!bounds_finite(object.local_bounds)) {
        return invalid("object local bounds must be finite");
    }
    if (!object_valid(object)) {
        return invalid("object transform is not valid");
    }
    const LinearParts p = linear_parts(object);
    return resize_to(p, object, bounds_center(target), w, h);
}

// =============================================================================
//  Align / Distribute
// =============================================================================

namespace {

// Validates objects + computes the reference box for align/distribute.
[[nodiscard]] Result<BBox2D> reference_box(std::span<LayoutObject> objects, bool margins_mode,
                                           const PageSetup& page) {
    for (const LayoutObject& o : objects) {
        if (!bounds_finite(o.local_bounds) || !transform_valid(o.transform)) {
            return invalid_value<BBox2D>("object has non-finite bounds or an invalid transform",
                                         o.name);
        }
    }
    if (margins_mode) {
        if (auto v = page.validate(); !v.has_value()) {
            return Result<BBox2D>(Unexpected<gs::core::Error>{v.error()});
        }
        return page.margin_box();
    }
    BBox2D ref = object_page_bounds(objects.front());
    for (std::size_t i = 1; i < objects.size(); ++i) {
        const BBox2D b = object_page_bounds(objects[i]);
        ref.xmin = std::min(ref.xmin, b.xmin);
        ref.xmax = std::max(ref.xmax, b.xmax);
        ref.ymin = std::min(ref.ymin, b.ymin);
        ref.ymax = std::max(ref.ymax, b.ymax);
    }
    return ref;
}

}  // namespace

Result<AlignOutcome> align_objects(std::span<LayoutObject> objects, AlignEdge edge,
                                   const AlignOptions& options) {
    if (objects.empty()) {
        return invalid_value<AlignOutcome>("align requires at least one selected object");
    }
    if (!options.align_to_margins && objects.size() < 2) {
        return invalid_value<AlignOutcome>("align requires at least two selected objects",
                                           "enable Align to Margins to align a single object");
    }
    auto ref_res = reference_box(objects, options.align_to_margins, options.page);
    if (!ref_res.has_value()) {
        return Result<AlignOutcome>(Unexpected<gs::core::Error>{ref_res.error()});
    }
    const BBox2D ref = *ref_res;
    const Point2D ref_center = bounds_center(ref);

    AlignOutcome out;
    out.reference = ref;
    for (LayoutObject& o : objects) {
        if (o.locked) {
            ++out.skipped_locked;
            continue;
        }
        const BBox2D b = object_page_bounds(o);
        double dx = 0.0;
        double dy = 0.0;
        switch (edge) {
            case AlignEdge::Left:    dx = ref.xmin - b.xmin; break;
            case AlignEdge::CenterX: dx = ref_center.x - bounds_center(b).x; break;
            case AlignEdge::Right:   dx = ref.xmax - b.xmax; break;
            case AlignEdge::Top:     dy = ref.ymax - b.ymax; break;
            case AlignEdge::Middle:  dy = ref_center.y - bounds_center(b).y; break;
            case AlignEdge::Bottom:  dy = ref.ymin - b.ymin; break;
        }
        if (translate_by(o, dx, dy)) ++out.moved;
    }
    return out;
}

Result<DistributeOutcome> distribute_objects(std::span<LayoutObject> objects,
                                             DistributeAxis axis,
                                             const AlignOptions& options) {
    const bool horizontal = axis == DistributeAxis::Horizontal;
    if (objects.empty()) {
        return invalid_value<DistributeOutcome>("distribute requires selected objects");
    }
    if (options.align_to_margins) {
        if (objects.size() < 2) {
            return invalid_value<DistributeOutcome>(
                "distribute with Align to Margins requires at least two objects");
        }
    } else if (objects.size() < 3) {
        return invalid_value<DistributeOutcome>(
            "distribute requires at least three selected objects",
            "enable Align to Margins to distribute two objects");
    }
    auto ref_res = reference_box(objects, options.align_to_margins, options.page);
    if (!ref_res.has_value()) {
        return Result<DistributeOutcome>(Unexpected<gs::core::Error>{ref_res.error()});
    }
    const BBox2D ref = *ref_res;

    const std::size_t n = objects.size();
    std::vector<double> lo(n), hi(n), width(n), center(n);
    for (std::size_t i = 0; i < n; ++i) {
        const BBox2D b = object_page_bounds(objects[i]);
        lo[i] = horizontal ? b.xmin : b.ymin;
        hi[i] = horizontal ? b.xmax : b.ymax;
        width[i] = hi[i] - lo[i];
        center[i] = 0.5 * (lo[i] + hi[i]);
    }
    std::vector<std::size_t> order(n);
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return center[a] < center[b]; });

    double total_width = 0.0;
    for (std::size_t i = 0; i < n; ++i) total_width += width[i];

    DistributeOutcome out;
    out.reference = ref;

    const double ref_lo = horizontal ? ref.xmin : ref.ymin;
    const double ref_hi = horizontal ? ref.xmax : ref.ymax;

    if (options.align_to_margins) {
        const double gap = (ref_hi - ref_lo - total_width) / static_cast<double>(n - 1);
        out.gap = gap;
        double cursor = ref_lo;
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t i = order[k];
            LayoutObject& o = objects[i];
            const double delta = cursor - lo[i];
            if (!o.locked) {
                const bool changed = horizontal ? translate_by(o, delta, 0.0)
                                                : translate_by(o, 0.0, delta);
                if (changed) ++out.moved;
            } else {
                ++out.skipped_locked;
            }
            cursor += width[i] + gap;
        }
        return out;
    }

    // Bounding-box mode: outermost objects (first / last in centre order) stay
    // fixed; interior objects are placed between them with equal gaps.
    const std::size_t first = order.front();
    const std::size_t last = order.back();
    const double span_lo = lo[first];
    const double span_hi = hi[last];
    const double gap = (span_hi - span_lo - total_width) / static_cast<double>(n - 1);
    out.gap = gap;

    double cursor = hi[first] + gap;
    for (std::size_t k = 1; k + 1 < n; ++k) {
        const std::size_t i = order[k];
        LayoutObject& o = objects[i];
        const double delta = cursor - lo[i];
        if (!o.locked) {
            const bool changed = horizontal ? translate_by(o, delta, 0.0)
                                            : translate_by(o, 0.0, delta);
            if (changed) ++out.moved;
        } else {
            ++out.skipped_locked;
        }
        cursor += width[i] + gap;
    }
    // Count locked outermost objects as skipped as well.
    if (objects[first].locked) ++out.skipped_locked;
    if (objects[last].locked) ++out.skipped_locked;
    return out;
}

// =============================================================================
//  Size to Reference
// =============================================================================

Result<SizeOutcome> size_to_reference(std::span<LayoutObject> objects, SizeTarget target) {
    if (objects.size() < 2) {
        return invalid_value<SizeOutcome>("Size to Reference requires at least two objects");
    }
    for (const LayoutObject& o : objects) {
        if (!bounds_finite(o.local_bounds) || !transform_valid(o.transform)) {
            return invalid_value<SizeOutcome>(
                "object has non-finite bounds or an invalid transform", o.name);
        }
    }

    // Reference = FRONT-MOST selected object = last element of the z-ordered span.
    const std::size_t ref_index = objects.size() - 1;
    const LayoutObject& ref_obj = objects[ref_index];
    const BBox2D ref_bounds = object_page_bounds(ref_obj);
    const double ref_w = bounds_width(ref_bounds);
    const double ref_h = bounds_height(ref_bounds);

    const bool do_w = target == SizeTarget::Width || target == SizeTarget::Both;
    const bool do_h = target == SizeTarget::Height || target == SizeTarget::Both;
    if ((do_w && !(ref_w > 0.0)) || (do_h && !(ref_h > 0.0))) {
        return singular_value<SizeOutcome>("reference object has zero extent in the target "
                                           "dimension");
    }

    SizeOutcome out;
    out.reference_index = ref_index;
    out.reference_id = ref_obj.id;
    out.reference = ref_bounds;

    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (i == ref_index) continue;
        LayoutObject& o = objects[i];
        const BBox2D b = object_page_bounds(o);
        const double w = bounds_width(b);
        const double h = bounds_height(b);
        const double target_w = do_w ? ref_w : w;
        const double target_h = do_h ? ref_h : h;

        const bool same_w = !do_w || approx_equal_scaled(w, target_w);
        const bool same_h = !do_h || approx_equal_scaled(h, target_h);
        if (same_w && same_h) continue;

        // Size about the object's own bounding-box centre.
        const Point2D center = bounds_center(b);
        const LinearParts p = linear_parts(o);
        // Resize only along the requested dimension(s): use the requested
        // target for that axis and the current size for the other axis.
        auto r = resize_to(p, o, center, target_w, target_h);
        if (!r.has_value()) {
            // Degenerate object that cannot be resized: leave untouched.
            continue;
        }
        ++out.resized;
    }
    return out;
}

// =============================================================================
//  Z-order
// =============================================================================

Result<std::vector<std::uint64_t>> reorder_z(std::span<const LayoutObject> objects,
                                             std::span<const std::uint64_t> selected_ids,
                                             ZMove move) {
    const std::size_t n = objects.size();
    std::vector<std::uint64_t> ids(n);
    for (std::size_t i = 0; i < n; ++i) ids[i] = objects[i].id;

    std::vector<bool> selected(n, false);
    for (std::uint64_t sid : selected_ids) {
        bool found = false;
        for (std::size_t i = 0; i < n; ++i) {
            if (objects[i].id == sid) {
                selected[i] = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return invalid_value<std::vector<std::uint64_t>>(
                "selected id is not present in the object list", std::to_string(sid));
        }
    }

    if (move == ZMove::BringToFront) {
        std::vector<std::uint64_t> out;
        out.reserve(n);
        for (std::size_t i = 0; i < n; ++i) if (!selected[i]) out.push_back(ids[i]);
        for (std::size_t i = 0; i < n; ++i) if (selected[i]) out.push_back(ids[i]);
        return out;
    }
    if (move == ZMove::SendToBack) {
        std::vector<std::uint64_t> out;
        out.reserve(n);
        for (std::size_t i = 0; i < n; ++i) if (selected[i]) out.push_back(ids[i]);
        for (std::size_t i = 0; i < n; ++i) if (!selected[i]) out.push_back(ids[i]);
        return out;
    }
    if (move == ZMove::BringForward) {
        // Walk from the front down so objects adjacent to selected ones move
        // one position toward the front without skipping past each other.
        for (std::size_t i = n; i-- > 1;) {
            if (selected[i - 1] && !selected[i]) {
                std::swap(ids[i - 1], ids[i]);
                const bool tmp = selected[i - 1];
                selected[i - 1] = selected[i];
                selected[i] = tmp;
            }
        }
        return ids;
    }
    // SendBackward
    for (std::size_t i = 1; i < n; ++i) {
        if (selected[i] && !selected[i - 1]) {
            std::swap(ids[i], ids[i - 1]);
            const bool tmp = selected[i];
            selected[i] = selected[i - 1];
            selected[i - 1] = tmp;
        }
    }
    return ids;
}

Result<std::vector<LayoutObject>> apply_z_order(
    std::span<const LayoutObject> objects, std::span<const std::uint64_t> order_bottom_to_top) {
    if (order_bottom_to_top.size() != objects.size()) {
        return invalid_value<std::vector<LayoutObject>>(
            "z-order must list every object exactly once",
            "order size " + std::to_string(order_bottom_to_top.size()) + " != object count " +
                std::to_string(objects.size()));
    }
    std::vector<bool> used(objects.size(), false);
    std::vector<LayoutObject> out;
    out.reserve(objects.size());
    for (std::uint64_t id : order_bottom_to_top) {
        std::size_t found = objects.size();
        for (std::size_t i = 0; i < objects.size(); ++i) {
            if (!used[i] && objects[i].id == id) {
                found = i;
                break;
            }
        }
        if (found == objects.size()) {
            return invalid_value<std::vector<LayoutObject>>(
                "z-order contains an unknown or duplicated id", std::to_string(id));
        }
        used[found] = true;
        out.push_back(objects[found]);
    }
    return out;
}

// =============================================================================
//  Hit-test and Block Select
// =============================================================================

std::vector<std::size_t> hit_test_all(std::span<const LayoutObject> objects,
                                      Point2D page_point) {
    std::vector<std::size_t> hits;
    if (!finite(page_point.x) || !finite(page_point.y)) return hits;
    for (std::size_t i = objects.size(); i-- > 0;) {
        const LayoutObject& o = objects[i];
        if (!o.visible || !object_valid(o)) continue;
        if (bbox_contains_point(object_page_bounds(o), page_point)) hits.push_back(i);
    }
    return hits;
}

std::optional<std::size_t> hit_test(std::span<const LayoutObject> objects,
                                    Point2D page_point) noexcept {
    if (!finite(page_point.x) || !finite(page_point.y)) return std::nullopt;
    for (std::size_t i = objects.size(); i-- > 0;) {
        const LayoutObject& o = objects[i];
        if (!o.visible || !object_valid(o)) continue;
        if (bbox_contains_point(object_page_bounds(o), page_point)) return i;
    }
    return std::nullopt;
}

std::vector<std::size_t> block_select(std::span<const LayoutObject> objects, BBox2D rect,
                                      BlockSelectMode mode) {
    std::vector<std::size_t> hits;
    if (!bounds_finite(rect)) return hits;
    const BBox2D r = normalized_bbox(rect);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        const LayoutObject& o = objects[i];
        if (!o.visible || !object_valid(o)) continue;
        const BBox2D b = object_page_bounds(o);
        const bool match = (mode == BlockSelectMode::ExactContainment)
                               ? bbox_contains(r, b)
                               : bbox_intersects(r, b);
        if (match) hits.push_back(i);
    }
    return hits;
}

}  // namespace gs::geom
