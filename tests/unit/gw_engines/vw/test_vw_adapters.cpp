// Unit tests of the VarioWin adapters (registry, directional engine, cell and
// polygon declustering, normal score + back-transform).
#include "vw_test_support.hpp"

#include "vw_adapters.hpp"

#include "gw/engines/services.hpp"
#include "vw/variogram/experimental_variogram.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numeric>

using namespace gw;
using namespace gw::engines;
using Catch::Approx;

namespace {

std::unique_ptr<ServiceRegistry> registry() {
    auto r = std::make_unique<ServiceRegistry>();
    register_vw_services(*r);
    return r;
}

// Regular nx x ny grid (spacing 1); value = f(x, y).
template <class F>
Dataset grid_dataset(int nx, int ny, F f) {
    Dataset ds;
    ds.name = "grid";
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            x.values.push_back(i);
            y.values.push_back(j);
            v.values.push_back(f(static_cast<double>(i), static_cast<double>(j)));
        }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

ExpVarParams params_one(double az, double tol = 10.0) {
    ExpVarParams p;
    p.variables = {{"v", "v", Estimator::Semivariogram, 0.0}};
    p.directions = {{az, tol, 1e21, 0.0, 90.0, 1e21}};
    p.lag_spacing = 1.0;
    p.lag_tol = 0.5;
    p.nlags = 4;
    return p;
}

}  // namespace

TEST_CASE("register_vw_services registers the VarioWin services", "[vw][registry]") {
    auto r = registry();
    CHECK(r->info(ids::kDirectional)->kind == ServiceKind::ExperimentalEngine);
    CHECK(r->info(ids::kLevenbergMarquardt)->kind == ServiceKind::VariogramFitter);
    CHECK(r->info(ids::kCellDeclus)->kind == ServiceKind::Declusterer);
    CHECK(r->info(ids::kNormalScore)->kind == ServiceKind::Transform);
#if defined(GW_HAVE_VW_POLYGON_DECLUSTERING)
    CHECK(r->info(ids::kPolygonDeclus).has_value());
#endif
    CHECK(r->default_id(ServiceKind::Declusterer) == std::string(ids::kCellDeclus));
    CHECK(r->create<IExperimentalEngine>(ids::kDirectional)->id() == ids::kDirectional);
    CHECK(r->create<IVariogramFitter>(ids::kLevenbergMarquardt)->id() == ids::kLevenbergMarquardt);
    // Registering twice is refused for every id.
    ServiceRegistry twice;
    register_vw_services(twice);
    register_vw_services(twice);
    CHECK(twice.list(ServiceKind::Transform).size() == 1);
}

// ---- directional engine ---------------------------------------------------------------
TEST_CASE("vw.directional uses GSLIB azimuths (clockwise from north)", "[vw][directional]") {
    auto ds = grid_dataset(6, 6, [](double x, double) { return x; });   // varies east-west only
    auto eng = registry()->create<IExperimentalEngine>(ids::kDirectional);
    JobContext ctx;
    auto north = eng->compute(ds, params_one(0.0), ctx);
    auto east = eng->compute(ds, params_one(90.0), ctx);
    REQUIRE(north);
    REQUIRE(east);
    REQUIRE(north->curves.size() == 1);
    REQUIRE(north->curves[0].lags.size() == 5);   // nlags + 1 (gamv lags 2..nlag+2)
    const auto& ln = north->curves[0].lags[1];
    const auto& le = east->curves[0].lags[1];
    CHECK(ln.pairs == 30);
    CHECK(ln.value == Approx(0.0).margin(1e-12));
    CHECK(le.pairs == 30);
    CHECK(le.value == Approx(0.5));   // (dx = 1)^2 / 2
    CHECK(le.lag_center == Approx(1.0));
    CHECK(le.weight_sum == Approx(30.0));
    CHECK(north->engine == ExperimentalVariogram::Engine::Directional);
    // gamv head/tail: head = value at the pair's start along +direction (smaller x for east).
    CHECK(le.head_mean + 1.0 == Approx(le.tail_mean));
}

