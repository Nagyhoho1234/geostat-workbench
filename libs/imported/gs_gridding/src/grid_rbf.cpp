// =============================================================================
//  gs_gridding/grid_rbf.cpp — Task T-042: Radial Basis Function (RBF)
//  interpolation, 5 exact kernels (Doc 03 §3.4).
// =============================================================================

#include "grid_rbf.hpp"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <unordered_map>
#include <span>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef ERROR
#undef ERROR
#endif
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <unistd.h>
#endif

namespace gs::gridding {

using gs::core::ErrorCode;
using gs::core::make_error;

namespace {

constexpr double kDegToRad = 3.141592653589793238462643383279502884 / 180.0;

// Installed physical memory in bytes; 0 when it cannot be determined.
[[nodiscard]] uint64_t installed_physical_memory_bytes() noexcept {
    static const uint64_t cached = []() noexcept -> uint64_t {
#ifdef _WIN32
        MEMORYSTATUSEX st{};
        st.dwLength = sizeof(st);
        if (::GlobalMemoryStatusEx(&st)) return static_cast<uint64_t>(st.ullTotalPhys);
        return 0;
#elif defined(__APPLE__)
        uint64_t mem = 0;
        size_t len = sizeof(mem);
        int mib[2] = {CTL_HW, HW_MEMSIZE};
        if (::sysctl(mib, 2, &mem, &len, nullptr, 0) == 0) return mem;
        return 0;
#else
        const long pages = ::sysconf(_SC_PHYS_PAGES);
        const long page = ::sysconf(_SC_PAGESIZE);
        if (pages <= 0 || page <= 0) return 0;
        return static_cast<uint64_t>(pages) * static_cast<uint64_t>(page);
#endif
    }();
    return cached;
}

// "12 GiB" / "1.49 GiB" / "37.5 MiB".
std::string format_gib(uint64_t bytes) {
    const double mib = static_cast<double>(bytes) / (1024.0 * 1024.0);
    const double gib = mib / 1024.0;
    char buf[48];
    if (gib >= 10.0) std::snprintf(buf, sizeof(buf), "%.0f GiB", gib);
    else if (gib >= 1.0) std::snprintf(buf, sizeof(buf), "%.2f GiB", gib);
    else std::snprintf(buf, sizeof(buf), "%.3g MiB", mib);
    return buf;
}

inline double compute_aniso_h2(double dx, double dy, double ct, double st,
                               double rho, bool is_aniso) noexcept {
    if (!is_aniso) return dx * dx + dy * dy;
    const double u = ct * dx + st * dy;
    const double v = rho * (-st * dx + ct * dy);
    return u * u + v * v;
}

double max_abs_residual_mat(const Eigen::MatrixXd& m,
                            const Eigen::VectorXd& rhs,
                            const Eigen::VectorXd& w) {
    const Eigen::Index n = rhs.size();
    double worst = 0.0;
    for (Eigen::Index i = 0; i < n; ++i) {
        const double r = std::fabs(m.row(i).dot(w) - rhs(i));
        if (r > worst) worst = r;
    }
    return worst;
}

// Single-factorisation dense solve with optional O(N^2) iterative refinement
// reusing the SAME LU factorisation (avoids redundant double FullPivLU).
bool solve_rbf_system(const Eigen::MatrixXd& m, const Eigen::VectorXd& rhs,
                      std::vector<double>& weights_out, double& residual_out) {
    const Eigen::Index n = rhs.size();
    if (n <= 0) return false;

    // Primary path: PartialPivLU (single O(N^3) factorisation) + O(N^2) polish.
    Eigen::PartialPivLU<Eigen::MatrixXd> plu(m);
    Eigen::VectorXd sol = plu.solve(rhs);
    if (sol.allFinite()) {
        double res = max_abs_residual_mat(m, rhs, sol);
        if (res > 1e-13) {
            Eigen::VectorXd delta = rhs - m * sol;
            Eigen::VectorXd dw = plu.solve(delta);
            if (dw.allFinite()) {
                Eigen::VectorXd refined = sol + dw;
                const double res2 = max_abs_residual_mat(m, rhs, refined);
                if (std::isfinite(res2) && res2 < res) {
                    sol = std::move(refined);
                    res = res2;
                }
            }
        }
        const double scale = std::max(1.0, rhs.cwiseAbs().maxCoeff());
        if (std::isfinite(res) && res <= 1e-8 * scale) {
            weights_out.resize(static_cast<size_t>(n));
            for (Eigen::Index i = 0; i < n; ++i) weights_out[static_cast<size_t>(i)] = sol(i);
            residual_out = res;
            return true;
        }
    }

    // Fallback for nearly singular / poorly conditioned small-to-medium systems:
    // single FullPivLU factorisation with O(N^2) reuse for refinement.
    Eigen::FullPivLU<Eigen::MatrixXd> flu(m);
    if (!flu.isInvertible()) return false;
    sol = flu.solve(rhs);
    if (!sol.allFinite()) return false;
    double res = max_abs_residual_mat(m, rhs, sol);
    if (res > 1e-13) {
        Eigen::VectorXd delta = rhs - m * sol;
        Eigen::VectorXd dw = flu.solve(delta);
        if (dw.allFinite()) {
            Eigen::VectorXd refined = sol + dw;
            const double res2 = max_abs_residual_mat(m, rhs, refined);
            if (std::isfinite(res2) && res2 < res) {
                sol = std::move(refined);
                res = res2;
            }
        }
    }
    weights_out.resize(static_cast<size_t>(n));
    for (Eigen::Index i = 0; i < n; ++i) weights_out[static_cast<size_t>(i)] = sol(i);
    residual_out = res;
    return true;
}

uint64_t hash_xy_bits(double x, double y) noexcept {
    const double nx = (x == 0.0) ? 0.0 : x;
    const double ny = (y == 0.0) ? 0.0 : y;
    uint64_t a = 0, b = 0;
    std::memcpy(&a, &nx, sizeof(a));
    std::memcpy(&b, &ny, sizeof(b));
    uint64_t h = a * 0x9E3779B97F4A7C15ULL;
    h ^= b + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
    return h;
}

} // namespace

// -----------------------------------------------------------------------------
//  Kernel
// -----------------------------------------------------------------------------
// -----------------------------------------------------------------------------
//  Dense-system size guard
// -----------------------------------------------------------------------------
uint64_t rbf_dense_memory_bytes(size_t n) noexcept {
    const uint64_t n64 = static_cast<uint64_t>(n);
    const uint64_t kMax = std::numeric_limits<uint64_t>::max();
    if (n64 != 0 && n64 > kMax / n64) return kMax;
    const uint64_t n2 = n64 * n64;
    if (n2 > kMax / 16u) return kMax;
    return n2 * 16u;
}

size_t rbf_auto_max_dense_samples(uint64_t physical_memory_bytes,
                                  double memory_fraction) noexcept {
    constexpr size_t kFallback = 10000;   // historical fixed cap
    if (physical_memory_bytes == 0) physical_memory_bytes = installed_physical_memory_bytes();
    if (physical_memory_bytes == 0) return kFallback;
    if (!(memory_fraction > 0.0) || !std::isfinite(memory_fraction)) return kFallback;
    const double budget = static_cast<double>(physical_memory_bytes) * memory_fraction;
    const double nd = std::floor(std::sqrt(budget / 16.0));
    if (!(nd >= 1.0)) return 1;
    // Clamp far below any index overflow (2^31 samples would need 64 EiB).
    size_t cap = static_cast<size_t>(std::min(nd, 2147483647.0));
    // Guard the floating-point square root against being one too large.
    while (cap > 1 && static_cast<double>(rbf_dense_memory_bytes(cap)) > budget) --cap;
    return cap;
}

double rbf_kernel_value(double h2, double r2, RbfKernel kernel) noexcept {
    const double s = h2 + r2;
    switch (kernel) {
        case RbfKernel::Multiquadric:
            return std::sqrt(s);
        case RbfKernel::InverseMultiquadric:
            return s > 0.0 ? 1.0 / std::sqrt(s) : std::numeric_limits<double>::infinity();
        case RbfKernel::Multilog:
            return s > 0.0 ? std::log(s) : -std::numeric_limits<double>::infinity();
        case RbfKernel::NaturalCubic:
            return s * std::sqrt(s);
        case RbfKernel::ThinPlateSpline:
            return s > 0.0 ? s * std::log(s) : 0.0;
    }
    return 0.0;
}

// GW-ADAPT: Surfer's default R^2 is shown and used with two significant digits.
double rbf_round_two_significant(double v) noexcept {
    if (!(v > 0.0) || !std::isfinite(v)) return v;
    const double e = std::floor(std::log10(v)) - 1.0;
    const double scale = std::pow(10.0, e);
    const double r = std::round(v / scale) * scale;
    return r > 0.0 ? r : v;
}

Result<double> rbf_auto_r_squared(double l_diag_squared, size_t n) {
    if (!std::isfinite(l_diag_squared) || l_diag_squared < 0.0) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF auto R^2: invalid bounding-box diagonal squared",
                               "l_diag_squared must be finite and >= 0");
    }
    if (n == 0) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF auto R^2: sample count must be > 0");
    }
    const double r2 = l_diag_squared / (25.0 * static_cast<double>(n));
    if (!std::isfinite(r2)) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF auto R^2 is not finite");
    }
    return r2;
}

