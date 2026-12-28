// Regression tests of the Neon review fix round n2 (docs/review/neon-verdicts.md),
// gw_engines part: gs/vw adapters, the gridded engine, reproduction checks and
// the variogram map. Numerical cases are compared with analytic values.
#include "gw/engines/gridded.hpp"
#include "gw/engines/reproduction.hpp"
#include "gw/engines/services.hpp"
#include "gw/model/model_curve.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

ServiceRegistry& registry() {
    static ServiceRegistry r;
    static const bool once = [] {
        register_engine_services(r);
        return true;
    }();
    (void)once;
    return r;
}

fs::path work(const std::string& name) {
    const fs::path d = fs::temp_directory_path() / "gw_unit_neon_n2";
    fs::create_directories(d);
    return d / name;
}

Dataset random_points(std::size_t n, std::uint32_t seed, double ext = 100.0) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, ext);
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}}, w{"w", {}};
    for (std::size_t i = 0; i < n; ++i) {
        const double xi = u(rng), yi = u(rng);
        x.values.push_back(xi);
        y.values.push_back(yi);
        v.values.push_back(std::sin(xi / 15.0) + 0.5 * std::cos(yi / 9.0));
        w.values.push_back(std::cos(xi / 20.0) + 0.01 * yi);
    }
    d.columns = {x, y, v, w};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2, 3};
    return d;
}

VariogramModel sph_model(double nugget, double sill, double a, double anis1 = 1.0, double anis2 = 1.0) {
    VariogramModel m;
    m.nugget_micro = nugget;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = a;
    s.aniso.anis1 = anis1;
    s.aniso.anis2 = anis2;
    m.structures = {s};
    return m;
}

DirectionalCurve curve_of(const VariogramModel& m, const Direction3& d, double lag, int nlags) {
    DirectionalCurve c = model_curve(m, d, lag, nlags);
    for (auto& b : c.lags) {
        b.pairs = 100;
        b.weight_sum = 100.0;
    }
    c.head = c.tail = "v";
    return c;
}

Direction3 dir(double az, double atol, double dip = 0.0, double dtol = 90.0) {
    Direction3 d;
    d.azimuth = az;
    d.az_tol = atol;
    d.dip = dip;
    d.dip_tol = dtol;
    return d;
}

}  // namespace

// ---- variogram map ---------------------------------------------------------------------------

TEST_CASE("N-4: sparse sector curves are rasterised at their own lag bin", "[neon][n2][map]") {
    ExperimentalVariogram ev;
    ev.lag_spacing = 1.0;
    ev.nlags = 4;
    DirectionalCurve c;
    c.dir = dir(0.0, 90.0);
    LagBin b;
    b.lag_center = 2.5;   // bin 2; bins 0 and 1 are empty and not reported
    b.mean_distance = 2.4;
    b.pairs = 5;
    b.value = 7.0;
    c.lags = {b};
    ev.curves = {c};
    const VariogramMap m = rasterize_sector_curves(ev, 1);
    const auto at = [&](double x, double y) {
        const auto ix = static_cast<std::int64_t>(std::lround((x - m.lag_grid.xmn) / m.lag_grid.xsiz));
        const auto iy = static_cast<std::int64_t>(std::lround((y - m.lag_grid.ymn) / m.lag_grid.ysiz));
        return static_cast<std::size_t>(ix + m.lag_grid.nx * iy);
    };
    CHECK(std::isnan(m.values[at(0.5, 0.0)]));   // h = 0.5: bin 0, empty
    CHECK(m.pairs[at(0.5, 0.0)] == 0);
    CHECK(m.values[at(2.5, 0.0)] == 7.0);        // h = 2.5: bin 2
    CHECK(m.pairs[at(0.0, 2.0)] == 5);
}