TEST_CASE("vw.directional omnidirectional counts each pair once", "[vw][directional]") {
    auto ds = grid_dataset(4, 4, [](double x, double y) { return x + 2 * y; });
    auto p = params_one(0.0, 90.0);
    p.lag_tol = 0.25;   // bin 1 = [0.75, 1.25]: unit-distance pairs only
    JobContext ctx;
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, p, ctx);
    REQUIRE(ev);
    const auto& l1 = ev->curves[0].lags[1];   // distance 1: 12 + 12 pairs
    CHECK(l1.pairs == 24);
    CHECK(l1.head_mean == Approx(l1.tail_mean));   // symmetric in omni (gamv)
    CHECK(l1.value == Approx((12 * 1.0 + 12 * 4.0) / 24.0 / 2.0));
}

TEST_CASE("vw.directional bandwidth limits the deviation from the direction line", "[vw][directional]") {
    auto ds = grid_dataset(8, 8, [](double x, double y) { return x * y; });
    JobContext ctx;
    auto eng = registry()->create<IExperimentalEngine>(ids::kDirectional);
    auto wide = params_one(0.0, 45.0);
    auto narrow = wide;
    narrow.directions[0].bandh = 0.5;
    auto a = eng->compute(ds, wide, ctx);
    auto b = eng->compute(ds, narrow, ctx);
    REQUIRE(a);
    REQUIRE(b);
    // At lag 3 a 45° cone admits dx up to 2 (|dx| <= 2.12); the band admits only dx = 0.
    CHECK(b->curves[0].lags[3].pairs < a->curves[0].lags[3].pairs);
    CHECK(b->curves[0].lags[3].pairs == 8 * 5);
}

TEST_CASE("vw.directional honours weights, trimming and missing values", "[vw][directional]") {
    auto ds = grid_dataset(5, 5, [](double x, double y) { return std::sin(x) + y; });
    JobContext ctx;
    auto eng = registry()->create<IExperimentalEngine>(ids::kDirectional);
    auto p = params_one(90.0);
    auto base = eng->compute(ds, p, ctx);
    WeightSet ones{"ones", std::vector<double>(25, 1.0), std::nullopt};
    ds.weights.push_back(ones);
    p.weight_set = "ones";
    auto weighted = eng->compute(ds, p, ctx);
    REQUIRE(base);
    REQUIRE(weighted);
    for (std::size_t k = 0; k < base->curves[0].lags.size(); ++k)
        CHECK(base->curves[0].lags[k].value == Approx(weighted->curves[0].lags[k].value));
    // A NaN value and a trimmed value remove their rows.
    ds.columns[2].values[0] = std::numeric_limits<double>::quiet_NaN();
    ds.columns[2].values[1] = 1e30;
    p.tmax = 1e20;
    auto trimmed = eng->compute(ds, p, ctx);
    REQUIRE(trimmed);
    CHECK(trimmed->curves[0].lags[1].pairs == base->curves[0].lags[1].pairs - 2);
}

TEST_CASE("vw.directional errors and cancellation", "[vw][directional]") {
    auto ds = grid_dataset(4, 4, [](double x, double) { return x; });
    auto eng = registry()->create<IExperimentalEngine>(ids::kDirectional);
    JobContext ctx;
    auto p = params_one(0.0);
    p.variables[0].head = p.variables[0].tail = "nope";
    auto r1 = eng->compute(ds, p, ctx);
    REQUIRE_FALSE(r1);
    CHECK(detail_code(r1.error()) == vw_adapters::kUnknownColumn);

    p = params_one(0.0);
    p.variables[0].tail = "x";
    auto r2 = eng->compute(ds, p, ctx);
    REQUIRE_FALSE(r2);
    CHECK(detail_code(r2.error()) == kNotImplemented);

    auto no_xy = ds;
    no_xy.roles.erase(ColumnRole::X);
    auto r3 = eng->compute(no_xy, params_one(0.0), ctx);
    REQUIRE_FALSE(r3);
    CHECK(detail_code(r3.error()) == vw_adapters::kMissingCoordinates);

    JobContext cancelled;
    cancelled.request_cancel();
    auto r4 = eng->compute(ds, params_one(0.0), cancelled);
    REQUIRE_FALSE(r4);
    CHECK(r4.error().code == ErrorCode::Cancelled);
}

TEST_CASE("vw.directional reports progress", "[vw][directional]") {
    auto ds = grid_dataset(20, 20, [](double x, double y) { return x - y; });
    JobContext ctx;
    double last = -1.0;
    int calls = 0;
    ctx.set_progress_callback([&](double f, std::string_view) { last = f; ++calls; });
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, params_one(0.0), ctx);
    REQUIRE(ev);
    CHECK(calls > 10);
    CHECK(last == Approx(1.0));
}

