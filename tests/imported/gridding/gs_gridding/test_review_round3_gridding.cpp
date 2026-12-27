// =============================================================================
//  tests/gs_gridding/test_review_round3_gridding.cpp — regression tests for
//  the third review round of the gridding engine:
//    A. error nugget counted once (measurement-error model, Cressie 1993
//       §3.2.1): kriging + cokriging, point + block, textbook references
//    B. equilibrated kriging / cokriging systems: results invariant to the
//       units of Z (and of the secondary variable)
//    C. ordinary cokriging independent of how a nugget is encoded
//    D. diagnostics through grid_data() / cokriging / indicator kriging
//    E. automatic local search honours min_neighbors; neighbour-count blanking
//       is counted
//    F. RBF dense cap derived from physical memory, memory need in the error
//    H. minimum curvature relative tolerance tightens for small-valued data
//    I. cross-validation exports mention failed folds; Regularized fallback
//       level; KD-tree candidate path of the neighbour search
// =============================================================================

#include "cross_val.hpp"
#include "grid_cokriging.hpp"
#include "grid_indicator.hpp"
#include "grid_kriging.hpp"
#include "grid_mincurv.hpp"
#include "grid_rbf.hpp"
#include "gridding.hpp"
#include "pipeline_core.hpp"
#include "variogram_models.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <span>
#include <string>
#include <vector>
#include <utility>

using namespace gs::gridding;
using Catch::Approx;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

VariogramModel spherical(double scale, double range, double err = 0.0, double micro = 0.0) {
    VariogramModel m;
    m.nugget_error = err;
    m.nugget_micro = micro;
    VariogramComponent c;
    c.type = VariogramModelType::Spherical;
    c.scale = scale;
    c.range = range;
    m.components.push_back(c);
    return m;
}

VariogramModel scaled_model(VariogramModel m, double s) {
    m.nugget_error *= s;
    m.nugget_micro *= s;
    for (auto& c : m.components) c.scale *= s;
    return m;
}

std::vector<PipelinePoint> scattered(std::size_t n, double phase = 0.0) {
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = std::fmod(0.7548776662466927 * static_cast<double>(i + 1) + phase, 1.0);
        const double y = std::fmod(0.5698402909980532 * static_cast<double>(i + 1) + 0.5 * phase, 1.0);
        pts.push_back(PipelinePoint{x, y, std::sin(6.0 * x) + std::cos(5.0 * y) + 0.3 * x * y});
    }
    return pts;
}

std::vector<PipelinePoint> scale_z(std::vector<PipelinePoint> pts, double a) {
    for (auto& p : pts) p.z *= a;
    return pts;
}

// Dense solve (Gaussian elimination, partial pivoting) in long double: the
// independent reference for the hand-built textbook systems below.
std::vector<long double> solve_ref(std::vector<long double> a, std::vector<long double> b) {
    const std::size_t n = b.size();
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t p = k;
        for (std::size_t i = k + 1; i < n; ++i) {
            if (std::fabs(a[i * n + k]) > std::fabs(a[p * n + k])) p = i;
        }
        REQUIRE(std::fabs(a[p * n + k]) > 0.0L);
        if (p != k) {
            for (std::size_t j = 0; j < n; ++j) std::swap(a[k * n + j], a[p * n + j]);
            std::swap(b[k], b[p]);
        }
        for (std::size_t i = k + 1; i < n; ++i) {
            const long double f = a[i * n + k] / a[k * n + k];
            for (std::size_t j = k; j < n; ++j) a[i * n + j] -= f * a[k * n + j];
            b[i] -= f * b[k];
        }
    }
    std::vector<long double> x(n);
    for (std::size_t ii = n; ii-- > 0;) {
        long double s = b[ii];
        for (std::size_t j = ii + 1; j < n; ++j) s -= a[ii * n + j] * x[j];
        x[ii] = s / a[ii * n + ii];
    }
    return x;
}

// Covariance of the structured (nugget-free) part of a model: C_W(h).
double structured_cov(const VariogramModel& m, double dx, double dy) {
    VariogramModel s = m;
    s.nugget_error = 0.0;
    s.nugget_micro = 0.0;
    return s.total_sill() - s.evaluate(dx, dy);
}

struct RefEstimate {
    double value{0.0};
    double variance{0.0};
    std::vector<double> weights;
};

// Cressie (1993) §3.2.1 measurement-error kriging written down literally:
//   Cov(Z_i, Z_j)   = C_W(h_ij) + (c_micro + c_error) delta_ij
//   Cov(Z_i, S(p0)) = C_W(h_i0) + c_micro 1[h_i0 == 0]
//   Var S(p0)       = C_W(0) + c_micro
// ordinary == true adds the unbiasedness constraint; otherwise simple kriging
// with known mean `mean`.
RefEstimate textbook_kriging(const std::vector<PipelinePoint>& pts, Point2D q,
                             const VariogramModel& m, bool ordinary, double mean = 0.0) {
    const std::size_t n = pts.size();
    const std::size_t N = n + (ordinary ? 1 : 0);
    std::vector<long double> a(N * N, 0.0L), b(N, 0.0L);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            a[i * N + j] = structured_cov(m, pts[i].x - pts[j].x, pts[i].y - pts[j].y);
        }
        a[i * N + i] += m.nugget_micro + m.nugget_error;
        const double dx = pts[i].x - q.x;
        const double dy = pts[i].y - q.y;
        b[i] = structured_cov(m, dx, dy) + ((dx == 0.0 && dy == 0.0) ? m.nugget_micro : 0.0);
        if (ordinary) {
            a[i * N + n] = 1.0L;
            a[n * N + i] = 1.0L;
        }
    }
    if (ordinary) b[n] = 1.0L;
    const auto x = solve_ref(a, b);
    RefEstimate r;
    long double v = ordinary ? 0.0L : static_cast<long double>(mean);
    long double var = structured_cov(m, 0.0, 0.0) + m.nugget_micro;
    for (std::size_t i = 0; i < n; ++i) {
        v += x[i] * (static_cast<long double>(pts[i].z) - (ordinary ? 0.0L : mean));
        r.weights.push_back(static_cast<double>(x[i]));
    }
    for (std::size_t i = 0; i < N; ++i) var -= b[i] * x[i];
    r.value = static_cast<double>(v);
    r.variance = static_cast<double>(var);
    return r;
}

GridGeometry unit_grid(std::size_t n) {
    GridGeometry g;
    g.rows = n;
    g.cols = n;
    g.xmin = 0.0;
    g.xmax = 1.0;
    g.ymin = 0.0;
    g.ymax = 1.0;
    return g;
}

std::size_t count_nodata(const Grid2D& g) {
    std::size_t c = 0;
    for (double v : g.z) {
        if (gs::core::is_nodata(v)) ++c;
    }
    return c;
}

bool any_contains(const std::vector<std::string>& msgs, const std::string& needle) {
    return std::any_of(msgs.begin(), msgs.end(),
                       [&](const std::string& s) { return s.find(needle) != std::string::npos; });
}

}  // namespace

