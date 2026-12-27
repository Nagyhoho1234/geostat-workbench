#pragma once
// =============================================================================
//  gs_crs/warp_rbf.hpp — Exact RBF / IDW spatial warps (Task T-021, Ch. 26,
//  Doc 03 §5.1).
//
//  Implements the six exact warp methods of the 10-method spatial warp engine:
//
//    * ThinPlateSpline            phi(r) = r^2 * ln(r)                  N >= 4
//    * NaturalCubicSpline         phi(r) = r^3                         N >= 4
//    * MarkovSpline ("Marcov")    phi(r) = (1 + r/c) * exp(-r/c)       N >= 4
//    * ExponentialSpline          phi(r) = exp(-r/c)                   N >= 4
//    * RationalQuadraticSpline    phi(r) = 1 / (1 + r^2/c^2)           N >= 4
//    * InverseDistanceSquared     inverse squared distance weighted
//                                 average of GCP offsets (dX_i, dY_i)  N >= 4
//
//  The five radial basis function warps are exact interpolators of the form
//
//      X(u,v) = a0 + a1*u + a2*v + sum_i w_i * phi( |p - p_i| )
//      Y(u,v) = b0 + b1*u + b2*v + sum_i v_i * phi( |p - p_i| )
//
//  with the affine polynomial trend and the side conditions
//
//      sum_i w_i = 0,   sum_i w_i*u_i = 0,   sum_i w_i*v_i = 0
//
//  (and likewise for v_i), solved separately for X and Y as one
//  (N + 3) x (N + 3) symmetric system per axis.
//
//  The characteristic scale is c = mean pairwise control-point distance.
//  The fit is performed in isotropic normalised source coordinates
//
//      u = (x - origin_x) / scale,   v = (y - origin_y) / scale
//
//  which keeps the linear system well conditioned for large projected
//  coordinates (e.g. UTM) while leaving the affine trend space unchanged.
//  For every radial kernel the interpolant is invariant under this
//  re-parameterisation:
//    - TPS / NaturalCubic : the kernel is homogeneous; the extra term from
//      the scale factor is absorbed by the affine trend using the moment
//      side conditions.
//    - Markov / Exponential / RationalQuadratic : only r/c appears, which is
//      scale invariant because c is measured in the same coordinates.
//
//  Canonical method names (used for serialisation, e.g. `.georef`):
//    "ThinPlateSpline", "NaturalCubicSpline", "MarkovSpline",
//    "ExponentialSpline", "RationalQuadraticSpline", "InverseDistanceSquared".
//  parse_rbf_warp_method() is lenient (case-insensitive, ignores spaces,
//  underscores, hyphens) and accepts the legacy "Marcov" / "Marcov Spline"
//  spellings as aliases of MarkovSpline, as well as compact short names
//  ("TPS", "NatCubic", "Exp", "RatQuad", "IDW2", "IDW²").
// =============================================================================

#include <gs/core/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace gs::crs {

// --- Method enumeration ------------------------------------------------------
enum class RbfWarpMethod : std::uint8_t {
    ThinPlateSpline = 0,
    NaturalCubicSpline = 1,
    MarkovSpline = 2,             // legacy alias: "Marcov" / "Marcov Spline"
    ExponentialSpline = 3,
    RationalQuadraticSpline = 4,
    InverseDistanceSquared = 5
};

inline constexpr std::size_t kRbfMinPoints = 4;

[[nodiscard]] constexpr bool is_valid_rbf_warp_method(RbfWarpMethod method) noexcept {
    switch (method) {
        case RbfWarpMethod::ThinPlateSpline:
        case RbfWarpMethod::NaturalCubicSpline:
        case RbfWarpMethod::MarkovSpline:
        case RbfWarpMethod::ExponentialSpline:
        case RbfWarpMethod::RationalQuadraticSpline:
        case RbfWarpMethod::InverseDistanceSquared:
            return true;
    }
    return false;
}

// Minimum number of control points required by every RBF/IDW warp (4).
[[nodiscard]] constexpr std::size_t rbf_min_points(RbfWarpMethod method) noexcept {
    (void)method;
    return kRbfMinPoints;
}

// All six methods are exact interpolators at the control points (Ch. 26 notes
// that RMS is not reported for them).
[[nodiscard]] constexpr bool rbf_is_exact_interpolator(RbfWarpMethod method) noexcept {
    return is_valid_rbf_warp_method(method);
}

// True for the five radial basis function warps (affine trend + RBF sum);
// false for the inverse-distance-squared method.
[[nodiscard]] constexpr bool rbf_uses_affine_trend(RbfWarpMethod method) noexcept {
    return is_valid_rbf_warp_method(method) && method != RbfWarpMethod::InverseDistanceSquared;
}

// Canonical method name: "ThinPlateSpline", "NaturalCubicSpline",
// "MarkovSpline", "ExponentialSpline", "RationalQuadraticSpline",
// "InverseDistanceSquared" ("Unknown" for invalid enum values).
[[nodiscard]] const char* rbf_warp_method_name(RbfWarpMethod method) noexcept;

