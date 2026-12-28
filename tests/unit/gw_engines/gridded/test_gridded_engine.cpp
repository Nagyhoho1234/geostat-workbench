// Unit tests of the native gridded variogram engine (WS12): analytic values
// along the grid axes and diagonals, pair counts, estimators, trimming, the
// registry engine on lattice datasets, realization stacks and envelopes, and
// equality with vw.directional on regular data (tight tolerances select the
// same pairs).
#include "gw/engines/gridded.hpp"
#include "gw/engines/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <limits>
#include <numbers>

using namespace gw;
using namespace gw::engines;
using namespace gw::engines::gridded;
using Catch::Approx;

namespace {

GridDef grid(std::int64_t nx, std::int64_t ny, std::int64_t nz, double xs = 1, double ys = 1, double zs = 1) {
    GridDef g;
    g.nx = nx;
    g.ny = ny;
    g.nz = nz;
    g.xmn = 0.5 * xs;
    g.ymn = 0.5 * ys;
    g.zmn = 0.5 * zs;
    g.xsiz = xs;
    g.ysiz = ys;
    g.zsiz = zs;
    return g;
}

template <class F>
std::vector<double> band(const GridDef& g, F f) {
    std::vector<double> v(static_cast<std::size_t>(g.cell_count()));
    for (std::int64_t iz = 0; iz < g.nz; ++iz)
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix)
                v[static_cast<std::size_t>(g.index(ix, iy, iz))] =
                    f(static_cast<double>(ix), static_cast<double>(iy), static_cast<double>(iz));
    return v;
}

// Deterministic spatially correlated field: moving average of hashed noise.
double noise(std::int64_t i) {
    std::uint64_t x = static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ull + 12345;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    return static_cast<double>(x % 100000) / 100000.0 - 0.5;
}

std::vector<double> correlated(const GridDef& g) {
    std::vector<double> w(static_cast<std::size_t>(g.cell_count()));
    for (std::size_t i = 0; i < w.size(); ++i) w[i] = noise(static_cast<std::int64_t>(i));
    std::vector<double> out(w.size(), 0.0);
    for (std::int64_t iz = 0; iz < g.nz; ++iz)
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix) {
                double s = 0;
                int n = 0;
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dx = -2; dx <= 2; ++dx) {
                            const auto x = ix + dx, y = iy + dy, z = iz + dz;
                            if (x < 0 || y < 0 || z < 0 || x >= g.nx || y >= g.ny || z >= g.nz) continue;
                            s += w[static_cast<std::size_t>(g.index(x, y, z))];
                            ++n;
                        }
                out[static_cast<std::size_t>(g.index(ix, iy, iz))] = s / n;
            }
    return out;
}

Dataset lattice_dataset(const GridDef& g, const std::vector<double>& v, bool with_z) {
    Dataset ds;
    ds.name = "lattice";
    Column x{"x", {}}, y{"y", {}}, z{"z", {}}, c{"v", {}};
    for (std::int64_t iz = 0; iz < g.nz; ++iz)
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix) {
                x.values.push_back(g.xmn + static_cast<double>(ix) * g.xsiz);
                y.values.push_back(g.ymn + static_cast<double>(iy) * g.ysiz);
                z.values.push_back(g.zmn + static_cast<double>(iz) * g.zsiz);
                c.values.push_back(v[static_cast<std::size_t>(g.index(ix, iy, iz))]);
            }
    if (with_z) {
        ds.columns = {x, y, z, c};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        ds.roles[ColumnRole::Z] = {2};
        ds.roles[ColumnRole::Variable] = {3};
    } else {
        ds.columns = {x, y, c};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        ds.roles[ColumnRole::Variable] = {2};
    }
    return ds;
}

std::vector<float> to_float(const std::vector<double>& v) {
    std::vector<float> f;
    f.reserve(v.size());
    for (double x : v) f.push_back(static_cast<float>(x));
    return f;
}

std::filesystem::path work(const std::string& name) {
    std::filesystem::path d = std::filesystem::path(GW_TEST_WORK_DIR) / "gridded";
    std::filesystem::create_directories(d);
    return d / name;
}

}  // namespace