// =============================================================================
//  A. Error nugget is counted once (measurement-error model)
// =============================================================================
TEST_CASE("Round3 A: three-point reference with an error nugget (Cressie / PyKrige values)",
          "[review3][kriging][nugget]") {
    // x = 0, 0.1, 0.3 on y = 0; z = 1, 3, 2; spherical C = 1, A = 0.4;
    // C_error = 0.5, C_micro = 0. Reference: Cressie 1993 §3.2.1 (also
    // PyKrige exact_values=False for the estimates).
    const std::vector<PipelinePoint> pts = {{0.0, 0.0, 1.0}, {0.1, 0.0, 3.0}, {0.3, 0.0, 2.0}};
    KrigingConfig cfg;
    cfg.model = spherical(1.0, 0.4, 0.5, 0.0);
    cfg.solver_mode = KrigingSolverMode::StdDev;
    auto solver = KrigingSolver::create(pts, cfg);
    REQUIRE(solver.has_value());

    auto off = solver->evaluate(Point2D{0.2, 0.0});
    REQUIRE(off.has_value());
    REQUIRE(off->valid);
    CHECK(off->value == Approx(2.248963).margin(2e-6));
    CHECK(off->variance == Approx(0.607754).margin(2e-6));
    CHECK(off->stddev == Approx(std::sqrt(0.607754)).margin(2e-6));

    auto at = solver->evaluate(Point2D{0.1, 0.0});
    REQUIRE(at.has_value());
    REQUIRE(at->valid);
    CHECK(at->value == Approx(2.384899).margin(2e-6));
    CHECK(at->variance == Approx(0.309361).margin(2e-6));

    // The same numbers from the literal textbook system.
    const auto ref_off = textbook_kriging(pts, Point2D{0.2, 0.0}, cfg.model, true);
    const auto ref_at = textbook_kriging(pts, Point2D{0.1, 0.0}, cfg.model, true);
    CHECK(off->value == Approx(ref_off.value).margin(1e-12));
    CHECK(off->variance == Approx(ref_off.variance).margin(1e-12));
    CHECK(at->value == Approx(ref_at.value).margin(1e-12));
    CHECK(at->variance == Approx(ref_at.variance).margin(1e-12));

    // With a pure error nugget the estimate is continuous through the datum
    // (the datum is smoothed, not honoured).
    auto near = solver->evaluate(Point2D{0.1 + 1e-9, 0.0});
    REQUIRE(near.has_value());
    CHECK(near->value == Approx(at->value).margin(1e-6));
    CHECK(near->variance == Approx(at->variance).margin(1e-6));
}

TEST_CASE("Round3 A: kriging with error + micro nugget matches the textbook system",
          "[review3][kriging][nugget]") {
    const auto pts = scattered(30);
    const VariogramModel model = spherical(1.3, 0.45, 0.35, 0.2);
    const std::vector<Point2D> queries = {{0.37, 0.61}, {0.05, 0.93}, {pts[4].x, pts[4].y},
                                          {pts[17].x, pts[17].y}};
    SECTION("ordinary") {
        KrigingConfig cfg;
        cfg.model = model;
        cfg.solver_mode = KrigingSolverMode::StdDev;
        auto solver = KrigingSolver::create(pts, cfg);
        REQUIRE(solver.has_value());
        for (const Point2D& q : queries) {
            auto e = solver->evaluate(q);
            REQUIRE(e.has_value());
            REQUIRE(e->valid);
            const auto ref = textbook_kriging(pts, q, model, true);
            CHECK(e->value == Approx(ref.value).margin(1e-9));
            CHECK(e->variance == Approx(ref.variance).margin(1e-9));
            REQUIRE(e->weights.size() == ref.weights.size());
            for (std::size_t i = 0; i < ref.weights.size(); ++i) {
                CHECK(e->weights[i] == Approx(ref.weights[i]).margin(1e-9));
            }
        }
    }
    SECTION("simple") {
        KrigingConfig cfg;
        cfg.model = model;
        cfg.drift = KrigingDrift::Simple;
        cfg.simple_mean = 0.4;
        cfg.solver_mode = KrigingSolverMode::StdDev;
        auto solver = KrigingSolver::create(pts, cfg);
        REQUIRE(solver.has_value());
        for (const Point2D& q : queries) {
            auto e = solver->evaluate(q);
            REQUIRE(e.has_value());
            REQUIRE(e->valid);
            const auto ref = textbook_kriging(pts, q, model, false, 0.4);
            CHECK(e->value == Approx(ref.value).margin(1e-9));
            CHECK(e->variance == Approx(ref.variance).margin(1e-9));
        }
    }
}

TEST_CASE("Round3 A: error nugget X and micro nugget X give identical off-data estimates",
          "[review3][kriging][nugget]") {
    const auto pts = scattered(40);
    const double X = 0.4;
    const std::vector<Point2D> queries = {{0.37, 0.61}, {0.11, 0.27}, {0.83, 0.52}, {0.5, 0.95}};

    auto run = [&](KrigingDrift drift, KrigingKind kind, std::size_t max_nb) {
        KrigingConfig ce;
        ce.model = spherical(1.0, 0.4, X, 0.0);
        ce.drift = drift;
        ce.kind = kind;
        ce.block_dx = 0.0173;   // quadrature nodes never coincide with a sample
        ce.block_dy = 0.0211;
        ce.max_neighbors = max_nb;
        ce.solver_mode = KrigingSolverMode::StdDev;
        KrigingConfig cm = ce;
        cm.model = spherical(1.0, 0.4, 0.0, X);
        auto se = KrigingSolver::create(pts, ce);
        auto sm = KrigingSolver::create(pts, cm);
        REQUIRE(se.has_value());
        REQUIRE(sm.has_value());
        for (const Point2D& q : queries) {
            auto ee = se->evaluate(q);
            auto em = sm->evaluate(q);
            REQUIRE(ee.has_value());
            REQUIRE(em.has_value());
            REQUIRE(ee->valid);
            REQUIRE(em->valid);
            CHECK(ee->value == Approx(em->value).margin(1e-11));
            REQUIRE(ee->weights.size() == em->weights.size());
            for (std::size_t i = 0; i < ee->weights.size(); ++i) {
                CHECK(ee->weights[i] == Approx(em->weights[i]).margin(1e-11));
            }
            if (kind == KrigingKind::Point) {
                // Only the target differs: noise-free S (error) vs S incl. the
                // micro-structure, so the variances differ by exactly X.
                CHECK(em->variance - ee->variance == Approx(X).margin(1e-10));
            } else {
                // 3x3 Gauss block: the zero-lag term is X * sum_a w_a^2.
                const Gauss3Rule r = gauss3_rule();
                double s2 = 0.0;
                for (double a : r.weights) {
                    for (double b : r.weights) s2 += (a / 2.0) * (b / 2.0) * (a / 2.0) * (b / 2.0);
                }
                CHECK(em->variance - ee->variance == Approx(X * s2).margin(1e-10));
            }
        }
    };
    SECTION("ordinary point global") { run(KrigingDrift::Ordinary, KrigingKind::Point, 0); }
    SECTION("ordinary point local") { run(KrigingDrift::Ordinary, KrigingKind::Point, 12); }
    SECTION("linear drift point") { run(KrigingDrift::Linear, KrigingKind::Point, 0); }
    SECTION("simple point") { run(KrigingDrift::Simple, KrigingKind::Point, 0); }
    SECTION("ordinary block") { run(KrigingDrift::Ordinary, KrigingKind::Block, 0); }

    // At a datum the two encodings differ by design: the micro nugget honours
    // the datum exactly, the error nugget smooths it.
    KrigingConfig ce;
    ce.model = spherical(1.0, 0.4, X, 0.0);
    KrigingConfig cm;
    cm.model = spherical(1.0, 0.4, 0.0, X);
    auto ee = solve_kriging_node(pts, Point2D{pts[7].x, pts[7].y}, ce);
    auto em = solve_kriging_node(pts, Point2D{pts[7].x, pts[7].y}, cm);
    REQUIRE(ee.has_value());
    REQUIRE(em.has_value());
    CHECK(em->value == Approx(pts[7].z).margin(1e-9));
    CHECK(std::fabs(ee->value - pts[7].z) > 1e-4);
}

