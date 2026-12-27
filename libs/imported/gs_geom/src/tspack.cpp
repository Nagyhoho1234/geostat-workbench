// =============================================================================
//  gs_geom/tspack.cpp — Renka TSPACK Hyperbolic Tension Spline Smoothing
//  (Task T-059, Spec Ch. 28 & Doc 03 §5.2)
// =============================================================================

#include "tspack.hpp"

#include <algorithm>
#include <cmath>
#include <vector>
#include <cstddef>
#include <utility>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Result;

namespace {

[[nodiscard]] bool vertices_finite(const std::vector<Vertex>& verts, bool has_z) noexcept {
    for (const auto& v : verts) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return false;
        if (has_z && !std::isfinite(v.z)) return false;
    }
    return true;
}

// Dimensionless hyperbolic tension spline coefficients:
//   alpha(tau) = (tau * coth(tau) - 1) / tau^2   -> 1/3 as tau -> 0
//   beta(tau)  = (1 - tau / sinh(tau)) / tau^2   -> 1/6 as tau -> 0
void tension_coeffs(double tau, double& alpha, double& beta) noexcept {
    if (tau < 1e-3) {
        const double t2 = tau * tau;
        const double t4 = t2 * t2;
        alpha = (1.0 / 3.0) - t2 / 45.0 + (2.0 * t4) / 945.0;
        beta = (1.0 / 6.0) - (7.0 * t2) / 360.0 + (31.0 * t4) / 15120.0;
        return;
    }
    if (tau > 40.0) {
        // coth(tau) -> 1, 1/sinh(tau) -> 0 to better than 1e-17
        const double inv = 1.0 / tau;
        alpha = inv - inv * inv;
        beta = inv * inv;
        return;
    }
    const double sh = std::sinh(tau);
    const double ch = std::cosh(tau);
    const double t2 = tau * tau;
    alpha = (tau * (ch / sh) - 1.0) / t2;
    beta = (1.0 - tau / sh) / t2;
}

// Hyperbolic basis function: psi(tau, u) = (sinh(tau * u) / sinh(tau) - u) / tau^2
// Limits: (u^3 - u)/6 as tau -> 0; 0 as tau -> infinity; 0 at u=0 and u=1.
[[nodiscard]] double tension_psi(double tau, double u) noexcept {
    if (u <= 0.0 || u >= 1.0) return 0.0;
    if (tau < 1e-3) {
        const double u2 = u * u;
        const double t2 = tau * tau;
        return (u * (u2 - 1.0)) / 6.0 + t2 * u * (3.0 * u2 * u2 - 10.0 * u2 + 7.0) / 360.0;
    }
    const double t2 = tau * tau;
    if (tau > 40.0) {
        const double ratio = std::exp(-tau * (1.0 - u)) * (1.0 - std::exp(-2.0 * tau * u));
        return (ratio - u) / t2;
    }
    return (std::sinh(tau * u) / std::sinh(tau) - u) / t2;
}

// Solve strictly diagonally dominant tridiagonal system A x = rhs (Thomas algorithm).
[[nodiscard]] std::vector<double> solve_tridiag(const std::vector<double>& a,
                                                const std::vector<double>& b,
                                                const std::vector<double>& c,
                                                const std::vector<double>& rhs) {
    const std::size_t n = b.size();
    if (n == 0) return {};
    std::vector<double> cp(n, 0.0), dp(n, 0.0), x(n, 0.0);
    cp[0] = c[0] / b[0];
    dp[0] = rhs[0] / b[0];
    for (std::size_t i = 1; i < n; ++i) {
        const double denom = b[i] - a[i] * cp[i - 1];
        cp[i] = c[i] / denom;
        dp[i] = (rhs[i] - a[i] * dp[i - 1]) / denom;
    }
    x[n - 1] = dp[n - 1];
    for (std::size_t i = n - 1; i-- > 0;) {
        x[i] = dp[i] - cp[i] * x[i + 1];
    }
    return x;
}

// Solve cyclic (periodic) tridiagonal system via Sherman-Morrison formula.
//   a[0] is lower-corner (row 0, col n-1), c[n-1] is upper-corner (row n-1, col 0).
[[nodiscard]] std::vector<double> solve_cyclic_tridiag(std::vector<double> a,
                                                       std::vector<double> b,
                                                       std::vector<double> c,
                                                       const std::vector<double>& rhs) {
    const std::size_t n = b.size();
    if (n == 0) return {};
    if (n == 1) return {rhs[0] / b[0]};
    if (n == 2) {
        const double a01 = c[0] + a[0];
        const double a10 = a[1] + c[1];
        const double det = b[0] * b[1] - a01 * a10;
        return {(rhs[0] * b[1] - a01 * rhs[1]) / det,
                (b[0] * rhs[1] - a10 * rhs[0]) / det};
    }

    const double gamma = -b[0];
    const double alpha_corner = c[n - 1];
    const double beta_corner = a[0];

    std::vector<double> bb = b;
    bb[0] -= gamma;
    bb[n - 1] -= (alpha_corner * beta_corner) / gamma;
    a[0] = 0.0;
    c[n - 1] = 0.0;

    const std::vector<double> y = solve_tridiag(a, bb, c, rhs);
    std::vector<double> u(n, 0.0);
    u[0] = gamma;
    u[n - 1] = alpha_corner;
    const std::vector<double> z = solve_tridiag(a, bb, c, u);

    const double fact = (y[0] + (beta_corner / gamma) * y[n - 1]) /
                        (1.0 + z[0] + (beta_corner / gamma) * z[n - 1]);
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = y[i] - fact * z[i];
    }
    return x;
}

