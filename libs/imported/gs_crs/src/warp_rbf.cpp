// =============================================================================
//  gs_crs/warp_rbf.cpp — Exact RBF / IDW spatial warps (Task T-021, Doc 03 §5.1)
//
//  All arithmetic in the fit and evaluation is performed in extended precision
//  (long double) so that control points are reproduced far better than the
//  1e-9 absolute gate even for projected coordinates of ~1e6.
// =============================================================================

#include "warp_rbf.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace gs::crs {
namespace {

using ld = long double;

// --- Name normalisation ------------------------------------------------------
std::string normalise_name(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (char ch : name) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) != 0) {
            out.push_back(static_cast<char>(std::tolower(uc)));
        }
        // UTF-8 bytes of '²' etc. are >= 0x80 and never alnum in the "C" locale;
        // they are dropped so "IDW²" collapses to "idw".
    }
    return out;
}

// --- Dense LU with partial pivoting (long double) ----------------------------
struct LuFactor {
    std::size_t n{0};
    std::vector<ld> lu;
    std::vector<std::size_t> piv;  // row permutation
    bool ok{false};

    [[nodiscard]] ld& at(std::size_t r, std::size_t c) noexcept { return lu[r * n + c]; }
    [[nodiscard]] ld at(std::size_t r, std::size_t c) const noexcept { return lu[r * n + c]; }

    // Factor A (row-major n x n). Singularity is detected when a pivot falls
    // below tol_abs.
    bool factor(const std::vector<ld>& a, std::size_t n_, ld tol_abs) {
        n = n_;
        lu = a;
        piv.resize(n);
        for (std::size_t i = 0; i < n; ++i) piv[i] = i;

        for (std::size_t k = 0; k < n; ++k) {
            std::size_t p = k;
            ld best = std::abs(at(k, k));
            for (std::size_t r = k + 1; r < n; ++r) {
                const ld v = std::abs(at(r, k));
                if (v > best) {
                    best = v;
                    p = r;
                }
            }
            if (!(best > tol_abs) || !std::isfinite(static_cast<double>(best))) {
                ok = false;
                return false;
            }
            if (p != k) {
                for (std::size_t c = 0; c < n; ++c) std::swap(at(k, c), at(p, c));
                std::swap(piv[k], piv[p]);
            }
            const ld akk = at(k, k);
            for (std::size_t r = k + 1; r < n; ++r) {
                const ld f = at(r, k) / akk;
                at(r, k) = f;
                if (f != 0.0L) {
                    for (std::size_t c = k + 1; c < n; ++c) {
                        at(r, c) -= f * at(k, c);
                    }
                }
            }
        }
        ok = true;
        return true;
    }

    // Solve A x = b using the factors. Returns false on non-finite result.
    bool solve(const std::vector<ld>& b, std::vector<ld>& x) const {
        if (!ok || b.size() != n) return false;
        x.assign(n, 0.0L);
        for (std::size_t i = 0; i < n; ++i) x[i] = b[piv[i]];
        // Forward substitution (unit lower triangular).
        for (std::size_t i = 0; i < n; ++i) {
            ld s = x[i];
            for (std::size_t j = 0; j < i; ++j) s -= at(i, j) * x[j];
            x[i] = s;
        }
        // Back substitution.
        for (std::size_t i = n; i-- > 0;) {
            ld s = x[i];
            for (std::size_t j = i + 1; j < n; ++j) s -= at(i, j) * x[j];
            x[i] = s / at(i, i);
        }
        for (ld v : x) {
            if (!std::isfinite(static_cast<double>(v))) return false;
        }
        return true;
    }

    // Solve with one step of iterative refinement using the original matrix.
    bool solve_refined(const std::vector<ld>& original, const std::vector<ld>& b,
                       std::vector<ld>& x) const {
        if (!solve(b, x)) return false;
        // Residual r = b - A x (computed in extended precision).
        std::vector<ld> r(n, 0.0L);
        for (std::size_t i = 0; i < n; ++i) {
            ld s = b[i];
            for (std::size_t j = 0; j < n; ++j) s -= original[i * n + j] * x[j];
            r[i] = s;
        }
        std::vector<ld> dx;
        if (solve(r, dx)) {
            for (std::size_t i = 0; i < n; ++i) x[i] += dx[i];
        }
        for (ld v : x) {
            if (!std::isfinite(static_cast<double>(v))) return false;
        }
        return true;
    }
};

