// =============================================================================
//  grid_kriging.cpp — Task T-038: Kriging (Point & 3x3 Gauss block; Ordinary /
//  Universal Linear & Quadratic / External Drift; Fast & StdDev solvers).
// =============================================================================

#include "grid_kriging.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace gs::gridding {

namespace {

using gs::core::ErrorCode;

constexpr double kSqrt3Over5 = 0.77459666924148337703585307995648;  // sqrt(3/5)
constexpr double kDegToRad = 3.141592653589793238462643383279502884 / 180.0;

// -----------------------------------------------------------------------------
//  Dense LU factorisation with partial pivoting (row-major, size x size)
// -----------------------------------------------------------------------------
struct DenseLu {
    std::size_t n{0};
    std::vector<double> a;
    std::vector<std::size_t> perm;
    bool ok{false};
    bool cancelled{false};   // factorisation aborted by JobContext cancellation
    bool out_of_memory{false};
    // Equilibration: the covariance block of the factorised matrix was divided
    // by `scale` (an exact power of two), i.e. the factorisation is that of
    //     [ C / scale   F ]
    //     [ F^T         0 ]
    // whose solution for the RHS [ c0 / scale ; f0 ] is [ w ; mu / scale ].
    double scale{1.0};

    void clear() noexcept {
        n = 0;
        a.clear();
        perm.clear();
        ok = false;
        cancelled = false;
        out_of_memory = false;
        scale = 1.0;
    }
};

// Power of two s = 2^floor(log2(v)) so that v / s lies in [1, 2); 1 for a
// non-positive or non-finite v. Scaling by s is exact in binary floating
// point, so equilibration adds no rounding error of its own and magnitudes
// already in [1, 2) are left bit-identical.
double pow2_scale(double v) noexcept {
    if (!(v > 0.0) || !std::isfinite(v)) return 1.0;
    int e = 0;
    (void)std::frexp(v, &e);                       // v = f * 2^e, f in [0.5, 1)
    double s = std::ldexp(1.0, e - 1);
    // Keep 1 / s finite for subnormal magnitudes.
    if (!(s >= std::numeric_limits<double>::min())) s = std::numeric_limits<double>::min();
    return s;
}

// The pivot tolerance is relative to the largest entry of the matrix, so the
// caller must pass an equilibrated matrix (covariance block and drift block of
// comparable magnitude, see build_lu_for_subset); otherwise the singularity
// test would depend on the units of Z.
// Cancellation is polled every 16 pivot columns (each column is O(n^2) work).
DenseLu factor_dense(std::vector<double> a, std::size_t n, const JobContext* job = nullptr) {
    DenseLu lu;
    lu.n = n;
    lu.a = std::move(a);
    lu.perm.resize(n);
    for (std::size_t i = 0; i < n; ++i) lu.perm[i] = i;
    if (n == 0) {
        lu.ok = false;
        return lu;
    }

    double max_abs = 0.0;
    for (double v : lu.a) {
        if (!std::isfinite(v)) {
            lu.ok = false;
            return lu;
        }
        const double av = std::fabs(v);
        if (av > max_abs) max_abs = av;
    }
    if (!(max_abs > 0.0)) {
        lu.ok = false;
        return lu;
    }
    const double pivot_tol = max_abs * 1e-14;

    for (std::size_t k = 0; k < n; ++k) {
        if (job != nullptr && (k & 15u) == 0u && job->is_cancelled()) {
            lu.ok = false;
            lu.cancelled = true;
            return lu;
        }
        std::size_t p = k;
        double pmax = std::fabs(lu.a[k * n + k]);
        for (std::size_t i = k + 1; i < n; ++i) {
            const double v = std::fabs(lu.a[i * n + k]);
            if (v > pmax) {
                pmax = v;
                p = i;
            }
        }
        if (!(pmax > pivot_tol)) {
            lu.ok = false;
            return lu;
        }
        if (p != k) {
            for (std::size_t j = 0; j < n; ++j) {
                std::swap(lu.a[k * n + j], lu.a[p * n + j]);
            }
            std::swap(lu.perm[k], lu.perm[p]);
        }
        const double pivot = lu.a[k * n + k];
        for (std::size_t i = k + 1; i < n; ++i) {
            const double f = lu.a[i * n + k] / pivot;
            lu.a[i * n + k] = f;
            if (f == 0.0) continue;
            for (std::size_t j = k + 1; j < n; ++j) {
                lu.a[i * n + j] -= f * lu.a[k * n + j];
            }
        }
    }
    lu.ok = true;
    return lu;
}

// Solves A x = b from a successful factorisation. Returns false on non-finite.
bool solve_dense(const DenseLu& lu, std::span<const double> b,
                 std::vector<double>& x) {
    const std::size_t n = lu.n;
    if (!lu.ok || b.size() != n) return false;
    x.resize(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = b[lu.perm[i]];

    // Forward substitution (unit lower triangular L with stored multipliers).
    for (std::size_t i = 0; i < n; ++i) {
        double s = x[i];
        for (std::size_t j = 0; j < i; ++j) s -= lu.a[i * n + j] * x[j];
        x[i] = s;
        if (!std::isfinite(s)) return false;
    }
    // Back substitution (upper triangular U).
    for (std::size_t ii = n; ii-- > 0;) {
        double s = x[ii];
        for (std::size_t j = ii + 1; j < n; ++j) s -= lu.a[ii * n + j] * x[j];
        const double d = lu.a[ii * n + ii];
        s /= d;
        x[ii] = s;
        if (!std::isfinite(s)) return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
//  Quadrature helpers
// -----------------------------------------------------------------------------
struct BlockQuad {
    std::array<double, 9> px{};   // x offsets from node centre
    std::array<double, 9> py{};   // y offsets from node centre
    std::array<double, 9> w{};    // normalised product weights (sum == 1)
    // GW-ADAPT: weights of the block-averaged drift row: always the normalised
    // Gauss-Legendre product weights (exact cell average of a quadratic drift:
    // x^2 -> x0^2 + bx^2 / 12), also with the Surfer covariance table, so that the
    // unbiasedness constraint stays sum(lambda) = 1 as in Surfer. (Bug fix of the
    // Surfer rule ported from Gridding Studio 85a89ca: the Surfer table normalised
    // to sum 1 is not an exact cell average; findings V-F8.)
    std::array<double, 9> wd{};
};

// GW-ADAPT: rule selects the weight table (KrigingBlockRule); GaussLegendre is unchanged.
BlockQuad make_block_quad(double bx, double by,
                          KrigingBlockRule rule = KrigingBlockRule::GaussLegendre) noexcept {
    const Gauss3Rule r = gauss3_rule();
    // Raw 1D weights sum to 2; normalise to 1D average weights.
    std::array<double, 3> w1{};
    for (std::size_t q = 0; q < 3; ++q) w1[q] = r.weights[q] / 2.0;

    BlockQuad bq;
    std::size_t idx = 0;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            bq.px[idx] = r.nodes[static_cast<std::size_t>(i)] * bx * 0.5;
            bq.py[idx] = r.nodes[static_cast<std::size_t>(j)] * by * 0.5;
            bq.w[idx] = w1[static_cast<std::size_t>(i)] * w1[static_cast<std::size_t>(j)];
            bq.wd[idx] = bq.w[idx];  // GW-ADAPT: drift-row weights (see BlockQuad::wd)
            // GW-ADAPT: Surfer's corner weight is 25/384, not (5/18)^2 = 25/324 (found by
            // fitting Surfer 30.01.218 block grids, docs/validation/findings.md V-F8). The
            // RHS / self-covariance formulas below (C(0) - sum w gamma) are kept: with this
            // table they reproduce Surfer's estimates and standard deviations.
            if (rule == KrigingBlockRule::Surfer && i != 1 && j != 1) bq.w[idx] = 25.0 / 384.0;
            ++idx;
        }
    }
    return bq;
}

}  // namespace

// -----------------------------------------------------------------------------
//  Gauss3Rule (Doc 03 §3.2: nodes +-sqrt(3/5), 0; weights 5/9, 8/9, 5/9)
// -----------------------------------------------------------------------------
Gauss3Rule gauss3_rule() noexcept {
    Gauss3Rule r;
    r.nodes = {-kSqrt3Over5, 0.0, kSqrt3Over5};
    r.weights = {5.0 / 9.0, 8.0 / 9.0, 5.0 / 9.0};
    return r;
}

// -----------------------------------------------------------------------------
//  Covariance
// -----------------------------------------------------------------------------
double kriging_covariance(const VariogramModel& model, double dx, double dy) noexcept {
    const double c0 = model.total_sill();
    return c0 - model.evaluate(dx, dy);
}

// -----------------------------------------------------------------------------
//  External drift bilinear sampler
// -----------------------------------------------------------------------------
bool sample_external_drift(const Grid2D& grid, double x, double y,
                           double& out) noexcept {
    const GridGeometry& g = grid.geom;
    if (!g.is_valid() || !grid.has_consistent_size()) return false;
    if (!std::isfinite(x) || !std::isfinite(y)) return false;

    const double cols = static_cast<double>(g.cols);
    const double rows = static_cast<double>(g.rows);
    constexpr double kTol = 1e-9;
    // Reject queries outside the grid extent (tolerance: 1e-9 of the extent).
    const double xtol = std::max(kTol * std::fabs(g.xmax - g.xmin),
                                 1e-12 * std::max(1.0, std::fabs(g.xmin)));
    const double ytol = std::max(kTol * std::fabs(g.ymax - g.ymin),
                                 1e-12 * std::max(1.0, std::fabs(g.ymin)));
    if (x < g.xmin - xtol || x > g.xmax + xtol) return false;
    if (y < g.ymin - ytol || y > g.ymax + ytol) return false;

    const double fx = (g.cols > 1) ? std::clamp((x - g.xmin) / g.dx(), 0.0, cols - 1.0) : 0.0;
    const double fy = (g.rows > 1) ? std::clamp((y - g.ymin) / g.dy(), 0.0, rows - 1.0) : 0.0;

    const std::size_t c0 = static_cast<std::size_t>(std::floor(fx));
    const std::size_t r0 = static_cast<std::size_t>(std::floor(fy));
    const std::size_t c1 = std::min<std::size_t>(c0 + 1, g.cols - 1);
    const std::size_t r1 = std::min<std::size_t>(r0 + 1, g.rows - 1);
    const double tx = fx - static_cast<double>(c0);
    const double ty = fy - static_cast<double>(r0);

    const double v00 = grid.at(r0, c0);
    const double v01 = grid.at(r0, c1);
    const double v10 = grid.at(r1, c0);
    const double v11 = grid.at(r1, c1);
    if (!std::isfinite(v00) || !std::isfinite(v01) || !std::isfinite(v10) ||
        !std::isfinite(v11)) {
        return false;
    }
    if (gs::core::is_nodata(v00) || gs::core::is_nodata(v01) ||
        gs::core::is_nodata(v10) || gs::core::is_nodata(v11)) {
        return false;
    }

    const double a = v00 * (1.0 - tx) + v01 * tx;
    const double b = v10 * (1.0 - tx) + v11 * tx;
    const double v = a * (1.0 - ty) + b * ty;
    if (!std::isfinite(v)) return false;
    out = v;
    return true;
}

// -----------------------------------------------------------------------------
//  Configuration validation
// -----------------------------------------------------------------------------
Result<void> validate_kriging_config(const KrigingConfig& cfg) {
    auto err = [](std::string msg, std::string detail = {}) -> Result<void> {
        return Result<void>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                 std::move(msg), std::move(detail)));
    };

    if (auto vr = cfg.model.validate(); !vr) return vr;
    if (!std::isfinite(cfg.duplicate_tolerance) || cfg.duplicate_tolerance < 0.0) {
        return err("duplicate_tolerance must be finite and >= 0");
    }
    if (!std::isfinite(cfg.block_dx) || !std::isfinite(cfg.block_dy) ||
        cfg.block_dx < 0.0 || cfg.block_dy < 0.0) {
        return err("block_dx and block_dy must be finite and >= 0");
    }
    if (cfg.kind == KrigingKind::Block) {
        if (!(cfg.block_dx > 0.0) || !(cfg.block_dy > 0.0)) {
            return err("block kriging requires block_dx > 0 and block_dy > 0");
        }
    }
    if (cfg.drift == KrigingDrift::External) {
        if (!cfg.external_drift.has_value()) {
            return err("external drift requested but no external drift grid supplied");
        }
        const Grid2D& g = *cfg.external_drift;
        if (!g.geom.is_valid() || !g.has_consistent_size()) {
            return err("external drift grid geometry or storage is invalid");
        }
    }
    if (cfg.simple_mean.has_value() && !std::isfinite(*cfg.simple_mean)) {
        return err("simple_mean must be finite when provided");
    }
    if (cfg.drift == KrigingDrift::Simple && cfg.model.has_unbounded_component()) {
        return err("simple kriging requires a bounded variogram",
                   "Linear / Power / Logarithmic components have no sill, so C(h) = C(0) - "
                   "gamma(h) is not a valid covariance; use Ordinary or Universal kriging");
    }
    if (cfg.auto_local_neighbors == 0) {
        return err("auto_local_neighbors must be >= 1");
    }
    if (!std::isfinite(cfg.singular_jitter) || cfg.singular_jitter < 0.0) {
        return err("singular_jitter must be finite and >= 0");
    }
    if (!std::isfinite(cfg.search_radius) || cfg.search_radius < 0.0) {
        return err("search_radius must be finite and >= 0");
    }
    if (!std::isfinite(cfg.radius_minor) || cfg.radius_minor < 0.0) {
        return err("radius_minor must be finite and >= 0");
    }
    if (cfg.search_radius > 0.0 && cfg.radius_minor > 0.0 &&
        cfg.radius_minor > cfg.search_radius) {
        return err("radius_minor must be <= search_radius");
    }
    if (!std::isfinite(cfg.anisotropy.ratio) || cfg.anisotropy.ratio < 1.0) {
        return err("anisotropy ratio must be finite and >= 1");
    }
    if (!std::isfinite(cfg.anisotropy.angle_degrees)) {
        return err("anisotropy angle_degrees must be finite");
    }
    if (cfg.sectors < 1 || cfg.sectors > 32) {
        return err("sectors must be in [1, 32]");
    }
    // An explicit neighbour cap below the required minimum would blank every
    // node: a configuration error, not something to grid and warn about.
    if (auto nl = validate_neighbor_limits(cfg.min_neighbors, cfg.max_neighbors); !nl) return nl;
    if (!std::isfinite(cfg.breakline_tolerance) || cfg.breakline_tolerance < 0.0) {
        return err("breakline_tolerance must be finite and >= 0");
    }
    for (const ConstraintLine& line : cfg.constraints) {
        for (const Point2D& v : line.vertices) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
                return err("constraint line has a non-finite vertex");
            }
        }
    }
    return gs::core::ok_result();
}