// Compute natural open-curve second-derivative moments M[0..m] for a single coordinate.
[[nodiscard]] std::vector<double> compute_open_moments(const std::vector<double>& y,
                                                       const std::vector<double>& h,
                                                       double sigma) {
    const std::size_t m = h.size();  // number of segments; y.size() == m + 1
    std::vector<double> M(m + 1, 0.0);
    if (m < 2) return M;

    double alpha = 0.0, beta = 0.0;
    tension_coeffs(sigma, alpha, beta);

    const std::size_t ni = m - 1;  // interior knots 1..m-1
    std::vector<double> a(ni, 0.0), b(ni, 0.0), c(ni, 0.0), rhs(ni, 0.0);
    for (std::size_t k = 1; k < m; ++k) {
        const std::size_t i = k - 1;
        a[i] = h[k - 1] * beta;
        b[i] = (h[k - 1] + h[k]) * alpha;
        c[i] = h[k] * beta;
        rhs[i] = (y[k + 1] - y[k]) / h[k] - (y[k] - y[k - 1]) / h[k - 1];
    }
    a[0] = 0.0;
    c[ni - 1] = 0.0;

    const std::vector<double> inner = solve_tridiag(a, b, c, rhs);
    for (std::size_t k = 1; k < m; ++k) M[k] = inner[k - 1];
    return M;
}

// Compute periodic closed-curve second-derivative moments M[0..n-1] for a single coordinate.
[[nodiscard]] std::vector<double> compute_closed_moments(const std::vector<double>& y,
                                                         const std::vector<double>& h,
                                                         double sigma) {
    const std::size_t n = y.size();  // n segments: k -> (k+1)%n
    double alpha = 0.0, beta = 0.0;
    tension_coeffs(sigma, alpha, beta);

    std::vector<double> a(n, 0.0), b(n, 0.0), c(n, 0.0), rhs(n, 0.0);
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t prev = (k + n - 1) % n;
        const std::size_t next = (k + 1) % n;
        a[k] = h[prev] * beta;
        b[k] = (h[prev] + h[k]) * alpha;
        c[k] = h[k] * beta;
        rhs[k] = (y[next] - y[k]) / h[k] - (y[k] - y[prev]) / h[prev];
    }
    return solve_cyclic_tridiag(a, b, c, rhs);
}

[[nodiscard]] double eval_segment(double y0, double y1, double m0, double m1,
                                  double h, double sigma, double u) noexcept {
    const double lin = y0 * (1.0 - u) + y1 * u;
    if (m0 == 0.0 && m1 == 0.0) return lin;
    const double p0 = tension_psi(sigma, 1.0 - u);
    const double p1 = tension_psi(sigma, u);
    return lin + h * h * (m0 * p0 + m1 * p1);
}

[[nodiscard]] Result<void> validate_smooth_options(const SmoothOptions& opts) {
    if (!std::isfinite(opts.tension_percent) || opts.tension_percent < 0.0 ||
        opts.tension_percent > 100.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "tension_percent must be finite and in [0, 100]");
    }
    if (opts.insert_points > 10000) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "insert_points exceeds safety bound (10000)");
    }
    return {};
}

}  // namespace

double tension_percent_to_sigma(double tension_percent) noexcept {
    const double p = std::clamp(tension_percent, 0.0, 100.0) / 100.0;
    // Smooth monotone mapping [0%, 100%] -> [0, 50]
    return 50.0 * p;
}

