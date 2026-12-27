// =============================================================================
//  grid_cokriging.cpp — Task T-039: Cokriging (Simple / Ordinary / Traditional
//  Ordinary; Point & 3x3 Gauss-Legendre Block; Fast & StdDev solvers).
// =============================================================================

#include "grid_cokriging.hpp"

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
#include <memory>
#include <span>
#include <vector>

namespace gs::gridding {

namespace {

using gs::core::ErrorCode;

constexpr double kDegToRad = 3.141592653589793238462643383279502884 / 180.0;

// -----------------------------------------------------------------------------
//  Dense LU factorisation with partial pivoting (row-major, size x size)
// -----------------------------------------------------------------------------
struct DenseLu {
    std::size_t n{0};
    std::vector<double> a;
    std::vector<std::size_t> perm;
    bool ok{false};
    bool cancelled{false};
    bool out_of_memory{false};
    // Symmetric equilibration: the factorised matrix is D A D with
    // D = diag(dz I, du I, dl[0], dl[1]) (exact powers of two). A x = b is
    // solved as (D A D) y = D b, x = D y; note b^T x = (D b)^T y.
    double dz{1.0};
    double du{1.0};
    std::array<double, 2> dl{1.0, 1.0};

    void clear() noexcept {
        n = 0;
        a.clear();
        perm.clear();
        ok = false;
        cancelled = false;
        out_of_memory = false;
        dz = 1.0;
        du = 1.0;
        dl = {1.0, 1.0};
    }
};

// Integer k with v / 4^k in [1, 4) (0 for a non-positive / non-finite v), so
// that scaling a covariance block symmetrically by 2^-k per side brings its
// largest entry to [1, 4). Powers of two keep the scaling exact, and blocks
// whose magnitude already lies in [1, 4) are left bit-identical.
int pow4_exponent(double v) noexcept {
    if (!(v > 0.0) || !std::isfinite(v)) return 0;
    int e = 0;
    (void)std::frexp(v, &e);                 // v = f * 2^e, f in [0.5, 1)
    const int fl = e - 1;                    // floor(log2(v))
    return fl >= 0 ? fl / 2 : -((-fl + 1) / 2);
}

// The pivot tolerance is relative to the largest entry of the matrix, so the
// caller must pass an equilibrated matrix (see build_lu_for_subset).
// Cancellation is polled every 16 pivot columns.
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

    for (std::size_t i = 0; i < n; ++i) {
        double s = x[i];
        for (std::size_t j = 0; j < i; ++j) s -= lu.a[i * n + j] * x[j];
        x[i] = s;
        if (!std::isfinite(s)) return false;
    }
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
//  Block quadrature (same 3x3 rule as kriging, normalised product weights)
// -----------------------------------------------------------------------------
struct BlockQuad {
    std::array<double, 9> px{};   // x offsets from node centre
    std::array<double, 9> py{};   // y offsets from node centre
    std::array<double, 9> w{};    // normalised product weights (sum == 1)
};

BlockQuad make_block_quad(double bx, double by) noexcept {
    const Gauss3Rule r = gauss3_rule();
    std::array<double, 3> w1{};
    for (int q = 0; q < 3; ++q) w1[static_cast<std::size_t>(q)] = r.weights[static_cast<std::size_t>(q)] / 2.0;

    BlockQuad bq;
    std::size_t idx = 0;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            bq.px[idx] = r.nodes[static_cast<std::size_t>(i)] * bx * 0.5;
            bq.py[idx] = r.nodes[static_cast<std::size_t>(j)] * by * 0.5;
            bq.w[idx] = w1[static_cast<std::size_t>(i)] * w1[static_cast<std::size_t>(j)];
            ++idx;
        }
    }
    return bq;
}

// -----------------------------------------------------------------------------
//  Sample preparation: finite filter + O(N) spatial-hash duplicate merge
// -----------------------------------------------------------------------------
void filter_samples(std::span<const PipelinePoint> in, double tol,
                    std::vector<PipelinePoint>& clean_out,
                    std::vector<Point2D>& pts, std::vector<double>& vals) {
    PreprocessConfig pcfg;
    pcfg.remove_nonfinite = true;
    pcfg.remove_duplicates = true;
    pcfg.duplicate_tolerance = tol;
    clean_out.clear();
    auto st = preprocess_points(in, pcfg, clean_out);
    pts.clear();
    vals.clear();
    if (!st) return;
    pts.reserve(clean_out.size());
    vals.reserve(clean_out.size());
    for (const PipelinePoint& p : clean_out) {
        pts.push_back(Point2D{p.x, p.y});
        vals.push_back(p.z);
    }
}

// Cross-variogram validation: unlike auto-variograms, cross-variogram scales
// and nuggets may be negative (anti-correlated primary/secondary variables),
// subject to Cauchy-Schwarz positive definiteness |C_ZU(0)| <= sqrt(C_ZZ*C_UU).
Result<void> validate_cross_variogram_model(const VariogramModel& m) {
    if (!std::isfinite(m.nugget_error)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "cross-variogram nugget_error must be finite");
    }
    if (!std::isfinite(m.nugget_micro)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "cross-variogram nugget_micro must be finite");
    }
    for (std::size_t i = 0; i < m.components.size(); ++i) {
        const auto& c = m.components[i];
        if (!std::isfinite(c.scale)) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "cross-variogram component scale must be finite");
        }
        if (!std::isfinite(c.anisotropy.ratio) || c.anisotropy.ratio < 1.0) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "cross-variogram anisotropy ratio must be finite and >= 1");
        }
        if (!std::isfinite(c.anisotropy.angle_degrees)) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "cross-variogram anisotropy angle must be finite");
        }
        if (c.type != VariogramModelType::Nugget) {
            if (!std::isfinite(c.range) || c.range <= 0.0) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                            "cross-variogram component range must be finite and > 0");
            }
            if (c.type == VariogramModelType::Power &&
                (!std::isfinite(c.power) || c.power <= 0.0 || c.power >= 2.0)) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                            "cross-variogram power must be in (0, 2)");
            }
        }
    }
    return gs::core::ok_result();
}

}  // namespace