TEST_CASE("Round3 A: block kriging with a sample on a quadrature node drops the error nugget",
          "[review3][kriging][nugget][block]") {
    // The block centre is a quadrature node (weight 16/81); a sample there is
    // at zero lag from that node.
    auto pts = scattered(20);
    pts.push_back(PipelinePoint{0.5, 0.5, 1.25});
    const double e = 0.3;
    KrigingConfig cfg;
    cfg.model = spherical(1.0, 0.4, e, 0.1);
    cfg.kind = KrigingKind::Block;
    cfg.block_dx = 0.05;
    cfg.block_dy = 0.04;
    cfg.solver_mode = KrigingSolverMode::StdDev;
    auto est = solve_kriging_node(pts, Point2D{0.5, 0.5}, cfg);
    REQUIRE(est.has_value());
    REQUIRE(est->valid);

    // Hand-built block system: data covariance with C(0) on the diagonal,
    // quadrature-averaged target covariance (zero lag: C(0) - C_error).
    const std::size_t n = pts.size();
    const std::size_t N = n + 1;
    const double c0 = cfg.model.total_sill();
    const Gauss3Rule r = gauss3_rule();
    std::vector<double> qx, qy, qw;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            qx.push_back(0.5 + r.nodes[static_cast<std::size_t>(i)] * cfg.block_dx * 0.5);
            qy.push_back(0.5 + r.nodes[static_cast<std::size_t>(j)] * cfg.block_dy * 0.5);
            qw.push_back(r.weights[static_cast<std::size_t>(i)] / 2.0 *
                         r.weights[static_cast<std::size_t>(j)] / 2.0);
        }
    }
    auto target_cov = [&](double dx, double dy) {
        return c0 - cfg.model.evaluate(dx, dy) - ((dx == 0.0 && dy == 0.0) ? e : 0.0);
    };
    std::vector<long double> a(N * N, 0.0L), b(N, 0.0L);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            a[i * N + j] = (i == j) ? c0
                                    : c0 - cfg.model.evaluate(pts[i].x - pts[j].x,
                                                              pts[i].y - pts[j].y);
        }
        a[i * N + n] = 1.0L;
        a[n * N + i] = 1.0L;
        for (std::size_t q = 0; q < 9; ++q) {
            b[i] += qw[q] * target_cov(pts[i].x - qx[q], pts[i].y - qy[q]);
        }
    }
    b[n] = 1.0L;
    const auto x = solve_ref(a, b);
    long double value = 0.0L, var = 0.0L;
    for (std::size_t qa = 0; qa < 9; ++qa) {
        for (std::size_t qb = 0; qb < 9; ++qb) {
            var += qw[qa] * qw[qb] * target_cov(qx[qa] - qx[qb], qy[qa] - qy[qb]);
        }
    }
    for (std::size_t i = 0; i < n; ++i) value += x[i] * pts[i].z;
    for (std::size_t i = 0; i < N; ++i) var -= b[i] * x[i];
    CHECK(est->value == Approx(static_cast<double>(value)).margin(1e-10));
    CHECK(est->variance == Approx(static_cast<double>(var)).margin(1e-10));
}

TEST_CASE("Round3 A: cokriging counts the error nuggets once", "[review3][cokriging][nugget]") {
    const auto pz = scattered(14);
    auto pu = scattered(22, 0.37);
    for (auto& p : pu) p.z = 0.6 * p.z + 0.2 * std::sin(9.0 * p.x);
    pu.push_back(PipelinePoint{pz[3].x, pz[3].y, 0.77});   // collocated secondary sample

    const double X = 0.3, Y = 0.25;
    auto make_cfg = [&](bool as_error, CokrigingType type) {
        CokrigingConfig c;
        c.model_zz = as_error ? spherical(1.0, 0.5, X, 0.0) : spherical(1.0, 0.5, 0.0, X);
        c.model_uu = as_error ? spherical(0.8, 0.5, Y, 0.0) : spherical(0.8, 0.5, 0.0, Y);
        c.model_zu = spherical(0.5, 0.5);
        c.type = type;
        c.solver_mode = CokrigingSolverMode::StdDev;
        return c;
    };

    for (CokrigingType type : {CokrigingType::Simple, CokrigingType::Ordinary,
                               CokrigingType::TraditionalOrdinary}) {
        CAPTURE(static_cast<int>(type));
        const CokrigingConfig ce = make_cfg(true, type);
        const CokrigingConfig cm = make_cfg(false, type);
        auto se = CokrigingSolver::create(pz, pu, ce);
        auto sm = CokrigingSolver::create(pz, pu, cm);
        REQUIRE(se.has_value());
        REQUIRE(sm.has_value());

        // Off-data: the error / micro encodings give the same estimate, and
        // the target variances differ by exactly the primary nugget.
        for (const Point2D q : {Point2D{0.37, 0.61}, Point2D{0.81, 0.13}}) {
            auto ee = se->evaluate(q);
            auto em = sm->evaluate(q);
            REQUIRE(ee.has_value());
            REQUIRE(em.has_value());
            REQUIRE(ee->valid);
            REQUIRE(em->valid);
            CHECK(ee->value == Approx(em->value).margin(1e-10));
            CHECK(em->variance - ee->variance == Approx(X).margin(1e-10));
        }

        // Hand-built textbook system at a primary datum (which also has a
        // collocated secondary sample), error-nugget encoding:
        //   diag(ZZ) = C_W,ZZ(0) + X, diag(UU) = C_W,UU(0) + Y,
        //   c_Z0 = C_W,ZZ(h) (no nugget at zero lag), C_self = C_W,ZZ(0).
        const Point2D q{pz[3].x, pz[3].y};
        const std::size_t nz = pz.size(), nu = pu.size();
        const std::size_t p = cokriging_constraint_count(type);
        const std::size_t N = nz + nu + p;
        std::vector<long double> a(N * N, 0.0L), b(N, 0.0L);
        for (std::size_t i = 0; i < nz; ++i) {
            for (std::size_t j = 0; j < nz; ++j) {
                a[i * N + j] = structured_cov(ce.model_zz, pz[i].x - pz[j].x, pz[i].y - pz[j].y);
            }
            a[i * N + i] += X;
            for (std::size_t k = 0; k < nu; ++k) {
                const double c = structured_cov(ce.model_zu, pz[i].x - pu[k].x, pz[i].y - pu[k].y);
                a[i * N + (nz + k)] = c;
                a[(nz + k) * N + i] = c;
            }
            b[i] = structured_cov(ce.model_zz, pz[i].x - q.x, pz[i].y - q.y);
        }
        for (std::size_t k = 0; k < nu; ++k) {
            for (std::size_t l = 0; l < nu; ++l) {
                a[(nz + k) * N + (nz + l)] =
                    structured_cov(ce.model_uu, pu[k].x - pu[l].x, pu[k].y - pu[l].y);
            }
            a[(nz + k) * N + (nz + k)] += Y;
            b[nz + k] = structured_cov(ce.model_zu, q.x - pu[k].x, q.y - pu[k].y);
        }
        if (p == 1) {
            for (std::size_t i = 0; i < nz + nu; ++i) {
                a[i * N + (nz + nu)] = 1.0L;
                a[(nz + nu) * N + i] = 1.0L;
            }
            b[nz + nu] = 1.0L;
        } else if (p == 2) {
            for (std::size_t i = 0; i < nz; ++i) {
                a[i * N + (nz + nu)] = 1.0L;
                a[(nz + nu) * N + i] = 1.0L;
            }
            for (std::size_t k = 0; k < nu; ++k) {
                a[(nz + k) * N + (nz + nu + 1)] = 1.0L;
                a[(nz + nu + 1) * N + (nz + k)] = 1.0L;
            }
            b[nz + nu] = 1.0L;
        }
        const auto x = solve_ref(a, b);
        long double mz = 0.0L, mu = 0.0L;
        if (type == CokrigingType::Simple) {
            for (const auto& s : pz) mz += s.z;
            for (const auto& s : pu) mu += s.z;
            mz /= static_cast<long double>(nz);
            mu /= static_cast<long double>(nu);
        }
        long double value = mz;
        long double var = structured_cov(ce.model_zz, 0.0, 0.0);
        for (std::size_t i = 0; i < nz; ++i) value += x[i] * (pz[i].z - mz);
        for (std::size_t k = 0; k < nu; ++k) value += x[nz + k] * (pu[k].z - mu);
        for (std::size_t i = 0; i < N; ++i) var -= b[i] * x[i];

        auto at = se->evaluate(q);
        REQUIRE(at.has_value());
        REQUIRE(at->valid);
        CHECK(at->value == Approx(static_cast<double>(value)).margin(1e-9));
        CHECK(at->variance == Approx(static_cast<double>(var)).margin(1e-9));
        // Smoothing: the datum is not reproduced with an error nugget ...
        CHECK(std::fabs(at->value - pz[3].z) > 1e-4);
        // ... but it is with the micro-nugget encoding.
        auto at_m = sm->evaluate(q);
        REQUIRE(at_m.has_value());
        CHECK(at_m->value == Approx(pz[3].z).margin(1e-9));
    }
}

