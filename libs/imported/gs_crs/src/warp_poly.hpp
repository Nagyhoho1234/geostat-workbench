#pragma once
// =============================================================================
//  gs_crs/warp_poly.hpp — Polynomial spatial warps (Task T-020, Doc 03 §5.1)
//
//  Implements the four polynomial warp methods of the 10-method spatial warp
//  engine:
//
//    * Affine                    (6-param OLS)       : 1, x, y          N >= 3
//    * 1st-Order Bilinear        (8-param OLS)       : + x*y            N >= 4
//    * 2nd-Order Polynomial      (12-param OLS)      : complete deg 2   N >= 6
//    * 3rd-Order Polynomial      (20-param OLS)      : complete deg 3   N >= 10
//
//  Each axis (X and Y) is fitted independently by ordinary least squares.
//  The fit is performed in normalized source coordinates
//      u = (x - origin_x) / scale_x,  v = (y - origin_y) / scale_y
//  so that the design matrix is well conditioned even for large projected
//  coordinates (e.g. UTM). The polynomial space is invariant under this
//  affine re-parameterisation, so the fitted surface is the exact OLS
//  solution; raw-coordinate coefficients are available for inspection via
//  raw_coefficients_x() / raw_coefficients_y().
//
//  Per-point residuals (dx, dy, error = hypot(dx, dy)) and the RMS errors
//  are computed against the control points:
//      rms   = sqrt( sum(dx^2 + dy^2) / N )   (2-D total RMS)
//      rms_x = sqrt( sum(dx^2) / N )
//      rms_y = sqrt( sum(dy^2) / N )
//  where dx = predicted_x - target_x and dy = predicted_y - target_y.
//
//  Monomial ordering used by coefficient arrays (10 slots):
//      index:  0    1    2    3    4     5    6    7     8     9
//      term :  1    x    y    x^2  x*y   y^2  x^3  x^2*y x*y^2 y^3
//  (for the normalized basis substitute u for x and v for y).
//  FirstOrderBilinear uses indices {0, 1, 2, 4}.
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
enum class PolyWarpMethod : std::uint8_t {
    Affine = 0,                 // 1, u, v                    (3 terms)
    FirstOrderBilinear = 1,     // 1, u, v, u*v               (4 terms)
    SecondOrderPolynomial = 2,  // complete degree 2          (6 terms)
    ThirdOrderPolynomial = 3    // complete degree 3          (10 terms)
};

inline constexpr std::size_t kPolyMaxTerms = 10;

namespace poly_detail {
struct PolyMonomial {
    int x_power;
    int y_power;
};

// Monomial ordering shared by all coefficient arrays (max total degree 3).
inline constexpr std::array<PolyMonomial, kPolyMaxTerms> kPolyMonomials = {{
    {0, 0},  //  0: 1
    {1, 0},  //  1: u
    {0, 1},  //  2: v
    {2, 0},  //  3: u^2
    {1, 1},  //  4: uv
    {0, 2},  //  5: v^2
    {3, 0},  //  6: u^3
    {2, 1},  //  7: u^2 v
    {1, 2},  //  8: u v^2
    {0, 3},  //  9: v^3
}};
} // namespace poly_detail

[[nodiscard]] constexpr bool is_valid_poly_warp_method(PolyWarpMethod method) noexcept {
    switch (method) {
        case PolyWarpMethod::Affine:
        case PolyWarpMethod::FirstOrderBilinear:
        case PolyWarpMethod::SecondOrderPolynomial:
        case PolyWarpMethod::ThirdOrderPolynomial:
            return true;
    }
    return false;
}

// Number of polynomial terms fitted per axis (3 / 4 / 6 / 10).
[[nodiscard]] constexpr std::size_t poly_term_count(PolyWarpMethod method) noexcept {
    switch (method) {
        case PolyWarpMethod::Affine:                 return 3;
        case PolyWarpMethod::FirstOrderBilinear:     return 4;
        case PolyWarpMethod::SecondOrderPolynomial:  return 6;
        case PolyWarpMethod::ThirdOrderPolynomial:   return 10;
    }
    return 0;
}

// Minimum number of control points required to fit the method (3 / 4 / 6 / 10).
[[nodiscard]] constexpr std::size_t poly_min_points(PolyWarpMethod method) noexcept {
    return poly_term_count(method);
}

// Polynomial total degree of the method: Affine/Bilinear = 1, deg-2 = 2, deg-3 = 3.
[[nodiscard]] constexpr std::size_t poly_degree(PolyWarpMethod method) noexcept {
    switch (method) {
        case PolyWarpMethod::Affine:                 return 1;
        case PolyWarpMethod::FirstOrderBilinear:     return 1;
        case PolyWarpMethod::SecondOrderPolynomial:  return 2;
        case PolyWarpMethod::ThirdOrderPolynomial:   return 3;
    }
    return 0;
}

// Canonical method names: "Affine", "1stOrderBilinear", "2ndOrderPolynomial",
// "3rdOrderPolynomial" (returns "Unknown" for invalid enum values).
[[nodiscard]] const char* poly_warp_method_name(PolyWarpMethod method) noexcept;

// Lenient parser (case-insensitive, ignores spaces/underscores/hyphens).
// Accepts e.g. "Affine", "1st-Order Bilinear", "Bilinear", "1stOrder",
// "2nd Order Polynomial", "Polynomial2", "Quadratic", "3rdOrder", "Cubic".
[[nodiscard]] std::optional<PolyWarpMethod> parse_poly_warp_method(std::string_view name) noexcept;

