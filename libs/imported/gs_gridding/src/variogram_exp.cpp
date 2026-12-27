// =============================================================================
//  gs_gridding/variogram_exp.cpp — Task T-035 implementation.
//  Polar variogram grid (default 180 x 100), OLS linear/quadratic detrending
//  and the 4 experimental estimators. See variogram_exp.hpp for the contract.
// =============================================================================

#include "variogram_exp.hpp"

#include "pipeline_core.hpp"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace gs::gridding {

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr double kHalfPi = 0.5 * kPi;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kDegToRad = kPi / 180.0;

[[nodiscard]] bool is_finite_point(const gs::core::Point3D& p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           !gs::core::is_nodata(p.z);
}

// --- Scalability helpers (PolarComputeOptions) -------------------------------

// Minimum number of samples before the KD-tree pair pruning is used (below this
// the brute-force loop is cheaper than building the index).
constexpr std::size_t kSpatialIndexMinSamples = 64;

[[nodiscard]] std::uint64_t splitmix64_next(std::uint64_t& state) noexcept {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

// Deterministic subsample of `count` indices out of [0, total), returned in
// ascending order (partial Fisher-Yates driven by splitmix64).
[[nodiscard]] std::vector<std::size_t> subsample_indices(std::size_t total, std::size_t count,
                                                         std::uint64_t seed) {
    std::vector<std::size_t> idx(total);
    std::iota(idx.begin(), idx.end(), std::size_t{0});
    if (count >= total) return idx;
    std::uint64_t state = seed;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t span = total - i;
        const std::size_t r = i + static_cast<std::size_t>(splitmix64_next(state) % span);
        std::swap(idx[i], idx[r]);
    }
    idx.resize(count);
    std::sort(idx.begin(), idx.end());
    return idx;
}

void apply_subsample(std::vector<gs::core::Point3D>& pts, const std::vector<std::size_t>& keep) {
    std::vector<gs::core::Point3D> out;
    out.reserve(keep.size());
    for (std::size_t k : keep) out.push_back(pts[k]);
    pts.swap(out);
}

// Convex hull (Andrew's monotone chain) of the working-space points; returns
// the hull vertex indices. The diameter of a point set is attained by a pair
// of hull vertices, so the automatic max lag only needs hull x hull pairs.
[[nodiscard]] std::vector<std::size_t> convex_hull_indices(const std::vector<double>& u,
                                                           const std::vector<double>& v) {
    const std::size_t n = u.size();
    std::vector<std::size_t> order(n);
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (u[a] != u[b]) return u[a] < u[b];
        if (v[a] != v[b]) return v[a] < v[b];
        return a < b;
    });
    if (n < 3) return order;
    auto cross = [&](std::size_t o, std::size_t a, std::size_t b) {
        return (u[a] - u[o]) * (v[b] - v[o]) - (v[a] - v[o]) * (u[b] - u[o]);
    };
    std::vector<std::size_t> hull(2 * n);
    std::size_t k = 0;
    for (std::size_t i = 0; i < n; ++i) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], order[i]) <= 0.0) --k;
        hull[k++] = order[i];
    }
    for (std::size_t i = n - 1, t = k + 1; i > 0; --i) {
        while (k >= t && cross(hull[k - 2], hull[k - 1], order[i - 1]) <= 0.0) --k;
        hull[k++] = order[i - 1];
    }
    hull.resize(k > 1 ? k - 1 : k);
    return hull;
}

[[nodiscard]] bool job_cancelled(const gs::core::JobContext* job) noexcept {
    return job != nullptr && job->is_cancelled();
}

[[nodiscard]] gs::core::Error variogram_cancelled_error() {
    return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                "experimental variogram cancelled");
}

// Fraction of the triangular (i < j) pair loop done after `rows` outer rows.
[[nodiscard]] double triangle_progress(std::size_t rows, std::size_t n) noexcept {
    if (n == 0) return 1.0;
    const double rem = static_cast<double>(n - std::min(rows, n)) / static_cast<double>(n);
    return 1.0 - rem * rem;
}

// Builds a KD-tree over working-space coordinates (z unused).
[[nodiscard]] gs::core::Result<SpatialIndex2D> build_working_index(const std::vector<double>& u,
                                                                  const std::vector<double>& v) {
    std::vector<PipelinePoint> wp(u.size());
    for (std::size_t i = 0; i < u.size(); ++i) wp[i] = PipelinePoint{u[i], v[i], 0.0};
    return SpatialIndex2D::build(wp);
}

// Indices returned by the KD-tree radius query, padded by a relative margin
// so the exact (sqrt-based) max_distance test downstream decides membership.
[[nodiscard]] double padded_radius(double max_distance) noexcept {
    return max_distance * (1.0 + 1e-9) + std::numeric_limits<double>::min();
}

// Normalise an angle in radians to [0, pi).
[[nodiscard]] double normalize_angle_rad(double theta) noexcept {
    double t = std::fmod(theta, kPi);
    if (t < 0.0) {
        t += kPi;
    }
    // fmod of a tiny negative value can still round up to pi.
    if (t >= kPi) {
        t = 0.0;
    }
    return t;
}

// Normalise an angle in degrees to [0, 180).
[[nodiscard]] double normalize_angle_deg(double deg) noexcept {
    double d = std::fmod(deg, 180.0);
    if (d < 0.0) {
        d += 180.0;
    }
    if (d >= 180.0) {
        d = 0.0;
    }
    return d;
}

[[nodiscard]] double residual_rms(const std::vector<gs::core::Point3D>& res) noexcept {
    if (res.empty()) {
        return 0.0;
    }
    // Root-mean-square of the residual z values, accumulated in extended
    // precision: sqrt(mean(z^2)).
    long double acc = 0.0L;
    for (const auto& p : res) {
        const long double z = static_cast<long double>(p.z);
        acc += z * z;
    }
    return static_cast<double>(std::sqrt(acc / static_cast<long double>(res.size())));
}

}  // namespace

