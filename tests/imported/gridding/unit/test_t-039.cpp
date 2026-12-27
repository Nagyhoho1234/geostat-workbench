// =============================================================================
//  tests/unit/test_t-039.cpp — Task T-039: Cokriging
//  Simple / Ordinary / Traditional Ordinary; Point & 3x3 Gauss Block; StdDev.
//
//  Gates:
//    G-01  weight-sum constraints exact to < 1e-12
//          Ordinary            : sum w_Z + sum w_U == 1
//          Traditional Ordinary: sum w_Z == 1, sum w_U == 0
//    G-02  cokriging improves RMSE over single-variable kriging
//    G-03  independent reference solve matches (Simple / Ordinary)
//    G-04  exactness at primary data, StdDev behaviour, Block smoothing,
//          config / error handling
// =============================================================================

#include "grid_cokriging.hpp"
#include "grid_kriging.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>
#include <utility>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::Point2D;

namespace {

double franke(double x, double y) {
    return 0.75 * std::exp(-(9.0 * x - 2.0) * (9.0 * x - 2.0) / 4.0 -
                           (9.0 * y - 2.0) * (9.0 * y - 2.0) / 4.0) +
           0.75 * std::exp(-(9.0 * x + 1.0) * (9.0 * x + 1.0) / 49.0 -
                           (9.0 * y + 1.0) / 10.0) +
           0.50 * std::exp(-(9.0 * x - 7.0) * (9.0 * x - 7.0) / 4.0 -
                           (9.0 * y - 3.0) * (9.0 * y - 3.0) / 4.0) -
           0.20 * std::exp(-(9.0 * x - 4.0) * (9.0 * x - 4.0) -
                           (9.0 * y - 7.0) * (9.0 * y - 7.0));
}

std::vector<PipelinePoint> scatter(std::size_t n, double phase, double scale_z,
                                 double offset) {
    std::vector<PipelinePoint> pts;
    pts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = std::fmod(0.7548776662466927 * static_cast<double>(i + 1) + phase, 1.0);
        const double y = std::fmod(0.5698402909980532 * static_cast<double>(i + 1) + phase * 0.5, 1.0);
        pts.push_back(PipelinePoint{x, y, offset + scale_z * franke(x, y)});
    }
    return pts;
}

VariogramModel spherical_model(double scale, double range) {
    VariogramModel m;
    VariogramComponent c;
    c.type = VariogramModelType::Spherical;
    c.scale = scale;
    c.range = range;
    m.components.push_back(c);
    return m;
}

CokrigingConfig make_config(CokrigingType type, CokrigingKind kind = CokrigingKind::Point,
                            CokrigingSolverMode mode = CokrigingSolverMode::Fast) {
    CokrigingConfig cfg;
    cfg.model_zz = spherical_model(1.0, 0.3);
    cfg.model_uu = spherical_model(4.0, 0.3);
    cfg.model_zu = spherical_model(1.8, 0.3);
    cfg.type = type;
    cfg.kind = kind;
    cfg.solver_mode = mode;
    return cfg;
}

GridGeometry unit_grid(std::size_t n = 13) {
    GridGeometry g;
    g.rows = n;
    g.cols = n;
    g.xmin = 0.0;
    g.xmax = 1.0;
    g.ymin = 0.0;
    g.ymax = 1.0;
    return g;
}

double rmse_on_grid(const Grid2D& g) {
    double sum = 0.0;
    std::size_t cnt = 0;
    for (uint64_t r = 0; r < g.geom.rows; ++r) {
        for (uint64_t c = 0; c < g.geom.cols; ++c) {
            const double v = g.at(r, c);
            if (!std::isfinite(v) || gs::core::is_nodata(v)) continue;
            const double t = franke(g.geom.x_at(c), g.geom.y_at(r));
            sum += (v - t) * (v - t);
            ++cnt;
        }
    }
    return cnt == 0 ? std::numeric_limits<double>::infinity() : std::sqrt(sum / double(cnt));
}

