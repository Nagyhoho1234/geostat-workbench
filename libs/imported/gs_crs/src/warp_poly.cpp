// =============================================================================
//  gs_crs/src/warp_poly.cpp — Polynomial spatial warps (Task T-020, Doc 03 §5.1)
//
//  Implements Affine, 1st-Order Bilinear, 2nd-Order and 3rd-Order Polynomial
//  spatial warps with per-point residuals and RMS error reporting.
//
//  The least-squares fit uses Householder QR in long double on a normalized
//  design matrix, which yields near machine-precision solutions for exact
//  polynomial control points and reliably flags rank-deficient inputs.
// =============================================================================

#include "warp_poly.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace gs::crs {

namespace {

using ld = long double;

using ActiveTerms = std::array<std::size_t, kPolyMaxTerms>;
struct ActiveTermList {
    ActiveTerms indices{};
    std::size_t count{0};
};

constexpr ActiveTermList make_active_terms(PolyWarpMethod method) noexcept {
    switch (method) {
        case PolyWarpMethod::Affine:
            return {{{0, 1, 2, 0, 0, 0, 0, 0, 0, 0}}, 3};
        case PolyWarpMethod::FirstOrderBilinear:
            return {{{0, 1, 2, 4, 0, 0, 0, 0, 0, 0}}, 4};
        case PolyWarpMethod::SecondOrderPolynomial:
            return {{{0, 1, 2, 3, 4, 5, 0, 0, 0, 0}}, 6};
        case PolyWarpMethod::ThirdOrderPolynomial:
            return {{{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}}, 10};
    }
    return {};
}

constexpr ActiveTermList kNoneTerms{};
constexpr ActiveTermList kAffineTerms = make_active_terms(PolyWarpMethod::Affine);
constexpr ActiveTermList kBilinearTerms = make_active_terms(PolyWarpMethod::FirstOrderBilinear);
constexpr ActiveTermList kSecondOrderTerms =
    make_active_terms(PolyWarpMethod::SecondOrderPolynomial);
constexpr ActiveTermList kThirdOrderTerms =
    make_active_terms(PolyWarpMethod::ThirdOrderPolynomial);

// Map (x power, y power) -> monomial slot index, or kPolyMaxTerms if unknown.
constexpr std::size_t monomial_index(int xp, int yp) noexcept {
    for (std::size_t k = 0; k < kPolyMaxTerms; ++k) {
        if (poly_detail::kPolyMonomials[k].x_power == xp &&
            poly_detail::kPolyMonomials[k].y_power == yp) {
            return k;
        }
    }
    return kPolyMaxTerms;
}

// Evaluate the normalized monomial basis (all 10 slots) at normalized (u, v).
inline std::array<ld, kPolyMaxTerms> eval_normalized_basis(ld u, ld v) noexcept {
    const ld u2 = u * u;
    const ld v2 = v * v;
    return {ld{1}, u, v, u2, u * v, v2, u2 * u, u2 * v, u * v2, v2 * v};
}

inline ld eval_poly_ld(const std::array<double, kPolyMaxTerms>& coeff, ld u, ld v,
                       const ActiveTermList& terms) noexcept {
    const std::array<ld, kPolyMaxTerms> basis = eval_normalized_basis(u, v);
    ld sum = 0;
    for (std::size_t c = 0; c < terms.count; ++c) {
        const std::size_t slot = terms.indices[c];
        sum += static_cast<ld>(coeff[slot]) * basis[slot];
    }
    return sum;
}

// Householder QR least-squares solve of min ||A x - b|| for two right-hand
// sides simultaneously. `aug` has `rows` rows; columns 0..cols-1 are A and
// columns cols, cols+1 are the two right-hand sides. On success `solution`
// receives [x_x(0..cols-1), x_y(0..cols-1)]. Returns false if A is
// numerically rank deficient.
bool householder_qr(std::vector<std::array<ld, kPolyMaxTerms + 2>>& aug, std::size_t rows,
                    std::size_t cols, std::array<ld, 2 * kPolyMaxTerms>& solution) {
    if (rows < cols || cols == 0) {
        return false;
    }

    // Reference magnitude for rank-deficiency detection.
    ld max_col_norm = 0;
    for (std::size_t j = 0; j < cols; ++j) {
        ld s = 0;
        for (std::size_t i = 0; i < rows; ++i) {
            s += aug[i][j] * aug[i][j];
        }
        max_col_norm = std::max(max_col_norm, std::sqrt(s));
    }
    if (!(max_col_norm > 0)) {
        return false;
    }
    const ld rank_tol = max_col_norm * 1e-12L;

    std::vector<ld> v(rows, 0);

    for (std::size_t k = 0; k < cols; ++k) {
        ld norm_sq = 0;
        for (std::size_t i = k; i < rows; ++i) {
            norm_sq += aug[i][k] * aug[i][k];
        }
        const ld norm = std::sqrt(norm_sq);
        if (!(norm > rank_tol)) {
            return false;  // rank deficient
        }

        // Householder reflector: v = x - alpha * e_k, alpha = -sign(x_k) * ||x||
        const ld xk = aug[k][k];
        const ld alpha = (xk >= 0) ? -norm : norm;
        for (std::size_t i = k; i < rows; ++i) {
            v[i] = aug[i][k];
        }
        v[k] -= alpha;

        ld vnorm_sq = 0;
        for (std::size_t i = k; i < rows; ++i) {
            vnorm_sq += v[i] * v[i];
        }
        if (!(vnorm_sq > 0)) {
            continue;
        }
        const ld beta = 2 / vnorm_sq;

        // Apply reflector to columns k..cols+1.
        for (std::size_t j = k; j < cols + 2; ++j) {
            ld dot = 0;
            for (std::size_t i = k; i < rows; ++i) {
                dot += v[i] * aug[i][j];
            }
            const ld scale = beta * dot;
            for (std::size_t i = k; i < rows; ++i) {
                aug[i][j] -= scale * v[i];
            }
        }
        // Zero below diagonal explicitly for cleanliness.
        for (std::size_t i = k + 1; i < rows; ++i) {
            aug[i][k] = 0;
        }
    }

    // Back substitution for the two RHS columns.
    solution.fill(0);
    for (std::size_t rhs = cols; rhs < cols + 2; ++rhs) {
        std::array<ld, kPolyMaxTerms> x{};
        for (std::size_t kk = cols; kk-- > 0;) {
            ld s = aug[kk][rhs];
            for (std::size_t j = kk + 1; j < cols; ++j) {
                s -= aug[kk][j] * x[j];
            }
            const ld diag = aug[kk][kk];
            if (!(std::fabs(diag) > 0)) {
                return false;
            }
            x[kk] = s / diag;
        }
        const std::size_t base = (rhs - cols) * kPolyMaxTerms;
        for (std::size_t kk = 0; kk < cols; ++kk) {
            solution[base + kk] = x[kk];
        }
    }
    return true;
}

std::string simplify_method_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) != 0) {
            out.push_back(static_cast<char>(std::tolower(uc)));
        }
    }
    return out;
}

} // namespace