// --- DetrendResult -------------------------------------------------------------

double DetrendResult::evaluate(double x, double y) const noexcept {
    switch (order) {
        case DetrendOrder::None:
            return 0.0;
        case DetrendOrder::Linear:
            if (coefficients.size() < 3) {
                return 0.0;
            }
            return coefficients[0] + coefficients[1] * x + coefficients[2] * y;
        case DetrendOrder::Quadratic:
            if (coefficients.size() < 6) {
                return 0.0;
            }
            return coefficients[0] + coefficients[1] * x + coefficients[2] * y +
                   coefficients[3] * x * x + coefficients[4] * x * y +
                   coefficients[5] * y * y;
    }
    return 0.0;
}

// --- Global OLS detrending -------------------------------------------------------

gs::core::Result<DetrendResult>
detrend_ols(std::span<const gs::core::Point3D> samples, DetrendOrder order) {
    using gs::core::ErrorCode;

    DetrendResult out;
    out.order = order;
    out.residuals.reserve(samples.size());

    if (order == DetrendOrder::None) {
        out.coefficients = {0.0};
        out.residuals.assign(samples.begin(), samples.end());
        out.rms = residual_rms(out.residuals);
        return out;
    }

    for (const auto& p : samples) {
        if (!is_finite_point(p)) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "detrend_ols: sample contains non-finite or NoData value",
                                        "z=" + std::to_string(p.z));
        }
    }

    const std::size_t n = samples.size();
    const std::size_t nterms = (order == DetrendOrder::Linear) ? 3u : 6u;
    if (n < nterms) {
        return gs::core::make_error(
            ErrorCode::InvalidArgument,
            "detrend_ols: not enough samples for the requested polynomial order",
            "samples=" + std::to_string(n) + " required>=" + std::to_string(nterms));
    }

    // Centre the coordinates at the sample centroid for conditioning; the
    // fitted polynomial is converted back to the original (x, y) basis.
    long double sx = 0.0L, sy = 0.0L;
    for (const auto& p : samples) {
        sx += static_cast<long double>(p.x);
        sy += static_cast<long double>(p.y);
    }
    const double mx = static_cast<double>(sx / static_cast<long double>(n));
    const double my = static_cast<double>(sy / static_cast<long double>(n));

    Eigen::MatrixXd A(static_cast<Eigen::Index>(n), static_cast<Eigen::Index>(nterms));
    Eigen::VectorXd b(static_cast<Eigen::Index>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const double dx = samples[i].x - mx;
        const double dy = samples[i].y - my;
        const auto r = static_cast<Eigen::Index>(i);
        if (order == DetrendOrder::Linear) {
            A(r, 0) = 1.0;
            A(r, 1) = dx;
            A(r, 2) = dy;
        } else {
            A(r, 0) = 1.0;
            A(r, 1) = dx;
            A(r, 2) = dy;
            A(r, 3) = dx * dx;
            A(r, 4) = dx * dy;
            A(r, 5) = dy * dy;
        }
        b(r) = samples[i].z;
    }

    Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr(A);
    if (qr.rank() < static_cast<Eigen::Index>(nterms)) {
        return gs::core::make_error(
            ErrorCode::SingularMatrix,
            "detrend_ols: design matrix is rank deficient (collinear sample geometry)",
            "rank=" + std::to_string(qr.rank()) + " terms=" + std::to_string(nterms));
    }
    const Eigen::VectorXd c = qr.solve(b);
    if (!c.allFinite()) {
        return gs::core::make_error(ErrorCode::SingularMatrix,
                                    "detrend_ols: non-finite polynomial coefficients");
    }

    out.coefficients.assign(nterms, 0.0);
    if (order == DetrendOrder::Linear) {
        // c0 + c1 (x - mx) + c2 (y - my)
        out.coefficients[0] = c(0) - c(1) * mx - c(2) * my;
        out.coefficients[1] = c(1);
        out.coefficients[2] = c(2);
    } else {
        // Expand the centred quadratic polynomial into the original basis:
        //  a0 + a1 dx + a2 dy + a3 dx^2 + a4 dx dy + a5 dy^2, dx = x - mx, dy = y - my
        const double a0 = c(0), a1 = c(1), a2 = c(2);
        const double a3 = c(3), a4 = c(4), a5 = c(5);
        out.coefficients[0] = a0 - a1 * mx - a2 * my + a3 * mx * mx + a4 * mx * my +
                              a5 * my * my;
        out.coefficients[1] = a1 - 2.0 * a3 * mx - a4 * my;
        out.coefficients[2] = a2 - a4 * mx - 2.0 * a5 * my;
        out.coefficients[3] = a3;
        out.coefficients[4] = a4;
        out.coefficients[5] = a5;
    }

    out.residuals.reserve(n);
    for (const auto& p : samples) {
        gs::core::Point3D r{p.x, p.y, p.z - out.evaluate(p.x, p.y)};
        out.residuals.push_back(r);
    }
    out.rms = residual_rms(out.residuals);
    return out;
}

// --- PolarAccumulator --------------------------------------------------------------

namespace {

// Welford update of the running means and centred moments with one (h, t) pair.
inline void welford_add(PolarAccumulator& acc, long double h, long double t) noexcept {
    ++acc.count;
    const long double n = static_cast<long double>(acc.count);
    const long double dh = h - acc.mean_head;
    const long double dt = t - acc.mean_tail;
    acc.mean_head += dh / n;
    acc.mean_tail += dt / n;
    acc.m2_head += dh * (h - acc.mean_head);
    acc.m2_tail += dt * (t - acc.mean_tail);
    acc.co_moment += dh * (t - acc.mean_tail);
}

}  // namespace

