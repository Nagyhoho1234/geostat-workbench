// Unit tests of the Gridding Studio adapters (WS7a): gs.polar_grid,
// gs.powell, gs.kriging2d and the unified <-> GS 2D model bridge.
#include "gs_bridge.hpp"

#include "gw/engines/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>

using Catch::Approx;
using namespace gw;
using namespace gw::engines;

namespace {

Dataset make_dataset(std::size_t n, std::uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 100.0);
    Dataset d;
    d.name = "synthetic";
    Column x{"x", {}}, y{"y", {}}, v{"v", {}}, w{"w", {}};
    for (std::size_t i = 0; i < n; ++i) {
        const double xi = u(rng), yi = u(rng);
        x.values.push_back(xi);
        y.values.push_back(yi);
        v.values.push_back(std::sin(xi / 15.0) + 0.5 * std::cos(yi / 9.0) + 0.01 * u(rng));
        w.values.push_back(std::cos(xi / 20.0) + 0.02 * u(rng));
    }
    d.columns = {x, y, v, w};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2, 3};
    return d;
}

// Unified-convention reference for one structure (plan §3.1, horizontal):
// h = sqrt(major^2 + (minor/anis1)^2) / A, major along the azimuth.
double unified_h(const Structure& s, double dx, double dy) {
    const double az = s.aniso.azimuth * std::numbers::pi / 180.0;
    const double major = dx * std::sin(az) + dy * std::cos(az);
    const double minor = dx * std::cos(az) - dy * std::sin(az);
    return std::sqrt(major * major + (minor / s.aniso.anis1) * (minor / s.aniso.anis1)) / s.length;
}

double unified_sph(const VariogramModel& m, double dx, double dy) {
    if (dx == 0.0 && dy == 0.0) return 0.0;
    double g = m.nugget();
    for (const auto& s : m.structures) {
        const double h = unified_h(s, dx, dy);
        g += h < 1.0 ? s.sill * (1.5 * h - 0.5 * h * h * h) : s.sill;
    }
    return g;
}

ServiceRegistry& registry() {
    static ServiceRegistry r;
    static const bool once = [] {
        register_gs_services(r);
        return true;
    }();
    (void)once;
    return r;
}

}  // namespace

TEST_CASE("gs adapters are registered; Powell is the default fitter", "[gw_engines][gs]") {
    auto& r = registry();
    REQUIRE(r.create<IExperimentalEngine>(ids::kPolarGrid) != nullptr);
    REQUIRE(r.create<IVariogramFitter>(ids::kPowell) != nullptr);
    REQUIRE(r.create<IEstimator>(ids::kGsKriging) != nullptr);
    REQUIRE(r.default_id(ServiceKind::VariogramFitter) == std::string(ids::kPowell));
}

TEST_CASE("bridge: unified horizontal anisotropy maps exactly onto GS components", "[gw_engines][gs]") {
    VariogramModel m;
    m.nugget_micro = 0.2;
    m.nugget_error = 0.1;
    for (double anis1 : {1.0, 0.4, 2.5}) {
        m.structures = {Structure{StructureType::Spherical, 1.5, 30.0, 1.5, Anisotropy3{35.0, 0.0, 0.0, anis1, 1.0}}};
        auto g = gsadapt::to_gs_model(m);
        REQUIRE(g.has_value());
        for (double dx : {-20.0, 0.0, 3.0, 17.0, 45.0})
            for (double dy : {-11.0, 0.0, 8.0, 29.0}) {
                INFO("anis1 " << anis1 << " d=(" << dx << "," << dy << ")");
                CHECK(g->evaluate(dx, dy) == Approx(unified_sph(m, dx, dy)).epsilon(1e-12).margin(1e-12));
            }
        auto back = gsadapt::from_gs_model(*g);
        REQUIRE(back.has_value());
        CHECK_FALSE(back->vertical_defined);
    }
    m.structures = {Structure{StructureType::HoleEffectCos, 1.0, 10.0}};
    CHECK_FALSE(gsadapt::to_gs_model(m).has_value());
    // Dipping/plunging anisotropy: contract C3 (convert.hpp, to_gs2d) maps the
    // horizontal section of the ellipsoid, exact for every separation with dz = 0.
    m.structures = {Structure{StructureType::Spherical, 1.0, 10.0, 1.5, Anisotropy3{20.0, 30.0, 15.0, 0.5, 0.3}}};
    auto dipping = gsadapt::to_gs_model(m);
    REQUIRE(dipping.has_value());
    for (double dx : {-20.0, 0.0, 3.0, 7.0, 12.0})
        for (double dy : {-11.0, 0.0, 4.0, 9.0}) {
            INFO("dipping d=(" << dx << "," << dy << ")");
            CHECK(dipping->evaluate(dx, dy) == Approx(m.gamma(dx, dy, 0.0)).epsilon(1e-10).margin(1e-12));
        }
}