TEST_CASE("N-32: map sectors partition the pairs (no double counting)", "[neon][n2][map]") {
    const Dataset d = random_points(120, 4);
    auto pg = registry().create<IExperimentalEngine>(ids::kPolarGrid);
    REQUIRE(pg);
    ExpVarParams p;
    p.variables = {VariablePair{"v", "v", Estimator::Semivariogram, 0.0}};
    p.lag_spacing = 8.0;
    p.nlags = 5;
    JobContext ctx;
    auto omni = pg->compute(d, p, ctx);
    REQUIRE(omni);
    const int n = 18;
    ExpVarParams q = p;
    q.polar_angle_sectors = 2 * n;   // what gs.polar_grid.map now asks for
    for (int k = 0; k < n; ++k) q.directions.push_back(dir(k * 180.0 / n, 90.0 / n));
    auto sect = pg->compute(d, q, ctx);
    REQUIRE(sect);
    for (std::size_t l = 0; l < omni->curves[0].lags.size(); ++l) {
        const double h = omni->curves[0].lags[l].lag_center;
        std::int64_t sum = 0;
        for (const auto& c : sect->curves)
            for (const auto& b : c.lags)
                if (b.lag_center == h) sum += b.pairs;
        CHECK(sum == omni->curves[0].lags[l].pairs);
    }
    // The map engine itself: every non-empty cell carries the pair count of its sector bin.
    auto me = registry().create<IVariogramMapEngine>(ids::kPolarGridMap);
    REQUIRE(me);
    ExpVarParams mp = p;
    mp.polar_angle_sectors = n;
    auto map = me->compute(d, mp, ctx);
    REQUIRE(map);
    const VariogramMap direct = rasterize_sector_curves(*sect, n);
    CHECK(map->pairs == direct.pairs);
}

TEST_CASE("N-5: polar cross variogram uses only the rows valid for both variables", "[neon][n2][polar]") {
    Dataset d = random_points(80, 8);
    for (std::size_t i = 0; i < 80; i += 7) d.columns[3].values[i] = kNaN;   // w missing on some rows
    Dataset both = d;   // the collocated subset
    for (auto& c : both.columns) c.values.clear();
    for (std::size_t i = 0; i < 80; ++i)
        if (i % 7 != 0)
            for (std::size_t k = 0; k < 4; ++k) both.columns[k].values.push_back(d.columns[k].values[i]);
    auto pg = registry().create<IExperimentalEngine>(ids::kPolarGrid);
    REQUIRE(pg);
    ExpVarParams p;
    p.variables = {VariablePair{"v", "w", Estimator::CrossSemivariogram, 0.0}};
    p.lag_spacing = 10.0;
    p.nlags = 5;
    JobContext ctx;
    auto a = pg->compute(d, p, ctx);
    auto b = pg->compute(both, p, ctx);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(a->curves[0].lags.size() == b->curves[0].lags.size());
    for (std::size_t l = 0; l < a->curves[0].lags.size(); ++l) {
        CHECK(a->curves[0].lags[l].pairs == b->curves[0].lags[l].pairs);
        CHECK(a->curves[0].lags[l].value == Approx(b->curves[0].lags[l].value).epsilon(1e-12));
    }
}

// ---- gs.kriging2d ------------------------------------------------------------------------------

TEST_CASE("N-6: an x-only linear drift is refused by gs.kriging2d", "[neon][n2][gs]") {
    auto est = registry().create<IEstimator>(ids::kGsKriging);
    REQUIRE(est);
    KrigeParams p;
    p.type = KrigeParams::Type::UniversalDrift;
    p.variable = "v";
    p.drift_terms = {true, false, false, false, false, false, false, false, false};
    GridDef g;
    g.nx = g.ny = 5;
    g.xsiz = g.ysiz = 20.0;
    JobContext ctx;
    auto r = est->run(random_points(40, 2), sph_model(0.0, 1.0, 50.0), p, g, ctx);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == kNotImplemented);
}