// -----------------------------------------------------------------------------
//  KrigingSolver::Impl
// -----------------------------------------------------------------------------
struct KrigingSolver::Impl {
    // Fallback level used to factorise a local system.
    enum class Fallback : std::uint8_t { None = 0, Regularized = 1, ReducedDrift = 2 };

    struct LocalCache {
        std::vector<std::size_t> idx;
        DenseLu lu;
        bool valid{false};
        bool failed{false};          // idx is known to stay unsolvable after all fallbacks
        bool failed_oom{false};      // ... because the local matrix could not be allocated
        std::size_t p_used{0};       // drift columns in the cached factorisation
        Fallback level{Fallback::None};
        std::vector<double> b;
        std::vector<double> x;
        // Per-node diagnostics (flushed into KrigingGridStats by build_grid).
        std::size_t regularized{0};
        std::size_t reduced_drift{0};
        std::size_t singular{0};
        std::size_t too_few{0};      // nodes with fewer than the required neighbours
        std::size_t oom{0};          // nodes whose local system could not be allocated
    };

    KrigingConfig cfg{};
    std::vector<Point2D> pts;       // filtered, de-duplicated samples
    std::vector<double> z;          // sample values
    std::vector<ConstraintLine> faults;
    SpatialIndex2D index;
    bool use_local{false};
    bool auto_local{false};         // automatic local search replaced the global solve
    std::size_t n{0};
    std::size_t p{0};               // drift term count
    double resolved_simple_mean{0.0};