TEST_CASE("gs.polar_grid: cone slices equal the copied polar grid", "[gw_engines][gs]") {
    const Dataset d = make_dataset(150, 7);
    auto eng = registry().create<IExperimentalEngine>(ids::kPolarGrid);
    ExpVarParams p;
    p.variables = {{"v", "v"}};
    p.directions = {Direction3{}, Direction3{45.0, 22.5}};
    p.lag_spacing = 5.0;
    p.nlags = 12;
    JobContext ctx;
    auto ev = eng->compute(d, p, ctx);
    REQUIRE(ev.has_value());
    REQUIRE(ev->curves.size() == 2);
    CHECK(ev->engine == ExperimentalVariogram::Engine::PolarGrid);
    CHECK(ev->bin_layout == BinLayout::HalfOpenFromZero);   // D-04: [k·lag, (k+1)·lag), no zero lag
    CHECK_FALSE(ev->standardized);
    for (const auto& b : ev->curves[0].lags) CHECK_FALSE(is_zero_lag(b));

    auto smp = gsadapt::extract_samples(d, "v", -1e21, 1e21);
    REQUIRE(smp.has_value());
    gs::gridding::PolarGridConfig cfg;
    cfg.radial_bins = 12;
    cfg.max_distance = 60.0;
    auto grid = gs::gridding::PolarVariogramGrid::compute(gsadapt::to_point3d(*smp), cfg);
    REQUIRE(grid.has_value());
    const auto ref = grid->slice_cone(45.0, 22.5);   // azimuth 45 = 45 deg CCW from +X
    REQUIRE(ev->curves[1].lags.size() == ref.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
        CHECK(ev->curves[1].lags[i].value == ref[i].semivariogram);
        CHECK(ev->curves[1].lags[i].pairs == static_cast<std::int64_t>(ref[i].count));
    }
    // Omnidirectional: every pair within the cutoff is counted once.
    std::int64_t pairs = 0;
    for (const auto& b : ev->curves[0].lags) pairs += b.pairs;
    std::int64_t brute = 0;
    const auto& pts = smp->points;
    for (std::size_t i = 0; i < pts.size(); ++i)
        for (std::size_t j = i + 1; j < pts.size(); ++j)
            if (std::hypot(pts[i].x - pts[j].x, pts[i].y - pts[j].y) < 60.0) ++brute;
    CHECK(pairs == brute);

    p.variables = {{"v", "w", Estimator::CrossSemivariogram}};
    auto cross = eng->compute(d, p, ctx);
    REQUIRE(cross.has_value());
    CHECK_FALSE(cross->curves[0].lags.empty());
    p.weight_set = "declus";
    CHECK_FALSE(eng->compute(d, p, ctx).has_value());
}

