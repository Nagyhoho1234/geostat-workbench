// =============================================================================
//  gs_core/coords.cpp — Four-tier coordinate pipeline & PageTransform2D
//  implementation (T-005, Doc 02 §2.4, Ch. 22, Ch. 30).
// =============================================================================

#include <gs/core/coords.hpp>

#include <cmath>
#include <numbers>
#include <string>

namespace gs::core {
namespace {

constexpr double kDegToRad = std::numbers::pi / 180.0;
constexpr double kEpsDet = 1e-15;

[[nodiscard]] bool finite(double v) noexcept { return std::isfinite(v); }

// Builds a 3x3 homogeneous affine matrix from its a b tx / c d ty rows.
[[nodiscard]] PageMatrix2D make_affine(double a, double b, double tx,
                                       double c, double d, double ty) noexcept {
    PageMatrix2D out;
    out.m[0][0] = a;  out.m[0][1] = b;  out.m[0][2] = tx;
    out.m[1][0] = c;  out.m[1][1] = d;  out.m[1][2] = ty;
    out.m[2][0] = 0.0; out.m[2][1] = 0.0; out.m[2][2] = 1.0;
    return out;
}

} // namespace

// --- Matrix helpers ----------------------------------------------------------

PageMatrix2D operator*(const PageMatrix2D& a, const PageMatrix2D& b) noexcept {
    PageMatrix2D out;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            double sum = 0.0;
            for (int k = 0; k < 3; ++k) {
                sum += a.m[r][k] * b.m[k][c];
            }
            out.m[r][c] = sum;
        }
    }
    return out;
}

Point2D apply(const PageMatrix2D& m, const Point2D& p) noexcept {
    return Point2D{
        m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2],
        m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2],
    };
}

double determinant(const PageMatrix2D& m) noexcept {
    return m.m[0][0] * m.m[1][1] - m.m[0][1] * m.m[1][0];
}

// --- PageTransform2D ---------------------------------------------------------

PageMatrix2D PageTransform2D::scale_matrix() const noexcept {
    return make_affine(x_scale, 0.0, 0.0,
                       0.0, y_scale, 0.0);
}

PageMatrix2D PageTransform2D::shear_matrix() const noexcept {
    // X shifts by shear_dx_dy * Y; Y is unchanged.
    return make_affine(1.0, shear_dx_dy, 0.0,
                       0.0, 1.0, 0.0);
}

PageMatrix2D PageTransform2D::rotation_matrix() const noexcept {
    const double rad = rotation_deg * kDegToRad;
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    // Counterclockwise rotation in a +X right / +Y up page frame.
    return make_affine(c, -s, 0.0,
                       s,  c, 0.0);
}

PageMatrix2D PageTransform2D::translation_matrix() const noexcept {
    return make_affine(1.0, 0.0, x_offset_in,
                       0.0, 1.0, y_offset_in);
}

PageMatrix2D PageTransform2D::matrix() const noexcept {
    // STRICT application order: Scale -> Shear -> Rotate -> Translate.
    // With column vectors each stage premultiplies: M = T * R * Sh * S.
    return translation_matrix() * rotation_matrix() * shear_matrix() * scale_matrix();
}

Point2D PageTransform2D::apply(const Point2D& p) const noexcept {
    return gs::core::apply(matrix(), p);
}

Result<PageMatrix2D> PageTransform2D::inverted_matrix() const noexcept {
    const PageMatrix2D m = matrix();
    const double det = determinant(m);
    if (!finite(det) || std::abs(det) < kEpsDet) {
        return unexpected(make_error(ErrorCode::SingularMatrix,
                                     "PageTransform2D is not invertible",
                                     "|det| < 1e-15 (zero x_scale or y_scale)"));
    }
    const double inv = 1.0 / det;
    const double a = m.m[0][0], b = m.m[0][1], tx = m.m[0][2];
    const double c = m.m[1][0], d = m.m[1][1], ty = m.m[1][2];

    PageMatrix2D out;
    out.m[0][0] =  d * inv;
    out.m[0][1] = -b * inv;
    out.m[0][2] = (b * ty - d * tx) * inv;
    out.m[1][0] = -c * inv;
    out.m[1][1] =  a * inv;
    out.m[1][2] = (c * tx - a * ty) * inv;
    out.m[2][0] = 0.0;
    out.m[2][1] = 0.0;
    out.m[2][2] = 1.0;
    return out;
}