    // Drift normalisation (also used for the external drift channel).
    double x_mean{0.0}, y_mean{0.0}, xy_scale{1.0};
    double g_mean{0.0}, g_scale{1.0};
    bool has_external{false};
    std::vector<double> F;          // n * p drift basis rows at the samples
    std::vector<double> g_samples;  // raw external drift values at samples (n)

    // Measurement-error model Z(p_i) = S(p_i) + eps_i, Var(eps_i) = C_error:
    // the variogram (and therefore the sill) describes the noisy data Z, the
    // estimation target is the noise-free S.
    double c0{0.0};                 // C(0) of the data = sill (already contains C_error);
                                    // this is also the matrix diagonal C_ii
    double nugget_error{0.0};       // C_error: removed from the zero-lag covariance
                                    // between a datum and the target, and from
                                    // the target's own variance

    // Block quadrature (only meaningful in Block mode).
    BlockQuad quad{};

    // Global immutable factorisation (only populated when !use_local).
    DenseLu global_lu;
    std::vector<std::size_t> all_idx;

    // ---- drift evaluation -------------------------------------------------
    bool drift_row(double x, double y, double* out_row) const noexcept {
        switch (cfg.drift) {
            case KrigingDrift::Simple:
                return true;
            case KrigingDrift::Ordinary:
                out_row[0] = 1.0;
                return true;
            case KrigingDrift::Linear: {
                const double u = (x - x_mean) / xy_scale;
                const double v = (y - y_mean) / xy_scale;
                out_row[0] = 1.0;
                out_row[1] = u;
                out_row[2] = v;
                return true;
            }
            case KrigingDrift::Quadratic: {
                const double u = (x - x_mean) / xy_scale;
                const double v = (y - y_mean) / xy_scale;
                out_row[0] = 1.0;
                out_row[1] = u;
                out_row[2] = v;
                out_row[3] = u * u;
                out_row[4] = u * v;
                out_row[5] = v * v;
                return true;
            }
            case KrigingDrift::External: {
                double g = 0.0;
                if (!has_external || !cfg.external_drift.has_value()) return false;
                if (!sample_external_drift(*cfg.external_drift, x, y, g)) return false;
                out_row[0] = 1.0;
                out_row[1] = (g - g_mean) / g_scale;
                return true;
            }
        }
        return false;
    }

    // ---- covariance accessors --------------------------------------------
    // Data-to-data covariance Cov(Z_a, Z_b). The diagonal is C(0) = sill: the
    // error nugget is part of gamma (and of the sill) and must NOT be added a
    // second time.
    double cov_between(std::size_t a, std::size_t b) const noexcept {
        if (a == b) return c0;
        return c0 - cfg.model.evaluate(pts[a].x - pts[b].x, pts[a].y - pts[b].y);
    }

    // Covariance between a datum and the noise-free target at displacement
    // (dx, dy): C(0) - gamma(dp) for dp != 0 and C(0) - C_error at dp == 0
    // (the measurement error of a datum is uncorrelated with the signal). The
    // same function gives the target-to-target covariance.
    double target_cov(double dx, double dy) const noexcept {
        const double c = c0 - cfg.model.evaluate(dx, dy);
        return (dx == 0.0 && dy == 0.0) ? c - nugget_error : c;
    }

    // c0_i for a query point (Point) or block centre (Block).
    double rhs_cov(std::size_t i, double qx, double qy) const noexcept {
        if (cfg.kind == KrigingKind::Point) {
            return target_cov(pts[i].x - qx, pts[i].y - qy);
        }
        // Block: average of target_cov over the 9 quadrature nodes, written as
        // C(0) - sum_q w_q gamma - C_error * (weight of coincident nodes).
        double g_sum = 0.0;
        double w_zero = 0.0;
        for (std::size_t q = 0; q < 9; ++q) {
            const double dx = pts[i].x - (qx + quad.px[q]);
            const double dy = pts[i].y - (qy + quad.py[q]);
            g_sum += quad.w[q] * cfg.model.evaluate(dx, dy);
            if (dx == 0.0 && dy == 0.0) w_zero += quad.w[q];
        }
        return c0 - g_sum - nugget_error * w_zero;
    }

    // Variance of the noise-free target: C(0) - C_error for a point, the
    // quadrature average sum_{a,b} w_a w_b target_cov(q_a - q_b) for a block.
    double self_cov(double qx, double qy) const noexcept {
        (void)qx;
        (void)qy;
        if (cfg.kind == KrigingKind::Point) return c0 - nugget_error;
        double g_sum = 0.0;
        double w_zero = 0.0;
        for (std::size_t a = 0; a < 9; ++a) {
            for (std::size_t b = 0; b < 9; ++b) {
                const double dx = quad.px[a] - quad.px[b];
                const double dy = quad.py[a] - quad.py[b];
                g_sum += quad.w[a] * quad.w[b] * cfg.model.evaluate(dx, dy);
                if (dx == 0.0 && dy == 0.0) w_zero += quad.w[a] * quad.w[b];
            }
        }
        return c0 - g_sum - nugget_error * w_zero;
    }