TEST_CASE("grid steps, directions and nearest steps", "[gridded][steps]") {
    const GridDef g3 = grid(10, 8, 6, 2.0, 2.0, 1.0);
    CHECK(axis_steps(g3).size() == 3);
    CHECK(diagonal_steps(g3).size() == 10);
    CHECK(default_steps(grid(10, 8, 1), true).size() == 4);
    CHECK(step_length(g3, {1, 1, 0}) == Approx(std::sqrt(8.0)));

    auto d = step_direction(g3, {1, 0, 0});
    CHECK(d.azimuth == Approx(90.0));
    CHECK(d.dip == Approx(0.0));
    d = step_direction(g3, {0, 1, 0});
    CHECK(d.azimuth == Approx(0.0));
    d = step_direction(g3, {1, -1, 0});
    CHECK(d.azimuth == Approx(135.0));
    d = step_direction(g3, {0, 0, 1});
    CHECK(d.dip == Approx(90.0));
    d = step_direction(g3, {0, 1, 2});   // y 2, z 2 → 45° up towards north
    CHECK(d.azimuth == Approx(0.0));
    CHECK(d.dip == Approx(45.0));
    CHECK(d.az_tol == 0.0);

    Direction3 q;
    q.azimuth = 47.0;
    CHECK(nearest_step(g3, q) == GridStep{1, 1, 0});
    q.azimuth = 268.0;   // west = -x → canonical +x
    CHECK(nearest_step(g3, q) == GridStep{1, 0, 0});
    q.azimuth = 0.0;
    q.dip = 80.0;
    CHECK(nearest_step(g3, q) == GridStep{0, 0, 1});
    q.dip = 0.0;
    CHECK(nearest_step(g3, q, 6.0) == GridStep{0, 3, 0});   // 3 cells of 2
    CHECK(nearest_step(grid(10, 8, 1), q) == GridStep{0, 1, 0});
}

TEST_CASE("gridded semivariogram of a linear trend is analytic along axes and diagonals", "[gridded][analytic]") {
    const GridDef g = grid(12, 9, 5, 1.0, 2.0, 0.5);
    const double a = 0.3, b = -1.2, c = 2.0;
    const auto v = band(g, [&](double x, double y, double z) { return a * x + b * y + c * z; });
    GriddedParams p;
    p.steps = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {1, -1, 1}};
    p.nlags = 4;
    JobContext ctx;
    auto ev = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(ev);
    REQUIRE(ev->curves.size() == 5);
    CHECK(ev->engine == ExperimentalVariogram::Engine::Gridded);
    for (std::size_t ci = 0; ci < p.steps.size(); ++ci) {
        const auto s = p.steps[ci];
        const auto& curve = ev->curves[ci];
        REQUIRE(curve.lags.size() == 4);
        for (int k = 1; k <= 4; ++k) {
            const auto& bin = curve.lags[static_cast<std::size_t>(k - 1)];
            const double inc = k * (a * s.dx + b * s.dy + c * s.dz);
            const std::int64_t pairs = (g.nx - std::abs(s.dx) * k) * (g.ny - std::abs(s.dy) * k) *
                                       (g.nz - std::abs(s.dz) * k);
            if (pairs <= 0) {
                CHECK(bin.pairs == 0);
                CHECK(std::isnan(bin.value));
                continue;
            }
            CHECK(bin.pairs == pairs);
            CHECK(bin.value == Approx(0.5 * inc * inc).epsilon(1e-12));
            CHECK(bin.mean_distance == Approx(k * step_length(g, s)));
            CHECK(bin.head_mean - bin.tail_mean == Approx(inc).margin(1e-9));
        }
    }
}

TEST_CASE("gridded estimators: covariance, correlogram, madogram, indicator, standardized", "[gridded][estimators]") {
    const GridDef g = grid(40, 1, 1);
    const auto v = band(g, [](double x, double, double) { return std::cos(2.0 * std::numbers::pi * x / 8.0); });
    JobContext ctx;
    GriddedParams p;
    p.steps = {{1, 0, 0}};
    p.nlags = 8;

    p.est = Estimator::Correlogram;
    auto r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    CHECK(r->curves[0].lags[3].value == Approx(-1.0).margin(1e-9));   // half period
    CHECK(r->curves[0].lags[7].value == Approx(1.0).margin(1e-9));    // full period

    p.est = Estimator::Covariance;
    r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    CHECK(r->curves[0].lags[7].value > 0.45);

    p.est = Estimator::Madogram;
    r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    {
        // lag 4 = half a period: |Δ| = 2|cos| → Σ|Δ| / 2N = mean |cos| over the 36 tails.
        double m = 0;
        for (int x = 0; x < 36; ++x) m += std::abs(std::cos(2.0 * std::numbers::pi * x / 8.0));
        CHECK(r->curves[0].lags[3].value == Approx(m / 36.0).epsilon(1e-12));
    }

    p.est = Estimator::Indicator;
    p.cutoff = 0.5;
    r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    CHECK(r->curves[0].lags[7].value == Approx(0.0).margin(1e-12));   // full period
    CHECK(r->curves[0].lags[3].value == Approx(0.5 * 6.0 / 8.0).margin(1e-12));   // I differs at 6 of 8 phases
    CHECK(r->curves[0].cutoff == 0.5);

    p.est = Estimator::StandardizedSemivariogram;
    r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    CHECK(r->curves[0].lags[3].value == Approx(2.0).margin(0.01));   // γ = 2 mean cos² = 1, variance 0.5

    p.est = Estimator::GeneralRelative;
    r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(!r);
    CHECK(detail_code(r.error()) == kNotImplemented);
}