TEST_CASE("cancellation hook stops the original VarioWin paths", "[vw][directional]") {
    std::vector<::vw::DataPoint> pts;
    for (int i = 0; i < 50; ++i) pts.push_back({double(i), double(i % 7), {double(i)}, 1.0});
    ::vw::Dataset d({"v"}, pts);
    ::vw::variogram::ComputeParams cp;
    cp.lagSpacing = 1.0;
    cp.directions = {{0.0, 22.5}};
    cp.isCancelled = [] { return true; };
    CHECK_THROWS_AS(::vw::variogram::computeExperimentalVariogram(d, 0, cp),
                    ::vw::variogram::ComputationCancelled);
    // Bandwidth in the original 2D path.
    cp.isCancelled = {};
    cp.directions = {{0.0, 45.0}};
    const auto wide = ::vw::variogram::computeExperimentalVariogram(d, 0, cp);
    cp.directions[0].bandwidthH = 0.5;
    const auto narrow = ::vw::variogram::computeExperimentalVariogram(d, 0, cp);
    std::size_t nw = 0, nn = 0;
    for (const auto& l : wide.directions()[0].lags) nw += l.pairCount;
    for (const auto& l : narrow.directions()[0].lags) nn += l.pairCount;
    CHECK(nn < nw);
}

// ---- declustering ---------------------------------------------------------------------
TEST_CASE("vw.declus.cell gives mean-1 weights and NaN for trimmed rows", "[vw][declus]") {
    // A dense cluster in one corner plus a sparse regular grid.
    auto ds = grid_dataset(5, 5, [](double x, double y) { return x + y; });
    for (int k = 0; k < 9; ++k) {
        ds.columns[0].values.push_back(0.1 * (k % 3));
        ds.columns[1].values.push_back(0.1 * (k / 3));
        ds.columns[2].values.push_back(10.0);
    }
    ds.columns[2].values[3] = -5.0;   // trimmed by tmin
    DeclusParams p;
    p.variable = "v";
    p.tmin = 0.0;
    p.ncell = 10;
    p.cmin = 0.5;
    p.cmax = 5.0;
    p.noff = 4;
    p.weight_set_name = "dw";
    JobContext ctx;
    auto out = registry()->create<IDeclusterer>(ids::kCellDeclus)->run(ds, p, ctx);
    REQUIRE(out);
    CHECK(out->weights.name == "dw");
    REQUIRE(out->weights.w.size() == ds.row_count());
    CHECK(std::isnan(out->weights.w[3]));
    double s = 0.0;
    int n = 0;
    for (double w : out->weights.w)
        if (!std::isnan(w)) { s += w; ++n; }
    CHECK(s / n == Approx(1.0));
    CHECK(out->summary.cell_sizes.size() == 11);
    CHECK(out->summary.declustered_mean < out->summary.naive_mean);   // clustered high values
    CHECK(out->weights.w.back() < 1.0);                                // clustered points down-weighted

    p.method = DeclusParams::Method::Polygon;
    auto wrong = registry()->create<IDeclusterer>(ids::kCellDeclus)->run(ds, p, ctx);
    CHECK_FALSE(wrong);
}

TEST_CASE("vw.declus.cell keeps equal weights when no cell size improves the mean (GSLIB)", "[vw][declus]") {
    // Clustered LOW values: declustering raises the mean, so minimising never
    // improves on the naive mean.
    auto ds = grid_dataset(4, 4, [](double, double) { return 5.0; });
    for (int k = 0; k < 6; ++k) {
        ds.columns[0].values.push_back(0.05 * k);
        ds.columns[1].values.push_back(0.02);
        ds.columns[2].values.push_back(1.0);
    }
    DeclusParams p;
    p.variable = "v";
    p.ncell = 5;
    p.cmin = 1.0;
    p.cmax = 3.0;
    JobContext ctx;
    auto out = registry()->create<IDeclusterer>(ids::kCellDeclus)->run(ds, p, ctx);
    REQUIRE(out);
    CHECK(out->summary.chosen_cell_size == 0.0);
    for (double w : out->weights.w) CHECK(w == 1.0);
}

