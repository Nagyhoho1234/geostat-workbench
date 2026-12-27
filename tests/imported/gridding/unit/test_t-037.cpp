// =============================================================================
//  tests/unit/test_t-037.cpp — Task T-037: Powell AutoFit engine (Cressie WLS,
//  L1, Default objectives, parameter bounds / freeze, live Abort).
//
//  Wave 2 / WS-04, Spec Ch. 5, Doc 03 §2.3.
//  Verification gate (Oracle G-04): recovers synthetic Spherical + anisotropy
//  parameters to within < 3%.
// =============================================================================

#include "../../libs/gs_gridding/src/variogram_autofit.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <thread>
#include <vector>
#include <chrono>
#include <cstddef>
#include <string_view>
#include <utility>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::JobContext;

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

VariogramModel make_spherical_model(double C, double A, double rho, double theta_deg,
                                    double nugget) {
    VariogramModel m;
    m.nugget_error = 0.0;
    m.nugget_micro = nugget;
    VariogramComponent s;
    s.type = VariogramModelType::Spherical;
    s.scale = C;
    s.range = A;
    s.anisotropy = Anisotropy{rho, theta_deg};
    m.components.push_back(s);
    return m;
}

// Gaussian simulation with exact anisotropic spherical covariance on scattered
// points, deterministic PRNG seed.
std::vector<gs::core::Point3D> simulate_spherical_field(const VariogramModel& model, int n,
                                                        double extent, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> jitter(0.0, 1.0);
    std::normal_distribution<double> ndist(0.0, 1.0);
    std::vector<gs::core::Point3D> pts(static_cast<std::size_t>(n));
    // Stratified jittered sampling over a sqrt(n)-ish grid for even coverage.
    const int side = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
    const double cell = extent / static_cast<double>(side);
    int idx = 0;
    for (int gy = 0; gy < side && idx < n; ++gy) {
        for (int gx = 0; gx < side && idx < n; ++gx) {
            pts[static_cast<std::size_t>(idx)].x = gx * cell + jitter(rng) * cell * 0.9 + cell * 0.05;
            pts[static_cast<std::size_t>(idx)].y = gy * cell + jitter(rng) * cell * 0.9 + cell * 0.05;
            ++idx;
        }
    }
    const double total_sill = model.total_sill();
    std::vector<double> Lmat(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0);
    auto at = [&](int i, int j) -> double& {
        return Lmat[static_cast<std::size_t>(i) * static_cast<std::size_t>(n) +
                    static_cast<std::size_t>(j)];
    };
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j <= i; ++j) {
            double cov;
            if (i == j) {
                cov = total_sill;
            } else {
                const double dx = pts[static_cast<std::size_t>(i)].x - pts[static_cast<std::size_t>(j)].x;
                const double dy = pts[static_cast<std::size_t>(i)].y - pts[static_cast<std::size_t>(j)].y;
                cov = total_sill - model.evaluate(dx, dy);
            }
            double sum = cov;
            for (int k = 0; k < j; ++k) sum -= at(i, k) * at(j, k);
            if (i == j) {
                at(i, j) = std::sqrt(std::max(sum, 1e-12));
            } else {
                at(i, j) = sum / at(j, j);
            }
        }
    }
    std::vector<double> g(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) g[static_cast<std::size_t>(i)] = ndist(rng);
    for (int i = 0; i < n; ++i) {
        double v = 0.0;
        for (int j = 0; j <= i; ++j) v += at(i, j) * g[static_cast<std::size_t>(j)];
        pts[static_cast<std::size_t>(i)].z = v;
    }
    return pts;
}

// Hand-computed reference objective directly from Doc 03 §2.3.
double ref_objective(const PolarVariogramGrid& grid, const VariogramModel& model,
                     AutoFitObjective kind, double max_distance) {
    double phi = 0.0;
    for (const auto& c : grid.populated_cells()) {
        if (c.count == 0) continue;
        const double r = c.mean_radius;
        if (!(r > 0.0)) continue;
        if (max_distance > 0.0 && r > max_distance) continue;
        const double a = c.mean_angle_deg * kPi / 180.0;
        const double g = model.evaluate(r * std::cos(a), r * std::sin(a));
        const double gh = c.semivariogram;
        const double N = static_cast<double>(c.count);
        if (kind == AutoFitObjective::Default) {
            phi += (gh - g) * (gh - g);
        } else if (kind == AutoFitObjective::CressieWLS) {
            const double t = (gh - g) / g;
            phi += N * t * t;
        } else {
            phi += std::sqrt(N) * std::abs(gh - g);
        }
    }
    return phi;
}