TEST_CASE("gridded variogram honours NaN, trimming, float bands and cancellation", "[gridded][values]") {
    const GridDef g = grid(10, 1, 1);
    auto v = band(g, [](double x, double, double) { return x; });
    v[4] = std::numeric_limits<double>::quiet_NaN();
    v[7] = 1e30;   // trimmed by tmax
    GriddedParams p;
    p.steps = {{1, 0, 0}};
    p.nlags = 1;
    JobContext ctx;
    auto r = compute(g, std::span<const double>(v), p, ctx);
    REQUIRE(r);
    // pairs (i, i+1) without 4 and 7: (0,1)(1,2)(2,3)(5,6)(8,9) = 5
    CHECK(r->curves[0].lags[0].pairs == 5);
    CHECK(r->curves[0].lags[0].value == Approx(0.5));

    std::vector<float> f = to_float(v);
    auto rf = compute(g, std::span<const float>(f), p, ctx);
    REQUIRE(rf);
    CHECK(rf->curves[0].lags[0].pairs == 5);

    std::vector<double> wrong(3, 0.0);
    CHECK(!compute(g, std::span<const double>(wrong), p, ctx));
    p.steps = {{0, 0, 0}};
    CHECK(!compute(g, std::span<const double>(v), p, ctx));

    p.steps = {{1, 0, 0}};
    JobContext cancelled;
    cancelled.request_cancel();
    auto rc = compute(g, std::span<const double>(v), p, cancelled);
    REQUIRE(!rc);
    CHECK(rc.error().code == ErrorCode::Cancelled);
}

TEST_CASE("infer_lattice recognises grids and refuses scattered points", "[gridded][lattice]") {
    const GridDef g = grid(7, 5, 3, 10.0, 20.0, 2.0);
    const auto v = band(g, [](double x, double y, double z) { return x + y + z; });
    auto ds = lattice_dataset(g, v, true);
    auto lat = infer_lattice(ds);
    REQUIRE(lat);
    CHECK(lat->def == g);
    CHECK(lat->cell_of_row[10] == 10);
    // A missing row and a missing coordinate are fine.
    ds.columns[0].values[3] = std::numeric_limits<double>::quiet_NaN();
    lat = infer_lattice(ds);
    REQUIRE(lat);
    CHECK(lat->cell_of_row[3] == -1);
    // Off-lattice point.
    ds.columns[0].values[5] += 3.3;
    auto bad = infer_lattice(ds);
    REQUIRE(!bad);
    CHECK(detail_code(bad.error()) == kNotRegular);
}