// --- Method metadata ---------------------------------------------------------

const char* poly_warp_method_name(PolyWarpMethod method) noexcept {
    switch (method) {
        case PolyWarpMethod::Affine:                 return "Affine";
        case PolyWarpMethod::FirstOrderBilinear:     return "1stOrderBilinear";
        case PolyWarpMethod::SecondOrderPolynomial:  return "2ndOrderPolynomial";
        case PolyWarpMethod::ThirdOrderPolynomial:   return "3rdOrderPolynomial";
    }
    return "Unknown";
}

std::optional<PolyWarpMethod> parse_poly_warp_method(std::string_view name) noexcept {
    try {
        const std::string key = simplify_method_text(name);
        if (key.empty()) {
            return std::nullopt;
        }
        if (key == "affine" || key == "affine6" || key == "affine6param") {
            return PolyWarpMethod::Affine;
        }
        if (key == "1storderbilinear" || key == "1storder" || key == "firstorder" ||
            key == "firstorderbilinear" || key == "bilinear" || key == "bilinear1st" ||
            key == "1storderpolynomial" || key == "firstorderpolynomial" || key == "poly1" ||
            key == "polynomial1" || key == "polynomialdeg1" || key == "linear") {
            return PolyWarpMethod::FirstOrderBilinear;
        }
        if (key == "2ndorderpolynomial" || key == "2ndorder" || key == "secondorder" ||
            key == "secondorderpolynomial" || key == "polynomial2" || key == "poly2" ||
            key == "polynomialdeg2" || key == "quadratic") {
            return PolyWarpMethod::SecondOrderPolynomial;
        }
        if (key == "3rdorderpolynomial" || key == "3rdorder" || key == "thirdorder" ||
            key == "thirdorderpolynomial" || key == "polynomial3" || key == "poly3" ||
            key == "polynomialdeg3" || key == "cubic") {
            return PolyWarpMethod::ThirdOrderPolynomial;
        }
    } catch (...) {
        return std::nullopt;  // allocation failure while normalizing
    }
    return std::nullopt;
}