    // ---- neighbour selection (KD-tree + ellipse + sectors + faults) -------
    std::vector<std::size_t> select_neighbors(double qx, double qy) const {
        if (!use_local) return all_idx;

        const double rot_rad = cfg.anisotropy.angle_degrees * kDegToRad;
        const double rho = cfg.anisotropy.ratio;
        const std::size_t k_cap = (cfg.max_neighbors > 0 && cfg.max_neighbors < n)
                                      ? cfg.max_neighbors
                                      : n;
        const Point2D qpt{qx, qy};

        if (cfg.search_radius > 0.0) {
            const double semi_major = cfg.search_radius;
            const double semi_minor =
                cfg.radius_minor > 0.0 ? cfg.radius_minor : (semi_major / rho);

            EllipseSectorQuery eq;
            eq.center = qpt;
            eq.semi_major = semi_major;
            eq.semi_minor = semi_minor;
            eq.rotation_rad = rot_rad;
            eq.sectors = cfg.sectors;
            eq.max_neighbors = k_cap;
            eq.max_per_sector = cfg.max_per_sector;
            eq.max_normalized_distance = 1.0;
            eq.include_center = true;

            auto hits = index.query_filtered(eq, [&](const NeighborHit& h) {
                if (faults.empty() || h.normalized_distance == 0.0) return true;
                return !crossed_by_fault(qpt, pts[h.index], faults);
            });
            std::vector<std::size_t> out;
            if (!hits) return out;
            out.reserve(hits->size());
            for (const NeighborHit& h : *hits) out.push_back(h.index);
            std::sort(out.begin(), out.end());
            return out;
        }

        // Unlimited radius: fast KD-tree branch-and-bound k-NN when no faults
        // and no sector cap apply.
        if (faults.empty() && (cfg.sectors <= 1 || cfg.max_per_sector == 0) &&
            cfg.max_neighbors > 0 && cfg.max_neighbors < n) {
            auto knn = index.query_knn_aniso(qpt, k_cap, rot_rad, rho, 0.0);
            std::vector<std::size_t> out;
            out.reserve(knn.size());
            for (const auto& entry : knn) out.push_back(entry.second);
            std::sort(out.begin(), out.end());
            return out;
        }

        // Faults and/or sector caps with a neighbour cap: fetch a growing KD-tree
        // k-NN candidate list instead of scanning all n samples. Candidates are
        // re-ranked with exactly the metric and tie-break of the exhaustive scan
        // below (d2 = lx^2 + (rho ly)^2, then index), and only candidates that
        // are certainly closer than every sample outside the list are used, so
        // the selection is identical to the exhaustive scan.
        if (k_cap < n) {
            const double ct_k = std::cos(rot_rad);
            const double st_k = std::sin(rot_rad);
            const bool use_sectors = cfg.sectors > 1 && cfg.max_per_sector > 0;
            struct KCand {
                double d2;
                std::size_t idx;
                double lx;
                double ly;
            };
            std::vector<KCand> kc;
            std::vector<std::size_t> out;
            std::vector<std::size_t> per_sec(static_cast<std::size_t>(cfg.sectors), 0);
            std::size_t want = std::min(n, std::max<std::size_t>(4 * k_cap, 32));
            for (;;) {
                const auto knn = index.query_knn_aniso(qpt, want, rot_rad, rho, 0.0);
                const bool complete = knn.size() < want || want >= n;
                // Samples outside the list are at (hypot) distance >= the list's
                // largest one; the relative margin absorbs hypot-vs-d2 rounding.
                double d2_safe = std::numeric_limits<double>::infinity();
                if (!complete && !knn.empty()) {
                    const double dm = knn.back().first;
                    d2_safe = dm * dm * (1.0 - 1e-9);
                }
                kc.clear();
                for (const auto& entry : knn) {
                    const std::size_t i = entry.second;
                    const double dx = pts[i].x - qx;
                    const double dy = pts[i].y - qy;
                    const double lx = ct_k * dx + st_k * dy;
                    const double ly = -st_k * dx + ct_k * dy;
                    const double v = rho * ly;
                    const double d2 = lx * lx + v * v;
                    if (!complete && !(d2 < d2_safe)) continue;
                    if (d2 > 0.0 && !faults.empty() && crossed_by_fault(qpt, pts[i], faults)) {
                        continue;
                    }
                    kc.push_back(KCand{d2, i, lx, ly});
                }
                std::sort(kc.begin(), kc.end(), [](const KCand& a, const KCand& b) {
                    if (a.d2 != b.d2) return a.d2 < b.d2;
                    return a.idx < b.idx;
                });
                out.clear();
                std::fill(per_sec.begin(), per_sec.end(), std::size_t{0});
                for (const KCand& c : kc) {
                    if (use_sectors) {
                        const int s = ellipse_sector_of(c.lx, c.ly, 1.0, 1.0 / rho, cfg.sectors);
                        if (per_sec[static_cast<std::size_t>(s)] >= cfg.max_per_sector) continue;
                        ++per_sec[static_cast<std::size_t>(s)];
                    }
                    out.push_back(c.idx);
                    if (out.size() >= k_cap) break;
                }
                if (out.size() >= k_cap || complete) break;
                want = std::min(n, want * 2);
            }
            std::sort(out.begin(), out.end());
            return out;
        }

        // Unlimited radius with faults and/or angular sector caps.
        const double ct = std::cos(rot_rad);
        const double st = std::sin(rot_rad);
        struct Cand {
            double d2;
            std::size_t idx;
            double lx;
            double ly;
        };
        std::vector<Cand> cands;
        cands.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            const double dx = pts[i].x - qx;
            const double dy = pts[i].y - qy;
            const double lx = ct * dx + st * dy;
            const double ly = -st * dx + ct * dy;
            const double v = rho * ly;
            const double d2 = lx * lx + v * v;
            if (d2 > 0.0 && !faults.empty() && crossed_by_fault(qpt, pts[i], faults)) {
                continue;
            }
            cands.push_back(Cand{d2, i, lx, ly});
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
            if (a.d2 != b.d2) return a.d2 < b.d2;
            return a.idx < b.idx;
        });
        std::vector<std::size_t> out;
        out.reserve(std::min(cands.size(), k_cap));
        if (cfg.sectors > 1 && cfg.max_per_sector > 0) {
            std::vector<std::size_t> per_sec(static_cast<std::size_t>(cfg.sectors), 0);
            for (const Cand& c : cands) {
                const int s = ellipse_sector_of(c.lx, c.ly, 1.0, 1.0 / rho, cfg.sectors);
                if (per_sec[static_cast<std::size_t>(s)] >= cfg.max_per_sector) continue;
                ++per_sec[static_cast<std::size_t>(s)];
                out.push_back(c.idx);
                if (out.size() >= k_cap) break;
            }
        } else {
            const std::size_t take = std::min(cands.size(), k_cap);
            for (std::size_t i = 0; i < take; ++i) out.push_back(cands[i].idx);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // ---- factorisation ----------------------------------------------------
    // Assembles and factorises the augmented system of the subset `idx` using
    // the first `p_use` drift columns (p_use <= p; the drift bases are nested,
    // so a prefix is a lower-order drift). `jitter_rel` > 0 adds
    // jitter_rel * max|C_ij| to the covariance diagonal.
    //
    // The covariance block has the magnitude of the sill (units of Z^2) while
    // the drift block is O(1) by construction, so the matrix is equilibrated
    // before factorising: the covariance block is divided by a power of two
    // `scale` ~ max|C_ij| (see DenseLu::scale). Singularity detection and the
    // regularisation are therefore invariant to the units of Z.
    DenseLu build_lu_for_subset(const std::vector<std::size_t>& idx, std::size_t p_use,
                                double jitter_rel = 0.0,
                                const JobContext* job = nullptr) const {
        const std::size_t m = idx.size();
        if (m < p_use || m == 0) return DenseLu{};
        const std::size_t N = m + p_use;
        std::vector<double> A;
        try {
            if (N > static_cast<std::size_t>(
                        std::sqrt(static_cast<double>(std::numeric_limits<std::size_t>::max() /
                                                      sizeof(double))))) {
                throw std::bad_alloc();
            }
            A.assign(N * N, 0.0);
        } catch (const std::bad_alloc&) {
            DenseLu fail;
            fail.out_of_memory = true;
            return fail;
        }

        double max_cov = 0.0;
        for (std::size_t a = 0; a < m; ++a) {
            const std::size_t ia = idx[a];
            for (std::size_t b = 0; b < m; ++b) {
                const double c = cov_between(ia, idx[b]);
                A[a * N + b] = c;
                max_cov = std::max(max_cov, std::fabs(c));
            }
            for (std::size_t t = 0; t < p_use; ++t) {
                const double f = F[ia * p + t];
                A[a * N + (m + t)] = f;
                A[(m + t) * N + a] = f;
            }
        }
        if (jitter_rel > 0.0) {
            const double eps = jitter_rel * (max_cov > 0.0 ? max_cov : 1.0);
            for (std::size_t a = 0; a < m; ++a) A[a * N + a] += eps;
        }
        const double scale = pow2_scale(max_cov);
        if (scale != 1.0) {
            const double inv = 1.0 / scale;
            for (std::size_t a = 0; a < m; ++a) {
                for (std::size_t b = 0; b < m; ++b) A[a * N + b] *= inv;
            }
        }
        try {
            DenseLu lu = factor_dense(std::move(A), N, job);
            lu.scale = scale;
            return lu;
        } catch (const std::bad_alloc&) {
            DenseLu fail;
            fail.out_of_memory = true;
            return fail;
        }
    }

    // Lower-order drift used by the fallback (0 == no lower order exists).
    std::size_t reduced_drift_terms(std::size_t p_cur) const noexcept {
        if (cfg.drift == KrigingDrift::Simple) return 0;
        if (p_cur == 6) return 3;   // Quadratic -> Linear
        if (p_cur > 1) return 1;    // Linear / External -> Ordinary
        return 0;
    }

    // Returns the factorisation for `idx` (nullptr if singular after every
    // fallback, or if the local matrix cannot be allocated: cache.failed_oom)
    // and the number of drift columns it uses in `p_used`.
    const DenseLu* get_lu(const std::vector<std::size_t>& idx, LocalCache& cache,
                          std::size_t& p_used) const {
        if (!use_local) {
            p_used = p;
            return global_lu.ok ? &global_lu : nullptr;
        }
        auto count_level = [&cache](Fallback lvl) {
            if (lvl == Fallback::Regularized) ++cache.regularized;
            else if (lvl == Fallback::ReducedDrift) ++cache.reduced_drift;
        };
        if (cache.idx == idx && (cache.valid || cache.failed)) {
            if (cache.failed) return nullptr;
            p_used = cache.p_used;
            count_level(cache.level);
            return &cache.lu;
        }

        cache.valid = false;
        cache.failed = false;
        cache.failed_oom = false;
        cache.lu.clear();
        cache.idx = idx;

        auto accept = [&](DenseLu&& lu, std::size_t pu, Fallback lvl) -> const DenseLu* {
            cache.lu = std::move(lu);
            cache.valid = true;
            cache.p_used = pu;
            cache.level = lvl;
            p_used = pu;
            count_level(lvl);
            return &cache.lu;
        };

        // Allocation failure is not a singularity: retrying the same size with
        // jitter or a lower drift cannot help, and it must not be reported as
        // a singular system.
        auto give_up_oom = [&cache]() -> const DenseLu* {
            cache.failed = true;
            cache.failed_oom = true;
            return nullptr;
        };

        DenseLu lu = build_lu_for_subset(idx, p);
        if (lu.ok) return accept(std::move(lu), p, Fallback::None);
        if (lu.out_of_memory) return give_up_oom();

        const double jit = cfg.singular_jitter;
        if (jit > 0.0) {
            lu = build_lu_for_subset(idx, p, jit);
            if (lu.ok) return accept(std::move(lu), p, Fallback::Regularized);
            if (lu.out_of_memory) return give_up_oom();
        }
        for (std::size_t pr = reduced_drift_terms(p); pr > 0; pr = reduced_drift_terms(pr)) {
            lu = build_lu_for_subset(idx, pr);
            if (lu.ok) return accept(std::move(lu), pr, Fallback::ReducedDrift);
            if (lu.out_of_memory) return give_up_oom();
            if (jit > 0.0) {
                lu = build_lu_for_subset(idx, pr, jit);
                if (lu.ok) return accept(std::move(lu), pr, Fallback::ReducedDrift);
                if (lu.out_of_memory) return give_up_oom();
            }
        }
        cache.failed = true;
        return nullptr;
    }

    // ---- single solve -----------------------------------------------------
    Result<KrigingEstimate> solve_at(double qx, double qy, bool want_variance,
                                     LocalCache& cache) const {
        KrigingEstimate est;
        if (!std::isfinite(qx) || !std::isfinite(qy)) {
            est.valid = false;
            est.value = gs::core::kNoDataValue;
            return est;
        }

        // Drift vector at the query, averaged over the block in Block mode.
        std::vector<double> f0(p, 0.0);
        if (p > 0) {
            if (cfg.kind == KrigingKind::Point) {
                if (!drift_row(qx, qy, f0.data())) {
                    est.valid = false;
                    est.value = gs::core::kNoDataValue;
                    return est;
                }
            } else {
                std::vector<double> tmp(p, 0.0);
                for (std::size_t q = 0; q < 9; ++q) {
                    if (!drift_row(qx + quad.px[q], qy + quad.py[q], tmp.data())) {
                        est.valid = false;
                        est.value = gs::core::kNoDataValue;
                        return est;
                    }
                    for (std::size_t t = 0; t < p; ++t) f0[t] += quad.wd[q] * tmp[t];  // GW-ADAPT: wd
                }
            }
        }

        const std::vector<std::size_t> idx = select_neighbors(qx, qy);
        const std::size_t m = idx.size();
        const std::size_t min_req = std::max<std::size_t>(p, std::max<std::size_t>(1, cfg.min_neighbors));
        if (m < min_req) {
            ++cache.too_few;
            est.valid = false;
            est.value = gs::core::kNoDataValue;
            return est;
        }

        std::size_t p_used = p;
        const DenseLu* lu = get_lu(idx, cache, p_used);
        if (lu == nullptr) {
            if (use_local) {
                // Local neighbourhood stays singular after the regularisation
                // and reduced-drift retries (or its matrix could not be
                // allocated): NoData for this node only.
                if (cache.failed_oom) ++cache.oom;
                else ++cache.singular;
                est.valid = false;
                est.value = gs::core::kNoDataValue;
                return est;
            }
            return Result<KrigingEstimate>(gs::core::make_error(
                ErrorCode::SingularMatrix, "kriging system is singular",
                "augmented covariance matrix is rank deficient"));
        }

        // Equilibrated system (see DenseLu::scale): RHS [ c0 / s ; f0 ],
        // solution [ w ; mu / s ]. s is a power of two, so the scaling is exact.
        const double scale = lu->scale;
        const double inv_scale = 1.0 / scale;
        const std::size_t N = m + p_used;
        cache.b.assign(N, 0.0);
        for (std::size_t a = 0; a < m; ++a) cache.b[a] = rhs_cov(idx[a], qx, qy) * inv_scale;
        for (std::size_t t = 0; t < p_used; ++t) cache.b[m + t] = f0[t];

        if (!solve_dense(*lu, cache.b, cache.x)) {
            if (use_local) {
                ++cache.singular;
                est.valid = false;
                est.value = gs::core::kNoDataValue;
                return est;
            }
            return Result<KrigingEstimate>(gs::core::make_error(
                ErrorCode::SingularMatrix, "kriging system is singular",
                "non-finite value produced while solving"));
        }

        double value = 0.0;
        if (cfg.drift == KrigingDrift::Simple) {
            value = resolved_simple_mean;
            for (std::size_t a = 0; a < m; ++a) {
                value += cache.x[a] * (z[idx[a]] - resolved_simple_mean);
            }
        } else {
            for (std::size_t a = 0; a < m; ++a) value += cache.x[a] * z[idx[a]];
        }
        if (!std::isfinite(value)) {
            est.valid = false;
            est.value = gs::core::kNoDataValue;
            return est;
        }
        est.value = value;
        est.valid = true;
        est.weights.assign(cache.x.begin(), cache.x.begin() + static_cast<std::ptrdiff_t>(m));
        est.lagrange.assign(cache.x.begin() + static_cast<std::ptrdiff_t>(m), cache.x.end());
        for (double& mu : est.lagrange) mu *= scale;

        if (want_variance) {
            // w^T c0 + mu^T f0 = scale * (b_scaled^T x_scaled).
            double bt_x = 0.0;
            for (std::size_t a = 0; a < N; ++a) bt_x += cache.b[a] * cache.x[a];
            double var = self_cov(qx, qy) - scale * bt_x;
            if (!std::isfinite(var)) var = 0.0;
            if (var < 0.0) var = 0.0;
            est.variance = var;
            est.stddev = std::sqrt(var);
        } else {
            est.variance = 0.0;
            est.stddev = 0.0;
        }
        return est;
    }

    Result<Grid2D> build_grid(const GridGeometry& geom, bool as_stddev,
                              JobContext* job, KrigingGridStats* stats = nullptr) const {
        if (!geom.is_valid()) {
            return Result<Grid2D>(gs::core::make_error(
                ErrorCode::InvalidArgument, "invalid grid geometry"));
        }
        const auto nodes = geom.checked_node_count();
        if (!nodes.has_value()) {
            return Result<Grid2D>(gs::core::make_error(
                ErrorCode::InvalidArgument, "grid node count overflows"));
        }

        Grid2D out;
        out.geom = geom;
        try {
            out.z.assign(static_cast<std::size_t>(*nodes), gs::core::kNoDataValue);
        } catch (const std::bad_alloc&) {
            return Result<Grid2D>(gs::core::make_error(
                ErrorCode::OutOfMemory, "cannot allocate kriging grid"));
        }

        const bool want_variance = as_stddev || cfg.solver_mode == KrigingSolverMode::StdDev;
        std::atomic<bool> failed{false};
        std::mutex err_mu;
        gs::core::Error first_err{};
        std::atomic<std::size_t> n_regularized{0};
        std::atomic<std::size_t> n_reduced{0};
        std::atomic<std::size_t> n_singular{0};
        std::atomic<std::size_t> n_too_few{0};
        std::atomic<std::size_t> n_oom{0};

        // Adds a chunk's per-node fallback counters on every exit path.
        struct CounterFlush {
            LocalCache& cache;
            std::atomic<std::size_t>& reg;
            std::atomic<std::size_t>& red;
            std::atomic<std::size_t>& sing;
            std::atomic<std::size_t>& few;
            std::atomic<std::size_t>& oom;
            ~CounterFlush() {
                reg.fetch_add(cache.regularized, std::memory_order_relaxed);
                red.fetch_add(cache.reduced_drift, std::memory_order_relaxed);
                sing.fetch_add(cache.singular, std::memory_order_relaxed);
                few.fetch_add(cache.too_few, std::memory_order_relaxed);
                oom.fetch_add(cache.oom, std::memory_order_relaxed);
            }
        };

        auto run_res = detail::parallel_for_row_chunks(
            geom.rows, geom.cols, job, "kriging",
            [&](uint64_t r0, uint64_t r1, JobContext& jc) {
                LocalCache local_cache;
                CounterFlush flush{local_cache, n_regularized, n_reduced, n_singular,
                                   n_too_few, n_oom};
                for (uint64_t r = r0; r < r1; ++r) {
                    if (jc.is_cancelled() || failed.load(std::memory_order_relaxed)) return;
                    const double y = geom.y_at(r);
                    const std::size_t row_off =
                        static_cast<std::size_t>(r) * static_cast<std::size_t>(geom.cols);
                    for (uint64_t c = 0; c < geom.cols; ++c) {
                        if ((c & 63u) == 0u &&
                            (jc.is_cancelled() || failed.load(std::memory_order_relaxed))) {
                            return;
                        }
                        const double x = geom.x_at(c);
                        auto est = solve_at(x, y, want_variance, local_cache);
                        if (!est) {
                            if (!failed.exchange(true)) {
                                std::lock_guard<std::mutex> lk(err_mu);
                                first_err = est.error();
                            }
                            return;
                        }
                        double v = gs::core::kNoDataValue;
                        if (est->valid) {
                            v = as_stddev ? est->stddev : est->value;
                            if (!std::isfinite(v)) v = gs::core::kNoDataValue;
                        }
                        out.z[row_off + static_cast<std::size_t>(c)] = v;
                    }
                }
            });

        if (stats != nullptr) {
            stats->regularized_nodes = n_regularized.load();
            stats->reduced_drift_nodes = n_reduced.load();
            stats->singular_nodes = n_singular.load();
            stats->insufficient_neighbor_nodes = n_too_few.load();
            stats->out_of_memory_nodes = n_oom.load();
            stats->auto_local = auto_local;
            stats->effective_max_neighbors = use_local ? cfg.max_neighbors : 0;
            stats->min_neighbors_required =
                std::max<std::size_t>(p, std::max<std::size_t>(1, cfg.min_neighbors));
            stats->sample_count = n;
            stats->total_nodes = static_cast<std::size_t>(*nodes);
        }
        if (failed.load()) return Result<Grid2D>(first_err);
        if (!run_res) return Result<Grid2D>(run_res.error());
        out.recompute_extents();
        return out;
    }
};

