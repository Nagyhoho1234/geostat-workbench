// =============================================================================
//  tests/gs_gridding/test_f29_gridding.cpp — Finalization Task F-29
//  Regression tests for:
//    * Indicator Kriging (binary [0,1] probabilities, multi-cutoff order-relation
//      correction, monotonic E-type & quantiles, Ordinary & Simple IK)
//    * Cross-Variogram / Cross-Covariance C_12(h) (collocated & non-collocated)
//    * VariogramAutoFit Covariance / Correlation estimators & nugget_error
//    * Local-neighborhood Kriging vs Global, Simple Kriging, Faults/Sectors
//    * Negative Cross-Covariance C_ZU(h) < 0 Cokriging + local Cokriging
//    * CGAL CDT faulted triangulation + CW ESRI Shapefile winding + DBF date
//    * Precomputed-adjacency Natural Neighbor + Anisotropy
//    * Single-applied anisotropy in gather_neighbors, KD-tree k-NN at r=0
//    * RBF anisotropy, duplicate-XY merging & JobContext cancellation
//    * Single-metric Data Metrics & anisotropic Density area
//    * PipelineCore log10-after-clip & fault-before-sector-cap
//    * HTML report formatters (all 6 report types)
//    * Multi-threaded parallel determinism & unified gridding.hpp `grid_data`
// =============================================================================

#include "gridding.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <string>
#include <vector>
#include <cstddef>
#include <iterator>
#include <span>
#include <system_error>

using Catch::Approx;
using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

VariogramModel make_spherical(double scale, double range, double nugget = 0.0,
                              double ratio = 1.0, double angle = 0.0) {
    VariogramModel m;
    m.nugget_micro = nugget;
    VariogramComponent c;
    c.type = VariogramModelType::Spherical;
    c.scale = scale;
    c.range = range;
    c.anisotropy = Anisotropy{ratio, angle};
    m.components.push_back(c);
    return m;
}

std::vector<PipelinePoint> make_ramp_samples(int nx = 8, int ny = 8) {
    std::vector<PipelinePoint> pts;
    pts.reserve(static_cast<std::size_t>(nx * ny));
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const double x = static_cast<double>(i) / static_cast<double>(nx - 1) * 10.0;
            const double y = static_cast<double>(j) / static_cast<double>(ny - 1) * 10.0;
            const double jx = 0.05 * std::sin(3.1 * double(i + 7 * j));
            const double jy = 0.05 * std::cos(5.3 * double(i + 7 * j));
            const double px = x + jx;
            const double py = y + jy;
            pts.push_back(PipelinePoint{px, py, 2.0 * px + 0.5 * py});
        }
    }
    return pts;
}

double read_le64(const std::vector<uint8_t>& buf, size_t off) {
    uint64_t bits = 0;
    for (int b = 0; b < 8; ++b) {
        bits |= static_cast<uint64_t>(buf[off + static_cast<size_t>(b)]) << (8 * b);
    }
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof(d));
    return d;
}

}  // namespace

// =============================================================================
//  1. Indicator Kriging: binary probabilities in [0, 1] + monotonic multi-cutoff
//     E-type & quantile estimation
// =============================================================================
TEST_CASE("F-29 Indicator Kriging: binary probabilities & multi-cutoff E-type",
          "[f29][indicator]") {
    const auto pts = make_ramp_samples(7, 7);
    GridGeometry geom{11, 11, 0.0, 10.0, 0.0, 10.0};

    SECTION("Binary cutoff probabilities lie in [0, 1] and follow spatial trend") {
        IndicatorKrigingConfig cfg;
        cfg.cutoffs = {10.0};
        cfg.default_model = make_spherical(0.25, 6.0, 0.01);
        cfg.type = IndicatorKrigingType::Ordinary;
        cfg.output_mode = IndicatorOutputMode::Probability;

        auto grid = grid_indicator_kriging(pts, geom, cfg);
        REQUIRE(grid.has_value());
        REQUIRE(grid->nodata_count == 0);

        for (double v : grid->z) {
            CHECK(v >= 0.0);
            CHECK(v <= 1.0);
        }
        // Left edge (x=0, z~0..5 <= 10) has high P(Z <= 10); right edge (x=10, z~20..25) has low P.
        CHECK(grid->at(5, 0) > 0.85);
        CHECK(grid->at(5, 10) < 0.15);
    }

    SECTION("Multi-cutoff order-relation correction, monotonic E-type & quantiles") {
        // Direct unit test of Deutsch & Journel order-relation correction on non-monotonic raw estimates.
        std::vector<double> raw = {-0.1, 0.45, 0.35, 0.80, 1.15};
        indicator_order_relation_correct(raw);
        for (std::size_t k = 0; k < raw.size(); ++k) {
            CHECK(raw[k] >= 0.0);
            CHECK(raw[k] <= 1.0);
            if (k > 0) CHECK(raw[k] >= raw[k - 1] - 1e-15);
        }

        IndicatorKrigingConfig cfg;
        cfg.cutoffs = {4.0, 8.0, 12.0, 16.0, 20.0};
        cfg.default_model = make_spherical(0.25, 6.0, 0.01);
        cfg.type = IndicatorKrigingType::Simple;
        cfg.output_mode = IndicatorOutputMode::EType;
        cfg.quantile = 0.5;
        cfg.max_neighbors = 16;

        auto full = grid_indicator_kriging_full(pts, geom, cfg);
        REQUIRE(full.has_value());
        REQUIRE(full->cutoffs.size() == 5);
        REQUIRE(full->probabilities.size() == 5);

        // Every node satisfies 0 <= F*(z_0) <= F*(z_1) <= ... <= F*(z_4) <= 1.
        for (std::size_t idx = 0; idx < geom.node_count(); ++idx) {
            for (std::size_t k = 0; k < 5; ++k) {
                const double p = full->probabilities[k].z[idx];
                CHECK(p >= 0.0);
                CHECK(p <= 1.0);
                if (k > 0) {
                    CHECK(p >= full->probabilities[k - 1].z[idx] - 1e-12);
                }
            }
        }

        // E-type increases monotonically along the +x ramp (mid-row).
        CHECK(full->e_type.at(5, 10) > full->e_type.at(5, 5));
        CHECK(full->e_type.at(5, 5) > full->e_type.at(5, 0));

        // Median quantile tracks the ramp similarly.
        CHECK(full->quantile_grid.at(5, 10) > full->quantile_grid.at(5, 0));

        // Single-grid facade returns E-type matching full->e_type.
        auto et = grid_indicator_kriging(pts, geom, cfg);
        REQUIRE(et.has_value());
        CHECK(et->at(5, 5) == Approx(full->e_type.at(5, 5)).margin(1e-12));
    }
}