TEST_CASE("native.gridded engine through the registry", "[gridded][registry]") {
    ServiceRegistry reg;
    register_engine_services(reg);
    auto info = reg.info(ids::kGridded);
    REQUIRE(info);
    CHECK(info->kind == ServiceKind::ExperimentalEngine);
    CHECK(!info->is_default);
    auto eng = reg.create<IExperimentalEngine>(ids::kGridded);
    REQUIRE(eng);

    const GridDef g = grid(20, 16, 1, 1.0, 1.0, 1.0);
    const auto v = correlated(g);
    const auto ds = lattice_dataset(g, v, false);
    ExpVarParams p;
    p.variables = {{"v", "v", Estimator::Semivariogram, 0.0}};
    p.directions = {{90.0, 5.0, 1e21, 0.0, 5.0, 1e21}, {45.0, 5.0, 1e21, 0.0, 5.0, 1e21}, Direction3{}};
    p.lag_spacing = 2.0;   // two cells per lag along x
    p.nlags = 5;
    JobContext ctx;
    auto ev = eng->compute(ds, p, ctx);
    REQUIRE(ev);
    REQUIRE(ev->curves.size() == 3);
    CHECK(ev->curves[0].dir.azimuth == 90.0);   // requested direction kept

    GriddedParams gp;
    gp.steps = {{2, 0, 0}, {1, 1, 0}, {2, 0, 0}, {0, 2, 0}};
    gp.nlags = 5;
    auto direct = compute(g, std::span<const double>(v), gp, ctx);
    REQUIRE(direct);
    for (std::size_t l = 0; l < 5; ++l) {
        CHECK(ev->curves[0].lags[l].value == Approx(direct->curves[0].lags[l].value));
        CHECK(ev->curves[0].lags[l].pairs == direct->curves[0].lags[l].pairs);
        // 45°: |(1,1)| = 1.41 → round(2 / 1.41) = 1 step
        CHECK(ev->curves[1].lags[l].value == Approx(direct->curves[1].lags[l].value));
        // omnidirectional = x and y pooled, pair-weighted
        const auto& bx = direct->curves[2].lags[l];
        const auto& by = direct->curves[3].lags[l];
        CHECK(ev->curves[2].lags[l].pairs == bx.pairs + by.pairs);
        CHECK(ev->curves[2].lags[l].value ==
              Approx((bx.value * static_cast<double>(bx.pairs) + by.value * static_cast<double>(by.pairs)) /
                     static_cast<double>(bx.pairs + by.pairs)));
    }

    ExpVarParams w = p;
    w.weight_set = "declus";
    CHECK(!eng->compute(ds, w, ctx));

    // Services M10 (L1/D33): a bandwidth cannot exclude a lattice step: same
    // values, said in the run notes.
    CHECK(eng->run_notes().empty());
    ExpVarParams b = p;
    b.directions[0].bandh = 0.5;
    auto banded = eng->compute(ds, b, ctx);
    REQUIRE(banded);
    CHECK(banded->curves[0].lags[2].value == ev->curves[0].lags[2].value);
    REQUIRE(eng->run_notes().size() == 1);
    CHECK(eng->run_notes().front().find("bandwidths not used") != std::string::npos);
}

TEST_CASE("compute_stack: per-realization variograms, ensemble mean and envelope", "[gridded][stack]") {
    const GridDef g = grid(10, 6, 2);
    const auto path = work("stack_env.gwgrid");
    std::filesystem::remove(path);
    auto st = GridStack::create(g, 20, path);
    REQUIRE(st);
    for (std::int64_t r = 0; r < 20; ++r) {
        const auto v = band(g, [&](double x, double, double) { return (static_cast<double>(r) + 1.0) * x; });
        std::vector<float> f = to_float(v);
        REQUIRE(st->write(r, f));
    }
    GriddedParams p;
    p.nlags = 3;   // axis steps x, y, z
    JobContext ctx;
    auto ens = compute_stack(*st, {}, p, ctx);
    REQUIRE(ens);
    REQUIRE(ens->per_realization.size() == 20);
    REQUIRE(ens->env.p50.size() == 3);
    // Along x at lag 1: γ_r = (r+1)² / 2; r+1 = 1..20.
    std::vector<double> g1;
    for (int r = 1; r <= 20; ++r) g1.push_back(0.5 * r * r);
    double mean = 0;
    for (double x : g1) mean += x;
    mean /= 20.0;
    CHECK(ens->env.mean[0][0] == Approx(mean));
    CHECK(ens->env.p50[0][0] == Approx(sorted_quantile(g1, 0.5)));
    CHECK(ens->env.p05[0][0] == Approx(sorted_quantile(g1, 0.05)));
    CHECK(ens->env.p95[0][0] == Approx(sorted_quantile(g1, 0.95)));
    CHECK(ens->env.p50[1][0] == Approx(0.0));   // constant along y
    CHECK(ens->mean.curves[0].lags[0].value == Approx(mean));
    CHECK(ens->mean.curves[0].lags[0].pairs == 20 * 9 * 6 * 2);

    const std::int64_t pick[] = {0, 19};
    auto two = compute_stack(*st, pick, p, ctx);
    REQUIRE(two);
    CHECK(two->realizations == std::vector<std::int64_t>{0, 19});
    CHECK(two->env.mean[0][0] == Approx((0.5 + 200.0) / 2.0));
    const std::int64_t bad[] = {20};
    CHECK(!compute_stack(*st, bad, p, ctx));
}