std::span<const std::size_t> poly_active_term_indices(PolyWarpMethod method) noexcept {
    switch (method) {
        case PolyWarpMethod::Affine:
            return std::span<const std::size_t>(kAffineTerms.indices.data(), kAffineTerms.count);
        case PolyWarpMethod::FirstOrderBilinear:
            return std::span<const std::size_t>(kBilinearTerms.indices.data(),
                                                kBilinearTerms.count);
        case PolyWarpMethod::SecondOrderPolynomial:
            return std::span<const std::size_t>(kSecondOrderTerms.indices.data(),
                                                kSecondOrderTerms.count);
        case PolyWarpMethod::ThirdOrderPolynomial:
            return std::span<const std::size_t>(kThirdOrderTerms.indices.data(),
                                                kThirdOrderTerms.count);
    }
    return {};
}

// --- PolyWarp -----------------------------------------------------------------

PolyWarp::PolyWarp(PolyWarpMethod method, gs::core::Point2D origin, gs::core::Point2D scale,
                   std::array<double, kPolyMaxTerms> coeff_x,
                   std::array<double, kPolyMaxTerms> coeff_y) noexcept
    : method_(method), origin_(origin), scale_(scale), coeff_x_(coeff_x), coeff_y_(coeff_y) {}

gs::core::Point2D PolyWarp::apply(double src_x, double src_y) const noexcept {
    const ActiveTermList terms = make_active_terms(method_);
    const ld u = (static_cast<ld>(src_x) - static_cast<ld>(origin_.x)) /
                 static_cast<ld>(scale_.x);
    const ld v = (static_cast<ld>(src_y) - static_cast<ld>(origin_.y)) /
                 static_cast<ld>(scale_.y);
    const ld px = eval_poly_ld(coeff_x_, u, v, terms);
    const ld py = eval_poly_ld(coeff_y_, u, v, terms);
    return gs::core::Point2D{static_cast<double>(px), static_cast<double>(py)};
}

void PolyWarp::apply(std::span<const gs::core::Point2D> src,
                     std::span<gs::core::Point2D> dst) const {
    if (dst.size() < src.size()) {
        throw std::invalid_argument("PolyWarp::apply: destination span is smaller than source");
    }
    for (std::size_t i = 0; i < src.size(); ++i) {
        dst[i] = apply(src[i].x, src[i].y);
    }
}

PolyWarpReport PolyWarp::evaluate_residuals(
    std::span<const PolyControlPoint> control_points) const {
    const ActiveTermList terms = make_active_terms(method_);
    PolyWarpReport report;
    report.point_count = control_points.size();
    report.residuals.reserve(control_points.size());

    const ld inv_sx = ld{1} / static_cast<ld>(scale_.x);
    const ld inv_sy = ld{1} / static_cast<ld>(scale_.y);
    const ld ox = static_cast<ld>(origin_.x);
    const ld oy = static_cast<ld>(origin_.y);

    ld sum_x2 = 0;
    ld sum_y2 = 0;
    ld sum_e2 = 0;
    ld max_e = 0;

    for (const PolyControlPoint& cp : control_points) {
        const ld u = (static_cast<ld>(cp.src_x) - ox) * inv_sx;
        const ld v = (static_cast<ld>(cp.src_y) - oy) * inv_sy;
        const ld px = eval_poly_ld(coeff_x_, u, v, terms);
        const ld py = eval_poly_ld(coeff_y_, u, v, terms);
        const ld dx = px - static_cast<ld>(cp.dst_x);
        const ld dy = py - static_cast<ld>(cp.dst_y);
        const ld e = std::hypot(dx, dy);

        sum_x2 += dx * dx;
        sum_y2 += dy * dy;
        sum_e2 += dx * dx + dy * dy;
        max_e = std::max(max_e, e);

        report.residuals.push_back(PolyPointResidual{static_cast<double>(dx),
                                                     static_cast<double>(dy),
                                                     static_cast<double>(e)});
    }

    if (!control_points.empty()) {
        const ld n = static_cast<ld>(control_points.size());
        report.rms = static_cast<double>(std::sqrt(sum_e2 / n));
        report.rms_x = static_cast<double>(std::sqrt(sum_x2 / n));
        report.rms_y = static_cast<double>(std::sqrt(sum_y2 / n));
    }
    report.max_error = static_cast<double>(max_e);
    return report;
}