#if defined(GW_HAVE_VW_POLYGON_DECLUSTERING)
TEST_CASE("vw.declus.polygon gives Voronoi weights for 2D data", "[vw][declus]") {
    auto ds = grid_dataset(4, 4, [](double x, double y) { return x * y; });
    DeclusParams p;
    p.method = DeclusParams::Method::Polygon;
    p.variable = "v";
    JobContext ctx;
    auto dec = registry()->create<IDeclusterer>(ids::kPolygonDeclus);
    auto out = dec->run(ds, p, ctx);
    REQUIRE(out);
    const double s = std::accumulate(out->weights.w.begin(), out->weights.w.end(), 0.0);
    CHECK(s == Approx(16.0));
    CHECK(out->weights.w[5] > out->weights.w[0]);   // interior cell larger than the hull corner
    auto ds3 = ds;
    ds3.columns.push_back({"z", std::vector<double>(16, 0.0)});
    ds3.roles[ColumnRole::Z] = {3};
    auto r3 = dec->run(ds3, p, ctx);
    REQUIRE_FALSE(r3);
    CHECK(detail_code(r3.error()) == kNotImplemented);
}
#endif

// ---- normal score -----------------------------------------------------------------------
TEST_CASE("vw.nscore forward builds the table and the score column", "[vw][nscore]") {
    auto ds = grid_dataset(4, 1, [](double x, double) { return 10.0 * (x + 1); });   // 10 20 30 40
    NscoreParams p;
    p.variable = "v";
    JobContext ctx;
    auto out = registry()->create<ITransform>(ids::kNormalScore)->forward(ds, p, ctx);
    REQUIRE(out);
    CHECK(out->scores.name == "v_ns");
    REQUIRE(out->table.table.size() == 4);
    CHECK(out->table.zmin == 10.0);
    CHECK(out->table.zmax == 40.0);
    // Hazen plotting positions (i - 0.5)/n -> 0.125, 0.375, ...
    CHECK(vw_adapters::standard_normal_cdf(out->scores.values[0]) == Approx(0.125).epsilon(1e-6));
    CHECK(vw_adapters::standard_normal_cdf(out->scores.values[3]) == Approx(0.875).epsilon(1e-6));
    CHECK(out->table.table[1].first == 20.0);

    // Back-transform reproduces the data inside the table.
    auto back = registry()->create<ITransform>(ids::kNormalScore)->back(out->table, out->scores.values, ctx);
    REQUIRE(back);
    for (std::size_t i = 0; i < 4; ++i) CHECK((*back)[i] == Approx(ds.columns[2].values[i]));
}

TEST_CASE("back-transform tails follow GSLIB backtr", "[vw][nscore]") {
    TransformTable t;
    t.table = {{1.0, -1.0}, {2.0, 0.0}, {4.0, 1.0}};
    t.zmin = 0.0;
    t.zmax = 10.0;
    using vw_adapters::back_transform_value;
    using vw_adapters::standard_normal_cdf;
    const double g1 = standard_normal_cdf(-1.0);
    // inside: linear interpolation
    CHECK(back_transform_value(t, 0.5) == Approx(3.0));
    // lower linear: zmin + (z1 - zmin) * G(y)/G(y1)
    t.lower = {1, 0.0};
    CHECK(back_transform_value(t, -2.0) == Approx(standard_normal_cdf(-2.0) / g1));
    // lower power, omega = 2: exponent 1/2
    t.lower = {2, 2.0};
    CHECK(back_transform_value(t, -2.0) == Approx(std::sqrt(standard_normal_cdf(-2.0) / g1)));
    // lower other option: constant z1
    t.lower = {3, 1.0};
    CHECK(back_transform_value(t, -2.0) == Approx(1.0));
    // upper linear
    t.upper = {1, 0.0};
    const double gn = standard_normal_cdf(1.0);
    CHECK(back_transform_value(t, 2.0) == Approx(4.0 + 6.0 * (standard_normal_cdf(2.0) - gn) / (1 - gn)));
    // upper hyperbolic, omega = 1.5
    t.upper = {4, 1.5};
    const double lambda = std::pow(4.0, 1.5) * (1 - gn);
    CHECK(back_transform_value(t, 1.5) ==
          Approx(std::pow(lambda / (1 - standard_normal_cdf(1.5)), 1 / 1.5)));
    // clamped to zmax far out
    CHECK(back_transform_value(t, 8.0) == Approx(10.0));
    CHECK(std::isnan(back_transform_value(t, std::numeric_limits<double>::quiet_NaN())));
}