// -----------------------------------------------------------------------------
//  Model evaluation
// -----------------------------------------------------------------------------
double RbfModel::evaluate(double x, double y) const noexcept {
    const bool is_aniso = (anisotropy.ratio != 1.0) || (anisotropy.angle_degrees != 0.0);
    const double theta = anisotropy.angle_degrees * kDegToRad;
    const double ct = is_aniso ? std::cos(theta) : 1.0;
    const double st = is_aniso ? std::sin(theta) : 0.0;
    const double rho = anisotropy.ratio;

    double acc = 0.0;
    double comp = 0.0;  // Neumaier compensated summation
    const size_t n = centers.size();
    for (size_t i = 0; i < n; ++i) {
        const double dx = x - centers[i].x;
        const double dy = y - centers[i].y;
        const double h2 = compute_aniso_h2(dx, dy, ct, st, rho, is_aniso);
        const double term = weights[i] * rbf_kernel_value(h2, r_squared, kernel);
        const double t = acc + term;
        if (std::abs(acc) >= std::abs(term)) {
            comp += (acc - t) + term;
        } else {
            comp += (term - t) + acc;
        }
        acc = t;
    }
    // GW-ADAPT: polynomial term (zero unless fitted with RbfConfig::polynomial)
    const double poly = poly_c + poly_a * ((x - poly_x0) / poly_scale) + poly_b * ((y - poly_y0) / poly_scale);
    return acc + comp + poly;
}