// =============================================================================
//  B. Scale invariance (equilibrated systems)
// =============================================================================
TEST_CASE("Round3 B: kriging is invariant to the units of Z", "[review3][kriging][scale]") {
    const auto pts = scattered(120);
    const GridGeometry geom = unit_grid(9);
    const VariogramModel base_model = spherical(1.0, 0.4, 0.05, 0.02);

    struct Variant {
        KrigingDrift drift;
        std::size_t max_nb;
    };
    const Variant variants[] = {{KrigingDrift::Ordinary, 12}, {KrigingDrift::Ordinary, 0},
                                {KrigingDrift::Linear, 16},   {KrigingDrift::Quadratic, 24},
                                {KrigingDrift::Simple, 12}};
    for (const Variant& v : variants) {
        CAPTURE(static_cast<int>(v.drift), v.max_nb);
        auto run = [&](double s, Grid2D& values, Grid2D& stddev, KrigingGridStats& stats) {
            KrigingConfig cfg;
            cfg.model = scaled_model(base_model, s);
            cfg.drift = v.drift;
            cfg.max_neighbors = v.max_nb;
            if (v.drift == KrigingDrift::Simple) cfg.simple_mean = 0.25 * std::sqrt(s);
            const auto data = scale_z(pts, std::sqrt(s));
            auto g = grid_kriging(data, geom, cfg, nullptr, &stats);
            REQUIRE(g.has_value());
            auto sd = grid_kriging_stddev(data, geom, cfg, nullptr, nullptr);
            REQUIRE(sd.has_value());
            values = std::move(*g);
            stddev = std::move(*sd);
        };
        Grid2D base_v, base_sd;
        KrigingGridStats base_stats;
        run(1.0, base_v, base_sd, base_stats);
        REQUIRE(count_nodata(base_v) == 0);
        REQUIRE(base_stats.warning_count() == 0);

        // Powers of four scale sqrt(S) and S exactly, and the equilibration is
        // a power of two: the scaled runs are bit-identical up to the factor.
        for (int k : {-27, -9, 9, 20}) {
            const double s = std::ldexp(1.0, 2 * k);       // 5.6e-17 .. 1.1e12
            CAPTURE(s);
            Grid2D gv, gsd;
            KrigingGridStats st;
            run(s, gv, gsd, st);
            CHECK(count_nodata(gv) == 0);
            CHECK(st.warning_count() == 0);
            const double a = std::sqrt(s);
            bool exact = true;
            for (std::size_t i = 0; i < gv.z.size(); ++i) {
                if (gv.z[i] != base_v.z[i] * a || gsd.z[i] != base_sd.z[i] * a) exact = false;
            }
            CHECK(exact);
        }
        // Arbitrary scales (the finding: sill >= 3e7 or <= 1e-14 blanked the grid).
        for (double s : {1e-16, 1e-14, 3e-7, 3e7, 1e12}) {
            CAPTURE(s);
            Grid2D gv, gsd;
            KrigingGridStats st;
            run(s, gv, gsd, st);
            CHECK(count_nodata(gv) == 0);
            CHECK(st.warning_count() == 0);
            const double a = std::sqrt(s);
            double worst = 0.0, worst_sd = 0.0;
            for (std::size_t i = 0; i < gv.z.size(); ++i) {
                worst = std::max(worst, std::fabs(gv.z[i] / a - base_v.z[i]));
                worst_sd = std::max(worst_sd, std::fabs(gsd.z[i] / a - base_sd.z[i]));
            }
            CHECK(worst < 1e-8);
            CHECK(worst_sd < 1e-8);
        }
    }
}

TEST_CASE("Round3 B: unbounded variograms and Lagrange multipliers scale correctly",
          "[review3][kriging][scale]") {
    const auto pts = scattered(40);
    VariogramModel lin;
    VariogramComponent c;
    c.type = VariogramModelType::Linear;
    c.scale = 1.0;
    c.range = 1.0;
    lin.components.push_back(c);

    KrigingConfig base;
    base.model = lin;
    base.solver_mode = KrigingSolverMode::StdDev;
    auto e0 = solve_kriging_node(pts, Point2D{0.41, 0.33}, base);
    REQUIRE(e0.has_value());
    REQUIRE(e0->valid);

    const double s = 1e10;
    KrigingConfig big = base;
    big.model = scaled_model(lin, s);
    auto e1 = solve_kriging_node(scale_z(pts, std::sqrt(s)), Point2D{0.41, 0.33}, big);
    REQUIRE(e1.has_value());
    REQUIRE(e1->valid);
    CHECK(e1->value / std::sqrt(s) == Approx(e0->value).margin(1e-9));
    CHECK(e1->variance / s == Approx(e0->variance).margin(1e-9));
    REQUIRE(e1->lagrange.size() == 1);
    CHECK(e1->lagrange[0] / s == Approx(e0->lagrange[0]).margin(1e-9));
    // sigma^2 = C_self - w^T c0 - mu with the reported (unscaled) multiplier.
    double check = 0.0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        check -= e1->weights[i] * kriging_covariance(big.model, pts[i].x - 0.41, pts[i].y - 0.33);
    }
    check -= e1->lagrange[0];
    CHECK(e1->variance / s == Approx(check / s).margin(1e-9));
}