// Build a deterministic PolarVariogramGrid matching the Oracle G-04 synthetic
// cell model (g04_variogram_autofit.py): each cell (r_mid, alpha_mid) gets an
// isolated pair separated by >> max_lag from all other cells, with
// gamma_hat = gamma_true(r_mid, alpha_mid) * (1 + noise).
PolarVariogramGrid make_oracle_g04_grid(const VariogramModel& truth, int n_radial,
                                        int n_angular, double max_lag, double noise_amp,
                                        std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u(-noise_amp, noise_amp);
    const double dr = max_lag / static_cast<double>(n_radial);
    const double da = kPi / static_cast<double>(n_angular);
    const double spacing = 10.0 * max_lag;  // guarantees zero cross-cell pairs

    std::vector<gs::core::Point3D> pts;
    pts.reserve(static_cast<std::size_t>(n_radial * n_angular * 2));
    for (int kr = 0; kr < n_radial; ++kr) {
        const double r_mid = (static_cast<double>(kr) + 0.5) * dr;
        for (int ka = 0; ka < n_angular; ++ka) {
            const double a_mid = (static_cast<double>(ka) + 0.5) * da;
            const double dx = r_mid * std::cos(a_mid);
            const double dy = r_mid * std::sin(a_mid);
            const double g_obs = truth.evaluate(dx, dy) * (1.0 + u(rng));
            const double cx = static_cast<double>(kr) * spacing;
            const double cy = static_cast<double>(ka) * spacing;
            // (z_1 - z_0)^2 / 2 == g_obs
            pts.push_back(gs::core::Point3D{cx, cy, 0.0});
            pts.push_back(gs::core::Point3D{cx + dx, cy + dy, std::sqrt(2.0 * g_obs)});
        }
    }
    PolarGridConfig pc;
    pc.radial_bins = n_radial;
    pc.angular_bins = n_angular;
    pc.max_distance = max_lag;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    return std::move(*grid_r);
}

}  // namespace

TEST_CASE("T-037: objective formulas match Doc 03 Sec. 2.3", "[t-037]") {
    // Synthetic scattered samples with a smooth field to populate polar cells.
    std::vector<gs::core::Point3D> pts;
    for (int iy = 0; iy < 12; ++iy) {
        for (int ix = 0; ix < 12; ++ix) {
            const double x = ix * 3.0 + 0.1 * ((ix * 7 + iy * 3) % 5);
            const double y = iy * 3.0 + 0.1 * ((iy * 5 + ix * 2) % 5);
            const double z = std::sin(0.37 * x) + std::cos(0.51 * y) + 0.02 * x * y;
            pts.push_back(gs::core::Point3D{x, y, z});
        }
    }
    PolarGridConfig pc;
    pc.radial_bins = 10;
    pc.angular_bins = 12;
    pc.max_distance = 20.0;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    const auto& grid = *grid_r;

    const auto model = make_spherical_model(1.5, 8.0, 1.0, 0.0, 0.1);

    for (auto kind : {AutoFitObjective::Default, AutoFitObjective::CressieWLS,
                      AutoFitObjective::L1}) {
        auto r = evaluate_autofit_objective(grid, model, kind);
        REQUIRE(r.has_value());
        const double ref = ref_objective(grid, model, kind, 0.0);
        REQUIRE(std::abs(*r - ref) <= 1e-9 * (1.0 + std::abs(ref)));

        auto r2 = evaluate_autofit_objective(grid, model, kind, 12.0);
        REQUIRE(r2.has_value());
        const double ref2 = ref_objective(grid, model, kind, 12.0);
        REQUIRE(std::abs(*r2 - ref2) <= 1e-9 * (1.0 + std::abs(ref2)));
        // Fewer cells -> smaller objective.
        REQUIRE(*r2 <= *r);
    }

    // Objective names.
    REQUIRE(autofit_objective_name(AutoFitObjective::CressieWLS) == "CressieWLS");
    REQUIRE(autofit_objective_name(AutoFitObjective::L1) == "L1");
    REQUIRE(autofit_objective_name(AutoFitObjective::Default) == "Default");
}