// =============================================================================
//  2. Cross-Variogram & Cross-Covariance C_12(h)
// =============================================================================
TEST_CASE("F-29 Cross-Variogram / Cross-Covariance C_12(h)", "[f29][variogram][cross]") {
    std::vector<gs::core::Point3D> primary;
    std::vector<gs::core::Point3D> neg_secondary;
    std::vector<gs::core::Point3D> offset_secondary;

    for (int iy = 0; iy < 8; ++iy) {
        for (int ix = 0; ix < 8; ++ix) {
            const double x = static_cast<double>(ix) * 2.0;
            const double y = static_cast<double>(iy) * 2.0;
            const double z1 = std::sin(0.35 * x) + std::cos(0.25 * y);
            primary.push_back(gs::core::Point3D{x, y, z1});
            neg_secondary.push_back(gs::core::Point3D{x, y, -2.0 * z1 + 5.0});
            offset_secondary.push_back(gs::core::Point3D{x + 0.5, y + 0.5, 1.5 * z1});
        }
    }

    PolarGridConfig pc;
    pc.radial_bins = 10;
    pc.angular_bins = 6;
    pc.max_distance = 12.0;

    // Self cross-variogram matches auto-variogram exactly.
    auto auto_g = PolarVariogramGrid::compute(primary, pc);
    auto self_cross = PolarVariogramGrid::compute_cross(primary, primary, pc);
    REQUIRE(auto_g.has_value());
    REQUIRE(self_cross.has_value());
    REQUIRE(self_cross->total_pairs() == auto_g->total_pairs());
    for (int ka = 0; ka < pc.angular_bins; ++ka) {
        for (int kr = 0; kr < pc.radial_bins; ++kr) {
            const auto& ca = auto_g->cell(kr, ka);
            const auto& cc = self_cross->cell(kr, ka);
            REQUIRE(cc.count == ca.count);
            if (ca.count > 0) {
                CHECK(cc.semivariogram == Approx(ca.semivariogram).margin(1e-12));
                CHECK(cc.covariance == Approx(ca.covariance).margin(1e-12));
                CHECK(cc.correlation == Approx(ca.correlation).margin(1e-12));
            }
        }
    }

    // Negatively correlated collocated variables yield negative C_12(h) and gamma_12(h).
    auto neg_cross = PolarVariogramGrid::compute_cross(primary, neg_secondary, pc);
    REQUIRE(neg_cross.has_value());
    CHECK(neg_cross->global_variance() < 0.0);
    const auto neg_cells = neg_cross->slice_cone(0.0, 90.0);
    REQUIRE(!neg_cells.empty());
    CHECK(neg_cells.front().covariance < 0.0);
    CHECK(neg_cells.front().correlation < -0.5);
    CHECK(neg_cells.front().semivariogram < 0.0);

    // Non-collocated positively correlated variables yield positive short-lag C_12(h).
    auto off_cross = PolarVariogramGrid::compute_cross(primary, offset_secondary, pc);
    REQUIRE(off_cross.has_value());
    const auto off_cells = off_cross->slice_cone(0.0, 90.0);
    REQUIRE(!off_cells.empty());
    CHECK(off_cells.front().covariance > 0.0);
    CHECK(off_cells.front().correlation > 0.5);
}