void PolarAccumulator::add(double head, double tail, double radius,
                           double theta_rad) noexcept {
    // Subtract the shift in extended precision: (long double)head and the
    // double shift are exact in long double where it has extra precision.
    const long double shift = static_cast<long double>(value_shift);
    const long double h = static_cast<long double>(head) - shift;
    const long double t = static_cast<long double>(tail) - shift;
    // The squared difference is taken from the unshifted doubles: exact
    // differences of nearby values (Sterbenz) independent of the shift.
    const long double d = static_cast<long double>(head) - static_cast<long double>(tail);
    welford_add(*this, h, t);
    sum_sq_diff += d * d;
    sum_radius += static_cast<long double>(radius);
    sum_angle_rad += static_cast<long double>(theta_rad);
}

void PolarAccumulator::add_cross(double head, double tail, double cross_diff_prod,
                                 double radius, double theta_rad) noexcept {
    const long double shift = static_cast<long double>(value_shift);
    const long double h = static_cast<long double>(head) - shift;
    const long double t = static_cast<long double>(tail) - shift;
    welford_add(*this, h, t);
    sum_sq_diff += static_cast<long double>(cross_diff_prod);
    sum_radius += static_cast<long double>(radius);
    sum_angle_rad += static_cast<long double>(theta_rad);
}

void PolarAccumulator::merge(const PolarAccumulator& other) noexcept {
    if (other.count == 0) {
        return;
    }
    if (count == 0) {
        *this = other;
        return;
    }
    // Express other's means in this accumulator's shift frame; centred moments
    // are shift invariant. Then combine (Chan, Golub & LeVeque).
    const long double delta_shift =
        static_cast<long double>(other.value_shift) - static_cast<long double>(value_shift);
    const long double n1 = static_cast<long double>(count);
    const long double n2 = static_cast<long double>(other.count);
    const long double n = n1 + n2;
    const long double dh = (other.mean_head + delta_shift) - mean_head;
    const long double dt = (other.mean_tail + delta_shift) - mean_tail;
    const long double f = n1 * n2 / n;
    m2_head += other.m2_head + dh * dh * f;
    m2_tail += other.m2_tail + dt * dt * f;
    co_moment += other.co_moment + dh * dt * f;
    mean_head += dh * (n2 / n);
    mean_tail += dt * (n2 / n);
    count += other.count;
    sum_sq_diff += other.sum_sq_diff;
    sum_radius += other.sum_radius;
    sum_angle_rad += other.sum_angle_rad;
}

PolarCellStats PolarAccumulator::finalize(double radius_lower, double radius_upper,
                                          double angle_lower_deg,
                                          double angle_upper_deg) const noexcept {
    PolarCellStats s;
    s.radius_lower = radius_lower;
    s.radius_upper = radius_upper;
    s.angle_lower_deg = angle_lower_deg;
    s.angle_upper_deg = angle_upper_deg;
    s.count = count;
    if (count == 0) {
        return s;
    }

    const long double n = static_cast<long double>(count);
    const long double shift = static_cast<long double>(value_shift);
    const long double mh = mean_head;
    const long double mt = mean_tail;
    s.mean_head = static_cast<double>(mh + shift);
    s.mean_tail = static_cast<double>(mt + shift);
    s.mean_radius = static_cast<double>(sum_radius / n);
    s.mean_angle_deg = static_cast<double>(sum_angle_rad / n) * kRadToDeg;

    // Population variances from the centred moments (never negative up to
    // round-off; clamped at 0).
    const long double vh = m2_head > 0.0L ? m2_head / n : 0.0L;
    const long double vt = m2_tail > 0.0L ? m2_tail / n : 0.0L;
    s.var_head = static_cast<double>(vh);
    s.var_tail = static_cast<double>(vt);

    // 1. Classical (Matheron) semivariogram.
    const long double gamma = sum_sq_diff / (2.0L * n);
    s.semivariogram = static_cast<double>(gamma);

    const long double cov = co_moment / n;
    // 3. Autocovariance / cross-covariance.
    s.covariance = static_cast<double>(cov);

    const long double sigma_prod = std::sqrt(vh * vt);
    if (sigma_prod > 0.0L) {
        // 2. Standardized variogram: gamma(h) / (sigma_head * sigma_tail).
        s.standardized = static_cast<double>(gamma / sigma_prod);
        // 4. Autocorrelation (correlogram): C(h) / (sigma_head * sigma_tail).
        s.correlation = static_cast<double>(cov / sigma_prod);
    } else {
        s.standardized = 0.0;
        s.correlation = 0.0;
    }
    return s;
}

double PolarCellStats::value(VariogramEstimator estimator) const noexcept {
    if (count == 0) {
        return 0.0;
    }
    switch (estimator) {
        case VariogramEstimator::Classical:    return semivariogram;
        case VariogramEstimator::Standardized: return standardized;
        case VariogramEstimator::Covariance:   return covariance;
        case VariogramEstimator::Correlation:  return correlation;
    }
    return 0.0;
}

// --- PolarVariogramGrid -------------------------------------------------------------

std::size_t PolarVariogramGrid::index(int radial_bin, int angular_bin) const noexcept {
    return static_cast<std::size_t>(angular_bin) * static_cast<std::size_t>(radial_bins_) +
           static_cast<std::size_t>(radial_bin);
}

gs::core::Result<PolarVariogramGrid>
PolarVariogramGrid::compute(std::span<const gs::core::Point3D> samples,
                            const PolarGridConfig& config) {
    return compute(samples, config, PolarComputeOptions{});
}

