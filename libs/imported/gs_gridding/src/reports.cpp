// =============================================================================
//  gs_gridding/reports.cpp — Task T-034: statistical report implementations
//  (PCA, one-way ANOVA, Clark-Evans, Skellam, descriptive statistics).
//
//  Pure C++20 standard library; no external dependencies.
// =============================================================================

#include "reports.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <vector>
#include <span>
#include <string_view>
#include <utility>

namespace gs::gridding {

namespace {

using gs::core::make_error;
using gs::core::ErrorCode;

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] bool finite_all(std::span<const double> v) noexcept {
    for (double x : v) {
        if (!std::isfinite(x)) return false;
    }
    return true;
}

// --- Regularized incomplete beta I_x(a, b) via Lentz continued fraction ------
[[nodiscard]] double betacf(double a, double b, double x) noexcept {
    constexpr int kMaxIter = 300;
    constexpr double kEps = 3.0e-14;
    constexpr double kFpMin = 1.0e-300;

    const double qab = a + b;
    const double qap = a + 1.0;
    double c = 1.0;
    double d = 1.0 - qab * x / qap;
    if (std::abs(d) < kFpMin) d = kFpMin;
    d = 1.0 / d;
    double h = d;

    for (int m = 1; m <= kMaxIter; ++m) {
        const double m2 = 2.0 * static_cast<double>(m);
        double aa = static_cast<double>(m) * (b - m) * x /
                    ((a + m2 - 1.0) * (a + m2));
        d = 1.0 + aa * d;
        if (std::abs(d) < kFpMin) d = kFpMin;
        c = 1.0 + aa / c;
        if (std::abs(c) < kFpMin) c = kFpMin;
        d = 1.0 / d;
        h *= d * c;

        aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2));
        d = 1.0 + aa * d;
        if (std::abs(d) < kFpMin) d = kFpMin;
        c = 1.0 + aa / c;
        if (std::abs(c) < kFpMin) c = kFpMin;
        d = 1.0 / d;
        const double del = d * c;
        h *= del;
        if (std::abs(del - 1.0) < kEps) break;
    }
    return h;
}

// I_x(a, b): 0 <= x <= 1.
[[nodiscard]] double regularized_beta(double a, double b, double x) noexcept {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    const double lbeta = std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b);
    const double bt = std::exp(lbeta + a * std::log(x) + b * std::log(1.0 - x));
    if (x < (a + 1.0) / (a + b + 2.0)) {
        return bt * betacf(a, b, x) / a;
    }
    return 1.0 - bt * betacf(b, a, 1.0 - x) / b;
}

// --- Jacobi eigen decomposition of a symmetric n x n matrix (row-major) -----
// Returns eigenvalues (descending) and eigenvectors stored column-major in
// `vecs` as vecs[k * n + i] == component k, variable i (i.e. rows of the
// rotation matrix after transposing).
void jacobi_eigen(std::vector<double> a, size_t n,
                  std::vector<double>& eigenvalues,
                  std::vector<double>& eigenvectors) {
    // v holds eigenvectors as columns: v[i * n + j] = component of vector j at i.
    std::vector<double> v(n * n, 0.0);
    for (size_t i = 0; i < n; ++i) v[i * n + i] = 1.0;

    constexpr int kMaxSweeps = 100;
    for (int sweep = 0; sweep < kMaxSweeps; ++sweep) {
        double off = 0.0;
        for (size_t p = 0; p < n; ++p) {
            for (size_t q = p + 1; q < n; ++q) {
                off += std::abs(a[p * n + q]);
            }
        }
        if (off < 1.0e-15) break;

        for (size_t p = 0; p < n; ++p) {
            for (size_t q = p + 1; q < n; ++q) {
                const double apq = a[p * n + q];
                if (std::abs(apq) < 1.0e-300) continue;
                const double app = a[p * n + p];
                const double aqq = a[q * n + q];
                if (std::abs(apq) <= 1.0e-18 * (std::abs(app) + std::abs(aqq))) continue;

                const double theta = (aqq - app) / (2.0 * apq);
                const double t = (theta >= 0.0)
                                     ? 1.0 / (theta + std::sqrt(theta * theta + 1.0))
                                     : -1.0 / (-theta + std::sqrt(theta * theta + 1.0));
                const double c = 1.0 / std::sqrt(t * t + 1.0);
                const double s = t * c;

                for (size_t k = 0; k < n; ++k) {
                    const double akp = a[k * n + p];
                    const double akq = a[k * n + q];
                    a[k * n + p] = c * akp - s * akq;
                    a[k * n + q] = s * akp + c * akq;
                }
                for (size_t k = 0; k < n; ++k) {
                    const double apk = a[p * n + k];
                    const double aqk = a[q * n + k];
                    a[p * n + k] = c * apk - s * aqk;
                    a[q * n + k] = s * apk + c * aqk;
                }
                a[p * n + p] = c * c * app - 2.0 * s * c * apq + s * s * aqq;
                a[q * n + q] = s * s * app + 2.0 * s * c * apq + c * c * aqq;
                a[p * n + q] = 0.0;
                a[q * n + p] = 0.0;

                for (size_t k = 0; k < n; ++k) {
                    const double vkp = v[k * n + p];
                    const double vkq = v[k * n + q];
                    v[k * n + p] = c * vkp - s * vkq;
                    v[k * n + q] = s * vkp + c * vkq;
                }
            }
        }
    }

    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t lhs, size_t rhs) {
        return a[lhs * n + lhs] > a[rhs * n + rhs];
    });

    eigenvalues.assign(n, 0.0);
    eigenvectors.assign(n * n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        const size_t src = order[k];
        eigenvalues[k] = std::max(0.0, a[src * n + src]);

        // Loading vector for component k: column `src` of v about to be sign-normalised.
        double max_abs = -1.0;
        size_t max_idx = 0;
        for (size_t i = 0; i < n; ++i) {
            const double val = v[i * n + src];
            if (std::abs(val) > max_abs) {
                max_abs = std::abs(val);
                max_idx = i;
            }
        }
        const double sign = (max_abs > 0.0 && v[max_idx * n + src] < 0.0) ? -1.0 : 1.0;
        for (size_t i = 0; i < n; ++i) {
            eigenvectors[k * n + i] = sign * v[i * n + src];
        }
    }
}