// =============================================================================
//  3. VariogramAutoFit: Covariance/Correlation estimators & nugget_error
// =============================================================================
TEST_CASE("F-29 VariogramAutoFit: Covariance/Correlation transform & nugget_error",
          "[f29][autofit]") {
    // Generate spatially correlated samples on a grid.
    std::vector<gs::core::Point3D> pts;
    for (int iy = 0; iy < 14; ++iy) {
        for (int ix = 0; ix < 14; ++ix) {
            const double x = static_cast<double>(ix) * 3.0;
            const double y = static_cast<double>(iy) * 3.0;
            const double z = 3.0 * std::sin(0.18 * x) * std::cos(0.15 * y) +
                             1.5 * std::cos(0.12 * (x + y));
            pts.push_back(gs::core::Point3D{x, y, z});
        }
    }
    PolarGridConfig pc;
    pc.radial_bins = 12;
    pc.angular_bins = 6;
    pc.max_distance = 24.0;
    auto grid_r = PolarVariogramGrid::compute(pts, pc);
    REQUIRE(grid_r.has_value());
    const auto& grid = *grid_r;

    // Verify objective transforms gamma(h) -> C(0) - gamma(h) for Covariance
    // and 1 - gamma(h)/C(0) for Correlation.
    const auto model = make_spherical(4.0, 12.0, 0.2);
    auto cov_obj = evaluate_autofit_objective(grid, model, AutoFitObjective::Default,
                                              18.0, VariogramEstimator::Covariance);
    auto corr_obj = evaluate_autofit_objective(grid, model, AutoFitObjective::Default,
                                               18.0, VariogramEstimator::Correlation);
    REQUIRE(cov_obj.has_value());
    REQUIRE(corr_obj.has_value());

    double ref_cov = 0.0;
    double ref_corr = 0.0;
    const double sill = model.total_sill();
    for (const auto& c : grid.populated_cells()) {
        if (c.mean_radius <= 0.0 || c.mean_radius > 18.0) continue;
        const double ang = c.mean_angle_deg * (kPi / 180.0);
        const double g = model.evaluate(c.mean_radius * std::cos(ang),
                                        c.mean_radius * std::sin(ang));
        const double dcov = c.covariance - (sill - g);
        const double dcorr = c.correlation - (1.0 - g / sill);
        ref_cov += dcov * dcov;
        ref_corr += dcorr * dcorr;
    }
    CHECK(*cov_obj == Approx(ref_cov).margin(1e-9));
    CHECK(*corr_obj == Approx(ref_corr).margin(1e-9));

    // AutoFit with Covariance estimator reduces objective cleanly.
    AutoFitConfig cov_cfg;
    cov_cfg.estimator = VariogramEstimator::Covariance;
    cov_cfg.objective = AutoFitObjective::Default;
    cov_cfg.max_distance = 18.0;
    cov_cfg.initial_model = make_spherical(2.0, 8.0, 0.1);
    cov_cfg.max_iterations = 60;
    auto cov_fit = autofit_variogram_ex(grid, cov_cfg);
    REQUIRE(cov_fit.has_value());
    CHECK(cov_fit->objective <= cov_fit->initial_objective + 1e-12);

    // AutoFit with Correlation estimator reduces objective cleanly.
    AutoFitConfig corr_cfg = cov_cfg;
    corr_cfg.estimator = VariogramEstimator::Correlation;
    auto corr_fit = autofit_variogram_ex(grid, corr_cfg);
    REQUIRE(corr_fit.has_value());
    CHECK(corr_fit->objective <= corr_fit->initial_objective + 1e-12);

    // Exposing nugget_error optimization in build_layout.
    auto params_with_err = default_autofit_parameters(grid, cov_cfg.initial_model,
                                                      18.0, VariogramEstimator::Classical, true);
    REQUIRE(params_with_err.size() == 6);
    CHECK(params_with_err[0].name == "nugget");
    CHECK(params_with_err[1].name == "nugget_error");

    AutoFitConfig ne_cfg;
    ne_cfg.initial_model = make_spherical(2.0, 8.0, 0.0);
    ne_cfg.initial_model.nugget_error = 0.25;
    ne_cfg.optimize_nugget_error = true;
    ne_cfg.parameters = params_with_err;
    ne_cfg.parameters[0].value = 0.0;
    ne_cfg.parameters[0].frozen = true;  // freeze nugget_micro, optimize nugget_error
    ne_cfg.max_distance = 18.0;
    ne_cfg.max_iterations = 40;
    auto ne_fit = autofit_variogram_ex(grid, ne_cfg);
    REQUIRE(ne_fit.has_value());
    CHECK(ne_fit->parameters.size() == 6);
    CHECK(ne_fit->model.nugget_micro == 0.0);
    CHECK(ne_fit->objective <= ne_fit->initial_objective + 1e-12);
}