// --- Kernel evaluation (normalised coordinates) ------------------------------
// r_n : normalised source distance |p - p_i| / scale
// c_n : normalised characteristic scale (mean pairwise distance / scale)
// scale : normalisation scale (original units per normalised unit)
ld kernel_value(RbfWarpMethod method, ld r_n, ld c_n, ld scale) noexcept {
    switch (method) {
        case RbfWarpMethod::ThinPlateSpline: {
            if (r_n <= 0.0L) return 0.0L;
            // phi_raw(r_raw) = r_raw^2 ln(r_raw) with r_raw = scale * r_n.
            // Evaluated as (1/scale^2) * phi_raw(scale * r_n) so matrix entries
            // stay O(1); the constant factor 1/scale^2 is absorbed exactly by
            // the RBF weights, so the interpolant is unchanged.
            return r_n * r_n * std::log(scale * r_n);
        }
        case RbfWarpMethod::NaturalCubicSpline: {
            // phi_raw(r) = r^3 ; normalised by 1/scale^3.
            return r_n * r_n * r_n;
        }
        case RbfWarpMethod::MarkovSpline: {
            const ld t = r_n / c_n;
            return (1.0L + t) * std::exp(-t);
        }
        case RbfWarpMethod::ExponentialSpline: {
            const ld t = r_n / c_n;
            return std::exp(-t);
        }
        case RbfWarpMethod::RationalQuadraticSpline: {
            const ld t = r_n / c_n;
            return 1.0L / (1.0L + t * t);
        }
        case RbfWarpMethod::InverseDistanceSquared:
            break;
    }
    return 0.0L;
}

} // namespace

// --- Method names ------------------------------------------------------------
const char* rbf_warp_method_name(RbfWarpMethod method) noexcept {
    switch (method) {
        case RbfWarpMethod::ThinPlateSpline:        return "ThinPlateSpline";
        case RbfWarpMethod::NaturalCubicSpline:     return "NaturalCubicSpline";
        case RbfWarpMethod::MarkovSpline:           return "MarkovSpline";
        case RbfWarpMethod::ExponentialSpline:      return "ExponentialSpline";
        case RbfWarpMethod::RationalQuadraticSpline: return "RationalQuadraticSpline";
        case RbfWarpMethod::InverseDistanceSquared: return "InverseDistanceSquared";
    }
    return "Unknown";
}

std::optional<RbfWarpMethod> parse_rbf_warp_method(std::string_view name) noexcept {
    const std::string key = normalise_name(name);
    if (key.empty()) return std::nullopt;

    // Thin Plate Spline
    if (key == "thinplatespline" || key == "thinplate" || key == "tps" || key == "thinplatesplines")
        return RbfWarpMethod::ThinPlateSpline;

    // Natural Cubic Spline
    if (key == "naturalcubicspline" || key == "naturalcubic" || key == "natcubic" ||
        key == "naturalcubicsplines")
        return RbfWarpMethod::NaturalCubicSpline;

    // Markov Spline (legacy "Marcov" alias accepted)
    if (key == "markovspline" || key == "markov" || key == "markovsplines" ||
        key == "marcovspline" || key == "marcov" || key == "marcovsplines")
        return RbfWarpMethod::MarkovSpline;

    // Exponential Spline
    if (key == "exponentialspline" || key == "exponential" || key == "exponentialsplines" ||
        key == "exp")
        return RbfWarpMethod::ExponentialSpline;

    // Rational Quadratic Spline
    if (key == "rationalquadraticspline" || key == "rationalquadratic" ||
        key == "rationalquadraticsplines" || key == "ratquad" || key == "rational")
        return RbfWarpMethod::RationalQuadraticSpline;

    // Inverse Distance Squared ("IDW²" collapses to "idw" after stripping the
    // non-ASCII superscript)
    if (key == "inversedistancesquared" || key == "inversedistancesqd" ||
        key == "inversedistance" || key == "idw2" || key == "idwsquared" || key == "idw")
        return RbfWarpMethod::InverseDistanceSquared;

    return std::nullopt;
}