gs::core::Result<PolarVariogramGrid>
PolarVariogramGrid::compute(std::span<const gs::core::Point3D> samples,
                            const PolarGridConfig& config,
                            const PolarComputeOptions& options) {
    using gs::core::ErrorCode;
    gs::core::JobContext* const job = options.job;

    if (config.radial_bins < 1) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: radial_bins must be >= 1",
                                    "radial_bins=" + std::to_string(config.radial_bins));
    }
    if (config.angular_bins < 1) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: angular_bins must be >= 1",
                                    "angular_bins=" + std::to_string(config.angular_bins));
    }
    if (!std::isfinite(config.max_distance)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: max_distance must be finite");
    }
    if (!std::isfinite(config.anisotropy.ratio) || config.anisotropy.ratio < 1.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: anisotropy ratio must be >= 1",
                                    "ratio=" + std::to_string(config.anisotropy.ratio));
    }
    if (!std::isfinite(config.anisotropy.angle_degrees)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: anisotropy angle must be finite");
    }

    // Collect valid samples.
    std::vector<gs::core::Point3D> pts;
    pts.reserve(samples.size());
    for (const auto& p : samples) {
        if (is_finite_point(p)) {
            pts.push_back(p);
        }
    }
    if (pts.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: no valid samples");
    }
    if (options.max_samples > 0 && pts.size() > options.max_samples) {
        apply_subsample(pts, subsample_indices(pts.size(), options.max_samples,
                                               options.subsample_seed));
    }
    if (job_cancelled(job)) return variogram_cancelled_error();

    // Anisotropic working-space transform (Doc 03 §1).
    const double rho = config.anisotropy.ratio;
    const double theta = config.anisotropy.angle_degrees * kDegToRad;
    const double ct = std::cos(theta);
    const double st = std::sin(theta);

    const std::size_t n = pts.size();
    std::vector<double> ux(n), vy(n);
    for (std::size_t i = 0; i < n; ++i) {
        // Translate so the working coordinates stay well conditioned.
        const double x = pts[i].x - pts[0].x;
        const double y = pts[i].y - pts[0].y;
        ux[i] = ct * x + st * y;
        vy[i] = -rho * st * x + rho * ct * y;
    }

    // Global sample variance (population) of the original z values.
    long double sz = 0.0L, sz2 = 0.0L;
    for (const auto& p : pts) {
        const long double z = static_cast<long double>(p.z);
        sz += z;
        sz2 += z * z;
    }
    const long double mean_z = sz / static_cast<long double>(n);
    long double gvar = sz2 / static_cast<long double>(n) - mean_z * mean_z;
    if (gvar < 0.0L) {
        gvar = 0.0L;
    }

    PolarVariogramGrid grid;
    grid.config_ = config;
    grid.radial_bins_ = config.radial_bins;
    grid.angular_bins_ = config.angular_bins;
    grid.valid_samples_ = n;
    grid.global_variance_ = static_cast<double>(gvar);

    // Pass 1 (only when max_distance is automatic): the maximum pair lag is
    // the diameter of the sample set, attained by two convex-hull vertices.
    double max_distance = config.max_distance;
    if (max_distance <= 0.0) {
        double max_lag = 0.0;
        const std::vector<std::size_t> hull = convex_hull_indices(ux, vy);
        for (std::size_t a = 0; a < hull.size(); ++a) {
            if (job_cancelled(job)) return variogram_cancelled_error();
            const std::size_t i = hull[a];
            for (std::size_t b = a + 1; b < hull.size(); ++b) {
                const std::size_t j = hull[b];
                const double dx = ux[i] - ux[j];
                const double dy = vy[i] - vy[j];
                const double r = std::sqrt(dx * dx + dy * dy);
                if (r > max_lag) {
                    max_lag = r;
                }
            }
        }
        max_distance = (max_lag > 0.0) ? max_lag : 1.0;
    }
    grid.max_distance_ = max_distance;
    grid.radial_step_ = max_distance / static_cast<double>(config.radial_bins);
    grid.angular_step_rad_ = kPi / static_cast<double>(config.angular_bins);

    const std::size_t nscells =
        static_cast<std::size_t>(config.radial_bins) * static_cast<std::size_t>(config.angular_bins);
    grid.accumulators_.resize(nscells);
    for (auto& acc : grid.accumulators_) {
        acc.value_shift = static_cast<double>(mean_z);
    }

    // Pass 2: enumerate unordered pairs, orient into the upper half-plane and
    // accumulate. The head point is the one with the larger working-space vy
    // (ties broken by larger ux), so every pair is counted exactly once.
    const double dalpha = grid.angular_step_rad_;
    const double dr = grid.radial_step_;
    auto accumulate_pair = [&](std::size_t i, std::size_t j) {
            double du = ux[i] - ux[j];
            double dv = vy[i] - vy[j];
            if (du == 0.0 && dv == 0.0) {
                if (!config.include_zero_lag) {
                    return;
                }
            }
            // Orient so that dv >= 0 (head = point with larger vy). When the
            // horizontal separation is exactly zero, prefer du >= 0 so the
            // direction falls at angle 0 (deg) rather than pi.
            bool flip = (dv < 0.0) || (dv == 0.0 && du < 0.0);
            // Oriented displacement head -> tail, with hv >= 0.
            const std::size_t head_idx = flip ? j : i;
            const std::size_t tail_idx = flip ? i : j;
            const double hu = ux[head_idx] - ux[tail_idx];
            const double hv = vy[head_idx] - vy[tail_idx];
            const double r = std::sqrt(hu * hu + hv * hv);
            double alpha = std::atan2(hv, hu);  // in (-pi, pi]
            if (alpha < 0.0) {
                alpha += kPi;
            }
            if (alpha >= kPi) {
                alpha -= kPi;
            }
            alpha = normalize_angle_rad(alpha);

            if (r > max_distance) {
                return;
            }
            int kr = static_cast<int>(std::floor(r / dr));
            if (kr < 0) {
                kr = 0;
            }
            if (kr >= config.radial_bins) {
                kr = config.radial_bins - 1;
            }
            int ka = static_cast<int>(std::floor(alpha / dalpha));
            if (ka < 0) {
                ka = 0;
            }
            if (ka >= config.angular_bins) {
                ka = config.angular_bins - 1;
            }
            grid.accumulators_[grid.index(kr, ka)].add(pts[head_idx].z, pts[tail_idx].z,
                                                      r, alpha);
            ++grid.total_pairs_;
            if (r > grid.max_observed_radius_) {
                grid.max_observed_radius_ = r;
            }
    };

    // Only pairs within max_distance contribute. With an explicit cutoff the
    // KD-tree restricts each row to its neighbours; candidates are sorted so
    // the accumulation order (i ascending, then j ascending) is unchanged.
    const bool use_index = options.use_spatial_index && config.max_distance > 0.0 &&
                           n >= kSpatialIndexMinSamples;
    SpatialIndex2D kd;
    if (use_index) {
        auto built = build_working_index(ux, vy);
        if (!built) return built.error();
        kd = std::move(*built);
    }
    const double search_r = padded_radius(max_distance);
    std::vector<std::size_t> cand;
    for (std::size_t i = 0; i < n; ++i) {
        if (job_cancelled(job)) return variogram_cancelled_error();
        if (job != nullptr && (i & 63u) == 0u) {
            job->report_progress(triangle_progress(i, n), "variogram");
        }
        if (use_index) {
            auto hits = kd.query_radius(Point2D{ux[i], vy[i]}, search_r);
            if (!hits) return hits.error();
            cand.clear();
            for (std::size_t j : *hits) {
                if (j > i) cand.push_back(j);
            }
            std::sort(cand.begin(), cand.end());
            for (std::size_t j : cand) accumulate_pair(i, j);
        } else {
            for (std::size_t j = i + 1; j < n; ++j) accumulate_pair(i, j);
        }
    }
    if (job != nullptr) job->report_progress(1.0, "variogram");

    // Finalize every cell (populated or not) with its bin extents.
    grid.cells_.resize(nscells);
    for (int ka = 0; ka < config.angular_bins; ++ka) {
        const double a_lo = static_cast<double>(ka) * dalpha * kRadToDeg;
        const double a_hi = static_cast<double>(ka + 1) * dalpha * kRadToDeg;
        for (int kr = 0; kr < config.radial_bins; ++kr) {
            const double r_lo = static_cast<double>(kr) * dr;
            const double r_hi = static_cast<double>(kr + 1) * dr;
            const std::size_t idx = grid.index(kr, ka);
            grid.cells_[idx] =
                grid.accumulators_[idx].finalize(r_lo, r_hi, a_lo, a_hi);
        }
    }
    return grid;
}

