// Unit tests of the realization reproduction checks (WS12): weighted
// quantiles, envelopes at the data lags, histogram quantiles, statistics.
#include "gw/engines/reproduction.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <limits>

using namespace gw;
using namespace gw::engines;
using namespace gw::engines::reproduction;
using Catch::Approx;

namespace {

std::filesystem::path work(const std::string& name) {
    std::filesystem::path d = std::filesystem::path(GW_TEST_WORK_DIR) / "reproduction";
    std::filesystem::create_directories(d);
    return d / name;
}

GridDef line_grid(std::int64_t nx, std::int64_t ny = 1) {
    GridDef g;
    g.nx = nx;
    g.ny = ny;
    g.xmn = g.ymn = g.zmn = 0.5;
    return g;
}

// Stack of nreal realizations v = (r + 1) * x on an nx × ny grid.
GridStack trend_stack(const std::string& name, const GridDef& g, std::int64_t nreal) {
    const auto path = work(name);
    std::filesystem::remove(path);
    auto st = GridStack::create(g, nreal, path);
    REQUIRE(st);
    for (std::int64_t r = 0; r < nreal; ++r) {
        std::vector<float> f(static_cast<std::size_t>(g.cell_count()));
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix)
                f[static_cast<std::size_t>(g.index(ix, iy))] = static_cast<float>((r + 1) * ix);
        REQUIRE(st->write(r, f));
    }
    return *st;
}

}  // namespace

TEST_CASE("weighted_quantiles: midpoint cdf, weights, NaN", "[reproduction][quantiles]") {
    const std::vector<double> v = {4, 1, 3, 2, std::numeric_limits<double>::quiet_NaN()};
    const std::vector<double> lv = {0.0, 0.125, 0.5, 0.875, 1.0};
    auto q = weighted_quantiles(v, {}, lv);
    // F = 0.125, 0.375, 0.625, 0.875 for 1..4
    CHECK(q[0] == 1.0);
    CHECK(q[1] == Approx(1.0));
    CHECK(q[2] == Approx(2.5));
    CHECK(q[3] == Approx(4.0));
    CHECK(q[4] == 4.0);
    // A weight of 3 on value 1 (rows 0..3 = 4, 1, 3, 2): F(1) = 1.5 / 6 = 0.25.
    const std::vector<double> w = {1, 3, 1, 1, 1};
    auto qw = weighted_quantiles(v, w, std::vector<double>{0.25, 0.5});
    CHECK(qw[0] == Approx(1.0));
    CHECK(qw[1] == Approx(1.0 + (0.5 - 0.25) / (3.5 / 6 - 0.25)));
    CHECK(default_quantile_levels().front() == Approx(0.01));
    CHECK(default_quantile_levels().back() == Approx(0.99));
}

TEST_CASE("build_check without a data variogram follows the grid axes", "[reproduction][template]") {
    const GridDef g = line_grid(12, 3);
    const GridStack st = trend_stack("template.gwgrid", g, 10);
    CheckInputs in;
    in.stack = &st;
    in.gridded.nlags = 4;
    JobContext ctx;
    auto chk = build_check(in, ctx);
    REQUIRE(chk);
    REQUIRE(chk->data_variogram.curves.size() == 2);   // x, y
    REQUIRE(chk->realization_variograms.size() == 10);
    REQUIRE(chk->p50.size() == 2);
    REQUIRE(chk->p50[0].size() == 4);
    // γ_r(k) along x = (r+1)² k² / 2; P50 over r+1 = 1..10 at k = 2: type-7 median of 2(r+1)².
    std::vector<double> col;
    for (int r = 1; r <= 10; ++r) col.push_back(2.0 * r * r);
    CHECK(chk->p50[0][1] == Approx(gridded::sorted_quantile(col, 0.5)));
    CHECK(chk->p05[0][1] == Approx(gridded::sorted_quantile(col, 0.05)));
    CHECK(chk->p95[1][1] == Approx(0.0));   // constant along y
    CHECK(std::isnan(chk->p95[1][3]));       // ny = 3: no pairs at 4 cells
    CHECK(chk->data_quantiles.empty());
    CHECK(chk->realization_quantiles.size() == 10);
    CHECK(chk->quantile_levels.size() == chk->realization_quantiles[0].size());
}