// -----------------------------------------------------------------------------
//  Diagnostics -> human-readable warnings
// -----------------------------------------------------------------------------
std::vector<std::string> kriging_stats_warnings(const KrigingGridStats& stats,
                                                std::string_view method) {
    std::vector<std::string> out;
    const std::string who(method);
    if (stats.auto_local) {
        out.push_back(who + ": " + std::to_string(stats.sample_count) +
                      " samples exceed the global-solve limit; the grid was computed with an "
                      "automatic local search of the " +
                      std::to_string(stats.effective_max_neighbors) +
                      " nearest samples instead of all samples (results differ from a global "
                      "solve; set max_neighbors or a search radius explicitly, or "
                      "allow_large_global to force the global solve)");
    }
    if (stats.regularized_nodes > 0) {
        out.push_back(who + ": " + std::to_string(stats.regularized_nodes) +
                      " node(s) had a singular local system and were solved with a diagonal "
                      "regularisation");
    }
    if (stats.reduced_drift_nodes > 0) {
        out.push_back(who + ": " + std::to_string(stats.reduced_drift_nodes) +
                      " node(s) had a singular local system and were solved with a "
                      "lower-order drift");
    }
    if (stats.singular_nodes > 0) {
        out.push_back(who + ": " + std::to_string(stats.singular_nodes) +
                      " node(s) are NoData because their local system stayed singular");
    }
    if (stats.out_of_memory_nodes > 0) {
        out.push_back(who + ": " + std::to_string(stats.out_of_memory_nodes) +
                      " node(s) are NoData because their local system could not be allocated "
                      "(reduce max_neighbors)");
    }
    if (stats.insufficient_neighbor_nodes > 0) {
        if (stats.effective_max_neighbors > 0 &&
            stats.effective_max_neighbors < stats.min_neighbors_required) {
            out.push_back(who + ": max_neighbors (" +
                          std::to_string(stats.effective_max_neighbors) +
                          ") is smaller than the required minimum number of neighbours (" +
                          std::to_string(stats.min_neighbors_required) + "); " +
                          std::to_string(stats.insufficient_neighbor_nodes) +
                          " node(s) are NoData");
        } else if (stats.total_nodes > 0 &&
                   stats.insufficient_neighbor_nodes == stats.total_nodes) {
            out.push_back(who + ": every node is NoData because fewer than " +
                          std::to_string(stats.min_neighbors_required) +
                          " sample(s) were found in the search neighbourhood (check the "
                          "search radius, sectors, faults and min_neighbors)");
        }
    }
    return out;
}