// Indices into poly_detail::kPolyMonomials that are active for a method, in
// the design-matrix column order used during fitting.
[[nodiscard]] std::span<const std::size_t> poly_active_term_indices(PolyWarpMethod method) noexcept;

// --- Control point & residual value types ------------------------------------
struct PolyControlPoint {
    double src_x{0.0};
    double src_y{0.0};
    double dst_x{0.0};
    double dst_y{0.0};
};

struct PolyPointResidual {
    double dx{0.0};     // predicted x - target x
    double dy{0.0};     // predicted y - target y
    double error{0.0};  // hypot(dx, dy)
};

struct PolyWarpReport {
    std::size_t point_count{0};
    double rms{0.0};       // sqrt( sum(dx^2 + dy^2) / N )
    double rms_x{0.0};     // sqrt( sum(dx^2) / N )
    double rms_y{0.0};     // sqrt( sum(dy^2) / N )
    double max_error{0.0}; // max over points of hypot(dx, dy)
    std::vector<PolyPointResidual> residuals;
};

// --- Fitted polynomial warp --------------------------------------------------
class PolyWarp {
public:
    PolyWarp(const PolyWarp&) = default;
    PolyWarp(PolyWarp&&) noexcept = default;
    PolyWarp& operator=(const PolyWarp&) = default;
    PolyWarp& operator=(PolyWarp&&) noexcept = default;
    ~PolyWarp() = default;

    [[nodiscard]] PolyWarpMethod method() const noexcept { return method_; }
    [[nodiscard]] std::size_t degree() const noexcept { return poly_degree(method_); }
    [[nodiscard]] std::size_t term_count() const noexcept { return poly_term_count(method_); }
    [[nodiscard]] std::size_t min_points() const noexcept { return poly_min_points(method_); }

    // Evaluate the warp at a single source coordinate.
    [[nodiscard]] gs::core::Point2D apply(double src_x, double src_y) const noexcept;
    [[nodiscard]] gs::core::Point2D apply(const gs::core::Point2D& src) const noexcept {
        return apply(src.x, src.y);
    }

    // Batch evaluation. Requires dst.size() >= src.size(); throws
    // std::invalid_argument otherwise.
    void apply(std::span<const gs::core::Point2D> src, std::span<gs::core::Point2D> dst) const;

    // Per-point residuals and RMS statistics over the supplied control points.
    [[nodiscard]] PolyWarpReport evaluate_residuals(
        std::span<const PolyControlPoint> control_points) const;
    [[nodiscard]] double rms(std::span<const PolyControlPoint> control_points) const;

    // Source-coordinate normalization: u = (x - origin.x) / scale.x,
    // v = (y - origin.y) / scale.y.
    [[nodiscard]] gs::core::Point2D normalization_origin() const noexcept { return origin_; }
    [[nodiscard]] gs::core::Point2D normalization_scale() const noexcept { return scale_; }

    // Coefficients in the normalized basis, indexed by
    // poly_detail::kPolyMonomials (inactive slots are zero).
    [[nodiscard]] const std::array<double, kPolyMaxTerms>& coefficients_x() const noexcept {
        return coeff_x_;
    }
    [[nodiscard]] const std::array<double, kPolyMaxTerms>& coefficients_y() const noexcept {
        return coeff_y_;
    }

    // Coefficients converted to the raw source basis (x, y), same monomial
    // ordering. For Affine: slot 0 = constant, slot 1 = dX/dx, slot 2 = dX/dy.
    [[nodiscard]] std::array<double, kPolyMaxTerms> raw_coefficients_x() const noexcept;
    [[nodiscard]] std::array<double, kPolyMaxTerms> raw_coefficients_y() const noexcept;

private:
    friend gs::core::Result<PolyWarp> fit_poly_warp(PolyWarpMethod method,
                                                    std::span<const PolyControlPoint> control_points);

    PolyWarp(PolyWarpMethod method, gs::core::Point2D origin, gs::core::Point2D scale,
             std::array<double, kPolyMaxTerms> coeff_x,
             std::array<double, kPolyMaxTerms> coeff_y) noexcept;

    PolyWarpMethod method_{PolyWarpMethod::Affine};
    gs::core::Point2D origin_{0.0, 0.0};
    gs::core::Point2D scale_{1.0, 1.0};
    std::array<double, kPolyMaxTerms> coeff_x_{};
    std::array<double, kPolyMaxTerms> coeff_y_{};
};

// --- Fitting entry points ----------------------------------------------------
//
// Fits the requested polynomial warp by ordinary least squares. Returns
//   ErrorCode::InvalidArgument — unknown method, too few control points
//                                (N < poly_min_points(method)), or non-finite
//                                control point coordinates;
//   ErrorCode::SingularMatrix  — degenerate / rank-deficient configuration
//                                (e.g. collinear points, duplicated points).
[[nodiscard]] gs::core::Result<PolyWarp> fit_poly_warp(
    PolyWarpMethod method, std::span<const PolyControlPoint> control_points);

struct PolyWarpFit {
    PolyWarp warp;
    PolyWarpReport report;
};

// Convenience wrapper returning the fitted warp together with its residual /
// RMS report evaluated on the same control points.
[[nodiscard]] gs::core::Result<PolyWarpFit> fit_poly_warp_with_report(
    PolyWarpMethod method, std::span<const PolyControlPoint> control_points);

} // namespace gs::crs