// =============================================================================
//  4. Kriging (Local vs Global, Simple Kriging, Faults/Sectors) & Negative Cokriging
// =============================================================================
TEST_CASE("F-29 Kriging: local search scalability, Simple Kriging & faults",
          "[f29][kriging]") {
    // 400 scattered samples: local search (max_neighbors = 12) skips global O(N^3).
    std::vector<PipelinePoint> big_pts;
    big_pts.reserve(400);
    for (int j = 0; j < 20; ++j) {
        for (int i = 0; i < 20; ++i) {
            const double x = static_cast<double>(i) * 0.5 + 0.03 * std::sin(double(i * 3 + j));
            const double y = static_cast<double>(j) * 0.5 + 0.03 * std::cos(double(j * 5 + i));
            big_pts.push_back(PipelinePoint{x, y, std::sin(0.4 * x) + std::cos(0.4 * y)});
        }
    }

    KrigingConfig local_cfg;
    local_cfg.model = make_spherical(1.0, 3.0, 0.0);
    local_cfg.drift = KrigingDrift::Ordinary;
    local_cfg.max_neighbors = 12;
    local_cfg.search_radius = 4.0;

    GridGeometry geom{15, 15, 0.5, 9.0, 0.5, 9.0};
    auto local_grid = grid_kriging(big_pts, geom, local_cfg);
    REQUIRE(local_grid.has_value());
    CHECK(local_grid->nodata_count == 0);
    // Spot accuracy on smooth field.
    const double mid_true = std::sin(0.4 * geom.x_at(7)) + std::cos(0.4 * geom.y_at(7));
    CHECK(std::fabs(local_grid->at(7, 7) - mid_true) < 0.05);

    // Simple Kriging: exact at samples, reverts to known `simple_mean` beyond range.
    std::vector<PipelinePoint> sp = {{0.0, 0.0, 10.0}, {1.0, 0.0, 12.0}, {0.0, 1.0, 8.0}};
    KrigingConfig sk_cfg;
    sk_cfg.model = make_spherical(2.0, 2.0, 0.0);
    sk_cfg.drift = KrigingDrift::Simple;
    sk_cfg.simple_mean = 50.0;
    sk_cfg.solver_mode = KrigingSolverMode::StdDev;
    auto sk = KrigingSolver::create(sp, sk_cfg);
    REQUIRE(sk.has_value());
    CHECK(sk->drift_term_count() == 0);
    CHECK(kriging_drift_name(KrigingDrift::Simple) == "Simple");

    auto at_sample = sk->evaluate(Point2D{0.0, 0.0});
    REQUIRE(at_sample.has_value());
    CHECK(at_sample->valid);
    CHECK(at_sample->value == Approx(10.0).margin(1e-10));
    CHECK(at_sample->variance == Approx(0.0).margin(1e-10));

    // Far outside variogram range -> value == simple_mean (50.0), variance == sill (2.0).
    auto far = sk->evaluate(Point2D{100.0, 100.0});
    REQUIRE(far.has_value());
    CHECK(far->valid);
    CHECK(far->value == Approx(50.0).margin(1e-10));
    CHECK(far->variance == Approx(2.0).margin(1e-10));

    // Fault barrier in local Kriging isolates opposite sides of a fault.
    std::vector<PipelinePoint> fpts = {
        {-2.0, 0.0, 0.0}, {-1.0, 1.0, 0.0}, {-1.0, -1.0, 0.0},
        { 1.0, 1.0, 100.0}, { 1.0, -1.0, 100.0}, { 2.0, 0.0, 100.0},
    };
    ConstraintLine fault;
    fault.vertices = {Point2D{0.0, -10.0}, Point2D{0.0, 10.0}};
    fault.is_fault = true;
    KrigingConfig fcfg;
    fcfg.model = make_spherical(10.0, 5.0, 0.0);
    fcfg.constraints.push_back(fault);
    auto fk = KrigingSolver::create(fpts, fcfg);
    REQUIRE(fk.has_value());
    auto left_est = fk->evaluate(Point2D{-0.5, 0.0});
    auto right_est = fk->evaluate(Point2D{0.5, 0.0});
    REQUIRE(left_est.has_value());
    REQUIRE(right_est.has_value());
    CHECK(left_est->value == Approx(0.0).margin(1e-9));
    CHECK(right_est->value == Approx(100.0).margin(1e-9));
}