gs::core::Result<PolarVariogramGrid>
PolarVariogramGrid::compute_cross(std::span<const gs::core::Point3D> primary,
                                  std::span<const gs::core::Point3D> secondary,
                                  const PolarGridConfig& config) {
    return compute_cross(primary, secondary, config, PolarComputeOptions{});
}

gs::core::Result<PolarVariogramGrid>
PolarVariogramGrid::compute_cross(std::span<const gs::core::Point3D> primary,
                                  std::span<const gs::core::Point3D> secondary,
                                  const PolarGridConfig& config,
                                  const PolarComputeOptions& options) {
    using gs::core::ErrorCode;
    gs::core::JobContext* const job = options.job;

    if (config.radial_bins < 1) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: radial_bins must be >= 1",
                                    "radial_bins=" + std::to_string(config.radial_bins));
    }
    if (config.angular_bins < 1) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: angular_bins must be >= 1",
                                    "angular_bins=" + std::to_string(config.angular_bins));
    }
    if (!std::isfinite(config.max_distance)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: max_distance must be finite");
    }
    if (!std::isfinite(config.anisotropy.ratio) || config.anisotropy.ratio < 1.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: anisotropy ratio must be >= 1",
                                    "ratio=" + std::to_string(config.anisotropy.ratio));
    }
    if (!std::isfinite(config.anisotropy.angle_degrees)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid: anisotropy angle must be finite");
    }

    std::vector<gs::core::Point3D> pts1;
    std::vector<gs::core::Point3D> pts2;
    pts1.reserve(primary.size());
    pts2.reserve(secondary.size());
    for (const auto& p : primary) {
        if (is_finite_point(p)) pts1.push_back(p);
    }
    for (const auto& p : secondary) {
        if (is_finite_point(p)) pts2.push_back(p);
    }
    if (pts1.empty() || pts2.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "PolarVariogramGrid::compute_cross: primary and secondary must be non-empty");
    }

    // Detect collocated primary/secondary pairs (exact same sample locations).
    bool collocated = (pts1.size() == pts2.size());
    if (collocated) {
        for (std::size_t i = 0; i < pts1.size(); ++i) {
            if (std::hypot(pts1[i].x - pts2[i].x, pts1[i].y - pts2[i].y) > 1e-12) {
                collocated = false;
                break;
            }
        }
    }

    if (options.max_samples > 0) {
        if (collocated) {
            if (pts1.size() > options.max_samples) {
                const auto keep = subsample_indices(pts1.size(), options.max_samples,
                                                    options.subsample_seed);
                apply_subsample(pts1, keep);
                apply_subsample(pts2, keep);
            }
        } else {
            if (pts1.size() > options.max_samples) {
                apply_subsample(pts1, subsample_indices(pts1.size(), options.max_samples,
                                                        options.subsample_seed));
            }
            if (pts2.size() > options.max_samples) {
                apply_subsample(pts2, subsample_indices(pts2.size(), options.max_samples,
                                                        options.subsample_seed ^ 0xA5A5A5A5ULL));
            }
        }
    }
    if (job_cancelled(job)) return variogram_cancelled_error();

    const double rho = config.anisotropy.ratio;
    const double theta = config.anisotropy.angle_degrees * kDegToRad;
    const double ct = std::cos(theta);
    const double st = std::sin(theta);

    const double ox = pts1[0].x;
    const double oy = pts1[0].y;
    const std::size_t n1 = pts1.size();
    const std::size_t n2 = pts2.size();
    std::vector<double> u1(n1), v1(n1), u2(n2), v2(n2);
    for (std::size_t i = 0; i < n1; ++i) {
        const double x = pts1[i].x - ox;
        const double y = pts1[i].y - oy;
        u1[i] = ct * x + st * y;
        v1[i] = -rho * st * x + rho * ct * y;
    }
    for (std::size_t j = 0; j < n2; ++j) {
        const double x = pts2[j].x - ox;
        const double y = pts2[j].y - oy;
        u2[j] = ct * x + st * y;
        v2[j] = -rho * st * x + rho * ct * y;
    }

    // Global means and (when collocated) global cross-covariance Cov(Z1, Z2).
    long double sz1 = 0.0L, sz2 = 0.0L;
    for (const auto& p : pts1) sz1 += static_cast<long double>(p.z);
    for (const auto& p : pts2) sz2 += static_cast<long double>(p.z);
    const long double mean1 = sz1 / static_cast<long double>(n1);
    const long double mean2 = sz2 / static_cast<long double>(n2);
    double global_cov = 0.0;
    if (collocated) {
        long double acc = 0.0L;
        for (std::size_t i = 0; i < n1; ++i) {
            acc += (static_cast<long double>(pts1[i].z) - mean1) *
                   (static_cast<long double>(pts2[i].z) - mean2);
        }
        global_cov = static_cast<double>(acc / static_cast<long double>(n1));
    }

    PolarVariogramGrid grid;
    grid.config_ = config;
    grid.radial_bins_ = config.radial_bins;
    grid.angular_bins_ = config.angular_bins;
    grid.valid_samples_ = collocated ? n1 : (n1 + n2);
    grid.global_variance_ = global_cov;

    // Pass 1: find maximum lag if max_distance <= 0.
    // The maximum lag is attained by convex-hull vertices (of the primary set
    // for collocated data, of each set for primary x secondary pairs).
    double max_lag = 0.0;
    if (config.max_distance <= 0.0) {
        const std::vector<std::size_t> h1 = convex_hull_indices(u1, v1);
        if (collocated) {
            for (std::size_t a = 0; a < h1.size(); ++a) {
                if (job_cancelled(job)) return variogram_cancelled_error();
                for (std::size_t b = a + 1; b < h1.size(); ++b) {
                    const std::size_t i = h1[a];
                    const std::size_t j = h1[b];
                    const double r = std::hypot(u1[i] - u1[j], v1[i] - v1[j]);
                    if (r > max_lag) max_lag = r;
                }
            }
        } else {
            const std::vector<std::size_t> h2 = convex_hull_indices(u2, v2);
            for (std::size_t i : h1) {
                if (job_cancelled(job)) return variogram_cancelled_error();
                for (std::size_t j : h2) {
                    const double r = std::hypot(u1[i] - u2[j], v1[i] - v2[j]);
                    if (r > max_lag) max_lag = r;
                }
            }
        }
    }
    double max_distance = config.max_distance;
    if (max_distance <= 0.0) {
        max_distance = (max_lag > 0.0) ? max_lag : 1.0;
    }
    grid.max_distance_ = max_distance;
    grid.radial_step_ = max_distance / static_cast<double>(config.radial_bins);
    grid.angular_step_rad_ = kPi / static_cast<double>(config.angular_bins);

    const std::size_t ncells =
        static_cast<std::size_t>(config.radial_bins) * static_cast<std::size_t>(config.angular_bins);
    grid.accumulators_.resize(ncells);
    const double shift = static_cast<double>(0.5L * (mean1 + mean2));
    for (auto& acc : grid.accumulators_) {
        acc.value_shift = shift;
    }

    const double dalpha = grid.angular_step_rad_;
    const double dr = grid.radial_step_;

    auto bin_indices = [&](double hu, double hv, double& r_out, double& alpha_out,
                           int& kr_out, int& ka_out) -> bool {
        const double r = std::hypot(hu, hv);
        if (r > max_distance) return false;
        double alpha = std::atan2(hv, hu);
        if (alpha < 0.0) alpha += kPi;
        if (alpha >= kPi) alpha -= kPi;
        alpha = normalize_angle_rad(alpha);
        int kr = static_cast<int>(std::floor(r / dr));
        if (kr < 0) kr = 0;
        if (kr >= config.radial_bins) kr = config.radial_bins - 1;
        int ka = static_cast<int>(std::floor(alpha / dalpha));
        if (ka < 0) ka = 0;
        if (ka >= config.angular_bins) ka = config.angular_bins - 1;
        r_out = r;
        alpha_out = alpha;
        kr_out = kr;
        ka_out = ka;
        return true;
    };

    const bool use_index = options.use_spatial_index && config.max_distance > 0.0 &&
                           (collocated ? n1 : n2) >= kSpatialIndexMinSamples;
    SpatialIndex2D kd;
    if (use_index) {
        auto built = collocated ? build_working_index(u1, v1) : build_working_index(u2, v2);
        if (!built) return built.error();
        kd = std::move(*built);
    }
    const double search_r = padded_radius(max_distance);
    std::vector<std::size_t> cand;
    // Candidate partners of row i in ascending order: j > i (collocated) or
    // every secondary j (cross pairs), pruned by the KD-tree when enabled.
    auto row_candidates = [&](std::size_t i, std::size_t j_begin,
                              std::size_t j_end) -> gs::core::Result<void> {
        cand.clear();
        if (use_index) {
            auto hits = kd.query_radius(Point2D{u1[i], v1[i]}, search_r);
            if (!hits) return hits.error();
            for (std::size_t j : *hits) {
                if (j >= j_begin && j < j_end) cand.push_back(j);
            }
            std::sort(cand.begin(), cand.end());
        } else {
            cand.resize(j_end > j_begin ? j_end - j_begin : 0);
            std::iota(cand.begin(), cand.end(), j_begin);
        }
        return gs::core::ok_result();
    };

    if (collocated) {
        for (std::size_t i = 0; i < n1; ++i) {
            if (job_cancelled(job)) return variogram_cancelled_error();
            if (job != nullptr && (i & 63u) == 0u) {
                job->report_progress(triangle_progress(i, n1), "variogram");
            }
            if (auto rc = row_candidates(i, i + 1, n1); !rc) return rc.error();
            for (std::size_t j : cand) {
                const double du = u1[i] - u1[j];
                const double dv = v1[i] - v1[j];
                if (du == 0.0 && dv == 0.0 && !config.include_zero_lag) continue;
                const bool flip = (dv < 0.0) || (dv == 0.0 && du < 0.0);
                const std::size_t head_idx = flip ? j : i;
                const std::size_t tail_idx = flip ? i : j;
                const double hu = u1[head_idx] - u1[tail_idx];
                const double hv = v1[head_idx] - v1[tail_idx];
                double r = 0.0, alpha = 0.0;
                int kr = 0, ka = 0;
                if (!bin_indices(hu, hv, r, alpha, kr, ka)) continue;

                const double cross_diff = (pts1[head_idx].z - pts1[tail_idx].z) *
                                          (pts2[head_idx].z - pts2[tail_idx].z);
                grid.accumulators_[grid.index(kr, ka)].add_cross(
                    pts1[head_idx].z, pts2[tail_idx].z, cross_diff, r, alpha);
                ++grid.total_pairs_;
                if (r > grid.max_observed_radius_) grid.max_observed_radius_ = r;
            }
        }
    } else {
        for (std::size_t i = 0; i < n1; ++i) {
            if (job_cancelled(job)) return variogram_cancelled_error();
            if (job != nullptr && (i & 63u) == 0u) {
                job->report_progress(static_cast<double>(i) / static_cast<double>(n1),
                                     "variogram");
            }
            if (auto rc = row_candidates(i, 0, n2); !rc) return rc.error();
            for (std::size_t j : cand) {
                double hu = u1[i] - u2[j];
                double hv = v1[i] - v2[j];
                if (hu == 0.0 && hv == 0.0 && !config.include_zero_lag) continue;
                if (hv < 0.0 || (hv == 0.0 && hu < 0.0)) {
                    hu = -hu;
                    hv = -hv;
                }
                double r = 0.0, alpha = 0.0;
                int kr = 0, ka = 0;
                if (!bin_indices(hu, hv, r, alpha, kr, ka)) continue;

                const double diff = pts1[i].z - pts2[j].z;
                grid.accumulators_[grid.index(kr, ka)].add_cross(
                    pts1[i].z, pts2[j].z, diff * diff, r, alpha);
                ++grid.total_pairs_;
                if (r > grid.max_observed_radius_) grid.max_observed_radius_ = r;
            }
        }
    }
    if (job != nullptr) job->report_progress(1.0, "variogram");

    grid.cells_.resize(ncells);
    for (int ka = 0; ka < config.angular_bins; ++ka) {
        const double a_lo = static_cast<double>(ka) * dalpha * kRadToDeg;
        const double a_hi = static_cast<double>(ka + 1) * dalpha * kRadToDeg;
        for (int kr = 0; kr < config.radial_bins; ++kr) {
            const double r_lo = static_cast<double>(kr) * dr;
            const double r_hi = static_cast<double>(kr + 1) * dr;
            const std::size_t idx = grid.index(kr, ka);
            grid.cells_[idx] = grid.accumulators_[idx].finalize(r_lo, r_hi, a_lo, a_hi);
        }
    }
    return grid;
}