TEST_CASE("gs.powell recovers a known anisotropic model from exact lags", "[gw_engines][gs]") {
    VariogramModel truth;
    truth.nugget_micro = 0.3;
    truth.structures = {Structure{StructureType::Spherical, 1.2, 40.0, 1.5, Anisotropy3{30.0, 0.0, 0.0, 0.5, 1.0}}};
    auto gtruth = gsadapt::to_gs_model(truth);
    REQUIRE(gtruth.has_value());
    ExperimentalVariogram ev;
    for (double az : {0.0, 30.0, 75.0, 120.0}) {
        DirectionalCurve c;
        c.dir.azimuth = az;
        c.dir.az_tol = 22.5;
        for (int k = 1; k <= 15; ++k) {
            LagBin b;
            b.mean_distance = 4.0 * k;
            b.lag_center = b.mean_distance;
            b.pairs = 100;
            const double a = az * std::numbers::pi / 180.0;
            b.value = gtruth->evaluate(b.mean_distance * std::sin(a), b.mean_distance * std::cos(a));
            c.lags.push_back(b);
        }
        ev.curves.push_back(c);
    }
    VariogramModel start = truth;
    start.nugget_micro = 0.1;
    start.structures[0].sill = 0.8;
    start.structures[0].length = 25.0;
    start.structures[0].aniso.anis1 = 0.8;
    start.structures[0].aniso.azimuth = 10.0;
    FitSpec spec;
    spec.fix_angles = false;
    spec.weighting = FitSpec::Weighting::Equal;
    spec.tolerance = 1e-12;
    JobContext ctx;
    auto fit = registry().create<IVariogramFitter>(ids::kPowell)->fit(ev, start, spec, ctx);
    REQUIRE(fit.has_value());
    CHECK(fit->objective < 1e-8);
    const auto& s = fit->model.structures[0];
    CHECK(fit->model.nugget_micro == Approx(0.3).margin(1e-3));
    CHECK(s.sill == Approx(1.2).epsilon(1e-3));
    CHECK(s.length == Approx(40.0).epsilon(1e-3));
    CHECK(s.aniso.anis1 == Approx(0.5).epsilon(1e-3));
    CHECK(std::fmod(s.aniso.azimuth, 180.0) == Approx(30.0).margin(0.05));

    JobContext cancelled;
    cancelled.request_cancel();
    auto c = registry().create<IVariogramFitter>(ids::kPowell)->fit(ev, start, spec, cancelled);
    REQUIRE_FALSE(c.has_value());
    CHECK(c.error().code == ErrorCode::Cancelled);
}

TEST_CASE("gs.kriging2d equals the copied grid_kriging and adds the error nugget", "[gw_engines][gs]") {
    const Dataset d = make_dataset(60, 11);
    VariogramModel m;
    m.nugget_micro = 0.05;
    m.nugget_error = 0.02;
    m.structures = {Structure{StructureType::Exponential, 0.6, 12.0, 1.5, Anisotropy3{60.0, 0.0, 0.0, 0.6, 1.0}}};
    GridDef def;
    def.nx = 21;
    def.ny = 17;
    def.xmn = 2.0;
    def.ymn = 3.0;
    def.xsiz = 4.5;
    def.ysiz = 5.5;
    KrigeParams kp;
    kp.variable = "v";
    kp.search.max_data = 1000;   // >= sample count: global solve, as the GS default config
    JobContext ctx;
    auto est = registry().create<IEstimator>(ids::kGsKriging);
    auto g = est->run(d, m, kp, def, ctx);
    REQUIRE(g.has_value());
    REQUIRE(g->band_names == std::vector<std::string>{"estimate", "variance"});

    auto smp = gsadapt::extract_samples(d, "v", -1e21, 1e21);
    REQUIRE(smp.has_value());
    gs::gridding::KrigingConfig cfg;
    cfg.model = *gsadapt::to_gs_model(m);
    auto geom = def.to_gs2d();
    REQUIRE(geom.has_value());
    auto ref = gs::gridding::grid_kriging(smp->points, *geom, cfg);
    auto refsd = gs::gridding::grid_kriging_stddev(smp->points, *geom, cfg);
    REQUIRE(ref.has_value());
    REQUIRE(refsd.has_value());
    REQUIRE(g->bands[0].size() == ref->z.size());
    for (std::size_t i = 0; i < ref->z.size(); ++i) {
        CHECK(g->bands[0][i] == ref->z[i]);   // bit-identical estimate
        CHECK(g->bands[1][i] == Approx(refsd->z[i] * refsd->z[i] + m.nugget_error).epsilon(1e-12));
    }

    // GSLIB-style local search maps onto the GS neighbour cap.
    kp.search.max_data = 16;
    auto gl = est->run(d, m, kp, def, ctx);
    REQUIRE(gl.has_value());
    cfg.max_neighbors = 16;
    auto refl = gs::gridding::grid_kriging(smp->points, *geom, cfg);
    REQUIRE(refl.has_value());
    for (std::size_t i = 0; i < refl->z.size(); ++i) CHECK(gl->bands[0][i] == refl->z[i]);
    kp.search.max_data = 1000;

    kp.variance_includes_error_nugget = false;
    kp.report_stddev = true;
    auto g2 = est->run(d, m, kp, def, ctx);
    REQUIRE(g2.has_value());
    CHECK(g2->band_names[1] == "stddev");
    CHECK(g2->bands[1][5] == Approx(refsd->z[5]).epsilon(1e-12));

    auto cv = est->cross_validate(d, m, kp, ctx);
    REQUIRE(cv.has_value());
    CHECK(cv->rows.size() == 60);
    CHECK(cv->correlation > 0.5);
    CHECK(std::isfinite(cv->mean_standardized_squared_error));

    kp.type = KrigeParams::Type::NonStationarySimple;
    CHECK_FALSE(est->run(d, m, kp, def, ctx).has_value());
}