TEST_CASE("sorted_quantile is type 7", "[gridded][quantile]") {
    const std::vector<double> s = {1, 2, 3, 4};
    CHECK(sorted_quantile(s, 0.0) == 1.0);
    CHECK(sorted_quantile(s, 1.0) == 4.0);
    CHECK(sorted_quantile(s, 0.5) == Approx(2.5));
    CHECK(sorted_quantile(s, 0.25) == Approx(1.75));
    CHECK(std::isnan(sorted_quantile({}, 0.5)));
}

#if defined(GW_TEST_HAVE_VW)
TEST_CASE("gridded engine equals vw.directional on regular data (axes, diagonal, dip)", "[gridded][vw]") {
    ServiceRegistry reg;
    register_engine_services(reg);
    auto vw = reg.create<IExperimentalEngine>(ids::kDirectional);
    REQUIRE(vw);
    const GridDef g = grid(14, 12, 4, 1.0, 1.0, 1.0);
    const auto v = correlated(g);
    const auto ds = lattice_dataset(g, v, true);

    struct Case {
        GridStep step;
        double az, dip;
    };
    const Case cases[] = {{{1, 0, 0}, 90.0, 0.0}, {{0, 1, 0}, 0.0, 0.0}, {{1, 1, 0}, 45.0, 0.0},
                          {{1, -1, 0}, 135.0, 0.0}, {{0, 0, 1}, 0.0, 90.0}};
    JobContext ctx;
    for (const auto& c : cases) {
        const double len = step_length(g, c.step);
        ExpVarParams p;
        p.variables = {{"v", "v", Estimator::Semivariogram, 0.0}};
        p.directions = {{c.az, 1.0, 1e21, c.dip, 1.0, 1e21}};
        p.lag_spacing = len;
        p.lag_tol = 0.1 * len;
        p.nlags = 4;   // vw.directional reports the lag-0 bin first
        auto ref = vw->compute(ds, p, ctx);
        REQUIRE(ref);
        GriddedParams gp;
        gp.steps = {c.step};
        gp.nlags = 3;
        auto mine = compute(g, std::span<const double>(v), gp, ctx);
        REQUIRE(mine);
        INFO("az " << c.az << " dip " << c.dip);
        for (std::size_t l = 0; l < 3; ++l) {
            const auto& a = ref->curves[0].lags[l + 1];
            const auto& b = mine->curves[0].lags[l];
            CHECK(a.pairs == b.pairs);
            CHECK(a.value == Approx(b.value).epsilon(1e-9));
            CHECK(a.mean_distance == Approx(b.mean_distance).epsilon(1e-9));
        }
    }
}
#endif

TEST_CASE("gridded results carry the grid-step layout and the standardisation flag (D-04, M2, D-05)",
          "[gridded][layout]") {
    GridDef def;
    def.nx = 6;
    def.ny = 1;
    def.nz = 1;
    std::vector<double> v = {0.05, 0.05, 0.05, 1.0, 1.0, 1.0};
    gridded::GriddedParams p;
    p.nlags = 2;
    p.steps = {{1, 0, 0}};
    JobContext job;
    auto ev = gridded::compute(def, std::span<const double>(v), p, job);
    REQUIRE(ev);
    CHECK(ev->bin_layout == BinLayout::GridSteps);
    CHECK_FALSE(ev->standardized);
    for (const auto& b : ev->curves[0].lags) CHECK_FALSE(is_zero_lag(b));
    p.standardize_sill = true;
    auto st = gridded::compute(def, std::span<const double>(v), p, job);
    REQUIRE(st);
    CHECK(st->standardized);
    // Indicator at a cutoff equal to the low values: they code 1 (cdf convention, as vw.directional).
    p.standardize_sill = false;
    p.est = Estimator::Indicator;
    p.cutoff = 0.05;
    auto ind = gridded::compute(def, std::span<const double>(v), p, job);
    REQUIRE(ind);
    CHECK(ind->curves[0].lags[0].value == Approx(0.5 * 1.0 / 5.0));   // one 0/1 change among 5 pairs
    CHECK(ind->curves[0].lags[0].tail_mean == Approx(0.6));           // cells 0..4: three at the cutoff
}