double PolyWarp::rms(std::span<const PolyControlPoint> control_points) const {
    return evaluate_residuals(control_points).rms;
}

namespace {

// Re-express normalized basis coefficients in the raw (x, y) basis.
// f(x, y) = sum_{p,q} c_{pq} * ((x - ox)/sx)^p * ((y - oy)/sy)^q
//         = sum_{i,j} d_{ij} * x^i * y^j
std::array<double, kPolyMaxTerms> to_raw_coefficients(
    const std::array<double, kPolyMaxTerms>& coeff, const gs::core::Point2D& origin,
    const gs::core::Point2D& scale, const ActiveTermList& terms) {
    std::array<ld, kPolyMaxTerms> raw{};
    const ld ox = static_cast<ld>(origin.x);
    const ld oy = static_cast<ld>(origin.y);
    const ld sx = static_cast<ld>(scale.x);
    const ld sy = static_cast<ld>(scale.y);

    // Binomial coefficients up to degree 3.
    constexpr int kBinom[4][4] = {
        {1, 0, 0, 0},
        {1, 1, 0, 0},
        {1, 2, 1, 0},
        {1, 3, 3, 1},
    };

    for (std::size_t c = 0; c < terms.count; ++c) {
        const std::size_t slot = terms.indices[c];
        const int p = poly_detail::kPolyMonomials[slot].x_power;
        const int q = poly_detail::kPolyMonomials[slot].y_power;
        const ld coef = static_cast<ld>(coeff[slot]);

        ld sx_pow = 1;
        for (int k = 0; k < p; ++k) {
            sx_pow *= sx;
        }
        ld sy_pow = 1;
        for (int k = 0; k < q; ++k) {
            sy_pow *= sy;
        }
        const ld base = coef / (sx_pow * sy_pow);

        for (int i = 0; i <= p; ++i) {
            const ld cx = static_cast<ld>(kBinom[p][i]) *
                          std::pow(-ox, static_cast<ld>(p - i));
            for (int j = 0; j <= q; ++j) {
                const ld cy = static_cast<ld>(kBinom[q][j]) *
                              std::pow(-oy, static_cast<ld>(q - j));
                const std::size_t dst_slot = monomial_index(i, j);
                if (dst_slot < kPolyMaxTerms) {
                    raw[dst_slot] += base * cx * cy;
                }
            }
        }
    }

    std::array<double, kPolyMaxTerms> out{};
    for (std::size_t k = 0; k < kPolyMaxTerms; ++k) {
        out[k] = static_cast<double>(raw[k]);
    }
    return out;
}

} // namespace

std::array<double, kPolyMaxTerms> PolyWarp::raw_coefficients_x() const noexcept {
    return to_raw_coefficients(coeff_x_, origin_, scale_, make_active_terms(method_));
}

std::array<double, kPolyMaxTerms> PolyWarp::raw_coefficients_y() const noexcept {
    return to_raw_coefficients(coeff_y_, origin_, scale_, make_active_terms(method_));
}

// --- Fitting ------------------------------------------------------------------