[[nodiscard]] std::string fmt_num(double v, int precision = 6) {
    if (!std::isfinite(v)) return "nan";
    return std::format("{:.{}f}", v, precision);
}

} // namespace

// =============================================================================
//  Special functions
// =============================================================================

double chi_square_sf(double x, double df) noexcept {
    if (!(df > 0.0) || !std::isfinite(df)) {
        // x <= 0 handled below; invalid df => 1
        if (x <= 0.0) return 1.0;
        return 1.0;
    }
    if (x <= 0.0) return 1.0;
    if (!std::isfinite(x)) return 0.0;

    const double a = df / 2.0;
    const double xx = x / 2.0;
    // Regularized upper incomplete gamma Q(a, xx) via continued fraction when
    // xx >= a + 1, otherwise 1 - series P(a, xx).
    if (xx < a + 1.0) {
        double term = 1.0 / a;
        double sum = term;
        for (int i = 1; i <= 1000; ++i) {
            term *= xx / (a + static_cast<double>(i));
            sum += term;
            if (std::abs(term) <= std::abs(sum) * 1.0e-16) break;
        }
        const double p = sum * std::exp(-xx + a * std::log(xx) - std::lgamma(a));
        return std::clamp(1.0 - p, 0.0, 1.0);
    }

    constexpr double kEps = 3.0e-14;
    constexpr double kFpMin = 1.0e-300;
    double b = xx + 1.0 - a;
    double c = 1.0 / kFpMin;
    double d = 1.0 / b;
    double h = d;
    for (int i = 1; i <= 1000; ++i) {
        const double an = -static_cast<double>(i) * (static_cast<double>(i) - a);
        b += 2.0;
        d = an * d + b;
        if (std::abs(d) < kFpMin) d = kFpMin;
        c = b + an / c;
        if (std::abs(c) < kFpMin) c = kFpMin;
        d = 1.0 / d;
        const double del = d * c;
        h *= del;
        if (std::abs(del - 1.0) < kEps) break;
    }
    const double q = std::exp(-xx + a * std::log(xx) - std::lgamma(a)) * h;
    return std::clamp(q, 0.0, 1.0);
}

double f_sf(double x, double df1, double df2) noexcept {
    if (!(df1 > 0.0) || !(df2 > 0.0) || !std::isfinite(df1) || !std::isfinite(df2)) {
        return 1.0;
    }
    if (x <= 0.0) return 1.0;
    if (!std::isfinite(x)) return 0.0;
    const double z = df2 / (df2 + df1 * x);
    const double p = regularized_beta(df2 / 2.0, df1 / 2.0, z);
    return std::clamp(p, 0.0, 1.0);
}

double normal_two_sided_p(double z) noexcept {
    if (!std::isfinite(z)) return 0.0;
    return std::erfc(std::abs(z) / std::sqrt(2.0));
}

// =============================================================================
//  PCA
// =============================================================================

double PcaResult::pc1_angle_degrees() const noexcept {
    if (variables != 2 || loadings.size() < 2) return 0.0;
    const double lx = loadings[0];
    const double ly = loadings[1];
    if (lx == 0.0 && ly == 0.0) return 0.0;
    double deg = std::atan2(ly, lx) * 180.0 / kPi;
    while (deg < 0.0) deg += 180.0;
    while (deg >= 180.0) deg -= 180.0;
    return deg;
}

double PcaResult::correlation() const noexcept {
    if (variables != 2 || covariance.size() < 4) return 0.0;
    const double s0 = stddevs.size() >= 1 ? stddevs[0] : 0.0;
    const double s1 = stddevs.size() >= 2 ? stddevs[1] : 0.0;
    if (!(s0 > 0.0) || !(s1 > 0.0)) return 0.0;
    return std::clamp(covariance[1] / (s0 * s1), -1.0, 1.0);
}