TEST_CASE("Round3 B: cokriging is invariant to the units of both variables",
          "[review3][cokriging][scale]") {
    const auto pz = scattered(30);
    auto pu = scattered(60, 0.41);
    for (auto& p : pu) p.z = 0.7 * p.z + 0.1;
    const GridGeometry geom = unit_grid(7);

    auto run = [&](CokrigingType type, std::size_t max_nb, double sz, double su, Grid2D& out,
                   Grid2D& sd, KrigingGridStats& stats) {
        // z -> sqrt(sz) z, u -> sqrt(su) u: C_ZZ * sz, C_UU * su, C_ZU * sqrt(sz su).
        CokrigingConfig cfg;
        cfg.model_zz = scaled_model(spherical(1.0, 0.5, 0.03, 0.02), sz);
        cfg.model_uu = scaled_model(spherical(0.8, 0.5, 0.02, 0.01), su);
        cfg.model_zu = scaled_model(spherical(0.5, 0.5), std::sqrt(sz * su));
        cfg.type = type;
        cfg.max_neighbors = max_nb;
        const auto dz = scale_z(pz, std::sqrt(sz));
        const auto du = scale_z(pu, std::sqrt(su));
        auto g = grid_cokriging(dz, du, geom, cfg, nullptr, &stats);
        REQUIRE(g.has_value());
        auto s = grid_cokriging_stddev(dz, du, geom, cfg, nullptr, nullptr);
        REQUIRE(s.has_value());
        out = std::move(*g);
        sd = std::move(*s);
    };

    for (CokrigingType type : {CokrigingType::Simple, CokrigingType::Ordinary,
                               CokrigingType::TraditionalOrdinary}) {
        for (std::size_t max_nb : {std::size_t{0}, std::size_t{8}}) {
            CAPTURE(static_cast<int>(type), max_nb);
            Grid2D base, base_sd;
            KrigingGridStats base_stats;
            run(type, max_nb, 1.0, 1.0, base, base_sd, base_stats);
            REQUIRE(count_nodata(base) == 0);
            REQUIRE(base_stats.warning_count() == 0);

            // Common unit change of both variables: every type scales exactly.
            for (double s : {1e-16, 1e-9, 3e7, 1e12}) {
                CAPTURE(s);
                Grid2D g, sd;
                KrigingGridStats st;
                run(type, max_nb, s, s, g, sd, st);
                CHECK(count_nodata(g) == 0);
                CHECK(st.warning_count() == 0);
                double worst = 0.0, worst_sd = 0.0;
                for (std::size_t i = 0; i < g.z.size(); ++i) {
                    worst = std::max(worst, std::fabs(g.z[i] / std::sqrt(s) - base.z[i]));
                    worst_sd = std::max(worst_sd, std::fabs(sd.z[i] / std::sqrt(s) - base_sd.z[i]));
                }
                CHECK(worst < 1e-8);
                CHECK(worst_sd < 1e-8);
            }

            // Very different units for the secondary variable. Simple and
            // Traditional Ordinary cokriging of Z do not depend on the units
            // of U at all; single-constraint Ordinary cokriging does (its
            // constraint mixes the two variables) but must still be solvable.
            for (double su : {1e-12, 1e12}) {
                CAPTURE(su);
                Grid2D g, sd;
                KrigingGridStats st;
                run(type, max_nb, 1.0, su, g, sd, st);
                CHECK(count_nodata(g) == 0);
                CHECK(st.singular_nodes == 0);
                if (type != CokrigingType::Ordinary) {
                    CHECK(st.warning_count() == 0);
                    double worst = 0.0, worst_sd = 0.0;
                    for (std::size_t i = 0; i < g.z.size(); ++i) {
                        worst = std::max(worst, std::fabs(g.z[i] - base.z[i]));
                        worst_sd = std::max(worst_sd, std::fabs(sd.z[i] - base_sd.z[i]));
                    }
                    CHECK(worst < 1e-7);
                    CHECK(worst_sd < 1e-7);
                }
            }
        }
    }
}

// =============================================================================
//  C. Ordinary cokriging does not depend on the nugget encoding
// =============================================================================
TEST_CASE("Round3 C: cokriging result is independent of the nugget encoding",
          "[review3][cokriging][nugget]") {
    const auto pz = scattered(25);
    auto pu = scattered(40, 0.23);
    for (auto& p : pu) p.z = 0.5 * p.z + 1.0;

    auto with_micro = [](double scale, double nug) { return spherical(scale, 0.5, 0.0, nug); };
    auto with_component = [](double scale, double nug) {
        VariogramModel m = spherical(scale, 0.5);
        VariogramComponent n;
        n.type = VariogramModelType::Nugget;
        n.scale = nug;
        m.components.push_back(n);
        return m;
    };

    for (CokrigingType type : {CokrigingType::Simple, CokrigingType::Ordinary,
                               CokrigingType::TraditionalOrdinary}) {
        CAPTURE(static_cast<int>(type));
        CokrigingConfig a;
        a.model_zz = with_micro(1.0, 0.3);
        a.model_uu = with_micro(0.8, 0.2);
        a.model_zu = with_micro(0.5, 0.1);
        a.type = type;
        a.solver_mode = CokrigingSolverMode::StdDev;
        CokrigingConfig b = a;
        b.model_zz = with_component(1.0, 0.3);
        b.model_uu = with_component(0.8, 0.2);
        b.model_zu = with_component(0.5, 0.1);
        REQUIRE(validate_cokriging_config(a).has_value());
        REQUIRE(validate_cokriging_config(b).has_value());

        auto sa = CokrigingSolver::create(pz, pu, a);
        auto sb = CokrigingSolver::create(pz, pu, b);
        REQUIRE(sa.has_value());
        REQUIRE(sb.has_value());
        for (const Point2D q : {Point2D{0.37, 0.61}, Point2D{0.9, 0.2}, Point2D{pz[5].x, pz[5].y}}) {
            auto ea = sa->evaluate(q);
            auto eb = sb->evaluate(q);
            REQUIRE(ea.has_value());
            REQUIRE(eb.has_value());
            REQUIRE(ea->valid);
            REQUIRE(eb->valid);
            // Before the fix Ordinary differed by ~0.9 here.
            CHECK(ea->value == Approx(eb->value).margin(1e-10));
            CHECK(ea->variance == Approx(eb->variance).margin(1e-10));
        }
    }

    // The Cauchy-Schwarz check uses the same C(0) for every type.
    CokrigingConfig ck;
    ck.model_zz = with_component(1.0, 0.3);
    ck.model_uu = with_component(1.0, 0.3);
    ck.model_zu = spherical(1.2, 0.4);        // |1.2| <= sqrt(1.3 * 1.3)
    for (CokrigingType type : {CokrigingType::Simple, CokrigingType::Ordinary,
                               CokrigingType::TraditionalOrdinary}) {
        ck.type = type;
        CHECK(validate_cokriging_config(ck).has_value());
    }
    ck.model_zu = spherical(1.4, 0.4);        // violates it for every type
    for (CokrigingType type : {CokrigingType::Simple, CokrigingType::Ordinary,
                               CokrigingType::TraditionalOrdinary}) {
        ck.type = type;
        CHECK_FALSE(validate_cokriging_config(ck).has_value());
    }
    CHECK(cokriging_covariance(ck.model_zz, 0.0, 0.0) == Approx(1.3));
}