void KrigingGridStats::merge(const KrigingGridStats& o) noexcept {
    regularized_nodes += o.regularized_nodes;
    reduced_drift_nodes += o.reduced_drift_nodes;
    singular_nodes += o.singular_nodes;
    insufficient_neighbor_nodes += o.insufficient_neighbor_nodes;
    out_of_memory_nodes += o.out_of_memory_nodes;
    auto_local = auto_local || o.auto_local;
    effective_max_neighbors = std::max(effective_max_neighbors, o.effective_max_neighbors);
    min_neighbors_required = std::max(min_neighbors_required, o.min_neighbors_required);
    sample_count = std::max(sample_count, o.sample_count);
    total_nodes += o.total_nodes;
}

// -----------------------------------------------------------------------------
//  KrigingSolver — special members & construction
// -----------------------------------------------------------------------------
KrigingSolver::~KrigingSolver() = default;
KrigingSolver::KrigingSolver(const KrigingSolver&) = default;
KrigingSolver& KrigingSolver::operator=(const KrigingSolver&) = default;
KrigingSolver::KrigingSolver(KrigingSolver&&) noexcept = default;
KrigingSolver& KrigingSolver::operator=(KrigingSolver&&) noexcept = default;

Result<KrigingSolver> KrigingSolver::create(std::span<const PipelinePoint> samples,
                                            const KrigingConfig& cfg) {
    return create(samples, cfg, nullptr);
}