const PolarCellStats& PolarVariogramGrid::cell(int radial_bin, int angular_bin) const {
    if (radial_bin < 0 || radial_bin >= radial_bins_ || angular_bin < 0 ||
        angular_bin >= angular_bins_) {
        throw std::out_of_range("PolarVariogramGrid::cell: bin index out of range");
    }
    return cells_[index(radial_bin, angular_bin)];
}

const PolarAccumulator& PolarVariogramGrid::accumulator(int radial_bin, int angular_bin) const {
    if (radial_bin < 0 || radial_bin >= radial_bins_ || angular_bin < 0 ||
        angular_bin >= angular_bins_) {
        throw std::out_of_range("PolarVariogramGrid::accumulator: bin index out of range");
    }
    return accumulators_[index(radial_bin, angular_bin)];
}

std::vector<PolarCellStats> PolarVariogramGrid::populated_cells() const {
    std::vector<PolarCellStats> out;
    for (int ka = 0; ka < angular_bins_; ++ka) {
        for (int kr = 0; kr < radial_bins_; ++kr) {
            const auto& c = cells_[index(kr, ka)];
            if (c.count > 0) {
                out.push_back(c);
            }
        }
    }
    return out;
}

std::vector<PolarCellStats> PolarVariogramGrid::slice(int angular_bin) const {
    if (angular_bin < 0 || angular_bin >= angular_bins_) {
        throw std::out_of_range("PolarVariogramGrid::slice: angular bin out of range");
    }
    std::vector<PolarCellStats> out;
    for (int kr = 0; kr < radial_bins_; ++kr) {
        const auto& c = cells_[index(kr, angular_bin)];
        if (c.count > 0) {
            out.push_back(c);
        }
    }
    return out;
}