// -----------------------------------------------------------------------------
//  Fit
// -----------------------------------------------------------------------------
Result<RbfModel> fit_rbf(std::span<const PipelinePoint> samples, const RbfConfig& cfg,
                         JobContext* job) {
    if (job != nullptr && job->is_cancelled()) {
        return make_error(ErrorCode::Cancelled, "RBF fit cancelled");
    }
    if (samples.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF fit requires at least one sample point");
    }
    if (!std::isfinite(cfg.anisotropy.ratio) || cfg.anisotropy.ratio < 1.0) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF fit: anisotropy ratio must be finite and >= 1");
    }
    if (!std::isfinite(cfg.anisotropy.angle_degrees)) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF fit: anisotropy angle must be finite");
    }
    if (!std::isfinite(cfg.duplicate_tolerance) || cfg.duplicate_tolerance < 0.0) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF fit: duplicate_tolerance must be finite and >= 0");
    }

    // Validate sample finiteness.
    for (size_t i = 0; i < samples.size(); ++i) {
        const PipelinePoint& p = samples[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return make_error(ErrorCode::InvalidArgument,
                                   "RBF fit: non-finite sample coordinate",
                                   "sample index " + std::to_string(i));
        }
    }

    // Handle duplicate XY locations: merge (average Z) when enabled, or reject.
    std::vector<PipelinePoint> pts;
    if (cfg.merge_duplicates) {
        const double tol = cfg.duplicate_tolerance;
        const double tol2 = tol * tol;
        std::vector<size_t> counts;
        pts.reserve(samples.size());
        counts.reserve(samples.size());
        if (tol == 0.0) {
            std::unordered_map<uint64_t, std::vector<size_t>> seen;
            seen.reserve(samples.size());
            for (const PipelinePoint& p : samples) {
                const uint64_t h = hash_xy_bits(p.x, p.y);
                auto& bucket = seen[h];
                bool merged = false;
                for (size_t idx : bucket) {
                    if (pts[idx].x == p.x && pts[idx].y == p.y) {
                        pts[idx].z += p.z;
                        ++counts[idx];
                        merged = true;
                        break;
                    }
                }
                if (!merged) {
                    bucket.push_back(pts.size());
                    pts.push_back(p);
                    counts.push_back(1);
                }
            }
        } else {
            double xmin = samples[0].x, xmax = xmin, ymin = samples[0].y, ymax = ymin;
            for (const PipelinePoint& p : samples) {
                xmin = std::min(xmin, p.x);
                xmax = std::max(xmax, p.x);
                ymin = std::min(ymin, p.y);
                ymax = std::max(ymax, p.y);
            }
            const double span = std::max(xmax - xmin, ymax - ymin);
            const double cell = std::max(tol, span * 1e-12);
            const double inv = 1.0 / cell;
            struct CellKey {
                int64_t cx, cy;
                bool operator==(const CellKey& o) const noexcept { return cx == o.cx && cy == o.cy; }
            };
            struct CellHash {
                size_t operator()(const CellKey& k) const noexcept {
                    uint64_t h = static_cast<uint64_t>(k.cx) * 0x9E3779B97F4A7C15ULL;
                    h ^= static_cast<uint64_t>(k.cy) + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
                    return static_cast<size_t>(h);
                }
            };
            std::unordered_map<CellKey, std::vector<size_t>, CellHash> grid;
            grid.reserve(samples.size());
            for (const PipelinePoint& p : samples) {
                const int64_t cx = static_cast<int64_t>(std::floor((p.x - xmin) * inv));
                const int64_t cy = static_cast<int64_t>(std::floor((p.y - ymin) * inv));
                bool merged = false;
                for (int64_t ox = -1; ox <= 1 && !merged; ++ox) {
                    for (int64_t oy = -1; oy <= 1 && !merged; ++oy) {
                        auto it = grid.find(CellKey{cx + ox, cy + oy});
                        if (it == grid.end()) continue;
                        for (size_t idx : it->second) {
                            const double dx = p.x - pts[idx].x;
                            const double dy = p.y - pts[idx].y;
                            if (dx * dx + dy * dy <= tol2) {
                                pts[idx].z += p.z;
                                ++counts[idx];
                                merged = true;
                                break;
                            }
                        }
                    }
                }
                if (!merged) {
                    grid[CellKey{cx, cy}].push_back(pts.size());
                    pts.push_back(p);
                    counts.push_back(1);
                }
            }
        }
        for (size_t i = 0; i < pts.size(); ++i) {
            if (counts[i] > 1) pts[i].z /= static_cast<double>(counts[i]);
        }
    } else {
        // O(N) hash check for exact duplicates.
        std::unordered_map<uint64_t, std::vector<size_t>> seen;
        seen.reserve(samples.size());
        for (size_t i = 0; i < samples.size(); ++i) {
            const uint64_t h = hash_xy_bits(samples[i].x, samples[i].y);
            auto& bucket = seen[h];
            for (size_t j : bucket) {
                if (samples[i].x == samples[j].x && samples[i].y == samples[j].y) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "RBF fit: duplicate sample location",
                                      "samples " + std::to_string(j) + " and " + std::to_string(i));
                }
            }
            bucket.push_back(i);
        }
        pts.assign(samples.begin(), samples.end());
    }

    const size_t n = pts.size();
    const bool is_aniso = (cfg.anisotropy.ratio != 1.0) || (cfg.anisotropy.angle_degrees != 0.0);
    const double theta = cfg.anisotropy.angle_degrees * kDegToRad;
    const double ct = is_aniso ? std::cos(theta) : 1.0;
    const double st = is_aniso ? std::sin(theta) : 0.0;
    const double rho = cfg.anisotropy.ratio;

    // Bounding-box diagonal squared in working space (identical to Euclidean when isotropic).
    double umin = std::numeric_limits<double>::infinity();
    double umax = -std::numeric_limits<double>::infinity();
    double vmin = std::numeric_limits<double>::infinity();
    double vmax = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < n; ++i) {
        const double ux = is_aniso ? (ct * pts[i].x + st * pts[i].y) : pts[i].x;
        const double vy = is_aniso ? (rho * (-st * pts[i].x + ct * pts[i].y)) : pts[i].y;
        umin = std::min(umin, ux);
        umax = std::max(umax, ux);
        vmin = std::min(vmin, vy);
        vmax = std::max(vmax, vy);
    }

    // Resolve the shaping parameter R^2.
    double r2 = 0.0;
    if (cfg.auto_r_squared) {
        const double du = umax - umin;
        const double dv = vmax - vmin;
        const double l_diag2 = du * du + dv * dv;
        auto r = rbf_auto_r_squared(l_diag2, n);
        if (!r) return r.error();
        r2 = *r;
        if (cfg.r_squared_rule == RbfRSquaredRule::Surfer) {
            // GW-ADAPT: Surfer: extent of the data in input coordinates, two digits
            double xmn = pts[0].x, xmx = xmn, ymn = pts[0].y, ymx = ymn;
            for (const PipelinePoint& p : pts) {
                xmn = std::min(xmn, p.x);
                xmx = std::max(xmx, p.x);
                ymn = std::min(ymn, p.y);
                ymx = std::max(ymx, p.y);
            }
            auto rs = rbf_auto_r_squared((xmx - xmn) * (xmx - xmn) + (ymx - ymn) * (ymx - ymn), n);
            if (!rs) return rs.error();
            r2 = rbf_round_two_significant(*rs);
        }
    } else {
        r2 = cfg.r_squared;
        if (!std::isfinite(r2) || r2 < 0.0) {
            return make_error(ErrorCode::InvalidArgument,
                                   "RBF fit: invalid r_squared",
                                   "r_squared must be finite and >= 0");
        }
        if (r2 == 0.0 && cfg.kernel != RbfKernel::ThinPlateSpline) {
            return make_error(ErrorCode::InvalidArgument,
                                   "RBF fit: r_squared must be > 0 for this kernel",
                                   std::string(rbf_kernel_name(cfg.kernel)));
        }
    }

    // Dense-size guard: explicit cap, or (default) what fits in half of the
    // installed physical memory.
    const bool auto_cap = (cfg.max_dense_samples == kRbfDenseSamplesAuto);
    const size_t dense_cap = auto_cap ? rbf_auto_max_dense_samples() : cfg.max_dense_samples;
    if (dense_cap > 0 && n > dense_cap) {
        std::string detail = "samples=" + std::to_string(n) + " need about " +
                             format_gib(rbf_dense_memory_bytes(n)) +
                             " for the dense n x n solve (16 n^2 bytes); ";
        if (auto_cap) {
            const uint64_t ram = installed_physical_memory_bytes();
            detail += "the automatic limit is " + std::to_string(dense_cap) + " samples (" +
                      format_gib(rbf_dense_memory_bytes(dense_cap));
            if (ram > 0) {
                detail += ", half of the " + format_gib(ram) + " of physical memory";
            }
            detail += ")";
        } else {
            detail += "max_dense_samples=" + std::to_string(dense_cap) + " (" +
                      format_gib(rbf_dense_memory_bytes(dense_cap)) + ")";
        }
        detail += "; use kriging with a local search, decimate the data or raise "
                  "max_dense_samples (0 = no cap)";
        return make_error(ErrorCode::InvalidArgument,
                          "RBF fit: too many samples for the dense RBF system",
                          std::move(detail));
    }
    if (job != nullptr && job->is_cancelled()) {
        return make_error(ErrorCode::Cancelled, "RBF fit cancelled");
    }

    // GW-ADAPT: polynomial term (RbfPolynomial): m extra unknowns, the system
    // is bordered by the polynomial basis at the data and its transpose.
    const size_t m_poly = cfg.polynomial == RbfPolynomial::Linear     ? 3u
                          : cfg.polynomial == RbfPolynomial::Constant ? 1u
                                                                      : 0u;
    if (n < m_poly) {
        return make_error(ErrorCode::InvalidArgument,
                          "RBF fit: too few samples for the polynomial term",
                          "linear term needs at least 3 samples");
    }
    double px0 = 0.0, py0 = 0.0, pscale = 1.0;
    if (m_poly == 3u) {  // centred, scaled coordinates for the conditioning
        double xmn = pts[0].x, xmx = xmn, ymn = pts[0].y, ymx = ymn;
        for (const PipelinePoint& p : pts) {
            xmn = std::min(xmn, p.x);
            xmx = std::max(xmx, p.x);
            ymn = std::min(ymn, p.y);
            ymx = std::max(ymx, p.y);
        }
        px0 = 0.5 * (xmn + xmx);
        py0 = 0.5 * (ymn + ymx);
        pscale = std::max(xmx - xmn, ymx - ymn);
        if (!(pscale > 0.0)) pscale = 1.0;
    }
    const size_t nsys = n + m_poly;

    // Assemble symmetric kernel matrix in double precision.
    Eigen::MatrixXd mat;
    Eigen::VectorXd rhs;
    try {
        mat.resize(static_cast<Eigen::Index>(nsys), static_cast<Eigen::Index>(nsys));
        rhs.resize(static_cast<Eigen::Index>(nsys));
    } catch (const std::bad_alloc&) {
        return make_error(ErrorCode::OutOfMemory, "RBF fit: cannot allocate the kernel matrix",
                          "samples=" + std::to_string(n) + " need about " +
                              format_gib(rbf_dense_memory_bytes(n)));
    }
    for (size_t i = 0; i < n; ++i) {
        if (job != nullptr && (i & 63u) == 0u && job->is_cancelled()) {
            return make_error(ErrorCode::Cancelled, "RBF fit cancelled");
        }
        rhs(static_cast<Eigen::Index>(i)) = pts[i].z;
        mat(static_cast<Eigen::Index>(i), static_cast<Eigen::Index>(i)) =
            rbf_kernel_value(0.0, r2, cfg.kernel);
        for (size_t j = i + 1; j < n; ++j) {
            const double dx = pts[i].x - pts[j].x;
            const double dy = pts[i].y - pts[j].y;
            const double h2 = compute_aniso_h2(dx, dy, ct, st, rho, is_aniso);
            const double val = rbf_kernel_value(h2, r2, cfg.kernel);
            mat(static_cast<Eigen::Index>(i), static_cast<Eigen::Index>(j)) = val;
            mat(static_cast<Eigen::Index>(j), static_cast<Eigen::Index>(i)) = val;
        }
    }
    if (m_poly > 0) {  // GW-ADAPT: border [P; P^T 0], rhs 0
        const auto e = static_cast<Eigen::Index>(n);
        for (Eigen::Index i = 0; i < e; ++i) {
            const auto& p = pts[static_cast<size_t>(i)];
            const double basis[3] = {1.0, (p.x - px0) / pscale, (p.y - py0) / pscale};
            for (size_t k = 0; k < m_poly; ++k) {
                mat(i, e + static_cast<Eigen::Index>(k)) = basis[k];
                mat(e + static_cast<Eigen::Index>(k), i) = basis[k];
            }
        }
        for (size_t k = 0; k < m_poly; ++k) {
            for (size_t l = 0; l < m_poly; ++l)
                mat(e + static_cast<Eigen::Index>(k), e + static_cast<Eigen::Index>(l)) = 0.0;
            rhs(e + static_cast<Eigen::Index>(k)) = 0.0;
        }
    }

    if (job != nullptr && job->is_cancelled()) {
        return make_error(ErrorCode::Cancelled, "RBF fit cancelled");
    }

    std::vector<double> weights;
    double fit_residual = 0.0;
    bool solved = false;
    try {
        solved = solve_rbf_system(mat, rhs, weights, fit_residual);
    } catch (const std::bad_alloc&) {
        return make_error(ErrorCode::OutOfMemory, "RBF fit: out of memory while solving",
                          "samples=" + std::to_string(n) + " need about " +
                              format_gib(rbf_dense_memory_bytes(n)));
    }
    if (!solved) {
        return make_error(ErrorCode::SingularMatrix,
                               "RBF fit: kernel matrix is singular or not invertible",
                               std::string(rbf_kernel_name(cfg.kernel)));
    }

    RbfModel model;
    model.kernel = cfg.kernel;
    model.r_squared = r2;
    model.anisotropy = cfg.anisotropy;
    model.centers.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        model.centers.push_back(Point2D{pts[i].x, pts[i].y});
    }
    if (m_poly > 0) {  // GW-ADAPT: the last m_poly unknowns are the polynomial coefficients
        model.polynomial = cfg.polynomial;
        model.poly_x0 = px0;
        model.poly_y0 = py0;
        model.poly_scale = pscale;
        model.poly_c = weights[n];
        if (m_poly == 3u) {
            model.poly_a = weights[n + 1];
            model.poly_b = weights[n + 2];
        }
        weights.resize(n);
    }
    model.weights = std::move(weights);
    model.max_fit_residual = fit_residual;

    double max_z = 0.0;
    for (size_t i = 0; i < n; ++i) max_z = std::max(max_z, std::fabs(pts[i].z));
    if (!std::isfinite(model.max_fit_residual) ||
        model.max_fit_residual > 1e-6 * std::max(1.0, max_z)) {
        return make_error(ErrorCode::ConvergenceFailed,
                               "RBF fit: residual exceeds tolerance",
                               "max_fit_residual=" + std::to_string(model.max_fit_residual));
    }
    return model;
}