Result<Point2D> PageTransform2D::apply_inverse(const Point2D& p) const noexcept {
    const auto inv = inverted_matrix();
    if (!inv.has_value()) {
        return unexpected(inv.error());
    }
    return gs::core::apply(*inv, p);
}

bool PageTransform2D::is_identity(double eps) const noexcept {
    return std::abs(x_offset_in) <= eps && std::abs(y_offset_in) <= eps &&
           std::abs(x_scale - 1.0) <= eps && std::abs(y_scale - 1.0) <= eps &&
           std::abs(rotation_deg) <= eps && std::abs(shear_dx_dy) <= eps;
}

// --- MapCoordinatePipeline ---------------------------------------------------

Result<void> MapCoordinatePipeline::validate() const {
    if (!finite(limits.xmin) || !finite(limits.xmax) ||
        !finite(limits.ymin) || !finite(limits.ymax)) {
        return make_unexpected(ErrorCode::InvalidArgument, "Map limits are not finite");
    }
    if (!(limits.xmax > limits.xmin) || !(limits.ymax > limits.ymin)) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "Map limits must satisfy xmin < xmax and ymin < ymax",
                               "xmin=" + std::to_string(limits.xmin) +
                               " xmax=" + std::to_string(limits.xmax) +
                               " ymin=" + std::to_string(limits.ymin) +
                               " ymax=" + std::to_string(limits.ymax));
    }
    if (!finite(view.rotation_deg) || view.rotation_deg < 0.0 || view.rotation_deg > 360.0) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "View rotation must be in [0, 360] degrees");
    }
    if (!finite(view.tilt_deg) || view.tilt_deg < 0.0 || view.tilt_deg > 90.0) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "View tilt must be in [0, 90] degrees");
    }
    if (!finite(view.fov_deg) || view.fov_deg < 1.0 || view.fov_deg > 160.0) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "View field of view must be in [1, 160] degrees");
    }
    if (!finite(scale.x_units_per_page_unit) || scale.x_units_per_page_unit <= 0.0 ||
        !finite(scale.y_units_per_page_unit) || scale.y_units_per_page_unit <= 0.0 ||
        !finite(scale.z_units_per_page_unit) || scale.z_units_per_page_unit <= 0.0) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "Map scale must be finite and positive in X, Y and Z");
    }
    const PageTransform2D& pt = page_xform;
    if (!finite(pt.x_offset_in) || !finite(pt.y_offset_in) ||
        !finite(pt.x_scale) || !finite(pt.y_scale) ||
        !finite(pt.rotation_deg) || !finite(pt.shear_dx_dy)) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "Page transform parameters must be finite");
    }
    if (std::abs(pt.x_scale) < kEpsDet || std::abs(pt.y_scale) < kEpsDet) {
        return make_unexpected(ErrorCode::SingularMatrix,
                               "Page transform scale must be non-zero");
    }
    return ok_result();
}