// =============================================================================
//  D. Diagnostics surfaced through grid_data(), cokriging, indicator kriging
// =============================================================================
TEST_CASE("Round3 D: grid_data reports the automatic local search and fallbacks",
          "[review3][diagnostics]") {
    const auto pts = scattered(200);
    const GridGeometry geom = unit_grid(8);

    SECTION("kriging") {
        GriddingOptions opt;
        opt.method = GriddingMethod::Kriging;
        opt.kriging.model = spherical(1.0, 0.4);
        opt.kriging.global_max_samples = 50;
        opt.kriging.auto_local_neighbors = 16;

        GriddingDiagnostics diag;
        auto g = grid_data(pts, geom, opt, nullptr, &diag);
        REQUIRE(g.has_value());
        CHECK(diag.has_kriging_stats);
        CHECK(diag.kriging.auto_local);
        CHECK(diag.kriging.effective_max_neighbors == 16);
        CHECK(diag.kriging.sample_count == 200);
        CHECK(diag.kriging.total_nodes == 64);
        REQUIRE(diag.has_warnings());
        CHECK(any_contains(diag.warnings, "automatic local search"));
        CHECK(any_contains(diag.warnings, "16 nearest"));

        // The legacy signatures still work and return the same grid.
        auto legacy = grid_data(pts, geom, opt);
        REQUIRE(legacy.has_value());
        CHECK(legacy->z == g->z);
        JobContext job;
        auto legacy_ref = grid_data(pts, geom, opt, job);
        REQUIRE(legacy_ref.has_value());
        CHECK(legacy_ref->z == g->z);
        GriddingDiagnostics diag_ref;
        auto with_ref = grid_data(pts, geom, opt, job, diag_ref);
        REQUIRE(with_ref.has_value());
        CHECK(diag_ref.kriging.auto_local);

        // Opting into the global solve: different result, no warning.
        opt.kriging.allow_large_global = true;
        GriddingDiagnostics diag_g;
        auto gg = grid_data(pts, geom, opt, nullptr, &diag_g);
        REQUIRE(gg.has_value());
        CHECK(diag_g.has_kriging_stats);
        CHECK_FALSE(diag_g.kriging.auto_local);
        CHECK_FALSE(diag_g.has_warnings());
        CHECK(gg->z != g->z);
    }

    SECTION("cokriging") {
        auto pu = scattered(120, 0.31);
        GriddingOptions opt;
        opt.method = GriddingMethod::Cokriging;
        opt.secondary_samples = pu;
        opt.cokriging.model_zz = spherical(1.0, 0.5);
        opt.cokriging.model_uu = spherical(1.0, 0.5);
        opt.cokriging.model_zu = spherical(0.6, 0.5);
        opt.cokriging.global_max_samples = 100;
        opt.cokriging.auto_local_neighbors = 10;
        GriddingDiagnostics diag;
        auto g = grid_data(pts, geom, opt, nullptr, &diag);
        REQUIRE(g.has_value());
        CHECK(diag.has_kriging_stats);
        CHECK(diag.kriging.auto_local);
        CHECK(diag.kriging.effective_max_neighbors == 10);
        CHECK(diag.kriging.sample_count == 320);
        CHECK(any_contains(diag.warnings, "cokriging"));
        CHECK(any_contains(diag.warnings, "automatic local search"));
    }

    SECTION("indicator kriging") {
        IndicatorKrigingConfig ik;
        ik.cutoffs = {0.2, 0.9};
        ik.default_model = spherical(0.25, 0.4);
        ik.global_max_samples = 50;
        ik.auto_local_neighbors = 12;

        auto full = grid_indicator_kriging_full(pts, geom, ik);
        REQUIRE(full.has_value());
        CHECK(full->stats.auto_local);
        CHECK(full->stats.effective_max_neighbors == 12);
        CHECK(full->stats.total_nodes == 2 * 64);     // summed over the cutoffs
        CHECK(any_contains(full->warnings, "indicator kriging"));
        CHECK(any_contains(full->warnings, "automatic local search"));

        KrigingGridStats st;
        auto single = grid_indicator_kriging(pts, geom, ik, nullptr, &st);
        REQUIRE(single.has_value());
        CHECK(st.auto_local);

        GriddingOptions opt;
        opt.method = GriddingMethod::IndicatorKriging;
        opt.indicator = ik;
        GriddingDiagnostics diag;
        auto g = grid_data(pts, geom, opt, nullptr, &diag);
        REQUIRE(g.has_value());
        CHECK(diag.kriging.auto_local);
        CHECK(any_contains(diag.warnings, "automatic local search"));

        // allow_large_global is forwarded.
        ik.allow_large_global = true;
        auto global = grid_indicator_kriging_full(pts, geom, ik);
        REQUIRE(global.has_value());
        CHECK_FALSE(global->stats.auto_local);
        CHECK(global->warnings.empty());
    }

    SECTION("minimum curvature convergence") {
        GriddingOptions opt;
        opt.method = GriddingMethod::MinimumCurvature;
        opt.mincurv.threads = 1;
        opt.mincurv.max_iterations = 2;     // cannot converge
        opt.mincurv.multi_lattice = false;
        GriddingDiagnostics diag;
        auto g = grid_data(pts, unit_grid(21), opt, nullptr, &diag);
        REQUIRE(g.has_value());
        CHECK(diag.has_mincurv_stats);
        CHECK_FALSE(diag.mincurv_converged);
        CHECK(any_contains(diag.warnings, "not converged"));
        CHECK_FALSE(diag.has_kriging_stats);
    }

    SECTION("methods without diagnostics leave it empty") {
        GriddingOptions opt;
        opt.method = GriddingMethod::InverseDistance;
        GriddingDiagnostics diag;
        diag.warnings.push_back("stale");
        auto g = grid_data(pts, geom, opt, nullptr, &diag);
        REQUIRE(g.has_value());
        CHECK_FALSE(diag.has_warnings());
        CHECK_FALSE(diag.has_kriging_stats);
    }
}

// =============================================================================
//  E. min_neighbors vs. the automatic local search; neighbour-count blanking
// =============================================================================
TEST_CASE("Round3 E: automatic local search never uses fewer than min_neighbors",
          "[review3][kriging][neighbors]") {
    const auto pts = scattered(200);
    const GridGeometry geom = unit_grid(8);
    KrigingConfig cfg;
    cfg.model = spherical(1.0, 0.4);
    cfg.global_max_samples = 50;
    cfg.auto_local_neighbors = 8;
    cfg.min_neighbors = 20;             // > auto_local_neighbors: used to blank the grid

    KrigingGridStats stats;
    auto g = grid_kriging(pts, geom, cfg, nullptr, &stats);
    REQUIRE(g.has_value());
    CHECK(count_nodata(*g) == 0);
    CHECK(stats.auto_local);
    CHECK(stats.effective_max_neighbors == 20);
    CHECK(stats.min_neighbors_required == 20);
    CHECK(stats.insufficient_neighbor_nodes == 0);
    auto est = KrigingSolver::create(pts, cfg);
    REQUIRE(est.has_value());
    auto e = est->evaluate(Point2D{0.5, 0.5});
    REQUIRE(e.has_value());
    CHECK(e->weights.size() == 20);

    // An explicit max_neighbors below min_neighbors could only blank every
    // node: it is rejected as a configuration error (it used to grid an
    // all-NoData result with a warning). See also test_review_round4_gridding.
    KrigingConfig bad;
    bad.model = spherical(1.0, 0.4);
    bad.max_neighbors = 4;
    bad.min_neighbors = 8;
    KrigingGridStats bad_stats;
    auto blank = grid_kriging(pts, geom, bad, nullptr, &bad_stats);
    REQUIRE_FALSE(blank.has_value());
    CHECK(blank.error().code == ErrorCode::InvalidArgument);
    CHECK(blank.error().message.find("max_neighbors (4)") != std::string::npos);
    CHECK(blank.error().message.find("min_neighbors (8)") != std::string::npos);
    // The warning text for hand-built stats of that shape is unchanged.
    bad_stats = KrigingGridStats{};
    bad_stats.effective_max_neighbors = 4;
    bad_stats.min_neighbors_required = 8;
    bad_stats.insufficient_neighbor_nodes = 64;
    bad_stats.total_nodes = 64;
    const auto msgs = kriging_stats_warnings(bad_stats);
    REQUIRE(msgs.size() == 1);
    CHECK(msgs[0].find("max_neighbors (4)") != std::string::npos);
    CHECK(msgs[0].find("(8)") != std::string::npos);

    // Ordinary search-radius blanking is counted but is not a warning.
    KrigingConfig radius;
    radius.model = spherical(1.0, 0.4);
    radius.search_radius = 0.2;
    GridGeometry wide = unit_grid(8);
    wide.xmax = 3.0;                    // most of the grid is far from the data
    KrigingGridStats r_stats;
    auto partial = grid_kriging(pts, wide, radius, nullptr, &r_stats);
    REQUIRE(partial.has_value());
    CHECK(r_stats.insufficient_neighbor_nodes > 0);
    CHECK(r_stats.insufficient_neighbor_nodes < r_stats.total_nodes);
    CHECK(r_stats.insufficient_neighbor_nodes == count_nodata(*partial));
    CHECK(r_stats.warning_count() == 0);
    CHECK(kriging_stats_warnings(r_stats).empty());

    // ... unless it blanks the whole grid.
    GridGeometry far = unit_grid(4);
    far.xmin = 10.0;
    far.xmax = 11.0;
    KrigingGridStats f_stats;
    auto none = grid_kriging(pts, far, radius, nullptr, &f_stats);
    REQUIRE(none.has_value());
    CHECK(f_stats.insufficient_neighbor_nodes == 16);
    CHECK(any_contains(kriging_stats_warnings(f_stats), "every node is NoData"));
}