// --- Evaluation --------------------------------------------------------------
gs::core::Point2D RbfWarp::apply(double src_x, double src_y) const noexcept {
    if (source_points_.empty()) return {src_x, src_y};

    const ld inv_scale = 1.0L / static_cast<ld>(scale_);
    const ld u = (static_cast<ld>(src_x) - static_cast<ld>(origin_.x)) * inv_scale;
    const ld v = (static_cast<ld>(src_y) - static_cast<ld>(origin_.y)) * inv_scale;

    if (method_ == RbfWarpMethod::InverseDistanceSquared) {
        ld num_x = 0.0L, num_y = 0.0L, den = 0.0L;
        const std::size_t n = source_points_.size();
        for (std::size_t i = 0; i < n; ++i) {
            const ld dx = static_cast<ld>(src_x) - static_cast<ld>(source_points_[i].x);
            const ld dy = static_cast<ld>(src_y) - static_cast<ld>(source_points_[i].y);
            const ld d2 = dx * dx + dy * dy;
            if (d2 == 0.0L) {
                // Exact interpolator: a query at a control point returns that
                // control point's target coordinate.
                return target_points_[i];
            }
            const ld w = 1.0L / d2;
            num_x += w * offset_x_[i];
            num_y += w * offset_y_[i];
            den += w;
        }
        return {static_cast<double>(static_cast<ld>(src_x) + num_x / den),
                static_cast<double>(static_cast<ld>(src_y) + num_y / den)};
    }

    const ld c_n = static_cast<ld>(characteristic_norm_);
    ld fx = affine_x_[0] + affine_x_[1] * u + affine_x_[2] * v;
    ld fy = affine_y_[0] + affine_y_[1] * u + affine_y_[2] * v;
    const std::size_t n = source_points_.size();
    for (std::size_t i = 0; i < n; ++i) {
        const ld du = u - (static_cast<ld>(source_points_[i].x) - static_cast<ld>(origin_.x)) * inv_scale;
        const ld dv = v - (static_cast<ld>(source_points_[i].y) - static_cast<ld>(origin_.y)) * inv_scale;
        const ld r = std::sqrt(du * du + dv * dv);
        const ld phi = kernel_value(method_, r, c_n, static_cast<ld>(scale_));
        fx += weights_x_[i] * phi;
        fy += weights_y_[i] * phi;
    }
    return {static_cast<double>(fx), static_cast<double>(fy)};
}

void RbfWarp::apply(std::span<const gs::core::Point2D> src,
                    std::span<gs::core::Point2D> dst) const {
    if (dst.size() < src.size()) {
        throw std::invalid_argument("RbfWarp::apply: destination span is smaller than source span");
    }
    for (std::size_t i = 0; i < src.size(); ++i) {
        dst[i] = apply(src[i].x, src[i].y);
    }
}

std::array<double, 3> RbfWarp::affine_coefficients_x() const noexcept {
    return {static_cast<double>(affine_x_[0]), static_cast<double>(affine_x_[1]),
            static_cast<double>(affine_x_[2])};
}

std::array<double, 3> RbfWarp::affine_coefficients_y() const noexcept {
    return {static_cast<double>(affine_y_[0]), static_cast<double>(affine_y_[1]),
            static_cast<double>(affine_y_[2])};
}

std::vector<double> RbfWarp::weights_x() const {
    std::vector<double> out;
    out.reserve(weights_x_.size());
    for (ld w : weights_x_) out.push_back(static_cast<double>(w));
    return out;
}

std::vector<double> RbfWarp::weights_y() const {
    std::vector<double> out;
    out.reserve(weights_y_.size());
    for (ld w : weights_y_) out.push_back(static_cast<double>(w));
    return out;
}

namespace {
using gs::core::Error;
using gs::core::ErrorCode;

template <typename T>
gs::core::Result<T> fail(ErrorCode code, std::string message, std::string detail = {}) {
    return gs::core::Result<T>(gs::core::unexpected(Error{code, std::move(message), std::move(detail)}));
}
} // namespace