std::vector<PolarCellStats>
PolarVariogramGrid::slice_selected(const std::vector<char>& selected) const {
    // Merge the raw accumulators of the selected angular bins per radial bin,
    // then finalize; the radial extent is the bin extent, the angular extent
    // spans the full circle when a cone wraps around.
    std::vector<PolarCellStats> out;
    const double grid_shift = accumulators_.empty() ? 0.0 : accumulators_[0].value_shift;
    for (int kr = 0; kr < radial_bins_; ++kr) {
        PolarAccumulator merged;
        merged.value_shift = grid_shift;
        double a_lo = std::numeric_limits<double>::infinity();
        double a_hi = -std::numeric_limits<double>::infinity();
        for (int ka = 0; ka < angular_bins_; ++ka) {
            if (!selected[static_cast<std::size_t>(ka)]) {
                continue;
            }
            const auto& acc = accumulators_[index(kr, ka)];
            if (acc.count == 0) {
                continue;
            }
            merged.merge(acc);
            const auto& c = cells_[index(kr, ka)];
            a_lo = std::min(a_lo, c.angle_lower_deg);
            a_hi = std::max(a_hi, c.angle_upper_deg);
        }
        if (merged.count == 0) {
            continue;
        }
        const double r_lo = static_cast<double>(kr) * radial_step_;
        const double r_hi = static_cast<double>(kr + 1) * radial_step_;
        out.push_back(merged.finalize(r_lo, r_hi, a_lo, a_hi));
    }
    return out;
}