// -----------------------------------------------------------------------------
//  Covariance helpers
// -----------------------------------------------------------------------------
double cokriging_covariance(const VariogramModel& model, double dx, double dy) noexcept {
    return model.covariance_c0() - model.evaluate(dx, dy);
}

double cokriging_cross_covariance(const CokrigingConfig& cfg, double dx,
                                  double dy) noexcept {
    return cfg.model_zu.covariance_c0() - cfg.model_zu.evaluate(dx, dy);
}

double CokrigingEstimate::sum_primary() const noexcept {
    double s = 0.0;
    for (double w : weights_primary) s += w;
    return s;
}

double CokrigingEstimate::sum_secondary() const noexcept {
    double s = 0.0;
    for (double w : weights_secondary) s += w;
    return s;
}

// -----------------------------------------------------------------------------
//  Configuration validation
// -----------------------------------------------------------------------------
Result<void> validate_cokriging_config(const CokrigingConfig& cfg) {
    auto err = [](std::string msg, std::string detail = {}) -> Result<void> {
        return Result<void>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                 std::move(msg), std::move(detail)));
    };

    if (auto r = cfg.model_zz.validate(); !r) return r;
    if (auto r = cfg.model_uu.validate(); !r) return r;
    if (auto r = validate_cross_variogram_model(cfg.model_zu); !r) return r;
    if (cfg.type == CokrigingType::Simple &&
        (cfg.model_zz.has_unbounded_component() || cfg.model_uu.has_unbounded_component() ||
         cfg.model_zu.has_unbounded_component())) {
        return err("simple cokriging requires bounded variograms",
                   "Linear / Power / Logarithmic components have no sill");
    }
    if (cfg.auto_local_neighbors == 0) {
        return err("auto_local_neighbors must be >= 1");
    }
    if (!std::isfinite(cfg.singular_jitter) || cfg.singular_jitter < 0.0) {
        return err("singular_jitter must be finite and >= 0");
    }

    if (!std::isfinite(cfg.duplicate_tolerance) || cfg.duplicate_tolerance < 0.0) {
        return err("duplicate_tolerance must be finite and >= 0");
    }
    if (!std::isfinite(cfg.block_dx) || !std::isfinite(cfg.block_dy) ||
        cfg.block_dx < 0.0 || cfg.block_dy < 0.0) {
        return err("block_dx and block_dy must be finite and >= 0");
    }
    if (cfg.kind == CokrigingKind::Block) {
        if (!(cfg.block_dx > 0.0) || !(cfg.block_dy > 0.0)) {
            return err("block cokriging requires block_dx > 0 and block_dy > 0");
        }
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

    // Sill matrix positivity (Cauchy-Schwarz) when both auto-sills exist:
    // |C_ZU(0)| <= sqrt(C_ZZ(0) * C_UU(0)) (allows negative cross-covariance).
    // C(0) is covariance_c0() (includes Nugget-type components) for every
    // cokriging type, exactly as in the solver.
    const double c_zz = cfg.model_zz.covariance_c0();
    const double c_uu = cfg.model_uu.covariance_c0();
    const double c_zu = cfg.model_zu.covariance_c0();
    if (!std::isfinite(c_zz) || !std::isfinite(c_uu) || !std::isfinite(c_zu) ||
        c_zz < 0.0 || c_uu < 0.0) {
        return err("auto-variogram sills must be finite and >= 0");
    }
    if (c_zz > 0.0 && c_uu > 0.0) {
        const double lhs = c_zu * c_zu;
        const double rhs = c_zz * c_uu;
        if (lhs > rhs * (1.0 + 1e-12)) {
            return err("cross-variogram sill violates Cauchy-Schwarz",
                       "|C_ZU(0)| > sqrt(C_ZZ(0) * C_UU(0))");
        }
    }
    return gs::core::ok_result();
}

// -----------------------------------------------------------------------------
//  CokrigingSolver::Impl
// -----------------------------------------------------------------------------
struct CokrigingSolver::Impl {
    struct LocalCache {
        std::vector<std::size_t> iz;
        std::vector<std::size_t> iu;
        DenseLu lu;
        bool valid{false};
        bool failed{false};       // (iz, iu) stays singular even with regularisation
        bool failed_oom{false};   // ... or its matrix could not be allocated
        bool regularized_lu{false};
        std::vector<double> b;
        std::vector<double> x;
        std::size_t regularized{0};
        std::size_t singular{0};
        std::size_t too_few{0};   // nodes without enough samples for the constraints
        std::size_t oom{0};       // nodes whose local system could not be allocated
    };

    CokrigingConfig cfg{};
    std::vector<Point2D> pz;      // primary sample coordinates
    std::vector<double> vz;       // primary sample values
    std::vector<Point2D> pu;      // secondary sample coordinates
    std::vector<double> vu;       // secondary sample values
    std::vector<ConstraintLine> faults;
    SpatialIndex2D index_z;
    SpatialIndex2D index_u;
    bool use_local{false};
    bool auto_local{false};
    std::size_t nz{0};
    std::size_t nu{0};
    std::size_t p{0};             // constraint count