// Block weights (docs/validation/findings.md V-F8): block_rule maps onto
// KrigingConfig::block_rule; Surfer's table (corners 25/384) reproduces a Surfer
// 30 block value, the default stays Gridding Studio's Gauss-Legendre rule.
TEST_CASE("gs.kriging2d block_rule: Gauss-Legendre default, Surfer table on request", "[gw_engines][gs]") {
    // lattice12 case of the Surfer harness (nugx_lat12_block_N0): spherical C=3, A=3.5, 5x5 nodes
    const double pts[12][3] = {{0, 0, 10.0},   {2, 1, 12.5},     {4, 0, 9.0},      {1, 3, 14.2},
                               {3, 3, 11.1},   {4, 4, 8.3},      {2, 2, 13.0},     {0.5, 1.6, 11.7},
                               {2.7, 0.4, 10.9}, {3.4, 1.8, 12.2}, {1.3, 3.7, 13.4}, {0.2, 3.9, 12.8}};
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (const auto& p : pts) {
        x.values.push_back(p[0]);
        y.values.push_back(p[1]);
        v.values.push_back(p[2]);
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    VariogramModel m;
    m.structures = {Structure{StructureType::Spherical, 3.0, 3.5, 1.5, Anisotropy3{0.0, 0.0, 0.0, 1.0, 1.0}}};
    GridDef def;
    def.nx = 5;
    def.ny = 5;
    def.xsiz = 1.0;
    def.ysiz = 1.0;
    KrigeParams kp;
    kp.variable = "v";
    kp.search.max_data = 100;
    kp.block_discretization = {3, 3, 1};
    kp.report_stddev = true;
    JobContext ctx;
    auto est = registry().create<IEstimator>(ids::kGsKriging);

    auto gl = est->run(d, m, kp, def, ctx);
    REQUIRE(gl.has_value());
    auto smp = gsadapt::extract_samples(d, "v", -1e21, 1e21);
    REQUIRE(smp.has_value());
    gs::gridding::KrigingConfig cfg;
    cfg.model = *gsadapt::to_gs_model(m);
    cfg.kind = gs::gridding::KrigingKind::Block;
    cfg.block_dx = cfg.block_dy = 1.0;
    auto geom = def.to_gs2d();
    REQUIRE(geom.has_value());
    auto ref = gs::gridding::grid_kriging(smp->points, *geom, cfg);
    REQUIRE(ref.has_value());
    for (std::size_t i = 0; i < ref->z.size(); ++i) CHECK(gl->bands[0][i] == ref->z[i]);

    kp.block_rule = KrigeParams::BlockRule::Surfer;
    auto sf = est->run(d, m, kp, def, ctx);
    REQUIRE(sf.has_value());
    cfg.block_rule = gs::gridding::KrigingBlockRule::Surfer;
    auto refs = gs::gridding::grid_kriging(smp->points, *geom, cfg);
    REQUIRE(refs.has_value());
    for (std::size_t i = 0; i < refs->z.size(); ++i) CHECK(sf->bands[0][i] == refs->z[i]);
    // Surfer 30.01.218 block grid, node (0, 0) and (4, 4): value and standard deviation
    CHECK(sf->bands[0][0] == Approx(10.180623984438583).margin(1e-8));
    CHECK(sf->bands[1][0] == Approx(0.42271503706803804).margin(1e-8));
    CHECK(sf->bands[0][24] == Approx(8.83181908351232).margin(1e-8));
    CHECK(std::abs(gl->bands[0][0] - sf->bands[0][0]) > 0.02);   // the weight table matters

    // point kriging ignores the rule
    kp.block_discretization = {1, 1, 1};
    auto p1 = est->run(d, m, kp, def, ctx);
    kp.block_rule = KrigeParams::BlockRule::GaussLegendre;
    auto p2 = est->run(d, m, kp, def, ctx);
    REQUIRE(p1.has_value());
    REQUIRE(p2.has_value());
    CHECK(p1->bands[0] == p2->bands[0]);
}