Result<PcaResult> pca_matrix(std::span<const double> data, size_t n_rows,
                             size_t n_cols, bool sample_covariance) {
    if (n_cols == 0) {
        return make_error(ErrorCode::InvalidArgument, "PCA requires at least one variable",
                          "n_cols == 0");
    }
    if (n_rows < 2) {
        return make_error(ErrorCode::InvalidArgument, "PCA requires at least two observations",
                          "n_rows < 2");
    }
    if (n_rows > std::numeric_limits<size_t>::max() / n_cols ||
        data.size() != n_rows * n_cols) {
        return make_error(ErrorCode::InvalidArgument, "PCA data size mismatch",
                          "data.size() != n_rows * n_cols");
    }
    if (!finite_all(data)) {
        return make_error(ErrorCode::InvalidArgument, "PCA data contains non-finite values");
    }

    PcaResult r;
    r.count = n_rows;
    r.variables = n_cols;
    r.sample_covariance = sample_covariance;
    r.means.assign(n_cols, 0.0);
    for (size_t i = 0; i < n_rows; ++i) {
        for (size_t j = 0; j < n_cols; ++j) r.means[j] += data[i * n_cols + j];
    }
    for (size_t j = 0; j < n_cols; ++j) r.means[j] /= static_cast<double>(n_rows);

    r.covariance.assign(n_cols * n_cols, 0.0);
    for (size_t i = 0; i < n_rows; ++i) {
        for (size_t a = 0; a < n_cols; ++a) {
            const double da = data[i * n_cols + a] - r.means[a];
            for (size_t b = a; b < n_cols; ++b) {
                const double db = data[i * n_cols + b] - r.means[b];
                r.covariance[a * n_cols + b] += da * db;
            }
        }
    }
    const double denom = sample_covariance ? static_cast<double>(n_rows - 1)
                                           : static_cast<double>(n_rows);
    for (size_t a = 0; a < n_cols; ++a) {
        for (size_t b = a; b < n_cols; ++b) {
            const double v = r.covariance[a * n_cols + b] / denom;
            r.covariance[a * n_cols + b] = v;
            r.covariance[b * n_cols + a] = v;
        }
    }

    r.stddevs.assign(n_cols, 0.0);
    for (size_t j = 0; j < n_cols; ++j) {
        r.stddevs[j] = std::sqrt(std::max(0.0, r.covariance[j * n_cols + j]));
    }

    jacobi_eigen(r.covariance, n_cols, r.eigenvalues, r.loadings);

    double total = 0.0;
    for (double e : r.eigenvalues) total += e;
    r.explained_ratio.assign(n_cols, 0.0);
    if (total > 0.0) {
        for (size_t k = 0; k < n_cols; ++k) r.explained_ratio[k] = r.eigenvalues[k] / total;
    }
    return r;
}

Result<PcaResult> pca_2d(std::span<const Point2D> points, bool sample_covariance) {
    std::vector<double> data(points.size() * 2);
    for (size_t i = 0; i < points.size(); ++i) {
        data[i * 2] = points[i].x;
        data[i * 2 + 1] = points[i].y;
    }
    return pca_matrix(data, points.size(), 2, sample_covariance);
}

Result<std::vector<double>> pca_scores(const PcaResult& pca, std::span<const double> data,
                                       size_t n_rows) {
    if (pca.variables == 0 || pca.means.size() != pca.variables ||
        pca.loadings.size() != pca.variables * pca.variables) {
        return make_error(ErrorCode::InvalidArgument, "PCA result is not initialised");
    }
    if (n_rows == 0 || n_rows > std::numeric_limits<size_t>::max() / pca.variables ||
        data.size() != n_rows * pca.variables) {
        return make_error(ErrorCode::InvalidArgument, "Projection data size mismatch");
    }
    if (!finite_all(data)) {
        return make_error(ErrorCode::InvalidArgument, "Projection data contains non-finite values");
    }
    const size_t p = pca.variables;
    std::vector<double> scores(n_rows * p, 0.0);
    for (size_t i = 0; i < n_rows; ++i) {
        for (size_t k = 0; k < p; ++k) {
            double s = 0.0;
            for (size_t j = 0; j < p; ++j) {
                s += (data[i * p + j] - pca.means[j]) * pca.loadings[k * p + j];
            }
            scores[i * p + k] = s;
        }
    }
    return scores;
}

// =============================================================================
//  One-way ANOVA
// =============================================================================

Result<AnovaResult> anova_one_way(std::span<const std::vector<double>> groups) {
    std::vector<size_t> sizes;
    sizes.reserve(groups.size());
    size_t total = 0;
    for (const auto& g : groups) {
        if (g.empty()) {
            return make_error(ErrorCode::InvalidArgument, "ANOVA group is empty");
        }
        if (!finite_all(g)) {
            return make_error(ErrorCode::InvalidArgument, "ANOVA group contains non-finite values");
        }
        sizes.push_back(g.size());
        if (total > std::numeric_limits<size_t>::max() - g.size()) {
            return make_error(ErrorCode::InvalidArgument, "ANOVA input too large");
        }
        total += g.size();
    }
    if (groups.size() < 2) {
        return make_error(ErrorCode::InvalidArgument, "ANOVA requires at least two groups");
    }
    if (total <= groups.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "ANOVA requires positive within-group degrees of freedom",
                          "total_n <= group_count");
    }

    AnovaResult r;
    r.group_count = groups.size();
    r.total_n = total;
    r.group_sizes = sizes;
    r.group_means.assign(groups.size(), 0.0);

    double grand = 0.0;
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        double sum = 0.0;
        for (double v : groups[gi]) sum += v;
        r.group_means[gi] = sum / static_cast<double>(groups[gi].size());
        grand += sum;
    }
    r.grand_mean = grand / static_cast<double>(total);

    double ss_between = 0.0;
    double ss_within = 0.0;
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const double d = r.group_means[gi] - r.grand_mean;
        ss_between += static_cast<double>(groups[gi].size()) * d * d;
        const double gm = r.group_means[gi];
        for (double v : groups[gi]) {
            const double e = v - gm;
            ss_within += e * e;
        }
    }
    r.ss_between = ss_between;
    r.ss_within = ss_within;
    r.ss_total = ss_between + ss_within;
    r.df_between = static_cast<double>(groups.size() - 1);
    r.df_within = static_cast<double>(total - groups.size());
    r.ms_between = ss_between / r.df_between;
    r.ms_within = ss_within / r.df_within;
    r.eta_squared = r.ss_total > 0.0 ? ss_between / r.ss_total : 0.0;

    if (r.ms_within > 0.0) {
        r.f_statistic = r.ms_between / r.ms_within;
        r.p_value = f_sf(r.f_statistic, r.df_between, r.df_within);
    } else if (r.ms_between > 0.0) {
        r.f_statistic = std::numeric_limits<double>::infinity();
        r.p_value = 0.0;
    } else {
        r.f_statistic = 0.0;
        r.p_value = 1.0;
    }
    return r;
}