TEST_CASE("F-29 Cokriging: negative cross-covariance C_ZU < 0 & local search",
          "[f29][cokriging]") {
    // Primary Z = f(x, y); Secondary U = -2 * f(x, y) + 5 (anti-correlated!).
    auto field = [](double x, double y) {
        return std::sin(2.5 * x) * std::cos(2.5 * y) + 0.3 * x;
    };
    std::vector<PipelinePoint> pri, sec;
    for (int i = 0; i < 16; ++i) {
        const double x = std::fmod(0.7548776662 * double(i + 1), 1.0);
        const double y = std::fmod(0.5698402910 * double(i + 1), 1.0);
        pri.push_back(PipelinePoint{x, y, field(x, y)});
    }
    for (int i = 0; i < 100; ++i) {
        const double x = std::fmod(0.7548776662 * double(i + 1) + 0.31, 1.0);
        const double y = std::fmod(0.5698402910 * double(i + 1) + 0.17, 1.0);
        sec.push_back(PipelinePoint{x, y, -2.0 * field(x, y) + 5.0});
    }

    CokrigingConfig cfg;
    cfg.model_zz = make_spherical(1.0, 0.4);
    cfg.model_uu = make_spherical(4.0, 0.4);
    cfg.model_zu = make_spherical(-1.8, 0.4);  // negative cross-covariance: |-1.8| <= sqrt(1*4)=2
    cfg.type = CokrigingType::Simple;
    cfg.max_neighbors = 12;

    REQUIRE(validate_cokriging_config(cfg).has_value());

    // Negative cross-covariance violating Cauchy-Schwarz (|-2.5| > 2) must be rejected.
    CokrigingConfig bad = cfg;
    bad.model_zu = make_spherical(-2.5, 0.4);
    CHECK_FALSE(validate_cokriging_config(bad).has_value());

    GridGeometry geom{11, 11, 0.05, 0.95, 0.05, 0.95};
    auto ck_grid = grid_cokriging(pri, sec, geom, cfg);
    REQUIRE(ck_grid.has_value());

    KrigingConfig kcfg;
    kcfg.model = cfg.model_zz;
    kcfg.drift = KrigingDrift::Simple;
    auto ok_grid = grid_kriging(pri, geom, kcfg);
    REQUIRE(ok_grid.has_value());

    auto grid_rmse = [&](const Grid2D& g) {
        double sse = 0.0;
        for (uint64_t r = 0; r < geom.rows; ++r) {
            for (uint64_t c = 0; c < geom.cols; ++c) {
                const double e = g.at(r, c) - field(geom.x_at(c), geom.y_at(r));
                sse += e * e;
            }
        }
        return std::sqrt(sse / static_cast<double>(geom.node_count()));
    };
    CHECK(grid_rmse(*ck_grid) < grid_rmse(*ok_grid));
}