TEST_CASE("build_check interpolates realizations at the data lags and compares histograms", "[reproduction][data]") {
    const GridDef g = line_grid(20, 2);
    const GridStack st = trend_stack("data.gwgrid", g, 5);
    // Data variogram: one curve along x (azimuth 90) with lags at 1.5 and 3 and an
    // omnidirectional curve; values are those of realization 3 (γ = 9 h² / 2).
    ExperimentalVariogram dv;
    dv.engine = ExperimentalVariogram::Engine::Directional;
    DirectionalCurve cx;
    cx.dir = {90.0, 10.0, 1e21, 0.0, 10.0, 1e21};
    cx.head = cx.tail = "v";
    for (double h : {1.5, 3.0}) {
        LagBin b;
        b.lag_center = h;
        b.mean_distance = h;
        b.pairs = 10;
        b.value = 4.5 * h * h;
        cx.lags.push_back(b);
    }
    DirectionalCurve omni = cx;
    omni.dir = Direction3{};
    dv.curves = {cx, omni};

    // Data: 0, 1, …, 9 with a declustering weight set that doubles 0..4.
    Dataset ds;
    ds.name = "d";
    Column v{"v", {}};
    for (int i = 0; i < 10; ++i) v.values.push_back(i);
    ds.columns = {v};
    ds.roles[ColumnRole::Variable] = {0};
    WeightSet ws;
    ws.name = "declus";
    for (int i = 0; i < 10; ++i) ws.w.push_back(i < 5 ? 4.0 / 3.0 : 2.0 / 3.0);
    ds.weights = {ws};

    CheckInputs in;
    in.stack = &st;
    in.realizations = {0, 2, 4};
    in.data = &ds;
    in.variable = "v";
    in.weight_set = "declus";
    in.data_variogram = &dv;
    JobContext ctx;
    auto chk = build_check(in, ctx);
    REQUIRE(chk);
    CHECK(chk->realization_variograms.size() == 3);
    REQUIRE(chk->p50.size() == 2);
    REQUIRE(chk->p50[0].size() == 2);
    // At h = 1.5 the gridded values (k = 1, 2) are interpolated linearly:
    // γ_r(1.5) = (r+1)² (0.5 + 2) / 2 = 1.25 (r+1)²; r+1 ∈ {1, 3, 5} → median 1.25·9.
    CHECK(chk->p50[0][0] == Approx(1.25 * 9.0));
    CHECK(chk->p50[0][1] == Approx(4.5 * 9.0));   // h = 3 exact: (r+1)² 9 / 2 → median 40.5
    CHECK(chk->p05[0][1] < chk->p50[0][1]);
    // Omni = x and y pooled at the data lag distance (N-9). y is constant (γ = 0) and
    // has pairs at 1 cell only, so it reaches neither h = 1.5 nor h = 3: omni equals x.
    // (Pooling by step index used to mix y at 1 cell into x at 1 cell.)
    CHECK(chk->p50[1][0] == Approx(chk->p50[0][0]));
    CHECK(chk->p50[1][1] == Approx(chk->p50[0][1]));
    // Declustered histogram: the low half weighs twice the high half.
    REQUIRE(chk->data_quantiles.size() == chk->quantile_levels.size());
    const auto unweighted = weighted_quantiles(v.values, {}, chk->quantile_levels);
    std::size_t mid = 0;
    for (std::size_t i = 0; i < chk->quantile_levels.size(); ++i)
        if (std::abs(chk->quantile_levels[i] - 0.5) < 1e-9) mid = i;
    CHECK(chk->data_quantiles[mid] < unweighted[mid]);

    // Statistics: the data curve along x equals realization 3 → inside the envelope.
    VariogramModel m;
    m.nugget_micro = 0.0;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 40.0;
    s.length = 3.0;
    m.structures = {s};
    const auto stats = summarize(*chk, &m);
    CHECK(stats.realizations == 3);
    REQUIRE(stats.curves.size() == 2);
    CHECK(stats.curves[0].inside_fraction == Approx(1.0));
    CHECK(stats.curves[0].mean_abs_rel_dev < 0.05);   // linear interpolation of a parabola at 1.5
    CHECK(std::isfinite(stats.curves[0].model_rms));
    CHECK(stats.curves[1].label == "omnidirectional");
    CHECK(std::isfinite(stats.hist_inside_fraction));
    CHECK(std::isfinite(stats.data_median));

    CheckInputs bad = in;
    bad.weight_set = "nope";
    CHECK(!build_check(bad, ctx));
    bad = in;
    bad.realizations = {7};
    CHECK(!build_check(bad, ctx));
    bad = in;
    bad.stack = nullptr;
    auto e = build_check(bad, ctx);
    REQUIRE(!e);
    CHECK(detail_code(e.error()) == kNoInput);
}