    double mean_z{0.0};
    double mean_u{0.0};

    // C(0) = covariance_c0() of each model. The auto sills already contain the
    // error nuggets (they are part of gamma for dp != 0), so they are also the
    // diagonals of the auto-covariance blocks.
    double sill_zz{0.0};
    double sill_uu{0.0};
    double sill_zu{0.0};
    double diag_zz{0.0};          // C_ZZ(0)  (NOT + nugget_error: already in the sill)
    double diag_uu{0.0};          // C_UU(0)
    // Measurement-error model: the target is the noise-free primary S_Z. Its
    // zero-lag covariance with a collocated primary datum drops
    // nugget_error(ZZ), with a collocated secondary datum nugget_error(ZU).
    double err_zz{0.0};
    double err_zu{0.0};

    BlockQuad quad{};

    // Global immutable factorisation (only populated when !use_local).
    DenseLu global_lu;
    std::vector<std::size_t> all_iz;
    std::vector<std::size_t> all_iu;

    // ---- covariance accessors --------------------------------------------
    double cov_zz(std::size_t a, std::size_t b) const noexcept {
        if (a == b) return diag_zz;
        return sill_zz - cfg.model_zz.evaluate(pz[a].x - pz[b].x, pz[a].y - pz[b].y);
    }
    double cov_uu(std::size_t a, std::size_t b) const noexcept {
        if (a == b) return diag_uu;
        return sill_uu - cfg.model_uu.evaluate(pu[a].x - pu[b].x, pu[a].y - pu[b].y);
    }
    // C_ZU(p_i - u_k): symmetric cross-covariance.
    double cov_zu(std::size_t i, std::size_t k) const noexcept {
        return sill_zu - cfg.model_zu.evaluate(pz[i].x - pu[k].x, pz[i].y - pu[k].y);
    }

    // RHS covariance between a primary sample and the noise-free target at a
    // query / block centre: C_ZZ(0) - gamma_ZZ(dp), minus nugget_error(ZZ) at
    // exactly zero lag (block: for each coincident quadrature node).
    double rhs_z(std::size_t i, double qx, double qy) const noexcept {
        if (cfg.kind == CokrigingKind::Point) {
            const double dx = pz[i].x - qx;
            const double dy = pz[i].y - qy;
            const double c = sill_zz - cfg.model_zz.evaluate(dx, dy);
            return (dx == 0.0 && dy == 0.0) ? c - err_zz : c;
        }
        double g_sum = 0.0;
        double w_zero = 0.0;
        for (std::size_t q = 0; q < 9; ++q) {
            const double dx = pz[i].x - (qx + quad.px[q]);
            const double dy = pz[i].y - (qy + quad.py[q]);
            g_sum += quad.w[q] * cfg.model_zz.evaluate(dx, dy);
            if (dx == 0.0 && dy == 0.0) w_zero += quad.w[q];
        }
        return sill_zz - g_sum - err_zz * w_zero;
    }

    // RHS cross-covariance C(q, u_k) between a secondary sample and the
    // noise-free target; nugget_error(ZU) is dropped at exactly zero lag.
    double rhs_u(std::size_t k, double qx, double qy) const noexcept {
        if (cfg.kind == CokrigingKind::Point) {
            const double dx = qx - pu[k].x;
            const double dy = qy - pu[k].y;
            const double c = sill_zu - cfg.model_zu.evaluate(dx, dy);
            return (dx == 0.0 && dy == 0.0) ? c - err_zu : c;
        }
        double g_sum = 0.0;
        double w_zero = 0.0;
        for (std::size_t q = 0; q < 9; ++q) {
            const double dx = (qx + quad.px[q]) - pu[k].x;
            const double dy = (qy + quad.py[q]) - pu[k].y;
            g_sum += quad.w[q] * cfg.model_zu.evaluate(dx, dy);
            if (dx == 0.0 && dy == 0.0) w_zero += quad.w[q];
        }
        return sill_zu - g_sum - err_zu * w_zero;
    }

    // Variance of the noise-free target (point: C_ZZ(0) - nugget_error(ZZ);
    // block: quadrature average of the target covariance).
    double self_cov() const noexcept {
        if (cfg.kind == CokrigingKind::Point) return sill_zz - err_zz;
        double g_sum = 0.0;
        double w_zero = 0.0;
        for (std::size_t a = 0; a < 9; ++a) {
            for (std::size_t b = 0; b < 9; ++b) {
                const double dx = quad.px[a] - quad.px[b];
                const double dy = quad.py[a] - quad.py[b];
                g_sum += quad.w[a] * quad.w[b] * cfg.model_zz.evaluate(dx, dy);
                if (dx == 0.0 && dy == 0.0) w_zero += quad.w[a] * quad.w[b];
            }
        }
        return sill_zz - g_sum - err_zz * w_zero;
    }