Result<PolylineFeature> smooth_polyline_tspack(const PolylineFeature& polyline,
                                               const SmoothOptions& options) {
    if (polyline.vertices.size() < 2) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline must have >= 2 vertices");
    }
    if (!vertices_finite(polyline.vertices, polyline.has_z)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline contains non-finite coordinates");
    }
    if (auto ok = validate_smooth_options(options); !ok) return ok.error();

    PolylineFeature out = polyline;
    out.is_spline = false;
    const auto& pts = polyline.vertices;
    const std::size_t n = pts.size();
    const std::size_t m = n - 1;
    if (options.insert_points == 0) return out;

    const bool exact_linear = (options.tension_percent >= 100.0) || (n == 2);
    const double sigma = tension_percent_to_sigma(options.tension_percent);

    std::vector<double> xs(n), ys(n), zs(n), h(m);
    for (std::size_t i = 0; i < n; ++i) {
        xs[i] = pts[i].x;
        ys[i] = pts[i].y;
        zs[i] = polyline.has_z ? pts[i].z : 0.0;
    }
    for (std::size_t k = 0; k < m; ++k) {
        const double dx = xs[k + 1] - xs[k];
        const double dy = ys[k + 1] - ys[k];
        const double dz = polyline.has_z ? (zs[k + 1] - zs[k]) : 0.0;
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        h[k] = (d > 1e-12) ? d : 1.0;
    }

    std::vector<double> mx(n, 0.0), my(n, 0.0), mz(n, 0.0);
    if (!exact_linear) {
        mx = compute_open_moments(xs, h, sigma);
        my = compute_open_moments(ys, h, sigma);
        if (polyline.has_z) mz = compute_open_moments(zs, h, sigma);
    }

    const std::size_t steps = options.insert_points + 1;
    std::vector<Vertex> res;
    res.reserve(m * steps + 1);
    for (std::size_t k = 0; k < m; ++k) {
        // Emit original knot strictly unchanged!
        res.push_back(pts[k]);
        for (std::size_t j = 1; j < steps; ++j) {
            const double u = static_cast<double>(j) / static_cast<double>(steps);
            const double x = exact_linear ? (xs[k] * (1.0 - u) + xs[k + 1] * u)
                                          : eval_segment(xs[k], xs[k + 1], mx[k], mx[k + 1], h[k], sigma, u);
            const double y = exact_linear ? (ys[k] * (1.0 - u) + ys[k + 1] * u)
                                          : eval_segment(ys[k], ys[k + 1], my[k], my[k + 1], h[k], sigma, u);
            const double z = !polyline.has_z
                                 ? 0.0
                                 : (exact_linear ? (zs[k] * (1.0 - u) + zs[k + 1] * u)
                                                 : eval_segment(zs[k], zs[k + 1], mz[k], mz[k + 1], h[k], sigma, u));
            res.push_back(Vertex{x, y, z});
        }
    }
    res.push_back(pts.back());
    out.vertices = std::move(res);
    return out;
}

Result<PolygonFeature> smooth_polygon_tspack(const PolygonFeature& polygon,
                                             const SmoothOptions& options) {
    if (polygon.vertices.size() < 3) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon must have >= 3 vertices");
    }
    if (!vertices_finite(polygon.vertices, polygon.has_z)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon contains non-finite coordinates");
    }
    if (auto ok = validate_smooth_options(options); !ok) return ok.error();

    PolygonFeature out = polygon;
    const auto& pts = polygon.vertices;
    const std::size_t n = pts.size();
    if (options.insert_points == 0) return out;

    const bool exact_linear = (options.tension_percent >= 100.0);
    const double sigma = tension_percent_to_sigma(options.tension_percent);

    std::vector<double> xs(n), ys(n), zs(n), h(n);
    for (std::size_t i = 0; i < n; ++i) {
        xs[i] = pts[i].x;
        ys[i] = pts[i].y;
        zs[i] = polygon.has_z ? pts[i].z : 0.0;
    }
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t nxt = (k + 1) % n;
        const double dx = xs[nxt] - xs[k];
        const double dy = ys[nxt] - ys[k];
        const double dz = polygon.has_z ? (zs[nxt] - zs[k]) : 0.0;
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        h[k] = (d > 1e-12) ? d : 1.0;
    }

    std::vector<double> mx(n, 0.0), my(n, 0.0), mz(n, 0.0);
    if (!exact_linear) {
        mx = compute_closed_moments(xs, h, sigma);
        my = compute_closed_moments(ys, h, sigma);
        if (polygon.has_z) mz = compute_closed_moments(zs, h, sigma);
    }

    const std::size_t steps = options.insert_points + 1;
    std::vector<Vertex> res;
    res.reserve(n * steps);
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t nxt = (k + 1) % n;
        res.push_back(pts[k]);
        for (std::size_t j = 1; j < steps; ++j) {
            const double u = static_cast<double>(j) / static_cast<double>(steps);
            const double x = exact_linear ? (xs[k] * (1.0 - u) + xs[nxt] * u)
                                          : eval_segment(xs[k], xs[nxt], mx[k], mx[nxt], h[k], sigma, u);
            const double y = exact_linear ? (ys[k] * (1.0 - u) + ys[nxt] * u)
                                          : eval_segment(ys[k], ys[nxt], my[k], my[nxt], h[k], sigma, u);
            const double z = !polygon.has_z
                                 ? 0.0
                                 : (exact_linear ? (zs[k] * (1.0 - u) + zs[nxt] * u)
                                                 : eval_segment(zs[k], zs[nxt], mz[k], mz[nxt], h[k], sigma, u));
            res.push_back(Vertex{x, y, z});
        }
    }
    out.vertices = std::move(res);
    return out;
}

}  // namespace gs::geom