// Independent reference solve: plain Gaussian elimination with partial pivoting.
std::vector<double> ref_solve(std::vector<std::vector<double>> A, std::vector<double> b) {
    const std::size_t n = b.size();
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t p = k;
        for (std::size_t i = k + 1; i < n; ++i) {
            if (std::fabs(A[i][k]) > std::fabs(A[p][k])) p = i;
        }
        std::swap(A[k], A[p]);
        std::swap(b[k], b[p]);
        const double piv = A[k][k];
        for (std::size_t i = k + 1; i < n; ++i) {
            const double f = A[i][k] / piv;
            for (std::size_t j = k; j < n; ++j) A[i][j] -= f * A[k][j];
            b[i] -= f * b[k];
        }
    }
    std::vector<double> x(n, 0.0);
    for (std::size_t ii = n; ii-- > 0;) {
        double s = b[ii];
        for (std::size_t j = ii + 1; j < n; ++j) s -= A[ii][j] * x[j];
        x[ii] = s / A[ii][ii];
    }
    return x;
}

std::vector<PipelinePoint> primary_samples() { return scatter(18, 0.0, 1.0, 0.0); }
std::vector<PipelinePoint> secondary_samples() { return scatter(160, 0.37, 2.0, 0.5); }

}  // namespace

// ---------------------------------------------------------------------------
//  Config / error handling
// ---------------------------------------------------------------------------
TEST_CASE("T-039 config validation rejects bad inputs", "[t-039][cokriging]") {
    CokrigingConfig cfg = make_config(CokrigingType::Ordinary);
    REQUIRE(validate_cokriging_config(cfg).has_value());

    CokrigingConfig bad_dup = cfg;
    bad_dup.duplicate_tolerance = -1.0;
    REQUIRE(!validate_cokriging_config(bad_dup).has_value());

    CokrigingConfig bad_block = cfg;
    bad_block.kind = CokrigingKind::Block;
    bad_block.block_dx = 0.0;
    bad_block.block_dy = 0.1;
    REQUIRE(!validate_cokriging_config(bad_block).has_value());

    CokrigingConfig bad_model = cfg;
    bad_model.model_zz.components[0].scale = -1.0;
    REQUIRE(!validate_cokriging_config(bad_model).has_value());

    // Cauchy-Schwarz violation on the sill matrix: C_ZU^2 > C_ZZ * C_UU.
    CokrigingConfig bad_cs = cfg;
    bad_cs.model_zu = spherical_model(2.5, 0.3);   // 6.25 > 4.0
    REQUIRE(!validate_cokriging_config(bad_cs).has_value());

    // Empty samples.
    const auto pri = primary_samples();
    const auto sec = secondary_samples();
    const std::vector<PipelinePoint> none;
    auto empty_pri = CokrigingSolver::create(none, sec, cfg);
    REQUIRE(!empty_pri.has_value());
    REQUIRE(empty_pri.error().code == ErrorCode::InvalidArgument);
    auto empty_sec = CokrigingSolver::create(pri, none, cfg);
    REQUIRE(!empty_sec.has_value());

    // Non-finite samples are filtered; all non-finite -> error.
    const std::vector<PipelinePoint> nan_pts = {{0.0, 0.0, std::numeric_limits<double>::quiet_NaN()}};
    REQUIRE(!CokrigingSolver::create(nan_pts, sec, cfg).has_value());
}