    // ---- neighbour selection (KD-tree + ellipse + sectors + faults) -------
    std::vector<std::size_t> select_var_neighbors(
        const std::vector<Point2D>& pts,
        const SpatialIndex2D& idx,
        const std::vector<std::size_t>& all_ids,
        double qx, double qy) const {
        if (!use_local) return all_ids;

        const std::size_t n = pts.size();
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

            auto hits = idx.query_filtered(eq, [&](const NeighborHit& h) {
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

        if (faults.empty() && (cfg.sectors <= 1 || cfg.max_per_sector == 0) &&
            cfg.max_neighbors > 0 && cfg.max_neighbors < n) {
            auto knn = idx.query_knn_aniso(qpt, k_cap, rot_rad, rho, 0.0);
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
                const auto knn = idx.query_knn_aniso(qpt, want, rot_rad, rho, 0.0);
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

    // ---- constraint rows --------------------------------------------------
    void constraint_row_z(double* row) const noexcept {
        if (p == 0) return;
        row[0] = 1.0;
        if (p == 2) row[1] = 0.0;
    }
    void constraint_row_u(double* row) const noexcept {
        if (p == 0) return;
        if (p == 1) {
            row[0] = 1.0;
        } else {
            row[0] = 0.0;
            row[1] = 1.0;
        }
    }
    void constraint_rhs(double* f0) const noexcept {
        if (p == 0) return;
        f0[0] = 1.0;
        if (p == 2) f0[1] = 0.0;
    }

    // ---- factorisation ----------------------------------------------------
    // jitter_rel > 0 adds jitter_rel * max|C_block| to the diagonal of each
    // auto-covariance block (relative to that block's own magnitude: the two
    // variables may have very different units).
    //
    // The matrix is equilibrated symmetrically before factorising (see
    // DenseLu::dz / du / dl): each auto-covariance block is brought to O(1)
    // and the constraint entries to at most 1, so that singularity detection
    // does not depend on the units of Z and U.
    DenseLu build_lu_for_subset(const std::vector<std::size_t>& iz,
                                const std::vector<std::size_t>& iu,
                                double jitter_rel = 0.0,
                                const JobContext* job = nullptr) const {
        const std::size_t mz = iz.size();
        const std::size_t mu = iu.size();
        if (mz + mu < p || mz + mu == 0) return DenseLu{};
        if (p == 2 && (mz == 0 || mu == 0)) return DenseLu{};
        const std::size_t N = mz + mu + p;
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

        for (std::size_t a = 0; a < mz; ++a) {
            for (std::size_t b = 0; b < mz; ++b) {
                A[a * N + b] = cov_zz(iz[a], iz[b]);
            }
        }
        for (std::size_t a = 0; a < mu; ++a) {
            for (std::size_t b = 0; b < mu; ++b) {
                A[(mz + a) * N + (mz + b)] = cov_uu(iu[a], iu[b]);
            }
        }
        for (std::size_t a = 0; a < mz; ++a) {
            for (std::size_t b = 0; b < mu; ++b) {
                const double c = cov_zu(iz[a], iu[b]);
                A[a * N + (mz + b)] = c;
                A[(mz + b) * N + a] = c;
            }
        }
        if (p > 0) {
            std::array<double, 2> row{};
            for (std::size_t a = 0; a < mz; ++a) {
                constraint_row_z(row.data());
                for (std::size_t t = 0; t < p; ++t) {
                    A[a * N + (mz + mu + t)] = row[t];
                    A[(mz + mu + t) * N + a] = row[t];
                }
            }
            for (std::size_t a = 0; a < mu; ++a) {
                constraint_row_u(row.data());
                for (std::size_t t = 0; t < p; ++t) {
                    A[(mz + a) * N + (mz + mu + t)] = row[t];
                    A[(mz + mu + t) * N + (mz + a)] = row[t];
                }
            }
        }
        double max_zz = 0.0;
        double max_uu = 0.0;
        for (std::size_t a = 0; a < mz; ++a) {
            for (std::size_t b = 0; b < mz; ++b) {
                max_zz = std::max(max_zz, std::fabs(A[a * N + b]));
            }
        }
        for (std::size_t a = 0; a < mu; ++a) {
            for (std::size_t b = 0; b < mu; ++b) {
                max_uu = std::max(max_uu, std::fabs(A[(mz + a) * N + (mz + b)]));
            }
        }
        if (jitter_rel > 0.0) {
            const double eps_z = jitter_rel * (max_zz > 0.0 ? max_zz : 1.0);
            const double eps_u = jitter_rel * (max_uu > 0.0 ? max_uu : 1.0);
            for (std::size_t a = 0; a < mz; ++a) A[a * N + a] += eps_z;
            for (std::size_t a = 0; a < mu; ++a) A[(mz + a) * N + (mz + a)] += eps_u;
        }

        // Symmetric power-of-two equilibration D A D.
        const int kz = pow4_exponent(max_zz);
        const int ku = pow4_exponent(max_uu);
        const double dz = std::ldexp(1.0, -kz);
        const double du = std::ldexp(1.0, -ku);
        std::array<double, 2> dl{1.0, 1.0};
        if (p == 1) {
            // Single constraint sum w_Z + sum w_U = 1: scale its row so that
            // the larger of the two scaled coefficients is exactly 1.
            const int kl = (mu == 0) ? kz : (mz == 0) ? ku : std::min(kz, ku);
            dl[0] = std::ldexp(1.0, kl);
        } else if (p == 2) {
            dl[0] = std::ldexp(1.0, kz);     // sum w_Z = 1 -> coefficient 1
            dl[1] = std::ldexp(1.0, ku);     // sum w_U = 0 -> coefficient 1
        }
        if (dz != 1.0 || du != 1.0 || dl[0] != 1.0 || dl[1] != 1.0) {
            auto d_of = [&](std::size_t i) noexcept {
                if (i < mz) return dz;
                if (i < mz + mu) return du;
                return dl[i - mz - mu];
            };
            // Two exact multiplications per entry (never forms d_i * d_j,
            // which could overflow on its own).
            for (std::size_t i = 0; i < N; ++i) {
                const double di = d_of(i);
                for (std::size_t j = 0; j < N; ++j) A[i * N + j] = (A[i * N + j] * di) * d_of(j);
            }
        }
        try {
            DenseLu lu = factor_dense(std::move(A), N, job);
            lu.dz = dz;
            lu.du = du;
            lu.dl = dl;
            return lu;
        } catch (const std::bad_alloc&) {
            DenseLu fail;
            fail.out_of_memory = true;
            return fail;
        }
    }

    const DenseLu* get_lu(const std::vector<std::size_t>& iz,
                          const std::vector<std::size_t>& iu,
                          LocalCache& cache) const {
        if (!use_local) return global_lu.ok ? &global_lu : nullptr;
        if ((cache.valid || cache.failed) && cache.iz == iz && cache.iu == iu) {
            if (cache.failed) return nullptr;
            if (cache.regularized_lu) ++cache.regularized;
            return &cache.lu;
        }

        cache.iz = iz;
        cache.iu = iu;
        cache.valid = false;
        cache.failed = false;
        cache.failed_oom = false;
        cache.regularized_lu = false;
        cache.lu.clear();

        DenseLu lu = build_lu_for_subset(iz, iu);
        if (!lu.ok && !lu.out_of_memory && cfg.singular_jitter > 0.0) {
            // Singular local system: retry once with a small diagonal
            // regularisation relative to each block's largest covariance.
            lu = build_lu_for_subset(iz, iu, cfg.singular_jitter);
            if (lu.ok) cache.regularized_lu = true;
        }
        if (!lu.ok) {
            // Allocation failure is reported separately from singularity.
            cache.failed = true;
            cache.failed_oom = lu.out_of_memory;
            return nullptr;
        }
        if (cache.regularized_lu) ++cache.regularized;
        cache.lu = std::move(lu);
        cache.valid = true;
        return &cache.lu;
    }

    // ---- single solve -----------------------------------------------------
    Result<CokrigingEstimate> solve_at(double qx, double qy, bool want_variance,
                                       LocalCache& cache) const {
        CokrigingEstimate est;
        if (!std::isfinite(qx) || !std::isfinite(qy)) {
            est.valid = false;
            est.value = gs::core::kNoDataValue;
            return est;
        }

        const std::vector<std::size_t> iz = select_var_neighbors(pz, index_z, all_iz, qx, qy);
        const std::vector<std::size_t> iu = select_var_neighbors(pu, index_u, all_iu, qx, qy);
        const std::size_t mz = iz.size();
        const std::size_t mu = iu.size();
        if (mz + mu < p || mz + mu == 0 || (p == 2 && (mz == 0 || mu == 0))) {
            ++cache.too_few;
            est.valid = false;
            est.value = gs::core::kNoDataValue;
            return est;
        }

        const DenseLu* lu = get_lu(iz, iu, cache);
        if (lu == nullptr) {
            if (use_local) {
                // Still singular after regularisation (or the local matrix
                // could not be allocated): NoData for this node.
                if (cache.failed_oom) ++cache.oom;
                else ++cache.singular;
                est.valid = false;
                est.value = gs::core::kNoDataValue;
                return est;
            }
            return Result<CokrigingEstimate>(gs::core::make_error(
                ErrorCode::SingularMatrix, "cokriging system is singular",
                "augmented covariance matrix is rank deficient"));
        }

        // Equilibrated system (D A D) y = D b, x = D y (see DenseLu).
        const double dz = lu->dz;
        const double du = lu->du;
        const std::size_t N = mz + mu + p;
        cache.b.assign(N, 0.0);
        for (std::size_t a = 0; a < mz; ++a) cache.b[a] = rhs_z(iz[a], qx, qy) * dz;
        for (std::size_t a = 0; a < mu; ++a) cache.b[mz + a] = rhs_u(iu[a], qx, qy) * du;
        if (p > 0) {
            std::array<double, 2> f0{};
            constraint_rhs(f0.data());
            for (std::size_t t = 0; t < p; ++t) cache.b[mz + mu + t] = f0[t] * lu->dl[t];
        }

        if (!solve_dense(*lu, cache.b, cache.x)) {
            if (use_local) {
                ++cache.singular;
                est.valid = false;
                est.value = gs::core::kNoDataValue;
                return est;
            }
            return Result<CokrigingEstimate>(gs::core::make_error(
                ErrorCode::SingularMatrix, "cokriging system is singular",
                "non-finite value produced while solving"));
        }

        // b^T x = (D b)^T y: taken before x is mapped back to original units.
        double bt_x = 0.0;
        if (want_variance) {
            for (std::size_t a = 0; a < N; ++a) bt_x += cache.b[a] * cache.x[a];
        }
        for (std::size_t a = 0; a < mz; ++a) cache.x[a] *= dz;
        for (std::size_t a = 0; a < mu; ++a) cache.x[mz + a] *= du;
        for (std::size_t t = 0; t < p; ++t) cache.x[mz + mu + t] *= lu->dl[t];

        double value = 0.0;
        if (cfg.type == CokrigingType::Simple) {
            for (std::size_t a = 0; a < mz; ++a) value += cache.x[a] * (vz[iz[a]] - mean_z);
            for (std::size_t a = 0; a < mu; ++a) value += cache.x[mz + a] * (vu[iu[a]] - mean_u);
            value += mean_z;
        } else {
            for (std::size_t a = 0; a < mz; ++a) value += cache.x[a] * vz[iz[a]];
            for (std::size_t a = 0; a < mu; ++a) value += cache.x[mz + a] * vu[iu[a]];
        }
        if (!std::isfinite(value)) {
            est.valid = false;
            est.value = gs::core::kNoDataValue;
            return est;
        }
        est.value = value;
        est.valid = true;
        est.weights_primary.assign(cache.x.begin(),
                                   cache.x.begin() + static_cast<std::ptrdiff_t>(mz));
        est.weights_secondary.assign(cache.x.begin() + static_cast<std::ptrdiff_t>(mz),
                                     cache.x.begin() + static_cast<std::ptrdiff_t>(mz + mu));
        est.lagrange.assign(cache.x.begin() + static_cast<std::ptrdiff_t>(mz + mu), cache.x.end());

        if (want_variance) {
            double var = self_cov() - bt_x;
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
                ErrorCode::OutOfMemory, "cannot allocate cokriging grid"));
        }

        const bool want_variance = as_stddev || cfg.solver_mode == CokrigingSolverMode::StdDev;
        std::atomic<bool> failed{false};
        std::mutex err_mu;
        gs::core::Error first_err{};
        std::atomic<std::size_t> n_regularized{0};
        std::atomic<std::size_t> n_singular{0};
        std::atomic<std::size_t> n_too_few{0};
        std::atomic<std::size_t> n_oom{0};

        struct CounterFlush {
            LocalCache& cache;
            std::atomic<std::size_t>& reg;
            std::atomic<std::size_t>& sing;
            std::atomic<std::size_t>& few;
            std::atomic<std::size_t>& oom;
            ~CounterFlush() {
                reg.fetch_add(cache.regularized, std::memory_order_relaxed);
                sing.fetch_add(cache.singular, std::memory_order_relaxed);
                few.fetch_add(cache.too_few, std::memory_order_relaxed);
                oom.fetch_add(cache.oom, std::memory_order_relaxed);
            }
        };

        auto run_res = detail::parallel_for_row_chunks(
            geom.rows, geom.cols, job, "cokriging",
            [&](uint64_t r0, uint64_t r1, JobContext& jc) {
                LocalCache local_cache;
                CounterFlush flush{local_cache, n_regularized, n_singular, n_too_few, n_oom};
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
            stats->reduced_drift_nodes = 0;
            stats->singular_nodes = n_singular.load();
            stats->insufficient_neighbor_nodes = n_too_few.load();
            stats->out_of_memory_nodes = n_oom.load();
            stats->auto_local = auto_local;
            stats->effective_max_neighbors = use_local ? cfg.max_neighbors : 0;
            stats->min_neighbors_required = std::max<std::size_t>(p, 1);
            stats->sample_count = nz + nu;
            stats->total_nodes = static_cast<std::size_t>(*nodes);
        }
        if (failed.load()) return Result<Grid2D>(first_err);
        if (!run_res) return Result<Grid2D>(run_res.error());
        out.recompute_extents();
        return out;
    }
};

// -----------------------------------------------------------------------------
//  CokrigingSolver — special members & construction
// -----------------------------------------------------------------------------
CokrigingSolver::~CokrigingSolver() = default;
CokrigingSolver::CokrigingSolver(const CokrigingSolver&) = default;
CokrigingSolver& CokrigingSolver::operator=(const CokrigingSolver&) = default;
CokrigingSolver::CokrigingSolver(CokrigingSolver&&) noexcept = default;
CokrigingSolver& CokrigingSolver::operator=(CokrigingSolver&&) noexcept = default;

Result<CokrigingSolver>
CokrigingSolver::create(std::span<const PipelinePoint> primary,
                        std::span<const PipelinePoint> secondary,
                        const CokrigingConfig& cfg) {
    return create(primary, secondary, cfg, nullptr);
}

Result<CokrigingSolver>
CokrigingSolver::create(std::span<const PipelinePoint> primary,
                        std::span<const PipelinePoint> secondary,
                        const CokrigingConfig& cfg, JobContext* job) {
    auto err = [](ErrorCode code, std::string msg, std::string detail = {})
        -> Result<CokrigingSolver> {
        return Result<CokrigingSolver>(
            gs::core::make_error(code, std::move(msg), std::move(detail)));
    };

    if (auto vr = validate_cokriging_config(cfg); !vr) {
        return err(vr.error().code, vr.error().message, vr.error().detail);
    }

    auto impl = std::make_shared<Impl>();
    impl->cfg = cfg;
    impl->p = cokriging_constraint_count(cfg.type);
    // C(0) = covariance_c0() (total_sill() plus Nugget-type components) for
    // every cokriging type. Simple cokriging has no constraint and the single
    // constraint of Ordinary cokriging (sum w_Z + sum w_U = 1) does NOT make
    // the system invariant to shifting the three covariances by different
    // constants, so both need the true C(0); with total_sill() a nugget
    // encoded as a Nugget-type component gave a different estimate than the
    // same nugget in nugget_micro. Traditional Ordinary (sum w_Z = 1,
    // sum w_U = 0) is shift invariant, so the choice is harmless there.
    impl->sill_zz = cfg.model_zz.covariance_c0();
    impl->sill_uu = cfg.model_uu.covariance_c0();
    impl->sill_zu = cfg.model_zu.covariance_c0();
    // The sills already contain the error nuggets: no extra diagonal term.
    impl->diag_zz = impl->sill_zz;
    impl->diag_uu = impl->sill_uu;
    impl->err_zz = cfg.model_zz.nugget_error;
    impl->err_zu = cfg.model_zu.nugget_error;

    std::vector<PipelinePoint> clean_z, clean_u;
    filter_samples(primary, cfg.duplicate_tolerance, clean_z, impl->pz, impl->vz);
    filter_samples(secondary, cfg.duplicate_tolerance, clean_u, impl->pu, impl->vu);

    if (cfg.apply_breakline_supersede && !cfg.constraints.empty() && !clean_z.empty()) {
        (void)supersede_points_by_breaklines(std::span<PipelinePoint>(clean_z),
                                             cfg.constraints, cfg.breakline_tolerance);
        for (std::size_t i = 0; i < clean_z.size(); ++i) impl->vz[i] = clean_z[i].z;
    }
    for (const ConstraintLine& line : cfg.constraints) {
        if (line.is_fault && line.vertices.size() >= 2) impl->faults.push_back(line);
    }

    impl->nz = impl->pz.size();
    impl->nu = impl->pu.size();

    if (impl->nz == 0) {
        return err(ErrorCode::InvalidArgument,
                   "cokriging requires at least one valid primary sample");
    }
    if (impl->nu == 0) {
        return err(ErrorCode::InvalidArgument,
                   "cokriging requires at least one valid secondary sample");
    }
    if (impl->nz + impl->nu < impl->p) {
        return err(ErrorCode::InvalidArgument,
                   "not enough samples for the requested cokriging constraints",
                   "samples=" + std::to_string(impl->nz + impl->nu) +
                       " constraints=" + std::to_string(impl->p));
    }

    // Means for Simple cokriging (zero-mean residuals).
    double sz = 0.0, su = 0.0;
    for (double v : impl->vz) sz += v;
    for (double v : impl->vu) su += v;
    impl->mean_z = sz / static_cast<double>(impl->nz);
    impl->mean_u = su / static_cast<double>(impl->nu);

    if (cfg.kind == CokrigingKind::Block) {
        impl->quad = make_block_quad(cfg.block_dx, cfg.block_dy);
    }

    impl->use_local =
        (cfg.max_neighbors > 0 && (cfg.max_neighbors < impl->nz || cfg.max_neighbors < impl->nu)) ||
        (cfg.search_radius > 0.0) || !impl->faults.empty() ||
        (cfg.sectors > 1 && cfg.max_per_sector > 0);

    // Scale guard (see KrigingConfig): a dense global (nz + nu + p)^2 system
    // above global_max_samples switches to a k-nearest local search per
    // variable unless allow_large_global is set.
    if (!impl->use_local && cfg.max_neighbors == 0 && !cfg.allow_large_global &&
        impl->nz + impl->nu > cfg.global_max_samples) {
        impl->cfg.max_neighbors = std::max<std::size_t>(cfg.auto_local_neighbors, 1);
        impl->use_local = true;
        impl->auto_local = true;
    }

    if (impl->use_local) {
        // Local-neighborhood mode: build KD-trees and skip O((nz+nu)^3) global factorisation.
        auto iz_idx = SpatialIndex2D::build(clean_z);
        if (!iz_idx) return err(iz_idx.error().code, iz_idx.error().message, iz_idx.error().detail);
        auto iu_idx = SpatialIndex2D::build(clean_u);
        if (!iu_idx) return err(iu_idx.error().code, iu_idx.error().message, iu_idx.error().detail);
        impl->index_z = std::move(*iz_idx);
        impl->index_u = std::move(*iu_idx);
    } else {
        impl->all_iz.resize(impl->nz);
        impl->all_iu.resize(impl->nu);
        for (std::size_t i = 0; i < impl->nz; ++i) impl->all_iz[i] = i;
        for (std::size_t i = 0; i < impl->nu; ++i) impl->all_iu[i] = i;
        impl->global_lu = impl->build_lu_for_subset(impl->all_iz, impl->all_iu, 0.0, job);
        if (impl->global_lu.cancelled) {
            return err(ErrorCode::Cancelled, "cokriging factorisation cancelled");
        }
        if (impl->global_lu.out_of_memory) {
            return err(ErrorCode::OutOfMemory, "cannot allocate the global cokriging matrix",
                       "samples=" + std::to_string(impl->nz + impl->nu) +
                           "; use max_neighbors > 0 for a local search");
        }
        if (!impl->global_lu.ok) {
            return err(ErrorCode::SingularMatrix,
                       "cokriging matrix is singular for the supplied samples",
                       "rank-deficient covariance/constraint system");
        }
    }

    CokrigingSolver out;
    out.impl_ = std::move(impl);
    return out;
}

bool CokrigingSolver::ready() const noexcept { return impl_ != nullptr; }
bool CokrigingSolver::auto_local() const noexcept { return impl_ && impl_->auto_local; }
std::size_t CokrigingSolver::primary_count() const noexcept {
    return impl_ ? impl_->nz : 0;
}
std::size_t CokrigingSolver::secondary_count() const noexcept {
    return impl_ ? impl_->nu : 0;
}
std::size_t CokrigingSolver::constraint_count() const noexcept {
    return impl_ ? impl_->p : 0;
}
const CokrigingConfig& CokrigingSolver::config() const noexcept {
    static const CokrigingConfig kEmpty{};
    return impl_ ? impl_->cfg : kEmpty;
}

Result<CokrigingEstimate> CokrigingSolver::evaluate(Point2D query) const {
    if (!impl_) {
        return Result<CokrigingEstimate>(gs::core::make_error(
            ErrorCode::InvalidArgument, "cokriging solver is not initialised"));
    }
    const bool want_variance = impl_->cfg.solver_mode == CokrigingSolverMode::StdDev;
    Impl::LocalCache local_cache;
    return impl_->solve_at(query.x, query.y, want_variance, local_cache);
}

Result<std::vector<double>>
CokrigingSolver::evaluate_batch(std::span<const Point2D> queries, JobContext* job) const {
    if (!impl_) {
        return Result<std::vector<double>>(gs::core::make_error(
            ErrorCode::InvalidArgument, "cokriging solver is not initialised"));
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const bool want_variance = impl_->cfg.solver_mode == CokrigingSolverMode::StdDev;
    Impl::LocalCache local_cache;
    const std::size_t total = queries.size();
    for (std::size_t i = 0; i < total; ++i) {
        if (job != nullptr && (i & 0xFFu) == 0u) {
            if (job->is_cancelled()) {
                return Result<std::vector<double>>(gs::core::make_error(
                    ErrorCode::Cancelled, "cokriging evaluation cancelled"));
            }
            job->report_progress(total == 0 ? 1.0
                                            : static_cast<double>(i) /
                                                  static_cast<double>(total),
                                 "cokriging");
        }
        auto est = impl_->solve_at(queries[i].x, queries[i].y, want_variance, local_cache);
        if (!est) return Result<std::vector<double>>(est.error());
        out.push_back(est->valid ? est->value : gs::core::kNoDataValue);
    }
    if (job != nullptr) job->report_progress(1.0, "cokriging");
    return out;
}

Result<Grid2D> CokrigingSolver::evaluate_grid(const GridGeometry& geom,
                                              JobContext* job) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "cokriging solver is not initialised"));
    }
    return impl_->build_grid(geom, false, job);
}