Result<KrigingSolver> KrigingSolver::create(std::span<const PipelinePoint> samples,
                                            const KrigingConfig& cfg, JobContext* job) {
    auto err = [](ErrorCode code, std::string msg, std::string detail = {})
        -> Result<KrigingSolver> {
        return Result<KrigingSolver>(
            gs::core::make_error(code, std::move(msg), std::move(detail)));
    };

    if (auto vr = validate_kriging_config(cfg); !vr) {
        return err(vr.error().code, vr.error().message, vr.error().detail);
    }

    auto impl = std::make_shared<Impl>();
    impl->cfg = cfg;
    impl->p = kriging_drift_term_count(cfg.drift);
    impl->has_external = (cfg.drift == KrigingDrift::External);
    impl->nugget_error = cfg.model.nugget_error;
    // C(0): Simple kriging needs the true covariance at zero lag, which must
    // include Nugget-type components (covariance_c0). Ordinary / Universal /
    // External drift keep the historical total_sill(): their unbiasedness
    // constraint (sum w = 1) makes them invariant to a constant covariance
    // shift, and keeping it leaves their results bit-identical.
    // Either way C(0) already contains the error nugget C_error (it is part of
    // gamma for dp != 0), so the matrix diagonal is C(0) itself; C_error is
    // only subtracted on the target side (Impl::target_cov / self_cov).
    impl->c0 = (cfg.drift == KrigingDrift::Simple) ? cfg.model.covariance_c0()
                                                   : cfg.model.total_sill();

    // Filter non-finite samples and de-duplicate via O(N) spatial hash.
    PreprocessConfig pcfg;
    pcfg.remove_nonfinite = true;
    pcfg.remove_duplicates = true;
    pcfg.duplicate_tolerance = cfg.duplicate_tolerance;
    std::vector<PipelinePoint> clean;
    auto pstats = preprocess_points(samples, pcfg, clean);
    if (!pstats) {
        return err(pstats.error().code, pstats.error().message, pstats.error().detail);
    }
    if (cfg.apply_breakline_supersede && !cfg.constraints.empty()) {
        (void)supersede_points_by_breaklines(std::span<PipelinePoint>(clean),
                                             cfg.constraints, cfg.breakline_tolerance);
    }

    impl->pts.reserve(clean.size());
    impl->z.reserve(clean.size());
    for (const PipelinePoint& pt : clean) {
        impl->pts.push_back(Point2D{pt.x, pt.y});
        impl->z.push_back(pt.z);
    }

    for (const ConstraintLine& line : cfg.constraints) {
        if (line.is_fault && line.vertices.size() >= 2) impl->faults.push_back(line);
    }

    impl->n = impl->pts.size();
    if (impl->n == 0) {
        return err(ErrorCode::InvalidArgument, "kriging requires at least one valid sample");
    }
    if (impl->n < impl->p) {
        return err(ErrorCode::InvalidArgument,
                   "not enough samples for the requested drift basis",
                   "samples=" + std::to_string(impl->n) + " terms=" + std::to_string(impl->p));
    }
    if (cfg.max_neighbors > 0 && cfg.max_neighbors < impl->p) {
        return err(ErrorCode::InvalidArgument,
                   "max_neighbors is smaller than the number of drift terms");
    }

    // Simple kriging mean (explicit or sample mean).
    if (cfg.simple_mean.has_value()) {
        impl->resolved_simple_mean = *cfg.simple_mean;
    } else {
        double sz = 0.0;
        for (double v : impl->z) sz += v;
        impl->resolved_simple_mean = sz / static_cast<double>(impl->n);
    }

    // Drift normalisation.
    double sx = 0.0, sy = 0.0;
    for (const auto& pt : impl->pts) {
        sx += pt.x;
        sy += pt.y;
    }
    impl->x_mean = sx / static_cast<double>(impl->n);
    impl->y_mean = sy / static_cast<double>(impl->n);
    double ext = 0.0;
    for (const auto& pt : impl->pts) {
        ext = std::max(ext, std::fabs(pt.x - impl->x_mean));
        ext = std::max(ext, std::fabs(pt.y - impl->y_mean));
    }
    if (!(ext > 0.0) || !std::isfinite(ext)) ext = 1.0;
    impl->xy_scale = ext;

    if (impl->has_external) {
        impl->g_samples.resize(impl->n);
        double sg = 0.0;
        for (std::size_t i = 0; i < impl->n; ++i) {
            double g = 0.0;
            if (!sample_external_drift(*cfg.external_drift, impl->pts[i].x,
                                       impl->pts[i].y, g)) {
                return err(ErrorCode::InvalidArgument,
                           "external drift grid has no valid value at a sample location",
                           "sample=" + std::to_string(i));
            }
            impl->g_samples[i] = g;
            sg += g;
        }
        impl->g_mean = sg / static_cast<double>(impl->n);
        double gext = 0.0;
        for (std::size_t i = 0; i < impl->n; ++i) {
            gext = std::max(gext, std::fabs(impl->g_samples[i] - impl->g_mean));
        }
        if (!(gext > 0.0) || !std::isfinite(gext)) {
            return err(ErrorCode::InvalidArgument,
                       "external drift is constant over the samples");
        }
        impl->g_scale = gext;
    } else {
        impl->g_mean = 0.0;
        impl->g_scale = 1.0;
    }

    // Assemble the sample drift rows.
    impl->F.assign(impl->n * impl->p, 0.0);
    if (impl->p > 0) {
        for (std::size_t i = 0; i < impl->n; ++i) {
            double* row = impl->F.data() + i * impl->p;
            switch (cfg.drift) {
                case KrigingDrift::Simple:
                    break;
                case KrigingDrift::Ordinary:
                    row[0] = 1.0;
                    break;
                case KrigingDrift::Linear: {
                    const double u = (impl->pts[i].x - impl->x_mean) / impl->xy_scale;
                    const double v = (impl->pts[i].y - impl->y_mean) / impl->xy_scale;
                    row[0] = 1.0;
                    row[1] = u;
                    row[2] = v;
                    break;
                }
                case KrigingDrift::Quadratic: {
                    const double u = (impl->pts[i].x - impl->x_mean) / impl->xy_scale;
                    const double v = (impl->pts[i].y - impl->y_mean) / impl->xy_scale;
                    row[0] = 1.0;
                    row[1] = u;
                    row[2] = v;
                    row[3] = u * u;
                    row[4] = u * v;
                    row[5] = v * v;
                    break;
                }
                case KrigingDrift::External:
                    row[0] = 1.0;
                    row[1] = (impl->g_samples[i] - impl->g_mean) / impl->g_scale;
                    break;
            }
        }
    }

    if (cfg.kind == KrigingKind::Block) {
        impl->quad = make_block_quad(cfg.block_dx, cfg.block_dy, cfg.block_rule);  // GW-ADAPT: block rule
    }

    impl->use_local = (cfg.max_neighbors > 0 && cfg.max_neighbors < impl->n) ||
                      (cfg.search_radius > 0.0) || !impl->faults.empty() ||
                      (cfg.sectors > 1 && cfg.max_per_sector > 0);

    // Scale guard: the default "all samples" mode builds a dense
    // (n + p)^2 system and factorises it in O((n + p)^3). Above
    // global_max_samples switch to a k-nearest local search unless the caller
    // explicitly opted into the large global solve. k is never smaller than
    // min_neighbors (or the drift term count): otherwise every node would be
    // rejected for having too few neighbours and the grid would be blank.
    if (!impl->use_local && cfg.max_neighbors == 0 && !cfg.allow_large_global &&
        impl->n > cfg.global_max_samples) {
        const std::size_t k =
            std::max({cfg.auto_local_neighbors, impl->p, cfg.min_neighbors});
        if (k < impl->n) {
            impl->cfg.max_neighbors = k;
            impl->use_local = true;
            impl->auto_local = true;
        }
    }

    if (impl->use_local) {
        // Local-neighborhood mode: build O(N log N) KD-tree and avoid O(N^3)
        // dense global factorisation!
        auto idx = SpatialIndex2D::build(clean);
        if (!idx) return err(idx.error().code, idx.error().message, idx.error().detail);
        impl->index = std::move(*idx);
    } else {
        // Global mode: factorise the full (n + p) system once upfront.
        impl->all_idx.resize(impl->n);
        for (std::size_t i = 0; i < impl->n; ++i) impl->all_idx[i] = i;
        impl->global_lu = impl->build_lu_for_subset(impl->all_idx, impl->p, 0.0, job);
        if (impl->global_lu.cancelled) {
            return err(ErrorCode::Cancelled, "kriging factorisation cancelled");
        }
        if (impl->global_lu.out_of_memory) {
            return err(ErrorCode::OutOfMemory,
                       "cannot allocate the global kriging matrix",
                       "samples=" + std::to_string(impl->n) +
                           "; use max_neighbors > 0 for a local search");
        }
        if (!impl->global_lu.ok) {
            return err(ErrorCode::SingularMatrix,
                       "kriging matrix is singular for the supplied samples",
                       "rank-deficient covariance/drift system");
        }
    }

    KrigingSolver out;
    out.impl_ = std::move(impl);
    return out;
}