TEST_CASE("T-037: default parameters, bounds validation and freeze", "[t-037]") {
    std::vector<gs::core::Point3D> pts;
    for (int iy = 0; iy < 10; ++iy) {
        for (int ix = 0; ix < 10; ++ix) {
            const double x = ix * 2.0 + 0.25 * ((ix * 3 + iy) % 4);
            const double y = iy * 2.0 + 0.25 * ((iy * 3 + ix) % 4);
            const double z = 0.5 * x + 0.3 * y + std::sin(0.4 * x) + 0.2 * std::cos(0.7 * y);
            pts.push_back(gs::core::Point3D{x, y, z});
        }
    }
    PolarGridConfig pc;
    pc.radial_bins = 8;
    pc.angular_bins = 12;
    pc.max_distance = 15.0;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    const auto& grid = *grid_r;

    const auto base = make_spherical_model(2.0, 6.0, 1.2, 15.0, 0.15);
    const auto params = default_autofit_parameters(grid, base);
    // nugget, scale, range, ratio, angle
    REQUIRE(params.size() == 5);
    REQUIRE(params[0].name == "nugget");
    REQUIRE(params[1].name == "component[0].scale");
    REQUIRE(params[2].name == "component[0].range");
    REQUIRE(params[3].name == "component[0].ratio");
    REQUIRE(params[4].name == "component[0].angle");
    for (const auto& p : params) {
        REQUIRE(p.min <= p.value);
        REQUIRE(p.value <= p.max);
        REQUIRE(p.min < p.max);
    }
    REQUIRE(params[3].min >= 1.0);
    REQUIRE(params[4].min == 0.0);
    REQUIRE(params[4].max == 180.0);

    // Frozen parameter (min == max) is preserved exactly, and the fit still runs.
    AutoFitConfig cfg;
    cfg.initial_model = base;
    cfg.parameters = params;
    cfg.parameters[3].value = 2.5;
    cfg.parameters[3].min = 2.5;
    cfg.parameters[3].max = 2.5;  // freeze ratio
    cfg.parameters[4].frozen = true;
    cfg.parameters[4].value = 4.0;  // freeze angle via flag
    cfg.max_iterations = 15;
    cfg.target_precision = 1e-4;

    auto res = autofit_variogram_ex(grid, cfg);
    REQUIRE(res.has_value());
    REQUIRE(res->parameters[3].value == 2.5);
    REQUIRE(res->parameters[4].value == 4.0);
    REQUIRE(res->model.components[0].anisotropy.ratio == 2.5);
    REQUIRE(res->model.components[0].anisotropy.angle_degrees == 4.0);
    REQUIRE(res->cells_used > 0);
    REQUIRE(res->objective <= res->initial_objective + 1e-12);

    // Freezing every parameter returns the starting model immediately.
    AutoFitConfig all_frozen = cfg;
    for (auto& p : all_frozen.parameters) {
        p.min = p.value;
        p.max = p.value;
        p.frozen = true;
    }
    auto res2 = autofit_variogram_ex(grid, all_frozen);
    REQUIRE(res2.has_value());
    REQUIRE(res2->iterations == 0);
    REQUIRE(res2->converged);
    REQUIRE(res2->model.components[0].scale == params[1].value);

    // Malformed bounds: min > max.
    AutoFitConfig bad = cfg;
    bad.parameters[0].min = 5.0;
    bad.parameters[0].max = 1.0;
    auto bad_r = autofit_variogram_ex(grid, bad);
    REQUIRE_FALSE(bad_r.has_value());
    REQUIRE(bad_r.error().code == ErrorCode::InvalidArgument);

    // Parameter count mismatch.
    AutoFitConfig bad_count = cfg;
    bad_count.parameters.pop_back();
    auto bad_c = autofit_variogram_ex(grid, bad_count);
    REQUIRE_FALSE(bad_c.has_value());
    REQUIRE(bad_c.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-037: model_from_parameters roundtrip and validation", "[t-037]") {
    const auto base = make_spherical_model(2.0, 6.0, 1.2, 15.0, 0.15);
    auto m = make_spherical_model(2.0, 6.0, 1.2, 15.0, 0.15);
    std::vector<AutoFitParameter> params = {
        {"nugget", 0.3, 0.0, 10.0, false},
        {"component[0].scale", 4.0, 0.0, 100.0, false},
        {"component[0].range", 9.0, 0.1, 100.0, false},
        {"component[0].ratio", 3.0, 1.0, 10.0, false},
        {"component[0].angle", 60.0, 0.0, 180.0, false},
    };
    auto r = model_from_parameters(base, params);
    REQUIRE(r.has_value());
    REQUIRE(r->nugget_micro == 0.3);
    REQUIRE(r->nugget_error == base.nugget_error);
    REQUIRE(r->components[0].scale == 4.0);
    REQUIRE(r->components[0].range == 9.0);
    REQUIRE(r->components[0].anisotropy.ratio == 3.0);
    REQUIRE(r->components[0].anisotropy.angle_degrees == 60.0);

    // Invalid ratio (< 1) rejected.
    auto bad = params;
    bad[3].value = 0.5;
    auto rb = model_from_parameters(base, bad);
    REQUIRE_FALSE(rb.has_value());
    REQUIRE(rb.error().code == ErrorCode::InvalidArgument);

    // Invalid range (<= 0) rejected.
    auto bad2 = params;
    bad2[2].value = 0.0;
    auto rb2 = model_from_parameters(base, bad2);
    REQUIRE_FALSE(rb2.has_value());
    REQUIRE(rb2.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-037: errors on unusable input and cancelled context", "[t-037]") {
    std::vector<gs::core::Point3D> pts;
    for (int iy = 0; iy < 8; ++iy) {
        for (int ix = 0; ix < 8; ++ix) {
            const double x = ix * 3.0 + 0.13 * ((ix + 2 * iy) % 4);
            const double y = iy * 3.0 + 0.17 * ((iy + 3 * ix) % 4);
            pts.push_back(gs::core::Point3D{x, y, std::sin(0.3 * x) + std::cos(0.2 * y)});
        }
    }
    PolarGridConfig pc;
    pc.radial_bins = 8;
    pc.angular_bins = 12;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    const auto& grid = *grid_r;

    AutoFitConfig cfg;
    cfg.initial_model = make_spherical_model(1.0, 8.0, 1.0, 0.0, 0.05);

    // Pre-cancelled context -> Cancelled.
    {
        JobContext ctx;
        ctx.request_cancel();
        auto r = autofit_variogram(grid, cfg, ctx);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::Cancelled);
    }

    // Live cancellation from a progress callback after the first iteration.
    {
        JobContext ctx;
        int calls = 0;
        ctx.set_progress_callback([&](double, std::string_view) {
            ++calls;
            ctx.request_cancel();
        });
        cfg.max_iterations = 500;
        cfg.target_precision = 1e-12;
        auto r = autofit_variogram_ex(grid, cfg, ctx);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::Cancelled);
        REQUIRE(calls >= 1);
    }

    // Live cancellation from another thread mid-flight.
    {
        JobContext ctx;
        std::thread canceller([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            ctx.request_cancel();
        });
        AutoFitConfig slow = cfg;
        slow.max_iterations = 100000;
        slow.target_precision = 1e-14;
        auto r = autofit_variogram_ex(grid, slow, ctx);
        canceller.join();
        if (!r.has_value()) {
            REQUIRE(r.error().code == ErrorCode::Cancelled);
        }
        // If it converged before the canceller ran, that is acceptable too.
        REQUIRE((r.has_value() || r.error().code == ErrorCode::Cancelled));
    }

    // Empty grid -> InvalidArgument.
    {
        PolarVariogramGrid empty;
        auto r = autofit_variogram_ex(empty, cfg);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }

    // Bad config values.
    {
        AutoFitConfig bad = cfg;
        bad.target_precision = 0.0;
        auto r = autofit_variogram_ex(grid, bad);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);

        AutoFitConfig bad2 = cfg;
        bad2.max_iterations = -1;
        auto r2 = autofit_variogram_ex(grid, bad2);
        REQUIRE_FALSE(r2.has_value());
        REQUIRE(r2.error().code == ErrorCode::InvalidArgument);
    }
}