Result<Grid2D> CokrigingSolver::evaluate_grid(const GridGeometry& geom, JobContext* job,
                                              KrigingGridStats* stats) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "cokriging solver is not initialised"));
    }
    return impl_->build_grid(geom, false, job, stats);
}

Result<Grid2D> CokrigingSolver::evaluate_grid_stddev(const GridGeometry& geom,
                                                     JobContext* job) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "cokriging solver is not initialised"));
    }
    return impl_->build_grid(geom, true, job);
}

Result<Grid2D> CokrigingSolver::evaluate_grid_stddev(const GridGeometry& geom, JobContext* job,
                                                     KrigingGridStats* stats) const {
    if (!impl_) {
        return Result<Grid2D>(gs::core::make_error(
            ErrorCode::InvalidArgument, "cokriging solver is not initialised"));
    }
    return impl_->build_grid(geom, true, job, stats);
}

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
namespace {

Result<CokrigingConfig> resolve_cokriging_grid_config(const CokrigingConfig& cfg,
                                                      const GridGeometry& geom) {
    CokrigingConfig c = cfg;
    if (c.kind == CokrigingKind::Block) {
        if (c.block_dx <= 0.0) c.block_dx = geom.dx();
        if (c.block_dy <= 0.0) c.block_dy = geom.dy();
    }
    return c;
}

}  // namespace