Result<AnovaResult> anova_one_way(std::span<const double> values,
                                  std::span<const int> group_ids) {
    if (values.size() != group_ids.size()) {
        return make_error(ErrorCode::InvalidArgument, "ANOVA values and group ids differ in size");
    }
    if (values.empty()) {
        return make_error(ErrorCode::InvalidArgument, "ANOVA requires at least two groups");
    }
    std::vector<int> order;
    std::vector<std::vector<double>> groups;
    for (size_t i = 0; i < values.size(); ++i) {
        const int id = group_ids[i];
        auto it = std::find(order.begin(), order.end(), id);
        size_t idx = 0;
        if (it == order.end()) {
            order.push_back(id);
            groups.emplace_back();
            idx = order.size() - 1;
        } else {
            idx = static_cast<size_t>(it - order.begin());
        }
        groups[idx].push_back(values[i]);
    }
    return anova_one_way(std::span<const std::vector<double>>(groups));
}

// =============================================================================
//  Clark-Evans nearest-neighbour index
// =============================================================================

Result<ClarkEvansResult> clark_evans(std::span<const Point2D> points, double area) {
    if (points.size() < 2) {
        return make_error(ErrorCode::InvalidArgument, "Clark-Evans requires at least two points");
    }
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            return make_error(ErrorCode::InvalidArgument, "Clark-Evans points must be finite");
        }
    }
    double study_area = area;
    if (study_area <= 0.0) {
        double xmin = points[0].x, xmax = points[0].x;
        double ymin = points[0].y, ymax = points[0].y;
        for (const auto& p : points) {
            xmin = std::min(xmin, p.x);
            xmax = std::max(xmax, p.x);
            ymin = std::min(ymin, p.y);
            ymax = std::max(ymax, p.y);
        }
        study_area = (xmax - xmin) * (ymax - ymin);
    }
    if (!(study_area > 0.0) || !std::isfinite(study_area)) {
        return make_error(ErrorCode::InvalidArgument, "Clark-Evans study area must be positive",
                          "degenerate bounding box");
    }

    const size_t n = points.size();
    double sum_nnd = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double best = std::numeric_limits<double>::infinity();
        for (size_t j = 0; j < n; ++j) {
            if (j == i) continue;
            const double dx = points[i].x - points[j].x;
            const double dy = points[i].y - points[j].y;
            const double d2 = dx * dx + dy * dy;
            if (d2 < best) best = d2;
        }
        sum_nnd += std::sqrt(best);
    }

    ClarkEvansResult r;
    r.count = n;
    r.area = study_area;
    r.density = static_cast<double>(n) / study_area;
    r.mean_nnd = sum_nnd / static_cast<double>(n);
    r.expected_nnd = 0.5 / std::sqrt(r.density);
    r.variance_per_point = (4.0 - kPi) / (4.0 * kPi * r.density);
    r.r_ratio = r.mean_nnd / r.expected_nnd;
    const double se = std::sqrt(r.variance_per_point / static_cast<double>(n));
    r.z_score = se > 0.0 ? (r.mean_nnd - r.expected_nnd) / se : 0.0;
    r.p_value = normal_two_sided_p(r.z_score);
    return r;
}

// =============================================================================
//  Skellam quadrat count test
// =============================================================================