// --- Fitting -----------------------------------------------------------------
gs::core::Result<RbfWarp> fit_rbf_warp(RbfWarpMethod method,
                                       std::span<const RbfControlPoint> control_points) {
    if (!is_valid_rbf_warp_method(method)) {
        return fail<RbfWarp>(ErrorCode::InvalidArgument,
                               "fit_rbf_warp: unknown warp method",
                               std::string("enum value=") +
                                   std::to_string(static_cast<int>(method)));
    }
    const std::size_t n = control_points.size();
    if (n < kRbfMinPoints) {
        return fail<RbfWarp>(
            ErrorCode::InvalidArgument,
            "fit_rbf_warp: at least 4 control points are required",
            "received " + std::to_string(n) + " control points");
    }
    for (std::size_t i = 0; i < n; ++i) {
        const auto& p = control_points[i];
        if (!std::isfinite(p.src_x) || !std::isfinite(p.src_y) ||
            !std::isfinite(p.dst_x) || !std::isfinite(p.dst_y)) {
            return fail<RbfWarp>(ErrorCode::InvalidArgument,
                                   "fit_rbf_warp: non-finite control point coordinate",
                                   "point index " + std::to_string(i));
        }
    }

    // --- Normalisation (isotropic) -------------------------------------------
    ld sum_x = 0.0L, sum_y = 0.0L;
    for (const auto& p : control_points) {
        sum_x += static_cast<ld>(p.src_x);
        sum_y += static_cast<ld>(p.src_y);
    }
    const gs::core::Point2D origin{static_cast<double>(sum_x / static_cast<ld>(n)),
                                   static_cast<double>(sum_y / static_cast<ld>(n))};

    ld max_r = 0.0L;
    for (const auto& p : control_points) {
        const ld dx = static_cast<ld>(p.src_x) - static_cast<ld>(origin.x);
        const ld dy = static_cast<ld>(p.src_y) - static_cast<ld>(origin.y);
        max_r = std::max(max_r, std::sqrt(dx * dx + dy * dy));
    }
    if (!(max_r > 0.0L)) {
        return fail<RbfWarp>(ErrorCode::SingularMatrix,
                               "fit_rbf_warp: all source control points coincide");
    }
    const ld scale = max_r;  // normalised coordinates lie in the unit disk

    // Normalised source coordinates.
    std::vector<ld> ux(n), uy(n);
    for (std::size_t i = 0; i < n; ++i) {
        ux[i] = (static_cast<ld>(control_points[i].src_x) - static_cast<ld>(origin.x)) / scale;
        uy[i] = (static_cast<ld>(control_points[i].src_y) - static_cast<ld>(origin.y)) / scale;
    }

    // Mean pairwise distance (characteristic scale c), original units.
    ld pair_sum = 0.0L;
    std::size_t pair_count = 0;
    ld min_pair = std::numeric_limits<ld>::infinity();
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            const ld dx = static_cast<ld>(control_points[i].src_x) -
                          static_cast<ld>(control_points[j].src_x);
            const ld dy = static_cast<ld>(control_points[i].src_y) -
                          static_cast<ld>(control_points[j].src_y);
            const ld d = std::sqrt(dx * dx + dy * dy);
            pair_sum += d;
            ++pair_count;
            min_pair = std::min(min_pair, d);
        }
    }
    const ld c_raw = pair_sum / static_cast<ld>(pair_count);
    if (!(c_raw > 0.0L) || !(min_pair > 0.0L)) {
        return fail<RbfWarp>(ErrorCode::SingularMatrix,
                               "fit_rbf_warp: coincident source control points");
    }

    RbfWarp warp;
    warp.method_ = method;
    warp.origin_ = origin;
    warp.scale_ = static_cast<double>(scale);
    warp.characteristic_scale_ = static_cast<double>(c_raw);
    warp.characteristic_norm_ = static_cast<double>(c_raw / scale);
    warp.source_points_.resize(n);
    warp.target_points_.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        warp.source_points_[i] = {control_points[i].src_x, control_points[i].src_y};
        warp.target_points_[i] = {control_points[i].dst_x, control_points[i].dst_y};
    }

    // --- Inverse Distance Squared --------------------------------------------
    if (method == RbfWarpMethod::InverseDistanceSquared) {
        warp.offset_x_.resize(n);
        warp.offset_y_.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            warp.offset_x_[i] = static_cast<ld>(control_points[i].dst_x) -
                                static_cast<ld>(control_points[i].src_x);
            warp.offset_y_[i] = static_cast<ld>(control_points[i].dst_y) -
                                static_cast<ld>(control_points[i].src_y);
        }
        return warp;
    }

    // --- RBF with affine trend: (N + 3) x (N + 3) symmetric system ------------
    const std::size_t m = n + 3;
    std::vector<ld> a(static_cast<std::size_t>(m) * m, 0.0L);
    const ld c_n = c_raw / scale;

    ld max_abs = 0.0L;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i; j < n; ++j) {
            const ld dx = ux[i] - ux[j];
            const ld dy = uy[i] - uy[j];
            const ld r = std::sqrt(dx * dx + dy * dy);
            const ld phi = kernel_value(method, r, c_n, scale);
            a[i * m + j] = phi;
            a[j * m + i] = phi;
            max_abs = std::max(max_abs, std::abs(phi));
        }
    }
    // Polynomial block P: rows i, columns n, n+1, n+2  ->  [1, u_i, v_i]
    for (std::size_t i = 0; i < n; ++i) {
        a[i * m + (n + 0)] = 1.0L;
        a[i * m + (n + 1)] = ux[i];
        a[i * m + (n + 2)] = uy[i];
        a[(n + 0) * m + i] = 1.0L;
        a[(n + 1) * m + i] = ux[i];
        a[(n + 2) * m + i] = uy[i];
    }
    // Lower-right 3x3 block stays zero.
    max_abs = std::max(max_abs, 1.0L);

    const ld lu_tol = max_abs * static_cast<ld>(m) * 64.0L * std::numeric_limits<ld>::epsilon();
    LuFactor lu;
    if (!lu.factor(a, m, lu_tol)) {
        return fail<RbfWarp>(ErrorCode::SingularMatrix,
                               "fit_rbf_warp: singular RBF system (degenerate control points)",
                               "method=" + std::string(rbf_warp_method_name(method)) +
                                   " points=" + std::to_string(n));
    }

    // Target coordinates are centred on their mean for conditioning; the
    // constant is restored through the affine term a0 afterwards.
    ld mean_dx = 0.0L, mean_dy = 0.0L;
    for (std::size_t i = 0; i < n; ++i) {
        mean_dx += static_cast<ld>(control_points[i].dst_x);
        mean_dy += static_cast<ld>(control_points[i].dst_y);
    }
    mean_dx /= static_cast<ld>(n);
    mean_dy /= static_cast<ld>(n);

    std::vector<ld> rhs_x(m, 0.0L), rhs_y(m, 0.0L);
    for (std::size_t i = 0; i < n; ++i) {
        rhs_x[i] = static_cast<ld>(control_points[i].dst_x) - mean_dx;
        rhs_y[i] = static_cast<ld>(control_points[i].dst_y) - mean_dy;
    }

    std::vector<ld> sol_x, sol_y;
    if (!lu.solve_refined(a, rhs_x, sol_x) || !lu.solve_refined(a, rhs_y, sol_y)) {
        return fail<RbfWarp>(ErrorCode::SingularMatrix,
                               "fit_rbf_warp: failed to solve RBF system",
                               "method=" + std::string(rbf_warp_method_name(method)));
    }

    warp.weights_x_.assign(sol_x.begin(), sol_x.begin() + static_cast<std::ptrdiff_t>(n));
    warp.weights_y_.assign(sol_y.begin(), sol_y.begin() + static_cast<std::ptrdiff_t>(n));
    warp.affine_x_ = {sol_x[n] + mean_dx, sol_x[n + 1], sol_x[n + 2]};
    warp.affine_y_ = {sol_y[n] + mean_dy, sol_y[n + 1], sol_y[n + 2]};

    for (ld v : warp.weights_x_)
        if (!std::isfinite(static_cast<double>(v)))
            return fail<RbfWarp>(ErrorCode::SingularMatrix, "fit_rbf_warp: non-finite weights");
    for (ld v : warp.weights_y_)
        if (!std::isfinite(static_cast<double>(v)))
            return fail<RbfWarp>(ErrorCode::SingularMatrix, "fit_rbf_warp: non-finite weights");

    return warp;
}

gs::core::Result<RbfWarp> fit_rbf_warp(std::string_view method_name,
                                       std::span<const RbfControlPoint> control_points) {
    const auto parsed = parse_rbf_warp_method(method_name);
    if (!parsed) {
        return fail<RbfWarp>(gs::core::ErrorCode::InvalidArgument,
                             "fit_rbf_warp: unknown warp method name", std::string(method_name));
    }
    return fit_rbf_warp(*parsed, control_points);
}

} // namespace gs::crs