Result<CokrigingEstimate>
solve_cokriging_node(std::span<const PipelinePoint> primary,
                     std::span<const PipelinePoint> secondary,
                     Point2D query, const CokrigingConfig& cfg) {
    auto solver = CokrigingSolver::create(primary, secondary, cfg);
    if (!solver) return Result<CokrigingEstimate>(solver.error());
    return solver->evaluate(query);
}

Result<Grid2D> grid_cokriging(std::span<const PipelinePoint> primary,
                              std::span<const PipelinePoint> secondary,
                              const GridGeometry& geom, const CokrigingConfig& cfg,
                              JobContext* job) {
    return grid_cokriging(primary, secondary, geom, cfg, job, nullptr);
}

Result<Grid2D> grid_cokriging(std::span<const PipelinePoint> primary,
                              std::span<const PipelinePoint> secondary,
                              const GridGeometry& geom, const CokrigingConfig& cfg,
                              JobContext* job, KrigingGridStats* stats) {
    if (!geom.is_valid()) {
        return Result<Grid2D>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                   "invalid grid geometry"));
    }
    auto resolved = resolve_cokriging_grid_config(cfg, geom);
    if (!resolved) return Result<Grid2D>(resolved.error());
    auto solver = CokrigingSolver::create(primary, secondary, *resolved, job);
    if (!solver) return Result<Grid2D>(solver.error());
    return solver->evaluate_grid(geom, job, stats);
}