TEST_CASE("T-037: Oracle G-04 recovers synthetic Spherical+Aniso within 3%", "[t-037]") {
    // Truth from Oracle G-04 (g04_variogram_autofit.py):
    // C = 10, A = 50, c0 = 1, anisotropy (ratio = 2.0, angle = 30 deg),
    // 25 radial x 18 angular cells, max lag = 200, +/- 0.2% noise.
    const double C_true = 10.0;
    const double A_true = 50.0;
    const double rho_true = 2.0;
    const double theta_true = 30.0;
    const double nugget_true = 1.0;

    const auto truth = make_spherical_model(C_true, A_true, rho_true, theta_true, nugget_true);
    const auto grid = make_oracle_g04_grid(truth, 25, 18, 200.0, 0.002, 777ULL);
    REQUIRE(grid.populated_cells().size() == 25u * 18u);

    for (auto kind : {AutoFitObjective::CressieWLS, AutoFitObjective::L1,
                      AutoFitObjective::Default}) {
        CAPTURE(autofit_objective_name(kind));
        AutoFitConfig cfg;
        cfg.objective = kind;
        cfg.initial_model = make_spherical_model(5.0, 30.0, 1.2, 10.0, 0.3);
        cfg.target_precision = 1e-8;
        cfg.brent_tolerance = 1e-9;
        cfg.max_iterations = 250;

        auto res = autofit_variogram_ex(grid, cfg);
        REQUIRE(res.has_value());

        const auto& c = res->model.components.at(0);
        const double C_fit = c.scale;
        const double A_fit = c.range;
        const double rho_fit = c.anisotropy.ratio;
        const double theta_fit = c.anisotropy.angle_degrees;
        const double nugget_fit = res->model.nugget();

        INFO("C_fit=" << C_fit << " (true " << C_true << ")");
        INFO("A_fit=" << A_fit << " (true " << A_true << ")");
        INFO("rho_fit=" << rho_fit << " (true " << rho_true << ")");
        INFO("theta_fit=" << theta_fit << " (true " << theta_true << ")");
        INFO("nugget_fit=" << nugget_fit << " (true " << nugget_true << ")");
        INFO("iterations=" << res->iterations << " evals=" << res->evaluations
                           << " objective=" << res->objective << " cells=" << res->cells_used);

        REQUIRE(res->converged);
        REQUIRE(std::abs(C_fit - C_true) / C_true < 0.03);
        REQUIRE(std::abs(A_fit - A_true) / A_true < 0.03);
        REQUIRE(std::abs(rho_fit - rho_true) / rho_true < 0.03);
        REQUIRE(std::abs(theta_fit - theta_true) / theta_true < 0.03);
        REQUIRE(std::abs(nugget_fit - nugget_true) / nugget_true < 0.03);
        REQUIRE(res->model.validate().has_value());
    }
}