// -----------------------------------------------------------------------------
//  Evaluation
// -----------------------------------------------------------------------------
Result<std::vector<double>> evaluate_rbf(const RbfModel& model,
                                         std::span<const Point2D> queries,
                                         JobContext* job) {
    const size_t n = model.centers.size();
    if (n == 0 || model.weights.size() != n) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF evaluate: model is not fitted");
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const size_t total = queries.size();
    for (size_t i = 0; i < total; ++i) {
        if (job != nullptr && (i & 0xFFu) == 0u) {
            if (job->is_cancelled()) {
                return make_error(ErrorCode::Cancelled, "RBF evaluate cancelled");
            }
            if (total > 0) {
                job->report_progress(static_cast<double>(i) / static_cast<double>(total), "rbf");
            }
        }
        const Point2D& q = queries[i];
        if (!std::isfinite(q.x) || !std::isfinite(q.y)) {
            out.push_back(std::numeric_limits<double>::quiet_NaN());
            continue;
        }
        out.push_back(model.evaluate(q.x, q.y));
    }
    if (job != nullptr && !job->is_cancelled()) job->report_progress(1.0, "rbf");
    return out;
}

Result<Grid2D> evaluate_rbf_grid(const RbfModel& model, const GridGeometry& geom,
                                 JobContext* job) {
    if (!geom.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF grid: invalid grid geometry");
    }
    const auto count = geom.checked_node_count();
    if (!count) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF grid: node count overflows");
    }
    if (model.centers.empty() || model.weights.size() != model.centers.size()) {
        return make_error(ErrorCode::InvalidArgument,
                               "RBF grid: model is not fitted");
    }

    Grid2D grid;
    grid.geom = geom;
    grid.z.assign(static_cast<size_t>(*count), gs::core::kNoDataValue);

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        rows, cols, job, "rbf",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const size_t base = static_cast<size_t>(r) * static_cast<size_t>(cols);
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    grid.z[base + static_cast<size_t>(c)] = model.evaluate(x, y);
                }
            }
        });
    if (!run_res) return run_res.error();

    grid.nodata_count = 0;
    grid.recompute_extents();
    return grid;
}

Result<Grid2D> grid_rbf(std::span<const PipelinePoint> samples,
                        const GridGeometry& geom, const RbfConfig& cfg,
                        JobContext* job) {
    auto fit = fit_rbf(samples, cfg, job);
    if (!fit) return fit.error();
    return evaluate_rbf_grid(*fit, geom, job);
}

} // namespace gs::gridding