TEST_CASE("back-transform rejects invalid tables", "[vw][nscore]") {
    JobContext ctx;
    auto ns = registry()->create<ITransform>(ids::kNormalScore);
    TransformTable t;
    t.table = {{1.0, -1.0}, {0.5, 0.0}};
    t.zmin = 0.0;
    t.zmax = 2.0;
    std::vector<double> y{0.0};
    auto r1 = ns->back(t, y, ctx);
    REQUIRE_FALSE(r1);
    CHECK(detail_code(r1.error()) == vw_adapters::kBadTransformTable);
    t.table = {{1.0, -1.0}, {1.5, 0.0}};
    t.zmin = 1.2;   // above z1
    CHECK_FALSE(ns->back(t, y, ctx));
    t.zmin = 0.0;
    t.upper = {4, 1.0};
    t.table = {{-2.0, -1.0}, {-1.0, 0.0}};   // hyperbolic tail with z_n <= 0
    CHECK_FALSE(ns->back(t, y, ctx));
}

TEST_CASE("vw.nscore drops trimmed and zero-weight rows", "[vw][nscore]") {
    auto ds = grid_dataset(5, 1, [](double x, double) { return x; });
    ds.weights.push_back({"w", {1.0, 0.0, 1.0, 1.0, 1.0}, std::nullopt});
    NscoreParams p;
    p.variable = "v";
    p.weight_set = "w";
    p.tmax = 4.0;   // trims the last row
    p.output_column = "ns";
    JobContext ctx;
    auto out = registry()->create<ITransform>(ids::kNormalScore)->forward(ds, p, ctx);
    REQUIRE(out);
    CHECK(out->scores.name == "ns");
    CHECK(std::isnan(out->scores.values[1]));
    CHECK(std::isnan(out->scores.values[4]));
    CHECK(out->table.table.size() == 3);
    CHECK(out->table.weight_set == std::optional<std::string>("w"));
}

TEST_CASE("vw.directional codes indicators like ik3d/sisim: a value at the cutoff is below (D-05)",
          "[vw][directional][indicator]") {
    // Half the values sit exactly at the cutoff (a detection limit), the rest above it.
    auto ds = grid_dataset(6, 6, [](double x, double) { return x < 3.0 ? 0.05 : 1.0; });
    ExpVarParams p = params_one(90.0);
    p.variables = {{"v", "v", Estimator::Indicator, 0.05}};
    JobContext ctx;
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, p, ctx);
    REQUIRE(ev);
    const auto& l = ev->curves[0].lags[1];
    // gamv's "v < cut -> 0" would code every value 1 and give a flat zero variogram.
    CHECK(l.value > 0.0);
    CHECK(l.head_mean + l.tail_mean == Approx(1.0));   // F = 0.5 of the indicator 1{v <= 0.05}
    CHECK(ev->curves[0].cutoff == 0.05);
    CHECK_FALSE(ev->curves[0].categorical);
}

TEST_CASE("vw.directional reports its bin layout and standardisation (D-04, M2)", "[vw][directional]") {
    auto ds = grid_dataset(5, 5, [](double x, double y) { return x * y; });
    JobContext ctx;
    auto eng = registry()->create<IExperimentalEngine>(ids::kDirectional);
    auto plain = eng->compute(ds, params_one(0.0), ctx);
    REQUIRE(plain);
    CHECK(plain->bin_layout == BinLayout::CentredOnMultiples);
    CHECK_FALSE(plain->standardized);
    CHECK(is_zero_lag(plain->curves[0].lags[0]));
    CHECK_FALSE(is_zero_lag(plain->curves[0].lags[1]));
    ExpVarParams p = params_one(0.0);
    p.standardize_sill = true;
    auto st = eng->compute(ds, p, ctx);
    REQUIRE(st);
    CHECK(st->standardized);
}

TEST_CASE("rasterize_sector_curves records the nominal lag request (M4/D-06)", "[vw][map]") {
    ExperimentalVariogram ev;
    ev.lag_spacing = 4.0;
    ev.nlags = 3;
    ev.standardized = true;
    const VariogramMap m = rasterize_sector_curves(ev, 4);
    CHECK(m.lag_spacing == 4.0);
    CHECK(m.nlags == 3);
    CHECK(m.lag_grid.nx == 13);          // half-lag cells: 4·nlags + 1
    CHECK(m.lag_grid.xsiz == 2.0);
    CHECK(m.standardized);
}