Result<SkellamResult> skellam_quadrat(std::span<const Point2D> points, uint32_t rows,
                                      uint32_t cols, std::optional<BBox2D> extent) {
    if (rows == 0 || cols == 0) {
        return make_error(ErrorCode::InvalidArgument, "Skellam quadrat grid must be non-empty");
    }
    const uint64_t quadrats = static_cast<uint64_t>(rows) * static_cast<uint64_t>(cols);
    if (quadrats < 2) {
        return make_error(ErrorCode::InvalidArgument, "Skellam requires at least two quadrats");
    }
    if (points.size() < 2) {
        return make_error(ErrorCode::InvalidArgument, "Skellam requires at least two points");
    }
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            return make_error(ErrorCode::InvalidArgument, "Skellam points must be finite");
        }
    }

    BBox2D box{};
    if (extent.has_value()) {
        box = *extent;
        if (!std::isfinite(box.xmin) || !std::isfinite(box.xmax) ||
            !std::isfinite(box.ymin) || !std::isfinite(box.ymax) ||
            !(box.xmax > box.xmin) || !(box.ymax > box.ymin)) {
            return make_error(ErrorCode::InvalidArgument, "Skellam extent must be a positive box");
        }
    } else {
        box.xmin = points[0].x;
        box.xmax = points[0].x;
        box.ymin = points[0].y;
        box.ymax = points[0].y;
        for (const auto& p : points) {
            box.xmin = std::min(box.xmin, p.x);
            box.xmax = std::max(box.xmax, p.x);
            box.ymin = std::min(box.ymin, p.y);
            box.ymax = std::max(box.ymax, p.y);
        }
        if (!(box.xmax > box.xmin) || !(box.ymax > box.ymin)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Skellam point bounding box is degenerate; pass an explicit extent");
        }
    }

    const double cell_w = (box.xmax - box.xmin) / static_cast<double>(cols);
    const double cell_h = (box.ymax - box.ymin) / static_cast<double>(rows);

    std::vector<double> counts(static_cast<size_t>(quadrats), 0.0);
    size_t included = 0;
    size_t outside = 0;
    for (const auto& p : points) {
        if (p.x < box.xmin || p.x > box.xmax || p.y < box.ymin || p.y > box.ymax) {
            ++outside;
            continue;
        }
        uint64_t col = static_cast<uint64_t>((p.x - box.xmin) / cell_w);
        uint64_t row = static_cast<uint64_t>((p.y - box.ymin) / cell_h);
        if (col >= cols) col = cols - 1;
        if (row >= rows) row = rows - 1;
        counts[static_cast<size_t>(row * cols + col)] += 1.0;
        ++included;
    }
    if (included < 2) {
        return make_error(ErrorCode::InvalidArgument,
                          "Skellam requires at least two points inside the extent");
    }

    SkellamResult r;
    r.count = included;
    r.quadrats = static_cast<size_t>(quadrats);
    r.points_outside = outside;
    r.counts = std::move(counts);
    r.mean_count = static_cast<double>(included) / static_cast<double>(quadrats);

    double s2 = 0.0;
    for (double c : r.counts) {
        const double d = c - r.mean_count;
        s2 += d * d;
    }
    r.variance_counts = static_cast<double>(quadrats) > 1.0
                            ? s2 / static_cast<double>(quadrats - 1)
                            : 0.0;
    r.variance_mean_ratio = r.variance_counts / r.mean_count;

    double chi = 0.0;
    const double inv_mean = 1.0 / r.mean_count;
    for (double c : r.counts) {
        const double d = c - r.mean_count;
        chi += d * d * inv_mean;
    }
    r.chi_square = chi;
    r.df = static_cast<double>(quadrats - 1);
    r.p_value = chi_square_sf(chi, r.df);
    return r;
}

// =============================================================================
//  Descriptive statistics
// =============================================================================

Result<DescriptiveStats> descriptive_stats(std::span<const double> values) {
    if (values.empty()) {
        return make_error(ErrorCode::InvalidArgument, "descriptive statistics require data");
    }
    if (!finite_all(values)) {
        return make_error(ErrorCode::InvalidArgument, "descriptive statistics data must be finite");
    }
    const size_t n = values.size();
    std::vector<double> sorted(values.begin(), values.end());
    if (sorted.empty()) {
        return make_error(ErrorCode::InvalidArgument, "descriptive statistics require data");
    }
    std::sort(sorted.begin(), sorted.end());

    DescriptiveStats r;
    r.count = n;
    r.min = sorted[0];
    r.max = sorted[n - 1];
    r.range = r.max - r.min;

    double sum = 0.0;
    for (double v : sorted) sum += v;
    r.sum = sum;
    r.mean = sum / static_cast<double>(n);

    double m2 = 0.0;
    for (double v : sorted) {
        const double d = v - r.mean;
        m2 += d * d;
    }
    r.variance = m2 / static_cast<double>(n);
    r.stddev = std::sqrt(r.variance);

    if (r.variance > 0.0) {
        double m3 = 0.0;
        double m4 = 0.0;
        for (double v : sorted) {
            const double d = v - r.mean;
            const double d2 = d * d;
            m3 += d2 * d;
            m4 += d2 * d2;
        }
        m3 /= static_cast<double>(n);
        m4 /= static_cast<double>(n);
        const double sd = r.stddev;
        r.skewness = m3 / (sd * sd * sd);
        r.kurtosis_excess = m4 / (r.variance * r.variance) - 3.0;
    }

    auto quantile = [&](double p) -> double {
        if (n == 1) return sorted[0];
        const double h = static_cast<double>(n - 1) * p;
        const double lo_d = std::floor(h);
        const size_t lo = static_cast<size_t>(lo_d);
        const size_t hi = std::min(lo + 1, n - 1);
        const double frac = h - lo_d;
        return sorted[lo] + frac * (sorted[hi] - sorted[lo]);
    };
    r.q1 = quantile(0.25);
    r.median = quantile(0.5);
    r.q3 = quantile(0.75);
    r.iqr = r.q3 - r.q1;
    r.coefficient_of_variation = r.mean != 0.0 ? r.stddev / std::abs(r.mean) : 0.0;
    return r;
}

// =============================================================================
//  Text report formatting
// =============================================================================