// =============================================================================
//  F. RBF dense cap follows the physical memory
// =============================================================================
TEST_CASE("Round3 F: RBF dense-size cap is derived from physical memory",
          "[review3][rbf][scale]") {
    constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;
    CHECK(rbf_dense_memory_bytes(0) == 0);
    CHECK(rbf_dense_memory_bytes(10000) == 1600000000ull);
    CHECK(rbf_dense_memory_bytes(static_cast<std::size_t>(-1)) ==
          std::numeric_limits<std::uint64_t>::max());

    CHECK(rbf_auto_max_dense_samples(8 * kGiB) == 16384);
    CHECK(rbf_auto_max_dense_samples(32 * kGiB) == 32768);
    CHECK(rbf_auto_max_dense_samples(128 * kGiB) == 65536);
    CHECK(rbf_auto_max_dense_samples(8 * kGiB, 0.25) < 16384);
    CHECK(rbf_auto_max_dense_samples(8 * kGiB, 0.0) == 10000);      // invalid fraction
    // The cap always fits its own budget.
    for (std::uint64_t ram : {1 * kGiB, 3 * kGiB, 12 * kGiB, 48 * kGiB}) {
        const std::size_t cap = rbf_auto_max_dense_samples(ram);
        CHECK(rbf_dense_memory_bytes(cap) <= ram / 2);
        CHECK(rbf_dense_memory_bytes(cap + 1) > ram / 2);
    }
    // This machine: some positive cap.
    CHECK(rbf_auto_max_dense_samples() >= 1);

    // The default is the automatic cap, and small systems still fit.
    RbfConfig cfg;
    CHECK(cfg.max_dense_samples == kRbfDenseSamplesAuto);
    CHECK(fit_rbf(scattered(30), cfg).has_value());

    // An explicit cap is kept, and the error states the memory need.
    cfg.max_dense_samples = 10;
    auto m = fit_rbf(scattered(20), cfg);
    REQUIRE_FALSE(m.has_value());
    CHECK(m.error().code == ErrorCode::InvalidArgument);
    CHECK(m.error().detail.find("samples=20") != std::string::npos);
    CHECK(m.error().detail.find("MiB") != std::string::npos);
    CHECK(m.error().detail.find("max_dense_samples=10") != std::string::npos);

    cfg.max_dense_samples = 0;      // no cap
    CHECK(fit_rbf(scattered(20), cfg).has_value());
}

// =============================================================================
//  H. Minimum curvature relative tolerance
// =============================================================================
TEST_CASE("Round3 H: mincurv relative tolerance tightens for small-valued data",
          "[review3][mincurv]") {
    auto make = [](double amp) {
        std::vector<PipelinePoint> pts;
        for (int i = 0; i < 40; ++i) {
            const double x = std::fmod(0.7548776662466927 * (i + 1), 1.0) * 10.0;
            const double y = std::fmod(0.5698402909980532 * (i + 1), 1.0) * 10.0;
            pts.push_back(PipelinePoint{x, y, amp * std::sin(0.6 * x) * std::cos(0.5 * y)});
        }
        return pts;
    };
    JobContext job;
    auto run = [&](double amp, bool relative, double tolerance) {
        MinCurvatureConfig cfg;
        cfg.geom = GridGeometry{31, 31, 0.0, 10.0, 0.0, 10.0};
        cfg.threads = 1;
        cfg.max_iterations = 20000;
        cfg.relative_tolerance = relative;
        cfg.tolerance = tolerance;
        auto r = grid_minimum_curvature(make(amp), cfg, job);
        REQUIRE(r.has_value());
        return *r;
    };

    // Default (flag off): the absolute tolerance, whatever the data range.
    const double tol = MinCurvatureConfig{}.tolerance;
    for (double amp : {1e-3, 1.0, 1e3}) {
        CHECK(run(amp, false, tol).effective_tolerance == tol);
    }

    // Flag on: the threshold is a fraction of the data range, so the three
    // data sets (identical up to a factor) take the same iterations and reach
    // the same relative accuracy.
    const auto small = run(1e-3, true, tol);
    const auto unit = run(1.0, true, tol);
    const auto large = run(1e3, true, tol);
    CHECK(small.effective_tolerance < 1e-2 * tol);
    CHECK(small.effective_tolerance > 0.0);
    CHECK(large.effective_tolerance > 1e2 * tol);
    CHECK(small.effective_tolerance / 1e-3 == Approx(unit.effective_tolerance).epsilon(1e-6));
    CHECK(large.effective_tolerance / 1e3 == Approx(unit.effective_tolerance).epsilon(1e-6));
    CHECK(small.converged);
    CHECK(std::abs(small.iterations - unit.iterations) <= unit.iterations / 10 + 2);
    CHECK(std::abs(large.iterations - unit.iterations) <= unit.iterations / 10 + 2);

    // Small-valued data: the absolute tolerance stops far too early, the
    // relative one is close to a tightly converged reference.
    const auto loose = run(1e-3, false, tol);
    const auto ref = run(1e-3, false, 1e-12);
    double err_abs = 0.0, err_rel = 0.0;
    for (std::size_t i = 0; i < ref.grid.z.size(); ++i) {
        err_abs = std::max(err_abs, std::fabs(loose.grid.z[i] - ref.grid.z[i]));
        err_rel = std::max(err_rel, std::fabs(small.grid.z[i] - ref.grid.z[i]));
    }
    CHECK(small.iterations > loose.iterations);
    CHECK(err_rel < 0.1 * err_abs);
    CHECK(err_rel < 1e-2 * 1e-3);       // < 1 % of the amplitude
}

// =============================================================================
//  I. Cross-validation exports, Regularized fallback, KD-tree candidate path
// =============================================================================
TEST_CASE("Round3 I: cross-validation exports mention failed folds and the first error",
          "[review3][cv]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 6; ++i) pts.push_back(PipelinePoint{double(i), double(i % 2), double(i)});
    CvConfig cfg;   // leave-one-out

    CvPredictor flaky = [](std::span<const PipelinePoint> train,
                           std::span<const PipelinePoint> targets)
        -> gs::core::Result<std::vector<double>> {
        for (const auto& t : targets) {
            if (t.x == 2.0) {
                return gs::core::make_error(ErrorCode::SingularMatrix, "singular <fold>",
                                            "target x=2");
            }
            if (t.x == 4.0) {
                return gs::core::make_error(ErrorCode::InvalidArgument, "second failure");
            }
        }
        double s = 0.0;
        for (const auto& p : train) s += p.z;
        return std::vector<double>(targets.size(), s / double(train.size()));
    };
    auto rep = run_cross_validation(pts, cfg, flaky);
    REQUIRE(rep.has_value());
    CHECK(rep->failed_folds == 2);
    CHECK(rep->failed_points == 2);
    CHECK(rep->first_fold_error.code == ErrorCode::SingularMatrix);
    CHECK(rep->first_fold_error.message == "singular <fold>");

    const std::string txt = format_cv_report(*rep);
    CHECK(txt.find("Failed folds: 2 of 6") != std::string::npos);
    CHECK(txt.find("Failed points: 2 of 6") != std::string::npos);
    CHECK(txt.find("First fold error: singular <fold>: target x=2") != std::string::npos);

    const std::string html = format_cv_html(*rep);
    CHECK(html.find("<td>Failed folds</td><td>2 of 6</td>") != std::string::npos);
    CHECK(html.find("singular &lt;fold&gt;: target x=2") != std::string::npos);
    CHECK(html.find("<fold>") == std::string::npos);      // escaped

    const std::string csv = cross_validation_to_csv(*rep);
    CHECK(csv.rfind(cv_csv_header() + "\n", 0) == 0);
    CHECK(csv.find("# failed_folds=2 of 6\n") != std::string::npos);
    CHECK(csv.find("# failed_points=2 of 6\n") != std::string::npos);
    CHECK(csv.find("# first_fold_error=singular <fold>: target x=2\n") != std::string::npos);

    // A clean run has none of it.
    CvPredictor fine = [](std::span<const PipelinePoint>, std::span<const PipelinePoint> targets)
        -> gs::core::Result<std::vector<double>> {
        return std::vector<double>(targets.size(), 1.0);
    };
    auto ok = run_cross_validation(pts, cfg, fine);
    REQUIRE(ok.has_value());
    CHECK(ok->failed_folds == 0);
    CHECK(ok->failed_points == 0);
    CHECK(ok->first_fold_error.ok());
    CHECK(format_cv_report(*ok).find("Failed") == std::string::npos);
    CHECK(format_cv_html(*ok).find("Failed") == std::string::npos);
    CHECK(cross_validation_to_csv(*ok).find('#') == std::string::npos);
}