// ---------------------------------------------------------------------------
//  G-01: weight-sum constraints exact to < 1e-12
// ---------------------------------------------------------------------------
TEST_CASE("T-039 weight-sum constraints are exact", "[t-039][cokriging][constraints]") {
    const auto pri = primary_samples();
    const auto sec = secondary_samples();

    SECTION("Ordinary: sum w_Z + sum w_U == 1") {
        const CokrigingConfig cfg = make_config(CokrigingType::Ordinary);
        auto solver = CokrigingSolver::create(pri, sec, cfg);
        REQUIRE(solver.has_value());
        REQUIRE(solver->constraint_count() == 1);

        const std::array<Point2D, 4> queries = {
            Point2D{0.23, 0.41}, Point2D{0.5, 0.5}, Point2D{0.77, 0.18}, Point2D{0.05, 0.93}};
        for (const Point2D& q : queries) {
            auto est = solver->evaluate(q);
            REQUIRE(est.has_value());
            REQUIRE(est->valid);
            REQUIRE(std::fabs(est->weight_sum() - 1.0) < 1e-12);
            REQUIRE(std::fabs(est->sum_primary() + est->sum_secondary() - 1.0) < 1e-12);
        }
    }

    SECTION("Traditional Ordinary: sum w_Z == 1 and sum w_U == 0") {
        const CokrigingConfig cfg = make_config(CokrigingType::TraditionalOrdinary);
        auto solver = CokrigingSolver::create(pri, sec, cfg);
        REQUIRE(solver.has_value());
        REQUIRE(solver->constraint_count() == 2);

        const std::array<Point2D, 4> queries = {
            Point2D{0.23, 0.41}, Point2D{0.5, 0.5}, Point2D{0.77, 0.18}, Point2D{0.05, 0.93}};
        for (const Point2D& q : queries) {
            auto est = solver->evaluate(q);
            REQUIRE(est.has_value());
            REQUIRE(est->valid);
            REQUIRE(std::fabs(est->sum_primary() - 1.0) < 1e-12);
            REQUIRE(std::fabs(est->sum_secondary()) < 1e-12);
        }
    }

    SECTION("constraints hold on every grid node (Ordinary + Traditional)") {
        const GridGeometry geom = unit_grid(7);
        for (CokrigingType type : {CokrigingType::Ordinary, CokrigingType::TraditionalOrdinary}) {
            const CokrigingConfig cfg = make_config(type);
            auto solver = CokrigingSolver::create(pri, sec, cfg);
            REQUIRE(solver.has_value());
            for (uint64_t r = 0; r < geom.rows; ++r) {
                for (uint64_t c = 0; c < geom.cols; ++c) {
                    auto est = solver->evaluate(Point2D{geom.x_at(c), geom.y_at(r)});
                    REQUIRE(est.has_value());
                    REQUIRE(est->valid);
                    if (type == CokrigingType::Ordinary) {
                        REQUIRE(std::fabs(est->weight_sum() - 1.0) < 1e-12);
                    } else {
                        REQUIRE(std::fabs(est->sum_primary() - 1.0) < 1e-12);
                        REQUIRE(std::fabs(est->sum_secondary()) < 1e-12);
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
//  G-02: cokriging improves RMSE over single-variable kriging
// ---------------------------------------------------------------------------
TEST_CASE("T-039 cokriging improves RMSE over single-variable kriging",
          "[t-039][cokriging][rmse]") {
    const auto pri = primary_samples();
    const auto sec = secondary_samples();
    const GridGeometry geom = unit_grid(13);

    // Baseline: ordinary point kriging on the primary data only.
    KrigingConfig kcfg;
    kcfg.model = spherical_model(1.0, 0.3);
    kcfg.drift = KrigingDrift::Ordinary;
    kcfg.kind = KrigingKind::Point;
    auto krig_grid = grid_kriging(pri, geom, kcfg);
    REQUIRE(krig_grid.has_value());
    const double rmse_krig = rmse_on_grid(*krig_grid);

    // Traditional Ordinary cokriging adds the dense correlated secondary.
    CokrigingConfig ccfg = make_config(CokrigingType::TraditionalOrdinary);
    auto cok_grid = grid_cokriging(pri, sec, geom, ccfg);
    REQUIRE(cok_grid.has_value());
    const double rmse_cok = rmse_on_grid(*cok_grid);

    REQUIRE(rmse_krig > 0.0);
    REQUIRE(rmse_cok < rmse_krig);

    // Simple residual cokriging with the same variograms must also improve.
    CokrigingConfig scfg = make_config(CokrigingType::Simple);
    auto simple_grid = grid_cokriging(pri, sec, geom, scfg);
    REQUIRE(simple_grid.has_value());
    const double rmse_simple = rmse_on_grid(*simple_grid);
    REQUIRE(rmse_simple < rmse_krig);
}

// ---------------------------------------------------------------------------
//  G-03: independent reference solve matches Simple / Ordinary
// ---------------------------------------------------------------------------
TEST_CASE("T-039 matches an independent reference solve",
          "[t-039][cokriging][reference]") {
    // Small hand-picked data sets so the reference system is tiny.
    const std::vector<PipelinePoint> pri = {
        {0.10, 0.20, 1.0}, {0.80, 0.15, 2.0}, {0.45, 0.85, 0.5}, {0.25, 0.60, 1.5}};
    const std::vector<PipelinePoint> sec = {
        {0.30, 0.30, 0.2}, {0.70, 0.70, 0.9}, {0.15, 0.75, 0.4}, {0.85, 0.35, 1.1}};
    const Point2D q{0.42, 0.37};

    CokrigingConfig base = make_config(CokrigingType::Ordinary);
    base.model_zz = spherical_model(1.0, 0.5);
    base.model_uu = spherical_model(1.5, 0.5);
    base.model_zu = spherical_model(1.1, 0.5);

    const std::size_t nz = pri.size();
    const std::size_t nu = sec.size();

    // Covariances via the public helpers.
    auto czz = [&](double dx, double dy) { return cokriging_covariance(base.model_zz, dx, dy); };
    auto cuu = [&](double dx, double dy) { return cokriging_covariance(base.model_uu, dx, dy); };
    auto czu = [&](double dx, double dy) { return cokriging_cross_covariance(base, dx, dy); };

    SECTION("Ordinary (single constraint)") {
        const std::size_t N = nz + nu + 1;
        std::vector<std::vector<double>> A(N, std::vector<double>(N, 0.0));
        std::vector<double> b(N, 0.0);
        for (std::size_t i = 0; i < nz; ++i) {
            for (std::size_t j = 0; j < nz; ++j) A[i][j] = czz(pri[i].x - pri[j].x, pri[i].y - pri[j].y);
            for (std::size_t k = 0; k < nu; ++k) {
                const double c = czu(pri[i].x - sec[k].x, pri[i].y - sec[k].y);
                A[i][nz + k] = c;
                A[nz + k][i] = c;
            }
            A[i][N - 1] = 1.0;
            A[N - 1][i] = 1.0;
            b[i] = czz(pri[i].x - q.x, pri[i].y - q.y);
        }
        for (std::size_t k = 0; k < nu; ++k) {
            for (std::size_t l = 0; l < nu; ++l)
                A[nz + k][nz + l] = cuu(sec[k].x - sec[l].x, sec[k].y - sec[l].y);
            A[nz + k][N - 1] = 1.0;
            A[N - 1][nz + k] = 1.0;
            b[nz + k] = czu(q.x - sec[k].x, q.y - sec[k].y);
        }
        b[N - 1] = 1.0;
        const auto xref = ref_solve(A, b);
        double vref = 0.0;
        for (std::size_t i = 0; i < nz; ++i) vref += xref[i] * pri[i].z;
        for (std::size_t k = 0; k < nu; ++k) vref += xref[nz + k] * sec[k].z;

        auto est = solve_cokriging_node(pri, sec, q, base);
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        REQUIRE(std::fabs(est->value - vref) < 1e-10);
        REQUIRE(est->weights_primary.size() == nz);
        REQUIRE(est->weights_secondary.size() == nu);
        for (std::size_t i = 0; i < nz; ++i)
            REQUIRE(std::fabs(est->weights_primary[i] - xref[i]) < 1e-10);
        for (std::size_t k = 0; k < nu; ++k)
            REQUIRE(std::fabs(est->weights_secondary[k] - xref[nz + k]) < 1e-10);
    }

    SECTION("Simple (no constraint, zero-mean residuals) and StdDev variance") {
        CokrigingConfig cfg = base;
        cfg.type = CokrigingType::Simple;
        cfg.solver_mode = CokrigingSolverMode::StdDev;

        const std::size_t N = nz + nu;
        std::vector<std::vector<double>> A(N, std::vector<double>(N, 0.0));
        std::vector<double> b(N, 0.0);
        for (std::size_t i = 0; i < nz; ++i) {
            for (std::size_t j = 0; j < nz; ++j) A[i][j] = czz(pri[i].x - pri[j].x, pri[i].y - pri[j].y);
            for (std::size_t k = 0; k < nu; ++k) {
                const double c = czu(pri[i].x - sec[k].x, pri[i].y - sec[k].y);
                A[i][nz + k] = c;
                A[nz + k][i] = c;
            }
            b[i] = czz(pri[i].x - q.x, pri[i].y - q.y);
        }
        for (std::size_t k = 0; k < nu; ++k) {
            for (std::size_t l = 0; l < nu; ++l)
                A[nz + k][nz + l] = cuu(sec[k].x - sec[l].x, sec[k].y - sec[l].y);
            b[nz + k] = czu(q.x - sec[k].x, q.y - sec[k].y);
        }
        const auto xref = ref_solve(A, b);

        double mean_z = 0.0, mean_u = 0.0;
        for (const auto& p : pri) mean_z += p.z;
        for (const auto& p : sec) mean_u += p.z;
        mean_z /= double(nz);
        mean_u /= double(nu);

        double vref = mean_z;
        for (std::size_t i = 0; i < nz; ++i) vref += xref[i] * (pri[i].z - mean_z);
        for (std::size_t k = 0; k < nu; ++k) vref += xref[nz + k] * (sec[k].z - mean_u);

        double bt_x = 0.0;
        for (std::size_t i = 0; i < N; ++i) bt_x += b[i] * xref[i];
        const double var_ref = czz(0.0, 0.0) - bt_x;

        auto est = solve_cokriging_node(pri, sec, q, cfg);
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        REQUIRE(est->lagrange.empty());
        REQUIRE(std::fabs(est->value - vref) < 1e-10);
        REQUIRE(std::fabs(est->variance - var_ref) < 1e-10);
        REQUIRE(std::fabs(est->stddev - std::sqrt(var_ref)) < 1e-10);
        REQUIRE(var_ref > 0.0);
    }

    SECTION("Traditional Ordinary (two constraints)") {
        CokrigingConfig cfg = base;
        cfg.type = CokrigingType::TraditionalOrdinary;
        auto est = solve_cokriging_node(pri, sec, q, cfg);
        REQUIRE(est.has_value());
        REQUIRE(est->valid);
        REQUIRE(est->lagrange.size() == 2);
        REQUIRE(std::fabs(est->sum_primary() - 1.0) < 1e-12);
        REQUIRE(std::fabs(est->sum_secondary()) < 1e-12);

        // Building the system explicitly by hand for the same two constraints.
        const std::size_t N = nz + nu + 2;
        std::vector<std::vector<double>> A(N, std::vector<double>(N, 0.0));
        std::vector<double> b(N, 0.0);
        for (std::size_t i = 0; i < nz; ++i) {
            for (std::size_t j = 0; j < nz; ++j) A[i][j] = czz(pri[i].x - pri[j].x, pri[i].y - pri[j].y);
            for (std::size_t k = 0; k < nu; ++k) {
                const double c = czu(pri[i].x - sec[k].x, pri[i].y - sec[k].y);
                A[i][nz + k] = c;
                A[nz + k][i] = c;
            }
            A[i][N - 2] = 1.0;
            A[N - 2][i] = 1.0;
            b[i] = czz(pri[i].x - q.x, pri[i].y - q.y);
        }
        for (std::size_t k = 0; k < nu; ++k) {
            for (std::size_t l = 0; l < nu; ++l)
                A[nz + k][nz + l] = cuu(sec[k].x - sec[l].x, sec[k].y - sec[l].y);
            A[nz + k][N - 1] = 1.0;
            A[N - 1][nz + k] = 1.0;
            b[nz + k] = czu(q.x - sec[k].x, q.y - sec[k].y);
        }
        b[N - 2] = 1.0;
        b[N - 1] = 0.0;
        const auto xref = ref_solve(A, b);
        double vref = 0.0;
        for (std::size_t i = 0; i < nz; ++i) vref += xref[i] * pri[i].z;
        for (std::size_t k = 0; k < nu; ++k) vref += xref[nz + k] * sec[k].z;
        REQUIRE(std::fabs(est->value - vref) < 1e-10);
    }
}

// ---------------------------------------------------------------------------
//  G-04: exactness, StdDev, Block, batch / grid consistency
// ---------------------------------------------------------------------------
TEST_CASE("T-039 exactness, Block mode and StdDev behaviour", "[t-039][cokriging]") {
    const auto pri = primary_samples();
    const auto sec = secondary_samples();

    SECTION("exact at primary samples (nugget_error == 0)") {
        for (CokrigingType type : {CokrigingType::Simple, CokrigingType::Ordinary,
                                   CokrigingType::TraditionalOrdinary}) {
            CokrigingConfig cfg = make_config(type);
            auto solver = CokrigingSolver::create(pri, sec, cfg);
            REQUIRE(solver.has_value());
            for (const auto& p : pri) {
                auto est = solver->evaluate(Point2D{p.x, p.y});
                REQUIRE(est.has_value());
                REQUIRE(est->valid);
                REQUIRE(std::fabs(est->value - p.z) < 1e-9);
            }
        }
    }

    SECTION("StdDev grid is sqrt(variance), 0 at data, positive off data") {
        CokrigingConfig cfg = make_config(CokrigingType::TraditionalOrdinary,
                                          CokrigingKind::Point, CokrigingSolverMode::StdDev);
        auto solver = CokrigingSolver::create(pri, sec, cfg);
        REQUIRE(solver.has_value());
        auto est_data = solver->evaluate(Point2D{pri[0].x, pri[0].y});
        REQUIRE(est_data.has_value());
        REQUIRE(est_data->stddev < 1e-8);
        auto est_off = solver->evaluate(Point2D{0.513, 0.487});
        REQUIRE(est_off.has_value());
        REQUIRE(est_off->variance > 0.0);
        REQUIRE(std::fabs(est_off->stddev - std::sqrt(est_off->variance)) < 1e-15);

        const GridGeometry geom = unit_grid(9);
        auto sd = grid_cokriging_stddev(pri, sec, geom, cfg);
        REQUIRE(sd.has_value());
        REQUIRE(sd->has_consistent_size());
        bool any_positive = false;
        for (double v : sd->z) {
            if (!std::isfinite(v) || gs::core::is_nodata(v)) continue;
            REQUIRE(v >= 0.0);
            if (v > 1e-6) any_positive = true;
        }
        REQUIRE(any_positive);
    }

    SECTION("Block mode smooths, keeps constraints, and fills block size from spacing") {
        const GridGeometry geom = unit_grid(11);
        CokrigingConfig cfg = make_config(CokrigingType::TraditionalOrdinary, CokrigingKind::Block);
        cfg.block_dx = 0.0;   // filled from spacing by grid_cokriging
        cfg.block_dy = 0.0;
        auto block_grid = grid_cokriging(pri, sec, geom, cfg);
        REQUIRE(block_grid.has_value());

        cfg.block_dx = geom.dx();
        cfg.block_dy = geom.dy();
        auto solver = CokrigingSolver::create(pri, sec, cfg);
        REQUIRE(solver.has_value());
        for (uint64_t r = 0; r < geom.rows; ++r) {
            for (uint64_t c = 0; c < geom.cols; ++c) {
                auto est = solver->evaluate(Point2D{geom.x_at(c), geom.y_at(r)});
                REQUIRE(est.has_value());
                REQUIRE(est->valid);
                REQUIRE(std::fabs(est->sum_primary() - 1.0) < 1e-12);
                REQUIRE(std::fabs(est->sum_secondary()) < 1e-12);
                REQUIRE(std::fabs(est->value - block_grid->at(r, c)) < 1e-12);
            }
        }

        // Block estimates are smoothed versions of the point estimates (they do
        // not reproduce individual primary samples exactly).
        CokrigingConfig point_cfg = make_config(CokrigingType::TraditionalOrdinary);
        auto point_grid = grid_cokriging(pri, sec, geom, point_cfg);
        REQUIRE(point_grid.has_value());
        REQUIRE(std::fabs(block_grid->at(0, 0) - point_grid->at(0, 0)) > 0.0);
    }

    SECTION("neighbour limit keeps constraints and grid equals batch evaluation") {
        CokrigingConfig cfg = make_config(CokrigingType::Ordinary);
        cfg.max_neighbors = 6;
        auto solver = CokrigingSolver::create(pri, sec, cfg);
        REQUIRE(solver.has_value());
        auto est = solver->evaluate(Point2D{0.31, 0.62});
        REQUIRE(est.has_value());
        REQUIRE(est->weights_primary.size() <= 6);
        REQUIRE(est->weights_secondary.size() <= 6);
        REQUIRE(std::fabs(est->weight_sum() - 1.0) < 1e-12);

        const GridGeometry geom = unit_grid(5);
        std::vector<Point2D> queries;
        for (uint64_t r = 0; r < geom.rows; ++r)
            for (uint64_t c = 0; c < geom.cols; ++c)
                queries.push_back(Point2D{geom.x_at(c), geom.y_at(r)});
        auto batch = solver->evaluate_batch(queries);
        auto grid = solver->evaluate_grid(geom);
        REQUIRE(batch.has_value());
        REQUIRE(grid.has_value());
        for (std::size_t i = 0; i < queries.size(); ++i) {
            REQUIRE(std::fabs((*batch)[i] - grid->z[i]) < 1e-12);
        }
    }

    SECTION("non-finite query and uninitialised solver") {
        CokrigingConfig cfg = make_config(CokrigingType::Ordinary);
        auto solver = CokrigingSolver::create(pri, sec, cfg);
        REQUIRE(solver.has_value());
        auto est = solver->evaluate(Point2D{std::numeric_limits<double>::quiet_NaN(), 0.5});
        REQUIRE(est.has_value());
        REQUIRE(!est->valid);
        REQUIRE(est->value == gs::core::kNoDataValue);

        CokrigingSolver empty;
        REQUIRE(!empty.ready());
        REQUIRE(!empty.evaluate(Point2D{0.1, 0.2}).has_value());
    }
}