std::string format_pca_report(const PcaResult& r) {
    std::string s;
    s += "PCA Report\n";
    s += "==========\n";
    s += std::format("Observations: {}\n", r.count);
    s += std::format("Variables: {}\n", r.variables);
    s += std::format("Covariance divisor: {} (n{})\n",
                     r.sample_covariance ? "n-1" : "n",
                     r.sample_covariance ? "-1" : "");
    for (size_t k = 0; k < r.eigenvalues.size(); ++k) {
        const double ratio = k < r.explained_ratio.size() ? r.explained_ratio[k] : 0.0;
        s += std::format("PC{}: eigenvalue={} explained={}%\n",
                         k + 1, fmt_num(r.eigenvalues[k]), fmt_num(ratio * 100.0, 2));
        for (size_t i = 0; i < r.variables; ++i) {
            s += std::format("  loading[var {}] = {}\n", i,
                             fmt_num(r.loadings[k * r.variables + i]));
        }
    }
    if (r.variables == 2) {
        s += std::format("PC1 angle (deg): {}\n", fmt_num(r.pc1_angle_degrees(), 3));
        s += std::format("Pearson r: {}\n", fmt_num(r.correlation()));
    }
    return s;
}

std::string format_anova_report(const AnovaResult& r) {
    std::string s;
    s += "One-Way ANOVA Report\n";
    s += "====================\n";
    s += std::format("Groups: {}  Total N: {}\n", r.group_count, r.total_n);
    s += std::format("Grand mean: {}\n", fmt_num(r.grand_mean));
    for (size_t i = 0; i < r.group_means.size(); ++i) {
        s += std::format("  Group {}: n={} mean={}\n", i, r.group_sizes[i],
                         fmt_num(r.group_means[i]));
    }
    s += std::format("SS_between: {}  df={}\n", fmt_num(r.ss_between), fmt_num(r.df_between, 0));
    s += std::format("SS_within:  {}  df={}\n", fmt_num(r.ss_within), fmt_num(r.df_within, 0));
    s += std::format("SS_total:   {}\n", fmt_num(r.ss_total));
    s += std::format("MS_between: {}  MS_within: {}\n", fmt_num(r.ms_between),
                     fmt_num(r.ms_within));
    s += std::format("F({},{}): {}  p={}\n", fmt_num(r.df_between, 0), fmt_num(r.df_within, 0),
                     fmt_num(r.f_statistic), fmt_num(r.p_value, 8));
    s += std::format("Eta squared: {}\n", fmt_num(r.eta_squared));
    return s;
}

std::string format_clark_evans_report(const ClarkEvansResult& r) {
    std::string s;
    s += "Clark-Evans Nearest-Neighbour Report\n";
    s += "====================================\n";
    s += std::format("Points: {}  Area: {}\n", r.count, fmt_num(r.area));
    s += std::format("Density: {}\n", fmt_num(r.density, 8));
    s += std::format("Mean NND: {}  Expected NND: {}\n", fmt_num(r.mean_nnd),
                     fmt_num(r.expected_nnd));
    s += std::format("R: {}  Z: {}  p: {}\n", fmt_num(r.r_ratio), fmt_num(r.z_score),
                     fmt_num(r.p_value, 8));
    return s;
}

std::string format_skellam_report(const SkellamResult& r) {
    std::string s;
    s += "Skellam Quadrat Count Report\n";
    s += "============================\n";
    s += std::format("Points: {}  Quadrats: {}  Outside: {}\n", r.count, r.quadrats,
                     r.points_outside);
    s += std::format("Mean count: {}  Variance: {}  Var/Mean: {}\n", fmt_num(r.mean_count),
                     fmt_num(r.variance_counts), fmt_num(r.variance_mean_ratio));
    s += std::format("Chi-square: {}  df: {}  p: {}\n", fmt_num(r.chi_square), fmt_num(r.df, 0),
                     fmt_num(r.p_value, 8));
    return s;
}

std::string format_descriptive_report(const DescriptiveStats& r) {
    std::string s;
    s += "Descriptive Statistics Report\n";
    s += "=============================\n";
    s += std::format("N: {}  Sum: {}\n", r.count, fmt_num(r.sum));
    s += std::format("Min: {}  Q1: {}  Median: {}  Q3: {}  Max: {}\n", fmt_num(r.min),
                     fmt_num(r.q1), fmt_num(r.median), fmt_num(r.q3), fmt_num(r.max));
    s += std::format("Mean: {}  StdDev: {}  Variance: {}\n", fmt_num(r.mean), fmt_num(r.stddev),
                     fmt_num(r.variance));
    s += std::format("Range: {}  IQR: {}  CV: {}\n", fmt_num(r.range), fmt_num(r.iqr),
                     fmt_num(r.coefficient_of_variation));
    s += std::format("Skewness: {}  Excess kurtosis: {}\n", fmt_num(r.skewness),
                     fmt_num(r.kurtosis_excess));
    return s;
}

// =============================================================================
//  CSV exports
// =============================================================================