Result<Grid2D> grid_cokriging(std::span<const PipelinePoint> primary,
                              std::span<const PipelinePoint> secondary,
                              const GridGeometry& geom, const CokrigingConfig& cfg,
                              JobContext& job) {
    return grid_cokriging(primary, secondary, geom, cfg, &job);
}

Result<Grid2D> grid_cokriging_stddev(std::span<const PipelinePoint> primary,
                                     std::span<const PipelinePoint> secondary,
                                     const GridGeometry& geom, const CokrigingConfig& cfg,
                                     JobContext* job) {
    return grid_cokriging_stddev(primary, secondary, geom, cfg, job, nullptr);
}

Result<Grid2D> grid_cokriging_stddev(std::span<const PipelinePoint> primary,
                                     std::span<const PipelinePoint> secondary,
                                     const GridGeometry& geom, const CokrigingConfig& cfg,
                                     JobContext* job, KrigingGridStats* stats) {
    if (!geom.is_valid()) {
        return Result<Grid2D>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                   "invalid grid geometry"));
    }
    auto resolved = resolve_cokriging_grid_config(cfg, geom);
    if (!resolved) return Result<Grid2D>(resolved.error());
    auto solver = CokrigingSolver::create(primary, secondary, *resolved, job);
    if (!solver) return Result<Grid2D>(solver.error());
    return solver->evaluate_grid_stddev(geom, job, stats);
}

Result<Grid2D> grid_cokriging_stddev(std::span<const PipelinePoint> primary,
                                     std::span<const PipelinePoint> secondary,
                                     const GridGeometry& geom, const CokrigingConfig& cfg,
                                     JobContext& job) {
    return grid_cokriging_stddev(primary, secondary, geom, cfg, &job);
}

}  // namespace gs::gridding
