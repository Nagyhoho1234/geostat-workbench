// =============================================================================
//  tests/unit/test_t-020.cpp — Polynomial spatial warps (T-020, Doc 03 §5.1)
//
//  Covers:
//    * Minimum point guards 3 / 4 / 6 / 10 (and one below each)
//    * Exact recovery of known affine rotation+scale to < 1e-12 (raw coeffs)
//    * Exact recovery of 1st-order bilinear, 2nd-order and 3rd-order polynomials
//    * Per-point residuals + RMS matching analytical ground truth to < 1e-12
//    * Error paths (unknown method, non-finite coords, singular configurations)
//    * Method-name parsing / metadata / batch evaluation
// =============================================================================

#include "../../libs/gs_crs/src/warp_poly.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

using namespace gs::crs;
using gs::core::ErrorCode;
using gs::core::Point2D;

namespace {

struct Truth {
    // dst_x = sum c_x[slot] * monomial(x, y); same for y.
    std::array<double, kPolyMaxTerms> cx{};
    std::array<double, kPolyMaxTerms> cy{};
};

double eval_monomials(double x, double y, const std::array<double, kPolyMaxTerms>& c) {
    const double terms[kPolyMaxTerms] = {1.0, x, y, x * x, x * y, y * y,
                                         x * x * x, x * x * y, x * y * y, y * y * y};
    double s = 0.0;
    for (std::size_t k = 0; k < kPolyMaxTerms; ++k) {
        s += c[k] * terms[k];
    }
    return s;
}

std::vector<PolyControlPoint> sample(const Truth& t,
                                     const std::vector<Point2D>& src) {
    std::vector<PolyControlPoint> out;
    out.reserve(src.size());
    for (const Point2D& p : src) {
        out.push_back(PolyControlPoint{p.x, p.y,
                                       eval_monomials(p.x, p.y, t.cx),
                                       eval_monomials(p.x, p.y, t.cy)});
    }
    return out;
}

// 12 generic, well-spread source points (no 4-point subsets degenerate).
std::vector<Point2D> twelve_points() {
    return {{-3.0, -2.0}, {-1.5, -2.5}, {0.0, -1.0}, {2.0, -2.0},
            {3.0, 0.5},   {1.0, 1.0},   {-1.0, 2.0}, {-2.5, 1.5},
            {0.5, 2.5},   {-0.5, -0.5}, {2.5, 2.0},  {-3.5, 0.0}};
}

constexpr double kTol = 1e-12;

} // namespace

// --- Method metadata & guards ------------------------------------------------

TEST_CASE("T-020 min point guards are 3/4/6/10", "[t020][warp_poly]") {
    REQUIRE(poly_min_points(PolyWarpMethod::Affine) == 3);
    REQUIRE(poly_min_points(PolyWarpMethod::FirstOrderBilinear) == 4);
    REQUIRE(poly_min_points(PolyWarpMethod::SecondOrderPolynomial) == 6);
    REQUIRE(poly_min_points(PolyWarpMethod::ThirdOrderPolynomial) == 10);

    const std::vector<Point2D> pts = twelve_points();
    const Truth t{};  // zero truth so every subset is exact
    const auto all = sample(t, pts);

    struct Case {
        PolyWarpMethod method;
        std::size_t min_pts;
    };
    const Case cases[] = {
        {PolyWarpMethod::Affine, 3},
        {PolyWarpMethod::FirstOrderBilinear, 4},
        {PolyWarpMethod::SecondOrderPolynomial, 6},
        {PolyWarpMethod::ThirdOrderPolynomial, 10},
    };

    for (const Case& c : cases) {
        // One below the minimum must be rejected with InvalidArgument.
        auto too_few = fit_poly_warp(c.method,
                                     std::span<const PolyControlPoint>(all.data(), c.min_pts - 1));
        REQUIRE_FALSE(too_few.has_value());
        REQUIRE(too_few.error().code == ErrorCode::InvalidArgument);

        // Empty input rejected too.
        auto none = fit_poly_warp(c.method, {});
        REQUIRE_FALSE(none.has_value());
        REQUIRE(none.error().code == ErrorCode::InvalidArgument);

        // Exactly the minimum is accepted and reproduces every point.
        auto exact = fit_poly_warp_with_report(
            c.method, std::span<const PolyControlPoint>(all.data(), c.min_pts));
        REQUIRE(exact.has_value());
        REQUIRE(exact->report.point_count == c.min_pts);
        REQUIRE(exact->report.rms < kTol);
        for (const auto& r : exact->report.residuals) {
            REQUIRE(std::fabs(r.dx) < kTol);
            REQUIRE(std::fabs(r.dy) < kTol);
            REQUIRE(r.error < kTol);
        }
    }
}