std::string pca_to_csv(const PcaResult& r) {
    std::string s = "metric,value\n";
    s += std::format("count,{}\n", r.count);
    s += std::format("variables,{}\n", r.variables);
    s += std::format("covariance_divisor,{}\n", r.sample_covariance ? "n-1" : "n");
    for (size_t k = 0; k < r.eigenvalues.size(); ++k) {
        s += std::format("eigenvalue_pc{},{}\n", k + 1, fmt_num(r.eigenvalues[k]));
        s += std::format("explained_ratio_pc{},{}\n", k + 1,
                         fmt_num(k < r.explained_ratio.size() ? r.explained_ratio[k] : 0.0));
        for (size_t i = 0; i < r.variables; ++i) {
            s += std::format("loading_pc{}_var{},{}\n", k + 1, i,
                             fmt_num(r.loadings[k * r.variables + i]));
        }
    }
    if (r.variables == 2) {
        s += std::format("pc1_angle_degrees,{}\n", fmt_num(r.pc1_angle_degrees(), 3));
        s += std::format("correlation,{}\n", fmt_num(r.correlation()));
    }
    return s;
}

std::string anova_to_csv(const AnovaResult& r) {
    std::string s = "metric,value\n";
    s += std::format("group_count,{}\n", r.group_count);
    s += std::format("total_n,{}\n", r.total_n);
    s += std::format("grand_mean,{}\n", fmt_num(r.grand_mean));
    s += std::format("ss_between,{}\n", fmt_num(r.ss_between));
    s += std::format("ss_within,{}\n", fmt_num(r.ss_within));
    s += std::format("ss_total,{}\n", fmt_num(r.ss_total));
    s += std::format("df_between,{}\n", fmt_num(r.df_between, 0));
    s += std::format("df_within,{}\n", fmt_num(r.df_within, 0));
    s += std::format("ms_between,{}\n", fmt_num(r.ms_between));
    s += std::format("ms_within,{}\n", fmt_num(r.ms_within));
    s += std::format("f_statistic,{}\n", fmt_num(r.f_statistic));
    s += std::format("p_value,{}\n", fmt_num(r.p_value, 8));
    s += std::format("eta_squared,{}\n", fmt_num(r.eta_squared));
    return s;
}

std::string clark_evans_to_csv(const ClarkEvansResult& r) {
    std::string s = "metric,value\n";
    s += std::format("count,{}\n", r.count);
    s += std::format("area,{}\n", fmt_num(r.area));
    s += std::format("density,{}\n", fmt_num(r.density, 8));
    s += std::format("mean_nnd,{}\n", fmt_num(r.mean_nnd));
    s += std::format("expected_nnd,{}\n", fmt_num(r.expected_nnd));
    s += std::format("r_ratio,{}\n", fmt_num(r.r_ratio));
    s += std::format("z_score,{}\n", fmt_num(r.z_score));
    s += std::format("p_value,{}\n", fmt_num(r.p_value, 8));
    return s;
}

std::string skellam_to_csv(const SkellamResult& r) {
    std::string s = "metric,value\n";
    s += std::format("count,{}\n", r.count);
    s += std::format("quadrats,{}\n", r.quadrats);
    s += std::format("points_outside,{}\n", r.points_outside);
    s += std::format("mean_count,{}\n", fmt_num(r.mean_count));
    s += std::format("variance_counts,{}\n", fmt_num(r.variance_counts));
    s += std::format("variance_mean_ratio,{}\n", fmt_num(r.variance_mean_ratio));
    s += std::format("chi_square,{}\n", fmt_num(r.chi_square));
    s += std::format("df,{}\n", fmt_num(r.df, 0));
    s += std::format("p_value,{}\n", fmt_num(r.p_value, 8));
    return s;
}

std::string descriptive_to_csv(const DescriptiveStats& r) {
    std::string s = "metric,value\n";
    s += std::format("count,{}\n", r.count);
    s += std::format("sum,{}\n", fmt_num(r.sum));
    s += std::format("min,{}\n", fmt_num(r.min));
    s += std::format("q1,{}\n", fmt_num(r.q1));
    s += std::format("median,{}\n", fmt_num(r.median));
    s += std::format("q3,{}\n", fmt_num(r.q3));
    s += std::format("max,{}\n", fmt_num(r.max));
    s += std::format("range,{}\n", fmt_num(r.range));
    s += std::format("iqr,{}\n", fmt_num(r.iqr));
    s += std::format("mean,{}\n", fmt_num(r.mean));
    s += std::format("variance,{}\n", fmt_num(r.variance));
    s += std::format("stddev,{}\n", fmt_num(r.stddev));
    s += std::format("skewness,{}\n", fmt_num(r.skewness));
    s += std::format("kurtosis_excess,{}\n", fmt_num(r.kurtosis_excess));
    s += std::format("cv,{}\n", fmt_num(r.coefficient_of_variation));
    return s;
}

// =============================================================================
//  HTML report formatters
// =============================================================================

namespace {

[[nodiscard]] std::string html_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
            case '&':  out += "&amp;"; break;
            case '<':  out += "&lt;"; break;
            case '>':  out += "&gt;"; break;
            case '"':  out += "&quot;"; break;
            default:   out.push_back(ch); break;
        }
    }
    return out;
}

[[nodiscard]] std::string html_begin(std::string_view title, std::string_view kind_attr) {
    std::string s;
    s += "<section class=\"gs-report\" data-kind=\"";
    s += html_escape(kind_attr);
    s += "\"><h2>";
    s += html_escape(title);
    s += "</h2><table><thead><tr><th>Metric</th><th>Value</th></tr></thead><tbody>\n";
    return s;
}

void html_row(std::string& s, std::string_view key, std::string_view val) {
    s += "<tr><td>";
    s += html_escape(key);
    s += "</td><td>";
    s += html_escape(val);
    s += "</td></tr>\n";
}