gs::core::Result<PolyWarp> fit_poly_warp(PolyWarpMethod method,
                                         std::span<const PolyControlPoint> control_points) {
    using gs::core::ErrorCode;
    using gs::core::make_error;
    using gs::core::Result;
    using gs::core::unexpected;

    if (!is_valid_poly_warp_method(method)) {
        return unexpected(make_error(ErrorCode::InvalidArgument, "unknown polynomial warp method",
                                     "method enum value is out of range"));
    }

    const std::size_t min_pts = poly_min_points(method);
    if (control_points.size() < min_pts) {
        return unexpected(make_error(
            ErrorCode::InvalidArgument, "insufficient control points for polynomial warp",
            std::string("method ") + poly_warp_method_name(method) + " requires at least " +
                std::to_string(min_pts) + " control points, got " +
                std::to_string(control_points.size())));
    }

    // Validate finite coordinates and compute the source bounding box.
    double min_x = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const PolyControlPoint& cp : control_points) {
        if (!std::isfinite(cp.src_x) || !std::isfinite(cp.src_y) ||
            !std::isfinite(cp.dst_x) || !std::isfinite(cp.dst_y)) {
            return unexpected(make_error(ErrorCode::InvalidArgument,
                                         "non-finite control point coordinate",
                                         "all src/dst coordinates must be finite"));
        }
        min_x = std::min(min_x, cp.src_x);
        max_x = std::max(max_x, cp.src_x);
        min_y = std::min(min_y, cp.src_y);
        max_y = std::max(max_y, cp.src_y);
    }

    gs::core::Point2D origin{(min_x + max_x) * 0.5, (min_y + max_y) * 0.5};
    gs::core::Point2D scale{(max_x - min_x) * 0.5, (max_y - min_y) * 0.5};
    // Degenerate axis: keep a unit scale so the algebra stays finite; QR will
    // then report SingularMatrix because the design matrix loses rank.
    if (!(scale.x > 0)) {
        scale.x = 1.0;
    }
    if (!(scale.y > 0)) {
        scale.y = 1.0;
    }

    const ActiveTermList terms = make_active_terms(method);
    const std::size_t cols = terms.count;
    const std::size_t rows = control_points.size();

    // Augmented design matrix: cols polynomial columns + 2 RHS columns.
    std::vector<std::array<ld, kPolyMaxTerms + 2>> aug(rows);
    const ld ox = static_cast<ld>(origin.x);
    const ld oy = static_cast<ld>(origin.y);
    const ld inv_sx = ld{1} / static_cast<ld>(scale.x);
    const ld inv_sy = ld{1} / static_cast<ld>(scale.y);

    for (std::size_t i = 0; i < rows; ++i) {
        const PolyControlPoint& cp = control_points[i];
        const ld u = (static_cast<ld>(cp.src_x) - ox) * inv_sx;
        const ld v = (static_cast<ld>(cp.src_y) - oy) * inv_sy;
        const std::array<ld, kPolyMaxTerms> basis = eval_normalized_basis(u, v);
        aug[i].fill(0);
        for (std::size_t c = 0; c < cols; ++c) {
            aug[i][c] = basis[terms.indices[c]];
        }
        aug[i][cols] = static_cast<ld>(cp.dst_x);
        aug[i][cols + 1] = static_cast<ld>(cp.dst_y);
    }

    // Householder QR in extended precision.
    std::array<ld, 2 * kPolyMaxTerms> solution{};
    if (!householder_qr(aug, rows, cols, solution)) {
        return unexpected(make_error(ErrorCode::SingularMatrix,
                                     "polynomial warp design matrix is singular",
                                     "control points are degenerate (collinear, duplicated, "
                                     "or insufficient distinct positions)"));
    }

    std::array<double, kPolyMaxTerms> coeff_x{};
    std::array<double, kPolyMaxTerms> coeff_y{};
    for (std::size_t c = 0; c < cols; ++c) {
        const std::size_t slot = terms.indices[c];
        coeff_x[slot] = static_cast<double>(solution[c]);
        coeff_y[slot] = static_cast<double>(solution[kPolyMaxTerms + c]);
    }

    return PolyWarp(method, origin, scale, coeff_x, coeff_y);
}

gs::core::Result<PolyWarpFit> fit_poly_warp_with_report(
    PolyWarpMethod method, std::span<const PolyControlPoint> control_points) {
    auto fitted = fit_poly_warp(method, control_points);
    if (!fitted.has_value()) {
        return gs::core::unexpected(fitted.error());
    }
    PolyWarpReport report = fitted->evaluate_residuals(control_points);
    return PolyWarpFit{std::move(*fitted), std::move(report)};
}

} // namespace gs::crs