Result<Point2D> MapCoordinatePipeline::data_to_page(const Point2D& data) const {
    if (auto v = validate(); !v.has_value()) {
        return unexpected(v.error());
    }
    if (view.projection == ProjectionMode::Perspective) {
        return unexpected(make_error(ErrorCode::UnsupportedFormat,
                                     "Perspective projection has no planar 2D mapping",
                                     "use the 3D view for perspective maps"));
    }
    if (!finite(data.x) || !finite(data.y)) {
        return unexpected(make_error(ErrorCode::InvalidArgument,
                                     "Data coordinate is not finite"));
    }

    // Tier 1 — Limits: limit centre maps to the page centre (origin).
    const double cx = 0.5 * (limits.xmin + limits.xmax);
    const double cy = 0.5 * (limits.ymin + limits.ymax);
    double x = data.x - cx;
    double y = data.y - cy;

    // Tier 2 — View: tilt foreshortens Y in the page plane, then the map is
    // rotated counterclockwise about its centre.
    const double tilt_rad = view.tilt_deg * kDegToRad;
    y *= std::sin(tilt_rad);
    {
        const double rot_rad = view.rotation_deg * kDegToRad;
        const double c = std::cos(rot_rad);
        const double s = std::sin(rot_rad);
        const double rx = c * x - s * y;
        const double ry = s * x + c * y;
        x = rx;
        y = ry;
    }

    // Tier 3 — Scale: map units per page unit -> page units (inches).
    const double ux = scale.x_units_per_page_unit;
    const double uy = scale.proportional_xy ? scale.x_units_per_page_unit
                                            : scale.y_units_per_page_unit;
    x /= ux;
    y /= uy;

    // Tier 4 — Page transform: Scale -> Shear -> Rotate -> Translate.
    return page_xform.apply(Point2D{x, y});
}

Result<Point2D> MapCoordinatePipeline::page_to_data(const Point2D& page) const {
    if (auto v = validate(); !v.has_value()) {
        return unexpected(v.error());
    }
    if (view.projection == ProjectionMode::Perspective) {
        return unexpected(make_error(ErrorCode::UnsupportedFormat,
                                     "Perspective projection has no planar 2D mapping"));
    }
    if (!finite(page.x) || !finite(page.y)) {
        return unexpected(make_error(ErrorCode::InvalidArgument,
                                     "Page coordinate is not finite"));
    }

    // Undo Tier 4.
    const auto unpage = page_xform.apply_inverse(page);
    if (!unpage.has_value()) {
        return unexpected(unpage.error());
    }
    double x = unpage->x;
    double y = unpage->y;

    // Undo Tier 3.
    const double ux = scale.x_units_per_page_unit;
    const double uy = scale.proportional_xy ? scale.x_units_per_page_unit
                                            : scale.y_units_per_page_unit;
    x *= ux;
    y *= uy;

    // Undo Tier 2: inverse rotation, then un-foreshorten Y.
    {
        const double rot_rad = view.rotation_deg * kDegToRad;
        const double c = std::cos(rot_rad);
        const double s = std::sin(rot_rad);
        const double rx =  c * x + s * y;
        const double ry = -s * x + c * y;
        x = rx;
        y = ry;
    }
    const double tilt_rad = view.tilt_deg * kDegToRad;
    const double sin_tilt = std::sin(tilt_rad);
    if (std::abs(sin_tilt) < kEpsDet) {
        return unexpected(make_error(ErrorCode::SingularMatrix,
                                     "Tilt of 0 degrees collapses the Y axis",
                                     "page_to_data is not invertible at tilt == 0"));
    }
    y /= sin_tilt;

    // Undo Tier 1.
    const double cx = 0.5 * (limits.xmin + limits.xmax);
    const double cy = 0.5 * (limits.ymin + limits.ymax);
    return Point2D{x + cx, y + cy};
}

double MapCoordinatePipeline::default_units_per_page_unit(const BBox2D& limits,
                                                          double longest_page_in) noexcept {
    const double w = std::abs(limits.xmax - limits.xmin);
    const double h = std::abs(limits.ymax - limits.ymin);
    const double span = w > h ? w : h;
    if (!(longest_page_in > 0.0) || !finite(longest_page_in) || !(span > 0.0)) {
        return 1.0;
    }
    return span / longest_page_in;
}

} // namespace gs::core