TEST_CASE("Round3 I: singular local systems are solved at the Regularized level",
          "[review3][kriging][degrade]") {
    // A Gaussian covariance over closely spaced samples is numerically
    // singular: the unregularised local LU fails, the jittered one succeeds.
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 12; ++i) {
        for (int j = 0; j < 12; ++j) {
            const double x = 0.01 * i + 0.0007 * ((i * 7 + j * 3) % 5);
            const double y = 0.01 * j + 0.0007 * ((i * 5 + j * 11) % 7);
            pts.push_back(PipelinePoint{x, y, 1.0 + x - 2.0 * y + 3.0 * x * y});
        }
    }
    VariogramModel gauss;
    VariogramComponent c;
    c.type = VariogramModelType::Gaussian;
    c.scale = 1.0;
    c.range = 1.0;
    gauss.components.push_back(c);

    GridGeometry geom;
    geom.rows = 6;
    geom.cols = 6;
    geom.xmin = 0.01;
    geom.xmax = 0.10;
    geom.ymin = 0.01;
    geom.ymax = 0.10;

    KrigingConfig cfg;
    cfg.model = gauss;
    cfg.max_neighbors = 24;
    REQUIRE(cfg.singular_jitter > 0.0);

    KrigingGridStats stats;
    auto g = grid_kriging(pts, geom, cfg, nullptr, &stats);
    REQUIRE(g.has_value());
    CHECK(stats.regularized_nodes > 0);
    CHECK(stats.reduced_drift_nodes == 0);      // Ordinary has no lower drift
    CHECK(stats.singular_nodes == 0);
    CHECK(count_nodata(*g) == 0);
    CHECK(any_contains(kriging_stats_warnings(stats), "diagonal regularisation"));
    // The regularised estimate still follows the (smooth) data closely.
    for (std::uint64_t r = 0; r < geom.rows; ++r) {
        for (std::uint64_t col = 0; col < geom.cols; ++col) {
            const double x = geom.x_at(col);
            const double y = geom.y_at(r);
            CHECK(g->at(r, col) == Approx(1.0 + x - 2.0 * y + 3.0 * x * y).margin(1e-3));
        }
    }

    // Without the regularisation the same nodes stay singular -> NoData.
    cfg.singular_jitter = 0.0;
    KrigingGridStats raw;
    auto g0 = grid_kriging(pts, geom, cfg, nullptr, &raw);
    REQUIRE(g0.has_value());
    CHECK(raw.regularized_nodes == 0);
    CHECK(raw.singular_nodes == stats.regularized_nodes);
    CHECK(count_nodata(*g0) == raw.singular_nodes);

    // The fallback is scale invariant too.
    cfg.singular_jitter = 1e-8;
    const double a = std::ldexp(1.0, 17);       // z * 131072, sill * 1.7e10
    cfg.model = scaled_model(gauss, a * a);
    KrigingGridStats big;
    auto gb = grid_kriging(scale_z(pts, a), geom, cfg, nullptr, &big);
    REQUIRE(gb.has_value());
    CHECK(big.regularized_nodes == stats.regularized_nodes);
    CHECK(big.singular_nodes == 0);
    double worst = 0.0;
    for (std::size_t i = 0; i < g->z.size(); ++i) {
        worst = std::max(worst, std::fabs(gb->z[i] / a - g->z[i]));
    }
    CHECK(worst < 1e-9);
}

TEST_CASE("Round3 I: KD-tree candidate search equals the exhaustive sector / fault search",
          "[review3][kriging][neighbors]") {
    const auto pts = scattered(300);
    const double rho = 2.0;
    const double angle = 30.0;

    struct Case {
        int sectors;
        std::size_t per_sector;
        std::size_t max_nb;
        bool fault;
    };
    const Case cases[] = {{4, 2, 6, false}, {8, 1, 8, false}, {1, 0, 10, true}, {8, 1, 8, true}};
    for (const Case& cs : cases) {
        CAPTURE(cs.sectors, cs.per_sector, cs.max_nb, cs.fault);
        KrigingConfig cfg;
        cfg.model = spherical(1.0, 0.4, 0.0, 0.01);
        cfg.max_neighbors = cs.max_nb;
        cfg.sectors = cs.sectors;
        cfg.max_per_sector = cs.per_sector;
        cfg.anisotropy = Anisotropy{rho, angle};
        std::vector<ConstraintLine> faults;
        if (cs.fault) {
            ConstraintLine f;
            f.is_fault = true;
            f.vertices = {Point2D{0.5, -1.0}, Point2D{0.5, 2.0}};
            faults.push_back(f);
            cfg.constraints = faults;
        }
        auto solver = KrigingSolver::create(pts, cfg);
        REQUIRE(solver.has_value());

        const double ct = std::cos(angle * kPi / 180.0);
        const double st = std::sin(angle * kPi / 180.0);
        // Queries include points hugging the fault, where most near
        // candidates are blocked and the candidate list has to grow.
        for (const Point2D q : {Point2D{0.31, 0.47}, Point2D{0.495, 0.5}, Point2D{0.505, 0.21},
                                Point2D{0.02, 0.97}, Point2D{0.77, 0.66}}) {
            CAPTURE(q.x, q.y);
            // Exhaustive reference selection (metric d2 = lx^2 + (rho ly)^2,
            // ties by index, fault sightlines, per-sector cap).
            struct Cand {
                double d2;
                std::size_t idx;
                double lx, ly;
            };
            std::vector<Cand> cands;
            for (std::size_t i = 0; i < pts.size(); ++i) {
                const double dx = pts[i].x - q.x;
                const double dy = pts[i].y - q.y;
                const double lx = ct * dx + st * dy;
                const double ly = -st * dx + ct * dy;
                const double d2 = lx * lx + (rho * ly) * (rho * ly);
                if (d2 > 0.0 && !faults.empty() &&
                    crossed_by_fault(q, Point2D{pts[i].x, pts[i].y}, faults)) {
                    continue;
                }
                cands.push_back(Cand{d2, i, lx, ly});
            }
            std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
                if (a.d2 != b.d2) return a.d2 < b.d2;
                return a.idx < b.idx;
            });
            std::vector<std::size_t> sel;
            std::vector<std::size_t> per_sec(static_cast<std::size_t>(cs.sectors), 0);
            for (const Cand& c : cands) {
                if (cs.sectors > 1 && cs.per_sector > 0) {
                    const int s = ellipse_sector_of(c.lx, c.ly, 1.0, 1.0 / rho, cs.sectors);
                    if (per_sec[static_cast<std::size_t>(s)] >= cs.per_sector) continue;
                    ++per_sec[static_cast<std::size_t>(s)];
                }
                sel.push_back(c.idx);
                if (sel.size() >= cs.max_nb) break;
            }
            std::sort(sel.begin(), sel.end());
            REQUIRE(!sel.empty());

            // Global kriging of exactly that subset is the reference estimate.
            std::vector<PipelinePoint> subset;
            for (std::size_t i : sel) subset.push_back(pts[i]);
            KrigingConfig ref_cfg;
            ref_cfg.model = cfg.model;
            auto ref = solve_kriging_node(subset, q, ref_cfg);
            REQUIRE(ref.has_value());
            REQUIRE(ref->valid);

            auto est = solver->evaluate(q);
            REQUIRE(est.has_value());
            REQUIRE(est->valid);
            REQUIRE(est->weights.size() == sel.size());
            CHECK(est->value == Approx(ref->value).margin(1e-10));
            for (std::size_t i = 0; i < sel.size(); ++i) {
                CHECK(est->weights[i] == Approx(ref->weights[i]).margin(1e-10));
            }
        }
    }
}