TEST_CASE("T-037: multi-start consistency on simulated field & angle wrap", "[t-037]") {
    // Simulated Gaussian field realization: because a single finite realization
    // has ergodic variance, verify both starts converge to the SAME empirical
    // optimum and strictly improve on (or match) the objective at truth.
    const auto truth = make_spherical_model(10.0, 50.0, 2.0, 30.0, 1.0);
    const auto pts = simulate_spherical_field(truth, 900, 300.0, 0xA170F127ULL);
    PolarGridConfig pc;
    pc.radial_bins = 16;
    pc.angular_bins = 24;
    pc.max_distance = 140.0;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    const auto& grid = *grid_r;

    const auto obj_true = evaluate_autofit_objective(grid, truth, AutoFitObjective::CressieWLS, 120.0);
    REQUIRE(obj_true.has_value());

    AutoFitConfig cfg1;
    cfg1.objective = AutoFitObjective::CressieWLS;
    cfg1.initial_model = make_spherical_model(5.0, 30.0, 1.2, 10.0, 0.3);
    cfg1.max_distance = 120.0;
    cfg1.target_precision = 1e-7;
    cfg1.brent_tolerance = 1e-8;
    cfg1.max_iterations = 250;

    AutoFitConfig cfg2 = cfg1;
    cfg2.initial_model = make_spherical_model(18.0, 90.0, 4.0, 145.0, 2.5);

    auto r1 = autofit_variogram_ex(grid, cfg1);
    auto r2 = autofit_variogram_ex(grid, cfg2);
    REQUIRE(r1.has_value());
    REQUIRE(r2.has_value());
    REQUIRE(r1->converged);
    REQUIRE(r2->converged);
    REQUIRE(r1->objective <= *obj_true + 1e-9);
    REQUIRE(std::abs(r1->objective - r2->objective) <= 1e-3 * (1.0 + r1->objective));
    REQUIRE(std::abs(r1->model.components[0].scale - r2->model.components[0].scale) < 0.05);
    REQUIRE(std::abs(r1->model.components[0].range - r2->model.components[0].range) < 0.5);

    // Angle near 180 deg starting from 5 deg (must cross barrier via coarse scan).
    const auto wrap_truth = make_spherical_model(10.0, 45.0, 2.5, 172.0, 0.5);
    const auto wrap_grid = make_oracle_g04_grid(wrap_truth, 20, 24, 150.0, 0.0, 42ULL);
    AutoFitConfig wrap_cfg;
    wrap_cfg.objective = AutoFitObjective::CressieWLS;
    wrap_cfg.initial_model = make_spherical_model(4.0, 25.0, 1.1, 5.0, 2.0);
    wrap_cfg.target_precision = 1e-8;
    wrap_cfg.brent_tolerance = 1e-9;
    wrap_cfg.max_iterations = 250;
    auto wr = autofit_variogram_ex(wrap_grid, wrap_cfg);
    REQUIRE(wr.has_value());
    REQUIRE(wr->converged);
    const auto& wc = wr->model.components[0];
    REQUIRE(std::abs(wc.scale - 10.0) / 10.0 < 0.01);
    REQUIRE(std::abs(wc.range - 45.0) / 45.0 < 0.01);
    REQUIRE(std::abs(wc.anisotropy.ratio - 2.5) / 2.5 < 0.01);
    REQUIRE(std::abs(wc.anisotropy.angle_degrees - 172.0) < 0.5);
    REQUIRE(std::abs(wr->model.nugget() - 0.5) / 0.5 < 0.01);
}