bool KrigingSolver::ready() const noexcept { return impl_ != nullptr; }
bool KrigingSolver::auto_local() const noexcept { return impl_ && impl_->auto_local; }
std::size_t KrigingSolver::sample_count() const noexcept {
    return impl_ ? impl_->n : 0;
}
std::size_t KrigingSolver::drift_term_count() const noexcept {
    return impl_ ? impl_->p : 0;
}
const KrigingConfig& KrigingSolver::config() const noexcept {
    static const KrigingConfig kEmpty{};
    return impl_ ? impl_->cfg : kEmpty;
}

Result<KrigingEstimate> KrigingSolver::evaluate(Point2D query) const {
    if (!impl_) {
        return Result<KrigingEstimate>(gs::core::make_error(
            ErrorCode::InvalidArgument, "kriging solver is not initialised"));
    }
    const bool want_variance = impl_->cfg.solver_mode == KrigingSolverMode::StdDev;
    Impl::LocalCache local_cache;
    return impl_->solve_at(query.x, query.y, want_variance, local_cache);
}

Result<std::vector<double>>
KrigingSolver::evaluate_batch(std::span<const Point2D> queries, JobContext* job) const {
    if (!impl_) {
        return Result<std::vector<double>>(gs::core::make_error(
            ErrorCode::InvalidArgument, "kriging solver is not initialised"));
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const bool want_variance = impl_->cfg.solver_mode == KrigingSolverMode::StdDev;
    Impl::LocalCache local_cache;
    const std::size_t total = queries.size();
    for (std::size_t i = 0; i < total; ++i) {
        if (job != nullptr && (i & 0xFFu) == 0u) {
            if (job->is_cancelled()) {
                return Result<std::vector<double>>(gs::core::make_error(
                    ErrorCode::Cancelled, "kriging evaluation cancelled"));
            }
            job->report_progress(total == 0 ? 1.0
                                            : static_cast<double>(i) /
                                                  static_cast<double>(total),
                                 "kriging");
        }
        auto est = impl_->solve_at(queries[i].x, queries[i].y, want_variance, local_cache);
        if (!est) return Result<std::vector<double>>(est.error());
        out.push_back(est->valid ? est->value : gs::core::kNoDataValue);
    }
    if (job != nullptr) job->report_progress(1.0, "kriging");
    return out;
}

Result<Grid2D> KrigingSolver::evaluate_grid(const GridGeometry& geom,
                                            JobContext* job) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "kriging solver is not initialised"));
    }
    return impl_->build_grid(geom, false, job);
}

Result<Grid2D> KrigingSolver::evaluate_grid(const GridGeometry& geom, JobContext* job,
                                            KrigingGridStats* stats) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "kriging solver is not initialised"));
    }
    return impl_->build_grid(geom, false, job, stats);
}

Result<Grid2D> KrigingSolver::evaluate_grid_stddev(const GridGeometry& geom,
                                                   JobContext* job) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "kriging solver is not initialised"));
    }
    return impl_->build_grid(geom, true, job);
}

Result<Grid2D> KrigingSolver::evaluate_grid_stddev(const GridGeometry& geom, JobContext* job,
                                                   KrigingGridStats* stats) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "kriging solver is not initialised"));
    }
    return impl_->build_grid(geom, true, job, stats);
}

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
namespace {

// Fills block sizes from the grid spacing when Block kriging was requested
// with zero block_dx / block_dy.
Result<KrigingConfig> resolve_grid_config(const KrigingConfig& cfg,
                                          const GridGeometry& geom) {
    KrigingConfig c = cfg;
    if (c.kind == KrigingKind::Block) {
        if (c.block_dx <= 0.0) c.block_dx = geom.dx();
        if (c.block_dy <= 0.0) c.block_dy = geom.dy();
    }
    return c;
}

}  // namespace

Result<KrigingEstimate>
solve_kriging_node(std::span<const PipelinePoint> samples, Point2D query,
                   const KrigingConfig& cfg) {
    auto solver = KrigingSolver::create(samples, cfg);
    if (!solver) return Result<KrigingEstimate>(solver.error());
    return solver->evaluate(query);
}

Result<Grid2D> grid_kriging(std::span<const PipelinePoint> samples,
                            const GridGeometry& geom, const KrigingConfig& cfg,
                            JobContext* job) {
    return grid_kriging(samples, geom, cfg, job, nullptr);
}

Result<Grid2D> grid_kriging(std::span<const PipelinePoint> samples,
                            const GridGeometry& geom, const KrigingConfig& cfg,
                            JobContext* job, KrigingGridStats* stats) {
    if (!geom.is_valid()) {
        return Result<Grid2D>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                   "invalid grid geometry"));
    }
    auto resolved = resolve_grid_config(cfg, geom);
    if (!resolved) return Result<Grid2D>(resolved.error());
    auto solver = KrigingSolver::create(samples, *resolved, job);
    if (!solver) return Result<Grid2D>(solver.error());
    return solver->evaluate_grid(geom, job, stats);
}

Result<Grid2D> grid_kriging(std::span<const PipelinePoint> samples,
                            const GridGeometry& geom, const KrigingConfig& cfg,
                            JobContext& job) {
    return grid_kriging(samples, geom, cfg, &job);
}

Result<Grid2D> grid_kriging_stddev(std::span<const PipelinePoint> samples,
                                   const GridGeometry& geom,
                                   const KrigingConfig& cfg, JobContext* job) {
    return grid_kriging_stddev(samples, geom, cfg, job, nullptr);
}

Result<Grid2D> grid_kriging_stddev(std::span<const PipelinePoint> samples,
                                   const GridGeometry& geom,
                                   const KrigingConfig& cfg, JobContext* job,
                                   KrigingGridStats* stats) {
    if (!geom.is_valid()) {
        return Result<Grid2D>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                   "invalid grid geometry"));
    }
    auto resolved = resolve_grid_config(cfg, geom);
    if (!resolved) return Result<Grid2D>(resolved.error());
    auto solver = KrigingSolver::create(samples, *resolved, job);
    if (!solver) return Result<Grid2D>(solver.error());
    return solver->evaluate_grid_stddev(geom, job, stats);
}

Result<Grid2D> grid_kriging_stddev(std::span<const PipelinePoint> samples,
                                   const GridGeometry& geom,
                                   const KrigingConfig& cfg, JobContext& job) {
    return grid_kriging_stddev(samples, geom, cfg, &job);
}

}  // namespace gs::gridding