void html_end(std::string& s) {
    s += "</tbody></table></section>\n";
}

} // namespace

std::string format_pca_html(const PcaResult& r) {
    std::string s = html_begin("PCA Report", "pca");
    html_row(s, "Observations", std::to_string(r.count));
    html_row(s, "Variables", std::to_string(r.variables));
    html_row(s, "Covariance Divisor", r.sample_covariance ? "n-1" : "n");
    for (size_t k = 0; k < r.eigenvalues.size(); ++k) {
        const double ratio = k < r.explained_ratio.size() ? r.explained_ratio[k] : 0.0;
        html_row(s, std::format("PC{} Eigenvalue", k + 1), fmt_num(r.eigenvalues[k]));
        html_row(s, std::format("PC{} Explained (%)", k + 1), fmt_num(ratio * 100.0, 2));
        for (size_t i = 0; i < r.variables; ++i) {
            html_row(s, std::format("PC{} Loading [var {}]", k + 1, i),
                     fmt_num(r.loadings[k * r.variables + i]));
        }
    }
    if (r.variables == 2) {
        html_row(s, "PC1 Angle (deg)", fmt_num(r.pc1_angle_degrees(), 3));
        html_row(s, "Pearson r", fmt_num(r.correlation()));
    }
    html_end(s);
    return s;
}

std::string format_anova_html(const AnovaResult& r) {
    std::string s = html_begin("One-Way ANOVA Report", "anova");
    html_row(s, "Groups", std::to_string(r.group_count));
    html_row(s, "Total N", std::to_string(r.total_n));
    html_row(s, "Grand Mean", fmt_num(r.grand_mean));
    for (size_t i = 0; i < r.group_means.size(); ++i) {
        html_row(s, std::format("Group {} (n={})", i, r.group_sizes[i]),
                 fmt_num(r.group_means[i]));
    }
    html_row(s, "SS Between", fmt_num(r.ss_between));
    html_row(s, "df Between", fmt_num(r.df_between, 0));
    html_row(s, "SS Within", fmt_num(r.ss_within));
    html_row(s, "df Within", fmt_num(r.df_within, 0));
    html_row(s, "SS Total", fmt_num(r.ss_total));
    html_row(s, "MS Between", fmt_num(r.ms_between));
    html_row(s, "MS Within", fmt_num(r.ms_within));
    html_row(s, "F Statistic", fmt_num(r.f_statistic));
    html_row(s, "p-value", fmt_num(r.p_value, 8));
    html_row(s, "Eta Squared", fmt_num(r.eta_squared));
    html_end(s);
    return s;
}

std::string format_clark_evans_html(const ClarkEvansResult& r) {
    std::string s = html_begin("Clark-Evans Nearest-Neighbour Report", "clark-evans");
    html_row(s, "Points", std::to_string(r.count));
    html_row(s, "Area", fmt_num(r.area));
    html_row(s, "Density", fmt_num(r.density, 8));
    html_row(s, "Observed Mean NND", fmt_num(r.mean_nnd));
    html_row(s, "Expected NND", fmt_num(r.expected_nnd));
    html_row(s, "R Ratio", fmt_num(r.r_ratio));
    html_row(s, "Z Score", fmt_num(r.z_score));
    html_row(s, "p-value", fmt_num(r.p_value, 8));
    html_end(s);
    return s;
}

std::string format_skellam_html(const SkellamResult& r) {
    std::string s = html_begin("Skellam Quadrat Count Report", "skellam");
    html_row(s, "Points", std::to_string(r.count));
    html_row(s, "Quadrats", std::to_string(r.quadrats));
    html_row(s, "Points Outside", std::to_string(r.points_outside));
    html_row(s, "Mean Count", fmt_num(r.mean_count));
    html_row(s, "Variance", fmt_num(r.variance_counts));
    html_row(s, "Variance / Mean Ratio", fmt_num(r.variance_mean_ratio));
    html_row(s, "Chi-Square", fmt_num(r.chi_square));
    html_row(s, "df", fmt_num(r.df, 0));
    html_row(s, "p-value", fmt_num(r.p_value, 8));
    html_end(s);
    return s;
}

std::string format_descriptive_html(const DescriptiveStats& r) {
    std::string s = html_begin("Descriptive Statistics Report", "descriptive");
    html_row(s, "Count", std::to_string(r.count));
    html_row(s, "Sum", fmt_num(r.sum));
    html_row(s, "Min", fmt_num(r.min));
    html_row(s, "Q1", fmt_num(r.q1));
    html_row(s, "Median", fmt_num(r.median));
    html_row(s, "Q3", fmt_num(r.q3));
    html_row(s, "Max", fmt_num(r.max));
    html_row(s, "Range", fmt_num(r.range));
    html_row(s, "IQR", fmt_num(r.iqr));
    html_row(s, "Mean", fmt_num(r.mean));
    html_row(s, "Variance", fmt_num(r.variance));
    html_row(s, "StdDev", fmt_num(r.stddev));
    html_row(s, "Skewness", fmt_num(r.skewness));
    html_row(s, "Excess Kurtosis", fmt_num(r.kurtosis_excess));
    html_row(s, "Coefficient of Variation", fmt_num(r.coefficient_of_variation));
    html_end(s);
    return s;
}

} // namespace gs::gridding