TEST_CASE("T-037: multi-component nested model fitting", "[t-037]") {
    VariogramModel truth;
    truth.nugget_micro = 0.5;
    VariogramComponent c0;
    c0.type = VariogramModelType::Spherical;
    c0.scale = 6.0;
    c0.range = 30.0;
    c0.anisotropy = Anisotropy{1.5, 20.0};
    VariogramComponent c1;
    c1.type = VariogramModelType::Exponential;
    c1.scale = 4.0;
    c1.range = 80.0;
    c1.anisotropy = Anisotropy{2.0, 110.0};
    truth.components = {c0, c1};

    const auto grid = make_oracle_g04_grid(truth, 24, 24, 200.0, 0.0, 99ULL);

    VariogramModel init = truth;
    init.nugget_micro = 1.0;
    init.components[0].scale = 4.0;
    init.components[0].range = 20.0;
    init.components[0].anisotropy = Anisotropy{1.2, 10.0};
    init.components[1].scale = 7.0;
    init.components[1].range = 55.0;
    init.components[1].anisotropy = Anisotropy{1.5, 95.0};

    const auto params = default_autofit_parameters(grid, init);
    // nugget + 2 * (scale, range, ratio, angle) = 9
    REQUIRE(params.size() == 9);
    REQUIRE(params[5].name == "component[1].scale");
    REQUIRE(params[8].name == "component[1].angle");

    AutoFitConfig cfg;
    cfg.objective = AutoFitObjective::CressieWLS;
    cfg.initial_model = init;
    cfg.target_precision = 1e-8;
    cfg.brent_tolerance = 1e-9;
    cfg.max_iterations = 300;
    auto res = autofit_variogram_ex(grid, cfg);
    REQUIRE(res.has_value());
    REQUIRE(res->objective < 1e-2 * res->initial_objective);
    REQUIRE(res->objective < 1e-2);
    REQUIRE(res->model.validate().has_value());
}

TEST_CASE("T-037: L1 and Default objectives also reduce the objective", "[t-037]") {
    std::vector<gs::core::Point3D> pts;
    std::mt19937_64 rng(12345);
    std::uniform_real_distribution<double> ud(0.0, 60.0);
    for (int i = 0; i < 150; ++i) {
        const double x = ud(rng);
        const double y = ud(rng);
        const double z = std::sin(0.21 * x) + 0.6 * std::cos(0.33 * y) + 0.05 * x;
        pts.push_back(gs::core::Point3D{x, y, z});
    }
    PolarGridConfig pc;
    pc.radial_bins = 20;
    pc.angular_bins = 18;
    pc.max_distance = 30.0;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    const auto& grid = *grid_r;

    for (auto kind : {AutoFitObjective::Default, AutoFitObjective::CressieWLS,
                      AutoFitObjective::L1}) {
        AutoFitConfig cfg;
        cfg.objective = kind;
        cfg.initial_model = make_spherical_model(2.0, 10.0, 1.0, 0.0, 0.1);
        cfg.target_precision = 1e-5;
        cfg.max_iterations = 40;
        auto res = autofit_variogram_ex(grid, cfg);
        REQUIRE(res.has_value());
        // The optimizer must not make the objective worse.
        REQUIRE(res->objective <= res->initial_objective + 1e-12);

        // Reported final objective matches an independent evaluation.
        auto chk = evaluate_autofit_objective(grid, res->model, kind);
        REQUIRE(chk.has_value());
        REQUIRE(std::abs(*chk - res->objective) <= 1e-8 * (1.0 + std::abs(*chk)));
    }
}