std::vector<PolarCellStats> PolarVariogramGrid::slice_cone(double center_deg,
                                                           double half_width_deg) const {
    if (!std::isfinite(center_deg)) {
        throw std::invalid_argument("PolarVariogramGrid::slice_cone: center must be finite");
    }
    if (!std::isfinite(half_width_deg) || half_width_deg < 0.0) {
        throw std::invalid_argument(
            "PolarVariogramGrid::slice_cone: half width must be finite and >= 0");
    }
    std::vector<char> selected(static_cast<std::size_t>(angular_bins_), 0);
    const double center = normalize_angle_deg(center_deg);
    if (half_width_deg >= 90.0) {
        std::fill(selected.begin(), selected.end(), 1);
        return slice_selected(selected);
    }
    for (int ka = 0; ka < angular_bins_; ++ka) {
        const auto& c = cells_[index(0, ka)];
        double diff = std::fabs(c.angle_center_deg() - center);
        if (diff > 90.0) {
            diff = 180.0 - diff;  // circular distance with period 180 deg
        }
        if (diff <= half_width_deg + 1e-12) {
            selected[static_cast<std::size_t>(ka)] = 1;
        }
    }
    return slice_selected(selected);
}

std::vector<PolarCellStats> PolarVariogramGrid::slice_angle_range(double from_deg,
                                                                  double to_deg) const {
    if (!std::isfinite(from_deg) || !std::isfinite(to_deg)) {
        throw std::invalid_argument("PolarVariogramGrid::slice_angle_range: bounds must be finite");
    }
    // Sweep counter-clockwise from `from_deg` to `to_deg`. A sweep of >= 180
    // deg covers the entire [0, 180) period; a negative raw sweep with
    // |sweep| < 180 wraps through 180/0.
    double span = to_deg - from_deg;
    if (span <= 0.0) {
        span += 180.0;
        while (span < 0.0) {
            span += 180.0;
        }
    }
    std::vector<char> selected(static_cast<std::size_t>(angular_bins_), 0);
    if (span >= 180.0 - 1e-12) {
        std::fill(selected.begin(), selected.end(), 1);
        return slice_selected(selected);
    }
    const double start = normalize_angle_deg(from_deg);
    for (int ka = 0; ka < angular_bins_; ++ka) {
        const auto& c = cells_[index(0, ka)];
        const double mid = c.angle_center_deg();
        double off = mid - start;
        while (off < 0.0) {
            off += 180.0;
        }
        off = std::fmod(off, 180.0);
        if (off <= span + 1e-12) {
            selected[static_cast<std::size_t>(ka)] = 1;
        }
    }
    return slice_selected(selected);
}

// --- Convenience pipeline ------------------------------------------------------------

gs::core::Result<PolarVariogramGrid>
compute_experimental_variogram(std::span<const gs::core::Point3D> samples,
                               const PolarGridConfig& config,
                               DetrendOrder detrend) {
    if (detrend == DetrendOrder::None) {
        return PolarVariogramGrid::compute(samples, config);
    }
    auto dr = detrend_ols(samples, detrend);
    if (!dr) {
        return dr.error();
    }
    // detrend_ols validates every sample (finite, non-NoData) before fitting,
    // so the residuals are all valid inputs for the polar grid.
    return PolarVariogramGrid::compute(dr->residuals, config);
}

gs::core::Result<PolarVariogramGrid>
compute_experimental_variogram(std::span<const gs::core::Point3D> samples,
                               const PolarGridConfig& config, DetrendOrder detrend,
                               const PolarComputeOptions& options) {
    if (detrend == DetrendOrder::None) {
        return PolarVariogramGrid::compute(samples, config, options);
    }
    if (options.job != nullptr && options.job->is_cancelled()) {
        return variogram_cancelled_error();
    }
    auto dr = detrend_ols(samples, detrend);
    if (!dr) {
        return dr.error();
    }
    return PolarVariogramGrid::compute(dr->residuals, config, options);
}

}  // namespace gs::gridding