TEST_CASE("T-020 unknown enum and non-finite coordinates are rejected",
          "[t020][warp_poly]") {
    const auto pts = sample(Truth{}, twelve_points());
    auto bad_method =
        fit_poly_warp(static_cast<PolyWarpMethod>(99), pts);
    REQUIRE_FALSE(bad_method.has_value());
    REQUIRE(bad_method.error().code == ErrorCode::InvalidArgument);

    auto nan_pts = pts;
    REQUIRE(nan_pts.size() >= 3);
    nan_pts.at(2).src_x = std::numeric_limits<double>::quiet_NaN();
    auto nan_fit = fit_poly_warp(PolyWarpMethod::Affine, nan_pts);
    REQUIRE_FALSE(nan_fit.has_value());
    REQUIRE(nan_fit.error().code == ErrorCode::InvalidArgument);

    auto inf_pts = pts;
    REQUIRE(inf_pts.size() >= 2);
    inf_pts.at(1).dst_y = std::numeric_limits<double>::infinity();
    auto inf_fit = fit_poly_warp(PolyWarpMethod::Affine, inf_pts);
    REQUIRE_FALSE(inf_fit.has_value());
    REQUIRE(inf_fit.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-020 degenerate control point configurations report SingularMatrix",
          "[t020][warp_poly]") {
    // Collinear points cannot support an affine fit.
    const std::vector<PolyControlPoint> collinear{
        {0.0, 0.0, 0.0, 0.0}, {1.0, 1.0, 2.0, 2.0}, {2.0, 2.0, 4.0, 4.0}};
    auto line_fit = fit_poly_warp(PolyWarpMethod::Affine, collinear);
    REQUIRE_FALSE(line_fit.has_value());
    REQUIRE(line_fit.error().code == ErrorCode::SingularMatrix);

    // Duplicated points are rank deficient as well.
    const std::vector<PolyControlPoint> dup{
        {0.0, 0.0, 0.0, 0.0}, {0.0, 0.0, 0.0, 0.0}, {0.0, 0.0, 0.0, 0.0}};
    auto dup_fit = fit_poly_warp(PolyWarpMethod::Affine, dup);
    REQUIRE_FALSE(dup_fit.has_value());
    REQUIRE(dup_fit.error().code == ErrorCode::SingularMatrix);
}

// --- Affine exact recovery ----------------------------------------------------

TEST_CASE("T-020 Affine recovers rotation+scale+translation to < 1e-12",
          "[t020][warp_poly][affine]") {
    // dst = R(theta) * S * src + t, with scale (2.5, 0.75), theta = 37 deg.
    const double theta = 37.0 * 3.14159265358979323846 / 180.0;
    const double c = std::cos(theta);
    const double s = std::sin(theta);
    const double sx = 2.5;
    const double sy = 0.75;
    const double tx = 500.25;
    const double ty = 400.5;

    // Column-major: dst_x = tx + (c*sx) x + (-s*sy) y
    //               dst_y = ty + (s*sx) x + ( c*sy) y
    const double a1 = c * sx;
    const double a2 = -s * sy;
    const double b1 = s * sx;
    const double b2 = c * sy;

    std::vector<PolyControlPoint> cps;
    for (const Point2D& p : twelve_points()) {
        cps.push_back(PolyControlPoint{p.x, p.y, tx + a1 * p.x + a2 * p.y,
                                       ty + b1 * p.x + b2 * p.y});
    }

    auto fit = fit_poly_warp_with_report(PolyWarpMethod::Affine, cps);
    REQUIRE(fit.has_value());
    REQUIRE(fit->warp.method() == PolyWarpMethod::Affine);
    REQUIRE(fit->warp.degree() == 1);
    REQUIRE(fit->warp.term_count() == 3);
    REQUIRE(fit->report.point_count == cps.size());
    // Moderate destination magnitude keeps double rounding well below 1e-12.
    // (The ~4e6 UTM-scale case is covered by the next test with a 1e-9 gate.)
    REQUIRE(fit->report.rms < kTol);
    REQUIRE(fit->report.rms_x < kTol);
    REQUIRE(fit->report.rms_y < kTol);
    REQUIRE(fit->report.max_error < kTol);

    // Raw-basis affine matrix: slot 0 = offset, slot 1 = dX/dx, slot 2 = dX/dy.
    const auto rx = fit->warp.raw_coefficients_x();
    const auto ry = fit->warp.raw_coefficients_y();
    REQUIRE(std::fabs(rx[0] - tx) < kTol * std::max(1.0, std::fabs(tx)) * 1e-3);
    REQUIRE(std::fabs(ry[0] - ty) < kTol * std::max(1.0, std::fabs(ty)) * 1e-3);
    REQUIRE(std::fabs(rx[1] - a1) < kTol);
    REQUIRE(std::fabs(rx[2] - a2) < kTol);
    REQUIRE(std::fabs(ry[1] - b1) < kTol);
    REQUIRE(std::fabs(ry[2] - b2) < kTol);
    // Recovered linear part equals R*S.
    REQUIRE(std::fabs(rx[1] - c * sx) < kTol);
    REQUIRE(std::fabs(ry[2] - c * sy) < kTol);
    REQUIRE(std::fabs(rx[2] + s * sy) < kTol);
    REQUIRE(std::fabs(ry[1] - s * sx) < kTol);

    // Evaluation at arbitrary points (including far outside the GCP hull).
    for (const Point2D& p : {Point2D{0.0, 0.0}, Point2D{10.0, -7.5}, Point2D{-4.25, 6.125}}) {
        const Point2D got = fit->warp.apply(p.x, p.y);
        REQUIRE(std::fabs(got.x - (tx + a1 * p.x + a2 * p.y)) < 1e-9);
        REQUIRE(std::fabs(got.y - (ty + b1 * p.x + b2 * p.y)) < 1e-9);
    }
}

TEST_CASE("T-020 Affine global offset/rotation is recovered without loss from big UTM coords",
          "[t020][warp_poly][affine]") {
    // Source coordinates of ~1e6 magnitude check the normalized basis.
    const double theta = -12.5 * 3.14159265358979323846 / 180.0;
    const double c = std::cos(theta);
    const double s = std::sin(theta);
    const double x0 = 512345.0;
    const double y0 = 4321987.0;
    std::vector<PolyControlPoint> cps;
    for (const Point2D& p : twelve_points()) {
        const double x = x0 + p.x * 1000.0;
        const double y = y0 + p.y * 1000.0;
        const double X = 100.0 + c * (x - x0) - s * (y - y0);
        const double Y = 200.0 + s * (x - x0) + c * (y - y0);
        cps.push_back(PolyControlPoint{x, y, X, Y});
    }
    auto fit = fit_poly_warp_with_report(PolyWarpMethod::Affine, cps);
    REQUIRE(fit.has_value());
    REQUIRE(fit->report.rms < 1e-9);
    const auto rx = fit->warp.raw_coefficients_x();
    const auto ry = fit->warp.raw_coefficients_y();
    REQUIRE(std::fabs(rx[1] - c) < 1e-9);
    REQUIRE(std::fabs(rx[2] + s) < 1e-9);
    REQUIRE(std::fabs(ry[1] - s) < 1e-9);
    REQUIRE(std::fabs(ry[2] - c) < 1e-9);
    // raw offset at (0,0): X = 100 + c(-x0) - s(-y0)
    const double expect_x0 = 100.0 - c * x0 + s * y0;
    const double expect_y0 = 200.0 - s * x0 - c * y0;
    REQUIRE(std::fabs(rx[0] - expect_x0) < 1e-6);
    REQUIRE(std::fabs(ry[0] - expect_y0) < 1e-6);
}

// --- Exact polynomial recovery -------------------------------------------------

TEST_CASE("T-020 1st-order bilinear recovers exact xy term and hits all GCPs < 1e-12",
          "[t020][warp_poly][bilinear]") {
    Truth t;
    t.cx = {10.0, 2.0, -3.0, 0.0, 0.125, 0.0, 0, 0, 0, 0};  // 10 + 2x - 3y + 0.125xy
    t.cy = {-5.0, 0.5, 4.0, 0.0, -0.25, 0.0, 0, 0, 0, 0};  // -5 + 0.5x + 4y - 0.25xy
    const auto cps = sample(t, twelve_points());

    auto fit = fit_poly_warp_with_report(PolyWarpMethod::FirstOrderBilinear, cps);
    REQUIRE(fit.has_value());
    REQUIRE(fit->warp.term_count() == 4);
    REQUIRE(fit->report.point_count == cps.size());
    REQUIRE(fit->report.rms < kTol);
    REQUIRE(fit->report.max_error < kTol);

    const auto rx = fit->warp.raw_coefficients_x();
    const auto ry = fit->warp.raw_coefficients_y();
    REQUIRE(std::fabs(rx[0] - 10.0) < kTol);
    REQUIRE(std::fabs(rx[1] - 2.0) < kTol);
    REQUIRE(std::fabs(rx[2] + 3.0) < kTol);
    REQUIRE(std::fabs(rx[4] - 0.125) < kTol);
    REQUIRE(std::fabs(ry[0] + 5.0) < kTol);
    REQUIRE(std::fabs(ry[1] - 0.5) < kTol);
    REQUIRE(std::fabs(ry[2] - 4.0) < kTol);
    REQUIRE(std::fabs(ry[4] + 0.25) < kTol);

    // Bilinear must NOT be restricted to affine: a single xy term is non-zero.
    const Point2D got = fit->warp.apply(3.0, 2.0);
    REQUIRE(std::fabs(got.x - eval_monomials(3.0, 2.0, t.cx)) < kTol);
    REQUIRE(std::fabs(got.y - eval_monomials(3.0, 2.0, t.cy)) < kTol);
}

TEST_CASE("T-020 2nd-order polynomial recovers all 6 terms per axis, hits GCPs < 1e-12",
          "[t020][warp_poly][poly2]") {
    Truth t;
    t.cx = {1.25, 0.75, -2.5, 0.0625, -0.3125, 0.5, 0, 0, 0, 0};
    t.cy = {-4.0, 1.5, 0.25, -0.1875, 0.625, -0.125, 0, 0, 0, 0};
    const auto cps = sample(t, twelve_points());

    auto fit = fit_poly_warp_with_report(PolyWarpMethod::SecondOrderPolynomial, cps);
    REQUIRE(fit.has_value());
    REQUIRE(fit->warp.term_count() == 6);
    REQUIRE(fit->warp.degree() == 2);
    REQUIRE(fit->report.point_count == cps.size());
    REQUIRE(fit->report.rms < kTol);
    REQUIRE(fit->report.max_error < kTol);

    const auto rx = fit->warp.raw_coefficients_x();
    const auto ry = fit->warp.raw_coefficients_y();
    for (std::size_t k = 0; k < 6; ++k) {
        REQUIRE(std::fabs(rx[k] - t.cx[k]) < kTol);
        REQUIRE(std::fabs(ry[k] - t.cy[k]) < kTol);
    }
    // No cubic terms in a degree-2 fit.
    for (std::size_t k = 6; k < kPolyMaxTerms; ++k) {
        REQUIRE(rx[k] == 0.0);
        REQUIRE(ry[k] == 0.0);
    }

    // Exactly six points: interpolation, zero residual.
    auto min_fit = fit_poly_warp_with_report(
        PolyWarpMethod::SecondOrderPolynomial,
        std::span<const PolyControlPoint>(cps.data(), 6));
    REQUIRE(min_fit.has_value());
    REQUIRE(min_fit->report.rms < kTol);
}

TEST_CASE("T-020 3rd-order polynomial recovers all 10 terms per axis, hits GCPs < 1e-12",
          "[t020][warp_poly][poly3]") {
    Truth t;
    t.cx = {2.0, -1.0, 0.5, 0.25, -0.125, 0.375, 0.015625, -0.03125, 0.0625, -0.0078125};
    t.cy = {-3.0, 0.25, 1.0, -0.5, 0.1875, -0.0625, -0.0234375, 0.015625, -0.03125, 0.01171875};

    // 10 control points as a subset of the 12 that is fit for a cubic basis.
    const std::vector<Point2D> pts = {
        {-3.0, -2.0}, {-1.5, -2.5}, {0.0, -1.0}, {2.0, -2.0}, {3.0, 0.5},
        {1.0, 1.0},   {-1.0, 2.0},  {-2.5, 1.5}, {0.5, 2.5},  {-3.5, 0.0}};
    const auto cps = sample(t, pts);
    REQUIRE(cps.size() == 10);

    auto fit = fit_poly_warp_with_report(PolyWarpMethod::ThirdOrderPolynomial, cps);
    REQUIRE(fit.has_value());
    REQUIRE(fit->warp.term_count() == 10);
    REQUIRE(fit->warp.degree() == 3);
    REQUIRE(fit->report.rms < kTol);
    REQUIRE(fit->report.max_error < kTol);

    const auto rx = fit->warp.raw_coefficients_x();
    const auto ry = fit->warp.raw_coefficients_y();
    for (std::size_t k = 0; k < kPolyMaxTerms; ++k) {
        REQUIRE(std::fabs(rx[k] - t.cx[k]) < kTol);
        REQUIRE(std::fabs(ry[k] - t.cy[k]) < kTol);
    }

    // Overdetermined cubic (all 12 points): still exact.
    const auto cps12 = sample(t, twelve_points());
    auto fit12 = fit_poly_warp_with_report(PolyWarpMethod::ThirdOrderPolynomial, cps12);
    REQUIRE(fit12.has_value());
    REQUIRE(fit12->report.rms < kTol);

    // Polynomial evaluation at a new point.
    const Point2D at = fit12->warp.apply(-0.75, 1.25);
    REQUIRE(std::fabs(at.x - eval_monomials(-0.75, 1.25, t.cx)) < 1e-9);
    REQUIRE(std::fabs(at.y - eval_monomials(-0.75, 1.25, t.cy)) < 1e-9);
}

// --- Residuals and RMS analytical ground truth --------------------------------

TEST_CASE("T-020 per-point residuals and RMS match analytical ground truth to < 1e-12",
          "[t020][warp_poly][rms]") {
    // Square control points: x,y in {+/-1}. The functions {1, x, y, xy} are
    // mutually orthogonal over these 4 points, so adding a residual pattern
    // proportional to xy to the destination leaves the affine OLS fit exactly
    // unchanged. Hence every point's residual is analytically known:
    //   dx_i = -e * x_i * y_i,  dy_i = 0,  error_i = |e|,
    //   rms = rms_x = |e|,  rms_y = 0.
    const double e = 0.25;
    const std::vector<PolyControlPoint> cps = {
        {-1.0, -1.0, 5000.0 + 2.0 * (-1.0) + 3.0 * (-1.0) - e * 1.0, 100.0},
        {1.0, -1.0, 5000.0 + 2.0 * 1.0 + 3.0 * (-1.0) - e * (-1.0), 100.0},
        {1.0, 1.0, 5000.0 + 2.0 * 1.0 + 3.0 * 1.0 - e * 1.0, 100.0},
        {-1.0, 1.0, 5000.0 + 2.0 * (-1.0) + 3.0 * 1.0 - e * (-1.0), 100.0},
    };

    auto fit = fit_poly_warp_with_report(PolyWarpMethod::Affine, cps);
    REQUIRE(fit.has_value());

    const PolyWarpReport& r = fit->report;
    REQUIRE(r.point_count == 4);
    REQUIRE(r.residuals.size() == 4);

    // Analytic RMS values.
    REQUIRE(std::fabs(r.rms - e) < kTol);
    REQUIRE(std::fabs(r.rms_x - e) < kTol);
    REQUIRE(std::fabs(r.rms_y - 0.0) < kTol);
    REQUIRE(std::fabs(r.max_error - e) < kTol);

    // Per-point signed residuals: dx = predicted - target = +e*x*y.
    for (std::size_t i = 0; i < 4; ++i) {
        const double expected_dx = e * cps[i].src_x * cps[i].src_y;
        REQUIRE(std::fabs(r.residuals[i].dx - expected_dx) < kTol);
        REQUIRE(std::fabs(r.residuals[i].dy) < kTol);
        REQUIRE(std::fabs(r.residuals[i].error - e) < kTol);
    }
    REQUIRE(std::fabs(fit->warp.rms(cps) - e) < kTol);

    // Fitted affine coefficients match the unperturbed truth exactly.
    const auto rx = fit->warp.raw_coefficients_x();
    const auto ry = fit->warp.raw_coefficients_y();
    REQUIRE(std::fabs(rx[0] - 5000.0) < kTol);
    REQUIRE(std::fabs(rx[1] - 2.0) < kTol);
    REQUIRE(std::fabs(rx[2] - 3.0) < kTol);
    REQUIRE(std::fabs(ry[0] - 100.0) < kTol);
    REQUIRE(std::fabs(ry[1]) < kTol);
    REQUIRE(std::fabs(ry[2]) < kTol);
}

TEST_CASE("T-020 RMS identity sqrt(sum(dx^2+dy^2)/N) holds for noisy cubic data",
          "[t020][warp_poly][rms]") {
    // Deterministic pseudo-noise added to a degree-3 surface. Verify the
    // report's RMS equals the definition computed independently, and that
    // residual vectors are self-consistent (error = hypot(dx, dy)).
    Truth t;
    t.cx = {1.0, 0.5, -0.25, 0.125, 0.0625, -0.03125, 0.005, -0.0025, 0.001, -0.0005};
    t.cy = {-2.0, 0.1, 0.4, -0.05, 0.02, 0.03, -0.001, 0.002, -0.003, 0.0004};
    auto cps = sample(t, twelve_points());
    for (std::size_t i = 0; i < cps.size(); ++i) {
        const double n = static_cast<double>(i) + 1.0;
        cps[i].dst_x += 0.01 * std::sin(n * 1.7);
        cps[i].dst_y += 0.01 * std::cos(n * 2.3);
    }

    auto fit = fit_poly_warp_with_report(PolyWarpMethod::ThirdOrderPolynomial, cps);
    REQUIRE(fit.has_value());

    double sum_e2 = 0;
    double sum_x2 = 0;
    double sum_y2 = 0;
    double max_e = 0;
    for (std::size_t i = 0; i < cps.size(); ++i) {
        const Point2D p = fit->warp.apply(cps[i].src_x, cps[i].src_y);
        const double dx = p.x - cps[i].dst_x;
        const double dy = p.y - cps[i].dst_y;
        const PolyPointResidual& r = fit->report.residuals[i];
        REQUIRE(std::fabs(r.dx - dx) < 1e-12);
        REQUIRE(std::fabs(r.dy - dy) < 1e-12);
        REQUIRE(std::fabs(r.error - std::hypot(dx, dy)) < 1e-12);
        sum_e2 += dx * dx + dy * dy;
        sum_x2 += dx * dx;
        sum_y2 += dy * dy;
        max_e = std::max(max_e, std::hypot(dx, dy));
    }
    const double n = static_cast<double>(cps.size());
    REQUIRE(fit->report.rms > 0.0);
    REQUIRE(std::fabs(fit->report.rms - std::sqrt(sum_e2 / n)) < 1e-14);
    REQUIRE(std::fabs(fit->report.rms_x - std::sqrt(sum_x2 / n)) < 1e-14);
    REQUIRE(std::fabs(fit->report.rms_y - std::sqrt(sum_y2 / n)) < 1e-14);
    REQUIRE(std::fabs(fit->report.max_error - max_e) < 1e-14);
    // OLS residual RMS must not exceed the raw perturbation scale by much.
    REQUIRE(fit->report.rms < 0.02);
}

// --- Batch evaluation & naming -------------------------------------------------

TEST_CASE("T-020 batch apply and undersized destination handling", "[t020][warp_poly]") {
    Truth t;
    t.cx = {5.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0, 0, 0, 0};
    t.cy = {-2.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0, 0, 0, 0};
    const auto cps = sample(t, twelve_points());
    auto fit = fit_poly_warp(PolyWarpMethod::Affine, cps);
    REQUIRE(fit.has_value());

    const std::vector<Point2D> src = {{0.0, 0.0}, {1.0, 2.0}, {-3.0, 4.5}};
    std::vector<Point2D> dst(src.size());
    fit->apply(src, dst);
    for (std::size_t i = 0; i < src.size(); ++i) {
        const Point2D single = fit->apply(src[i]);
        REQUIRE(dst[i].x == single.x);
        REQUIRE(dst[i].y == single.y);
        REQUIRE(std::fabs(dst[i].x - (5.0 + src[i].x)) < kTol);
        REQUIRE(std::fabs(dst[i].y - (-2.0 + src[i].y)) < kTol);
    }

    std::vector<Point2D> too_small(1);
    REQUIRE_THROWS_AS(fit->apply(src, too_small), std::invalid_argument);

    // Empty batch is a no-op.
    std::vector<Point2D> empty;
    REQUIRE_NOTHROW(fit->apply(std::span<const Point2D>{}, empty));
}

TEST_CASE("T-020 method names and lenient parser", "[t020][warp_poly]") {
    REQUIRE(std::string_view(poly_warp_method_name(PolyWarpMethod::Affine)) == "Affine");
    REQUIRE(std::string_view(poly_warp_method_name(PolyWarpMethod::FirstOrderBilinear)) ==
            "1stOrderBilinear");
    REQUIRE(std::string_view(poly_warp_method_name(PolyWarpMethod::SecondOrderPolynomial)) ==
            "2ndOrderPolynomial");
    REQUIRE(std::string_view(poly_warp_method_name(PolyWarpMethod::ThirdOrderPolynomial)) ==
            "3rdOrderPolynomial");
    REQUIRE(std::string_view(poly_warp_method_name(static_cast<PolyWarpMethod>(9))) == "Unknown");

    REQUIRE(parse_poly_warp_method("Affine") == PolyWarpMethod::Affine);
    REQUIRE(parse_poly_warp_method("affine") == PolyWarpMethod::Affine);
    REQUIRE(parse_poly_warp_method("1st-Order Bilinear") ==
            PolyWarpMethod::FirstOrderBilinear);
    REQUIRE(parse_poly_warp_method("Bilinear") == PolyWarpMethod::FirstOrderBilinear);
    REQUIRE(parse_poly_warp_method("2nd Order Polynomial") ==
            PolyWarpMethod::SecondOrderPolynomial);
    REQUIRE(parse_poly_warp_method("Poly2") == PolyWarpMethod::SecondOrderPolynomial);
    REQUIRE(parse_poly_warp_method("3rd-order polynomial") ==
            PolyWarpMethod::ThirdOrderPolynomial);
    REQUIRE(parse_poly_warp_method("3rdOrder") == PolyWarpMethod::ThirdOrderPolynomial);
    REQUIRE(parse_poly_warp_method("  ") == std::nullopt);
    REQUIRE(parse_poly_warp_method("ThinPlateSpline") == std::nullopt);
    REQUIRE(parse_poly_warp_method("bogus") == std::nullopt);

    // Round-trip canonical names.
    for (const PolyWarpMethod m :
         {PolyWarpMethod::Affine, PolyWarpMethod::FirstOrderBilinear,
          PolyWarpMethod::SecondOrderPolynomial, PolyWarpMethod::ThirdOrderPolynomial}) {
        REQUIRE(parse_poly_warp_method(poly_warp_method_name(m)) == m);
        REQUIRE(is_valid_poly_warp_method(m));
    }
    REQUIRE_FALSE(is_valid_poly_warp_method(static_cast<PolyWarpMethod>(7)));

    // Active term indices match the documented monomial ordering.
    const auto affine = poly_active_term_indices(PolyWarpMethod::Affine);
    REQUIRE(affine.size() == 3);
    REQUIRE(affine[0] == 0);
    REQUIRE(affine[1] == 1);
    REQUIRE(affine[2] == 2);
    const auto bilin = poly_active_term_indices(PolyWarpMethod::FirstOrderBilinear);
    REQUIRE(bilin.size() == 4);
    REQUIRE(bilin[3] == 4);
    const auto p2 = poly_active_term_indices(PolyWarpMethod::SecondOrderPolynomial);
    REQUIRE(p2.size() == 6);
    const auto p3 = poly_active_term_indices(PolyWarpMethod::ThirdOrderPolynomial);
    REQUIRE(p3.size() == 10);
}