TEST_CASE("N-33: unlimited major with a finite minor radius is a band in gs.kriging2d", "[neon][n2][gs]") {
    // Datum A along the azimuth (north, 50 away), datum B across (east, 50 away).
    // Search: unlimited along az 0, 10 across: only A is a neighbour of the node at the origin.
    Dataset d;
    d.columns = {Column{"x", {0.0, 50.0}}, Column{"y", {50.0, 0.0}}, Column{"v", {5.0, 1.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    auto est = registry().create<IEstimator>(ids::kGsKriging);
    REQUIRE(est);
    KrigeParams p;
    p.type = KrigeParams::Type::Ordinary;
    p.variable = "v";
    p.search.radii = {1e21, 10.0, 1e21};
    p.search.min_data = 1;
    GridDef g;
    g.nx = g.ny = 2;
    g.xsiz = g.ysiz = 1.0;
    JobContext ctx;
    auto r = est->run(d, sph_model(0.0, 1.0, 200.0), p, g, ctx);
    REQUIRE(r);
    CHECK(r->bands[0][0] == Approx(5.0).epsilon(1e-9));
}

// ---- fitters ------------------------------------------------------------------------------------

TEST_CASE("N-7: vw.lm counts a GSLIB vertical curve as directional", "[neon][n2][lm]") {
    const VariogramModel truth = sph_model(0.1, 1.0, 40.0, 0.6, 0.3);
    ExperimentalVariogram ev;
    ev.lag_spacing = 5.0;
    ev.nlags = 12;
    ev.curves = {curve_of(truth, dir(0.0, 22.5), 5.0, 12), curve_of(truth, dir(90.0, 22.5), 5.0, 12),
                 curve_of(truth, dir(0.0, 90.0, 90.0, 22.5), 2.0, 12)};   // vertical: az_tol 90, dip 90
    auto lm = registry().create<IVariogramFitter>(ids::kLevenbergMarquardt);
    REQUIRE(lm);
    FitSpec spec;
    VariogramModel start = sph_model(0.05, 0.8, 30.0, 1.0, 1.0);
    start.vertical_defined = true;
    JobContext ctx;
    auto r = lm->fit(ev, start, spec, ctx);
    // Before the fix the vertical curve was dropped as omnidirectional: only 2
    // directional curves, refused ("a 3D fit needs at least 3 directional curves").
    if (!r) INFO(r.error().message);
    REQUIRE(r);
    CHECK(r->model.structures[0].aniso.anis2 == Approx(0.3).margin(0.05));
}

TEST_CASE("N-8: gs.powell fits anis1 in a 3D fit from its horizontal curves", "[neon][n2][powell]") {
    const VariogramModel truth = sph_model(0.0, 1.0, 40.0, 0.5, 0.25);
    ExperimentalVariogram ev;
    ev.lag_spacing = 4.0;
    ev.nlags = 12;
    ev.curves = {curve_of(truth, dir(0.0, 22.5), 4.0, 12), curve_of(truth, dir(90.0, 22.5), 4.0, 12),
                 curve_of(truth, dir(0.0, 22.5, 90.0, 22.5), 1.0, 12)};
    auto pw = registry().create<IVariogramFitter>(ids::kPowell);
    REQUIRE(pw);
    FitSpec spec;
    spec.fix_nugget = true;
    VariogramModel start = sph_model(0.0, 0.8, 30.0, 1.0, 0.5);
    start.vertical_defined = true;
    JobContext ctx;
    auto r = pw->fit(ev, start, spec, ctx);
    REQUIRE(r);
    CHECK(r->model.structures[0].aniso.anis1 == Approx(0.5).margin(0.02));
    CHECK(r->model.structures[0].aniso.anis2 == Approx(0.25).margin(0.02));
}

TEST_CASE("N-37: gs.powell reaches a linear slope above 10x the largest gamma", "[neon][n2][powell]") {
    // γ = 20·h on lags up to 0.05 (degree-like coordinates): C = 20 with A = 1.
    VariogramModel truth;
    Structure s;
    s.type = StructureType::Linear;
    s.sill = 20.0;
    s.length = 1.0;
    truth.structures = {s};
    ExperimentalVariogram ev;
    ev.lag_spacing = 0.005;
    ev.nlags = 10;
    ev.curves = {curve_of(truth, dir(0.0, 90.0), 0.005, 10)};
    auto pw = registry().create<IVariogramFitter>(ids::kPowell);
    REQUIRE(pw);
    FitSpec spec;
    spec.fix_nugget = true;
    VariogramModel start = truth;
    start.structures[0].sill = 1.0;
    JobContext ctx;
    auto r = pw->fit(ev, start, spec, ctx);
    REQUIRE(r);
    CHECK(r->model.structures[0].sill == Approx(20.0).epsilon(1e-3));
}

TEST_CASE("N-64: vw.lm skips a non-finite bin", "[neon][n2][lm]") {
    const VariogramModel truth = sph_model(0.1, 1.0, 40.0);
    ExperimentalVariogram ev;
    ev.lag_spacing = 5.0;
    ev.nlags = 12;
    ev.curves = {curve_of(truth, dir(0.0, 90.0), 5.0, 12)};
    ev.curves[0].lags[4].value = kNaN;   // pairs > 0 but NaN
    auto lm = registry().create<IVariogramFitter>(ids::kLevenbergMarquardt);
    REQUIRE(lm);
    JobContext ctx;
    auto r = lm->fit(ev, sph_model(0.05, 0.8, 30.0), FitSpec{}, ctx);
    REQUIRE(r);
    CHECK(std::isfinite(r->model.structures[0].sill));
    CHECK(r->model.structures[0].sill == Approx(1.0).margin(0.05));
    CHECK(r->model.structures[0].length == Approx(40.0).margin(2.0));
}

// ---- gridded engine and reproduction ---------------------------------------------------------

TEST_CASE("N-34: gridded StandardizedSemivariogram divides by the per-lag sigmas", "[neon][n2][gridded]") {
    GridDef g;
    g.nx = 10;
    std::vector<double> v(10);
    for (int i = 0; i < 10; ++i) v[static_cast<std::size_t>(i)] = i;
    gridded::GriddedParams p;
    p.steps = {gridded::GridStep{1, 0, 0}};
    p.nlags = 5;
    p.est = Estimator::StandardizedSemivariogram;
    JobContext ctx;
    auto r = gridded::compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    // lag 5: γ = 25/2; heads 0..4 and tails 5..9 each have variance 2.
    CHECK(r->curves[0].lags[4].value == Approx(12.5 / 2.0).epsilon(1e-12));
    // standardize_sill (GSLIB isill) keeps the global variance (99/12).
    p.est = Estimator::Semivariogram;
    p.standardize_sill = true;
    r = gridded::compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    CHECK(r->curves[0].lags[4].value == Approx(12.5 / (99.0 / 12.0)).epsilon(1e-12));
}

TEST_CASE("N-65: a NaN axis does not poison the pooled omnidirectional bin", "[neon][n2][gridded]") {
    // 5x5 lattice, constant except the last column: the X-step correlogram has a
    // constant head (NaN), the Y step is finite.
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (int j = 0; j < 5; ++j)
        for (int i = 0; i < 5; ++i) {
            x.values.push_back(i);
            y.values.push_back(j);
            v.values.push_back(i == 4 ? static_cast<double>(j) : 1.0);
        }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    auto eng = registry().create<IExperimentalEngine>(ids::kGridded);
    REQUIRE(eng);
    ExpVarParams p;
    p.variables = {VariablePair{"v", "v", Estimator::Correlogram, 0.0}};
    p.lag_spacing = 1.0;
    p.nlags = 2;
    JobContext ctx;
    auto r = eng->compute(d, p, ctx);
    REQUIRE(r);
    CHECK(std::isfinite(r->curves[0].lags[0].value));
}

namespace {
GridStack x_trend_stack(const std::string& name, const GridDef& g) {
    const auto path = work(name);
    fs::remove(path);
    auto st = GridStack::create(g, 2, path);
    REQUIRE(st);
    for (std::int64_t r = 0; r < 2; ++r) {
        std::vector<float> f(static_cast<std::size_t>(g.cell_count()));
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix) f[static_cast<std::size_t>(g.index(ix, iy))] = float(ix);
        REQUIRE(st->write(r, f));
    }
    return *st;
}
LagBin data_lag(double h) {
    LagBin b;
    b.lag_center = b.mean_distance = h;
    b.pairs = 50;
    b.value = 1.0;
    return b;
}
}  // namespace

TEST_CASE("N-9: omnidirectional reproduction pools the axes at the same distance", "[neon][n2][reproduction]") {
    // 20 x 10 grid, xsiz 1, ysiz 3; field = ix. At h = 3: x axis γ = 4.5 with 17·10
    // pairs, y axis γ = 0 with 20·9 pairs → 4.5·170/350.
    GridDef g;
    g.nx = 20;
    g.ny = 10;
    g.xsiz = 1.0;
    g.ysiz = 3.0;
    const GridStack st = x_trend_stack("n9.gwgrid", g);
    ExperimentalVariogram dv;
    DirectionalCurve c;
    c.dir = dir(0.0, 90.0);
    c.head = c.tail = "v";
    c.lags = {data_lag(3.0), data_lag(6.0)};
    dv.curves = {c};
    reproduction::CheckInputs in;
    in.stack = &st;
    in.data_variogram = &dv;
    JobContext ctx;
    auto chk = reproduction::build_check(in, ctx);
    REQUIRE(chk);
    CHECK(chk->p50[0][0] == Approx(4.5 * 170.0 / 350.0).epsilon(1e-9));
    // h = 6: x γ = 18 (140 pairs), y γ = 0 (160 pairs).
    CHECK(chk->p50[0][1] == Approx(18.0 * 140.0 / 300.0).epsilon(1e-9));
}

TEST_CASE("N-35: a standardised data curve gets standardised envelopes", "[neon][n2][reproduction]") {
    GridDef g;
    g.nx = 20;
    g.ny = 10;
    const GridStack st = x_trend_stack("n35.gwgrid", g);
    ExperimentalVariogram dv;
    dv.standardized = true;
    DirectionalCurve c;
    c.dir = dir(90.0, 10.0);   // along x
    c.head = c.tail = "v";
    c.lags = {data_lag(1.0)};
    dv.curves = {c};
    reproduction::CheckInputs in;
    in.stack = &st;
    in.data_variogram = &dv;
    JobContext ctx;
    auto chk = reproduction::build_check(in, ctx);
    REQUIRE(chk);
    // γ(1) = 0.5, variance of ix over the grid = (20² − 1)/12.
    CHECK(chk->p50[0][0] == Approx(0.5 / (399.0 / 12.0)).epsilon(1e-6));
    CHECK(chk->realization_variograms[0].standardized);
}

// ---- declustering and back-transform ------------------------------------------------------

TEST_CASE("N-36: cell declustering refuses non-positive anisotropy", "[neon][n2][declus]") {
    auto dc = registry().create<IDeclusterer>(ids::kCellDeclus);
    REQUIRE(dc);
    DeclusParams p;
    p.variable = "v";
    p.ncell = 5;
    p.cmin = 5.0;
    p.cmax = 30.0;
    JobContext ctx;
    const Dataset d = random_points(50, 3);
    REQUIRE(dc->run(d, p, ctx));
    for (double a : {0.0, -1.0, kNaN}) {
        DeclusParams q = p;
        q.anis_y = a;
        CHECK_FALSE(dc->run(d, q, ctx));
    }
}

TEST_CASE("N-66: back-transform tables with NaN limits or infinite tail parameters are refused",
          "[neon][n2][nscore]") {
    auto tr = registry().create<ITransform>(ids::kNormalScore);
    REQUIRE(tr);
    TransformTable t;
    t.table = {{1.0, -1.0}, {2.0, 0.0}, {3.0, 1.0}};
    t.zmin = 0.0;
    t.zmax = 4.0;
    JobContext ctx;
    const std::vector<double> y = {0.5, 2.5};
    REQUIRE(tr->back(t, y, ctx));
    TransformTable a = t;
    a.zmin = kNaN;
    CHECK_FALSE(tr->back(a, y, ctx));
    TransformTable b = t;
    b.upper = {2, std::numeric_limits<double>::infinity()};
    CHECK_FALSE(tr->back(b, y, ctx));
    TransformTable c = t;
    c.lower = {2, kNaN};
    CHECK_FALSE(tr->back(c, y, ctx));
}