// =============================================================================
//  5. CGAL CDT Faulted Triangulation + CW .shp + Non-Hardcoded DBF Date
// =============================================================================
TEST_CASE("F-29 Triangulation: CGAL CDT constraints, CW SHP winding & DBF date",
          "[f29][triang]") {
    // 4 corners of a stretched rectangle where unconstrained Delaunay chooses
    // diagonal (0,0)-(1,1), while constrained Delaunay forces (0,1)-(1,0).
    std::vector<PipelinePoint> pts = {
        {0.0, 0.0, 1.0}, {4.0, 0.0, 2.0}, {4.0, 1.0, 3.0}, {0.0, 1.0, 4.0},
    };
    ConstraintLine diag;
    diag.vertices = {Point2D{0.0, 1.0}, Point2D{4.0, 0.0}};
    diag.is_fault = true;

    TriangConfig cfg;
    cfg.constraints.push_back(diag);
    auto model = LinearTriangulation::build(pts, cfg);
    REQUIRE(model.has_value());
    REQUIRE(model->triangles().size() == 2);

    // Verify constrained edge (0,1)-(4,0) is present in the mesh (no triangle crosses it).
    bool has_constrained_edge = false;
    for (const TriangTriangle& t : model->triangles()) {
        const size_t vs[3] = {t.a, t.b, t.c};
        for (int e = 0; e < 3; ++e) {
            const PipelinePoint& p0 = model->points()[vs[e]];
            const PipelinePoint& p1 = model->points()[vs[(e + 1) % 3]];
            const bool fwd = (p0.x == 0.0 && p0.y == 1.0 && p1.x == 4.0 && p1.y == 0.0);
            const bool rev = (p1.x == 0.0 && p1.y == 1.0 && p0.x == 4.0 && p0.y == 0.0);
            if (fwd || rev) has_constrained_edge = true;
        }
    }
    CHECK(has_constrained_edge);

    // Export .shp and verify CW outer-ring winding (signed area < 0) per ESRI spec.
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "gs_f29_shp_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto shp_path = dir / "cdt.shp";
    REQUIRE(model->export_shp(shp_path).has_value());

    {
        std::ifstream in(shp_path, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
        REQUIRE(bytes.size() > 100 + 8 + 48 + 4 * 16);
        // First record starts at offset 100: 8-byte record header, then shape content:
        // 4B type + 32B bbox + 4B num_parts + 4B num_points + 4B parts[0] = 48B -> points at +156.
        const size_t pt_off = 100 + 8 + 48;
        Point2D r[4];
        for (int k = 0; k < 4; ++k) {
            r[k].x = read_le64(bytes, pt_off + static_cast<size_t>(k) * 16);
            r[k].y = read_le64(bytes, pt_off + static_cast<size_t>(k) * 16 + 8);
        }
        CHECK(r[0].x == r[3].x);
        CHECK(r[0].y == r[3].y);
        // Signed area of CW ring must be strictly negative.
        const double signed_area2 = mesh_orient2d(r[0], r[1], r[2]);
        CHECK(signed_area2 < 0.0);
    }

    // Verify DBF header date is valid calendar yymmdd.
    {
        std::ifstream in(dir / "cdt.dbf", std::ios::binary);
        uint8_t hdr[32]{};
        in.read(reinterpret_cast<char*>(hdr), 32);
        CHECK(hdr[0] == 0x03);
        CHECK(hdr[2] >= 1);
        CHECK(hdr[2] <= 12);
        CHECK(hdr[3] >= 1);
        CHECK(hdr[3] <= 31);
    }

    std::filesystem::remove_all(dir, ec);
}

// =============================================================================
//  6. Fast Natural Neighbor with Anisotropy
// =============================================================================
TEST_CASE("F-29 Natural Neighbor: precomputed adjacency & anisotropy", "[f29][natneigh]") {
    auto pts = make_ramp_samples(10, 10);
    NatNeighConfig cfg;
    cfg.anisotropy = Anisotropy{2.5, 30.0};

    JobContext job;
    auto nn = NaturalNeighbor::build(pts, cfg, job);
    REQUIRE(nn.has_value());

    // Exact at sample locations under anisotropy.
    for (std::size_t i = 0; i < pts.size(); i += 7) {
        CHECK(nn->evaluate(pts[i].x, pts[i].y) == Approx(pts[i].z).margin(1e-8));
    }

    // Reproduces linear ramp everywhere inside hull even under anisotropy.
    GridGeometry geom{21, 21, 1.0, 9.0, 1.0, 9.0};
    auto g = nn->grid(geom, job);
    REQUIRE(g.has_value());
    CHECK(g->nodata_count == 0);
    for (uint64_t r = 0; r < geom.rows; r += 4) {
        for (uint64_t c = 0; c < geom.cols; c += 4) {
            const double expected = 2.0 * geom.x_at(c) + 0.5 * geom.y_at(r);
            CHECK(g->at(r, c) == Approx(expected).margin(1e-5));
        }
    }
}

// =============================================================================
//  7. gather_neighbors anisotropy fix, RBF upgrades, single-metric Data Metrics
// =============================================================================
TEST_CASE("F-29 gather_neighbors single anisotropy, RBF options & single DataMetric",
          "[f29][scalability]") {
    // gather_neighbors must NOT double-apply anisotropy ratio when radius_minor is set.
    std::vector<PipelinePoint> pts = {{0.0, 0.4, 1.0}, {0.0, 0.8, 2.0}, {1.5, 0.0, 3.0}};
    Anisotropy aniso{2.0, 0.0};
    auto nb = gather_neighbors(Point2D{0.0, 0.0}, pts, nullptr, aniso, 2.0, 0.5, {});
    // With R1=2.0, R2=0.5 (not double-scaled to 0.25!), (0, 0.4) IS inside and (0, 0.8) is outside.
    bool has_04 = false, has_08 = false, has_15 = false;
    for (const auto& g : nb) {
        if (g.index == 0) has_04 = true;
        if (g.index == 1) has_08 = true;
        if (g.index == 2) has_15 = true;
    }
    CHECK(has_04);
    CHECK_FALSE(has_08);
    CHECK(has_15);

    // RBF duplicate merging, anisotropic lag & cancellation.
    std::vector<PipelinePoint> rbf_pts = {
        {0.0, 0.0, 2.0}, {0.0, 0.0, 4.0},  // duplicate XY -> averaged to 3.0
        {1.0, 0.0, 5.0}, {0.0, 1.0, 7.0}, {1.0, 1.0, 9.0},
    };
    RbfConfig rcfg;
    rcfg.kernel = RbfKernel::Multiquadric;
    rcfg.anisotropy = Anisotropy{2.0, 45.0};
    rcfg.merge_duplicates = true;
    auto fit = fit_rbf(rbf_pts, rcfg);
    REQUIRE(fit.has_value());
    CHECK(fit->sample_count() == 4);
    CHECK(fit->evaluate(0.0, 0.0) == Approx(3.0).margin(1e-9));

    JobContext cancelled;
    cancelled.request_cancel();
    CHECK(fit_rbf(rbf_pts, rcfg, &cancelled).error().code == ErrorCode::Cancelled);

    // DataMetrics single-metric grid matches grid_all & Density accounts for anisotropy.ratio.
    std::vector<PipelinePoint> dm_pts = {
        {0.2, 0.0, 1.0}, {0.4, 0.0, 2.0}, {0.0, 0.2, 3.0}, {-0.2, 0.0, 4.0},
    };
    DataMetricsConfig dcfg;
    dcfg.search_radius = 1.0;
    dcfg.anisotropy = Anisotropy{2.0, 0.0};  // R1=1, R2=0.5 -> area = pi * 1 * 0.5
    auto dm = compute_data_metrics(dm_pts, Point2D{0.0, 0.0}, dcfg);
    REQUIRE(dm.has_value());
    CHECK((*dm)[DataMetric::Density] == Approx(4.0 / (kPi * 1.0 * 0.5)).margin(1e-11));

    GridGeometry dgeom{6, 6, -0.5, 0.5, -0.5, 0.5};
    auto ev = DataMetricsEvaluator::create(dm_pts, dcfg);
    REQUIRE(ev.has_value());
    auto all_dm = ev->grid_all(dgeom);
    REQUIRE(all_dm.has_value());
    for (DataMetric m : {DataMetric::ZMean, DataMetric::ZMedian, DataMetric::Density,
                         DataMetric::PlaneSlope, DataMetric::ZSkewness}) {
        auto single = ev->grid(m, dgeom);
        REQUIRE(single.has_value());
        const Grid2D& ref = (*all_dm)[static_cast<std::size_t>(m)];
        for (std::size_t i = 0; i < single->z.size(); ++i) {
            if (gs::core::is_nodata(ref.z[i])) {
                CHECK(gs::core::is_nodata(single->z[i]));
            } else {
                CHECK(single->z[i] == Approx(ref.z[i]).margin(1e-12));
            }
        }
    }
}

// =============================================================================
//  8. PipelineCore fixes: log10 after clip_to_bounds & fault-before-sector-cap
// =============================================================================
TEST_CASE("F-29 PipelineCore: log10 after clip & fault-before-sector-cap", "[f29][pipeline]") {
    // Out-of-bounds point with z = -5.0 must NOT break log10 when clip_to_bounds drops it.
    std::vector<PipelinePoint> in = {
        {1.0, 1.0, 10.0},
        {2.0, 2.0, 100.0},
        {99.0, 99.0, -5.0},  // outside bounds!
    };
    PreprocessConfig pcfg;
    pcfg.clip_to_bounds = true;
    pcfg.bounds = BBox2D{0.0, 10.0, 0.0, 10.0};
    pcfg.apply_log10 = true;
    std::vector<PipelinePoint> out;
    auto st = preprocess_points(in, pcfg, out);
    REQUIRE(st.has_value());
    REQUIRE(out.size() == 2);
    CHECK(out[0].z == Approx(1.0));
    CHECK(out[1].z == Approx(2.0));

    // Fault-filter-before-sector-cap in neighbors_of_source:
    // Source at (0, 0); fault at x = 0.5 blocks (1, 0) but does NOT block (0.3, 0)
    // Wait: reverse distances! Closer point (1, 0) is behind fault at x=0.5, while
    // farther unblocked point (-2, 0) or same-sector unblocked point (2, 0.01) behind
    // a finite fault segment:
    std::vector<PipelinePoint> npts = {
        {0.0, 0.0, 0.0},    // source (index 0)
        {1.0, 0.0, 1.0},    // closer, blocked by short fault at x=0.5, y in [-0.2, 0.2]
        {2.0, 0.5, 2.0},    // same sector 0, unblocked!
    };
    ConstraintLine short_fault;
    short_fault.vertices = {Point2D{0.5, -0.1}, Point2D{0.5, 0.1}};
    short_fault.is_fault = true;

    PipelineCore core;
    PipelineCore::BuildOptions bopts;
    bopts.constraints.push_back(short_fault);
    JobContext job;
    REQUIRE(core.build(npts, bopts, job).has_value());

    EllipseSectorQuery eq;
    eq.semi_major = 5.0;
    eq.semi_minor = 5.0;
    eq.sectors = 4;
    eq.max_per_sector = 1;  // cap = 1 per sector!
    eq.max_neighbors = 4;
    auto hits = core.neighbors_of_source(0, eq);
    REQUIRE(hits.has_value());
    // Must find index 2 (not drop sector 0 to empty because index 1 was fault-blocked!).
    REQUIRE(hits->size() == 1);
    CHECK((*hits)[0].index == 2);
}

// =============================================================================
//  9. HTML Report Formatters (all 6 types)
// =============================================================================
TEST_CASE("F-29 HTML statistical report formatters (all 6 types)", "[f29][reports][html]") {
    std::vector<Point2D> pts2 = {{0, 0}, {1, 2}, {2, 3.8}, {3, 6.1}, {4, 7.9}};
    auto pca = pca_2d(pts2);
    REQUIRE(pca.has_value());
    const std::string pca_html = format_pca_html(*pca);
    CHECK(pca_html.find("<section") != std::string::npos);
    CHECK(pca_html.find("<table>") != std::string::npos);
    CHECK(pca_html.find("PCA Report") != std::string::npos);

    std::vector<std::vector<double>> groups = {{1.0, 2.0, 3.0}, {10.0, 11.0, 12.0}};
    auto anova = anova_one_way(groups);
    REQUIRE(anova.has_value());
    const std::string anova_html = format_anova_html(*anova);
    CHECK(anova_html.find("One-Way ANOVA Report") != std::string::npos);
    CHECK(anova_html.find("</table>") != std::string::npos);

    auto ce = clark_evans(pts2, 40.0);
    REQUIRE(ce.has_value());
    const std::string ce_html = format_clark_evans_html(*ce);
    CHECK(ce_html.find("Clark-Evans") != std::string::npos);

    auto sk = skellam_quadrat(pts2, 2, 2);
    REQUIRE(sk.has_value());
    const std::string sk_html = format_skellam_html(*sk);
    CHECK(sk_html.find("Skellam") != std::string::npos);

    std::vector<double> vals = {1.0, 2.0, 3.0, 4.0, 5.0};
    auto desc = descriptive_stats(vals);
    REQUIRE(desc.has_value());
    const std::string desc_html = format_descriptive_html(*desc);
    CHECK(desc_html.find("Descriptive Statistics Report") != std::string::npos);

    std::vector<PipelinePoint> cv_pts = {{0, 0, 1}, {1, 0, 2}, {0, 1, 3}, {1, 1, 4}};
    CvConfig cvcfg;
    auto cv = run_cross_validation(
        cv_pts, cvcfg,
        [](std::span<const PipelinePoint> train, std::span<const PipelinePoint> targets)
            -> Result<std::vector<double>> {
            double mean = 0.0;
            for (const auto& p : train) mean += p.z;
            mean /= static_cast<double>(train.size());
            return std::vector<double>(targets.size(), mean);
        });
    REQUIRE(cv.has_value());
    const std::string cv_html = format_cv_html(*cv);
    CHECK(cv_html.find("Cross-Validation Report") != std::string::npos);
    CHECK(cv_html.find("RMSE") != std::string::npos);
}

// =============================================================================
//  10. Parallel Determinism (1 vs multi-thread) & Unified `gridding.hpp` Facade
// =============================================================================
TEST_CASE("F-29 Parallel determinism & unified grid_data facade", "[f29][parallel][facade]") {
    const auto pts = make_ramp_samples(8, 8);
    // 40x40 = 1600 nodes >= 1024 threshold so multi-thread JobScheduler executes.
    GridGeometry geom{40, 40, 0.5, 9.5, 0.5, 9.5};

    JobContext seq_job(1);
    JobContext par_job(4);

    // IDW: 1-thread vs 4-thread exact equality.
    {
        GriddingOptions opts;
        opts.method = GriddingMethod::InverseDistance;
        opts.idw.power = 2.0;
        opts.idw.max_neighbors = 12;
        auto g1 = grid_data(pts, geom, opts, seq_job);
        auto g4 = grid_data(pts, geom, opts, par_job);
        REQUIRE(g1.has_value());
        REQUIRE(g4.has_value());
        for (std::size_t i = 0; i < g1->z.size(); ++i) {
            CHECK(g1->z[i] == Approx(g4->z[i]).margin(1e-13));
        }
    }

    // Kriging: 1-thread vs 4-thread exact equality.
    {
        GriddingOptions opts;
        opts.method = GriddingMethod::Kriging;
        opts.kriging.model = make_spherical(1.0, 4.0, 0.0);
        opts.kriging.max_neighbors = 12;
        auto g1 = grid_data(pts, geom, opts, seq_job);
        auto g4 = grid_data(pts, geom, opts, par_job);
        REQUIRE(g1.has_value());
        REQUIRE(g4.has_value());
        for (std::size_t i = 0; i < g1->z.size(); ++i) {
            CHECK(g1->z[i] == Approx(g4->z[i]).margin(1e-12));
        }
    }

    // Unified facade smoke-check across additional methods.
    GridGeometry small_geom{9, 9, 1.0, 9.0, 1.0, 9.0};
    for (GriddingMethod m : {GriddingMethod::RadialBasisFunction,
                             GriddingMethod::ModifiedShepard,
                             GriddingMethod::Triangulation,
                             GriddingMethod::NaturalNeighbor,
                             GriddingMethod::NearestNeighbor,
                             GriddingMethod::MovingAverage,
                             GriddingMethod::PolynomialRegression,
                             GriddingMethod::LocalPolynomial,
                             GriddingMethod::DataMetrics,
                             GriddingMethod::MinimumCurvature}) {
        GriddingOptions opts;
        opts.method = m;
        opts.mincurv.max_iterations = 200;
        auto g = grid_data(pts, small_geom, opts);
        REQUIRE(g.has_value());
        CHECK(g->has_consistent_size());
        CHECK(g->nodata_count < g->z.size());
    }
}