// Lenient parser: case-insensitive, ignores spaces / underscores / hyphens /
// dots / parentheses. "Marcov" and "Marcov Spline" are accepted as aliases of
// MarkovSpline (the legacy chapter-26 spelling).
[[nodiscard]] std::optional<RbfWarpMethod> parse_rbf_warp_method(std::string_view name) noexcept;

// --- Control point value type ------------------------------------------------
struct RbfControlPoint {
    double src_x{0.0};
    double src_y{0.0};
    double dst_x{0.0};
    double dst_y{0.0};
};

// --- Fitted warp -------------------------------------------------------------
class RbfWarp {
public:
    RbfWarp(const RbfWarp&) = default;
    RbfWarp(RbfWarp&&) noexcept = default;
    RbfWarp& operator=(const RbfWarp&) = default;
    RbfWarp& operator=(RbfWarp&&) noexcept = default;
    ~RbfWarp() = default;

    [[nodiscard]] RbfWarpMethod method() const noexcept { return method_; }
    [[nodiscard]] std::size_t point_count() const noexcept { return source_points_.size(); }
    [[nodiscard]] std::size_t min_points() const noexcept { return kRbfMinPoints; }
    [[nodiscard]] bool uses_affine_trend() const noexcept { return rbf_uses_affine_trend(method_); }

    // Evaluate the warp (source -> destination) at a single source coordinate.
    [[nodiscard]] gs::core::Point2D apply(double src_x, double src_y) const noexcept;
    [[nodiscard]] gs::core::Point2D apply(const gs::core::Point2D& src) const noexcept {
        return apply(src.x, src.y);
    }

    // Batch evaluation. Requires dst.size() >= src.size(); throws
    // std::invalid_argument otherwise.
    void apply(std::span<const gs::core::Point2D> src, std::span<gs::core::Point2D> dst) const;

    // Characteristic scale c = mean pairwise source distance, in the original
    // source coordinate units (used by Markov / Exponential / RationalQuadratic).
    [[nodiscard]] double characteristic_scale() const noexcept { return characteristic_scale_; }

    // Source coordinate normalisation: u = (x - origin.x) / scale,
    // v = (y - origin.y) / scale (isotropic).
    [[nodiscard]] gs::core::Point2D normalization_origin() const noexcept { return origin_; }
    [[nodiscard]] double normalization_scale() const noexcept { return scale_; }

    // Affine trend coefficients in normalised coordinates:
    //   axis = a0 + a1*u + a2*v + sum_i w_i * phi(|p - p_i|)
    // (all zero for InverseDistanceSquared).
    [[nodiscard]] std::array<double, 3> affine_coefficients_x() const noexcept;
    [[nodiscard]] std::array<double, 3> affine_coefficients_y() const noexcept;

    // RBF weights w_i (x axis) and v_i (y axis), in control-point order.
    // Empty for InverseDistanceSquared.
    [[nodiscard]] std::vector<double> weights_x() const;
    [[nodiscard]] std::vector<double> weights_y() const;

    // Control points used to fit this warp.
    [[nodiscard]] const std::vector<gs::core::Point2D>& source_points() const noexcept {
        return source_points_;
    }
    [[nodiscard]] const std::vector<gs::core::Point2D>& target_points() const noexcept {
        return target_points_;
    }

private:
    friend gs::core::Result<RbfWarp> fit_rbf_warp(RbfWarpMethod,
                                                   std::span<const RbfControlPoint>);

    RbfWarp() = default;

    RbfWarpMethod method_{RbfWarpMethod::ThinPlateSpline};
    gs::core::Point2D origin_{0.0, 0.0};
    double scale_{1.0};
    double characteristic_scale_{0.0};  // c in original source units
    double characteristic_norm_{1.0};   // c in normalised source units

    std::array<long double, 3> affine_x_{};
    std::array<long double, 3> affine_y_{};
    std::vector<long double> weights_x_;
    std::vector<long double> weights_y_;

    // InverseDistanceSquared: per-point offsets delta = destination - source.
    std::vector<long double> offset_x_;
    std::vector<long double> offset_y_;

    std::vector<gs::core::Point2D> source_points_;
    std::vector<gs::core::Point2D> target_points_;
};

// --- Fitting entry points ----------------------------------------------------
//
// Fits the requested exact RBF/IDW warp. Returns
//   ErrorCode::InvalidArgument — unknown method, fewer than 4 control points
//                                (N < kRbfMinPoints), or non-finite coordinates;
//   ErrorCode::SingularMatrix  — coincident source control points, all points
//                                identical, or a rank-deficient configuration
//                                (e.g. collinear points, which Ch. 26 forbids).
[[nodiscard]] gs::core::Result<RbfWarp> fit_rbf_warp(
    RbfWarpMethod method, std::span<const RbfControlPoint> control_points);

// Convenience overload accepting a method name; lenient parsing as in
// parse_rbf_warp_method() (so "Marcov" is accepted). Unknown names return
// ErrorCode::InvalidArgument.
[[nodiscard]] gs::core::Result<RbfWarp> fit_rbf_warp(
    std::string_view method_name, std::span<const RbfControlPoint> control_points);

} // namespace gs::crs
