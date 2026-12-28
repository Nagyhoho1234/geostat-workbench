// link2_realization_reproduction (WS12, label links; live part gslib_live):
// link 2 of docs/plan.md §2.5 for realizations, headless.
//
//   synthetic  An ensemble of 2D moving-average fields (5×5 box filter of
//              independent noise, periodic) is written as a GSLIB GeoEAS
//              realization file and opened with the WS8 importer as a
//              GridStack. Its theoretical variogram along the grid axes is
//              known exactly (triangular up to 5 cells, then the sill). The
//              gridded engine's ensemble envelope covers it, the P50 is
//              close, the data variogram of samples of one realization (VarioWin
//              directional engine) and their declustered histogram are
//              compared in a ReproductionCheck stored in a project, saved and
//              re-opened.
//   live       GSLIB sgsim on cluster.dat (normal-score model, 10
//              realizations) through the binder and the orchestrator → the
//              GridStack is checked against the data variogram and the
//              histogram: realizations reproduce the data distribution.
#include "gslib_test_support.hpp"

#include "gw/engines/gridded.hpp"
#include "gw/engines/reproduction.hpp"
#include "gw/engines/services.hpp"
#include "gw/gslib/binder.hpp"
#include "gw/gslib/importers.hpp"
#include "gw/gslib/orchestrator.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>

using Catch::Approx;
using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

constexpr int kN = 48;      // grid nodes per axis
constexpr int kW = 5;       // box filter width (cells)
constexpr int kReal = 30;

GridDef synthetic_grid() {
    GridDef g;
    g.nx = g.ny = kN;
    g.nz = 1;
    g.xmn = g.ymn = 1.0;
    g.zmn = 0.5;
    g.xsiz = g.ysiz = 2.0;   // cell size 2 → lags in data units are 2k
    return g;
}

// Writes kReal realizations in GeoEAS grid order (x, y, realization).
fs::path write_realizations(const fs::path& dir) {
    fs::create_directories(dir);
    const fs::path path = dir / "sgsim_synthetic.out";
    std::ofstream out(path);
    out << "synthetic realizations\n1\nvalue\n";
    std::mt19937_64 rng(4242);
    std::normal_distribution<double> noise(0.0, 1.0);
    std::vector<double> w(static_cast<std::size_t>(kN * kN));
    char buf[64];
    for (int r = 0; r < kReal; ++r) {
        for (auto& x : w) x = noise(rng);
        for (int iy = 0; iy < kN; ++iy)
            for (int ix = 0; ix < kN; ++ix) {
                double s = 0;
                for (int dy = 0; dy < kW; ++dy)
                    for (int dx = 0; dx < kW; ++dx) s += w[static_cast<std::size_t>(((iy + dy) % kN) * kN + (ix + dx) % kN)];
                std::snprintf(buf, sizeof buf, "%.7g\n", 5.0 + s / kW);   // variance 1 per field
                out << buf;
            }
    }
    return path;
}

// Exact variogram of the box-filtered field along an axis at k cells: the
// covariance of the w×w mean scaled by w (variance 1) is (w − k)/w for k < w.
double gamma_true(int k) { return k >= kW ? 1.0 : static_cast<double>(k) / kW; }

}  // namespace

TEST_CASE("link2_realization_reproduction: synthetic ensemble through the GSLIB realization importer",
          "[links][link2][realizations]") {
    const fs::path dir = gwtest::work_dir("link2_synthetic");
    const fs::path file = write_realizations(dir);
    const GridDef g = synthetic_grid();
    auto stack = gslib::importers::realizations(file, g, kReal, -99.0, dir / "stack.gwgrid");
    REQUIRE(stack.has_value());
    REQUIRE(stack->realizations() == kReal);

    // Gridded engine on the stack: envelope covers the theory along x and y.
    gridded::GriddedParams gp;
    gp.nlags = 8;
    JobContext job;
    auto ens = gridded::compute_stack(*stack, {}, gp, job);
    REQUIRE(ens.has_value());
    REQUIRE(ens->env.p50.size() == 2);
    for (std::size_t c = 0; c < 2; ++c)
        for (int k = 1; k <= 8; ++k) {
            const auto l = static_cast<std::size_t>(k - 1);
            INFO("curve " << c << " lag " << k);
            CHECK(ens->env.p05[c][l] <= gamma_true(k) + 0.02);
            CHECK(ens->env.p95[c][l] >= gamma_true(k) - 0.02);
            CHECK(ens->env.mean[c][l] == Approx(gamma_true(k)).margin(0.12));
            CHECK(ens->per_realization[0].curves[c].lags[l].mean_distance == Approx(2.0 * k));
        }

    // Conditioning data = samples of realization 1 at every 4th node, with
    // declustering weights (equal: the samples are regular).
    auto r0 = stack->read(0);
    REQUIRE(r0.has_value());
    Dataset ds;
    ds.name = "samples";
    Column x{"X", {}}, y{"Y", {}}, v{"value", {}};
    for (int iy = 0; iy < kN; iy += 4)
        for (int ix = 0; ix < kN; ix += 4) {
            x.values.push_back(g.xmn + ix * g.xsiz);
            y.values.push_back(g.ymn + iy * g.ysiz);
            v.values.push_back((*r0)[static_cast<std::size_t>(g.index(ix, iy))]);
        }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    ds.weights.push_back(WeightSet{"declus", std::vector<double>(v.values.size(), 1.0), std::nullopt});

    ServiceRegistry reg;
    register_engine_services(reg);
    auto dir_engine = reg.create<IExperimentalEngine>(ids::kDirectional);
    REQUIRE(dir_engine);
    ExpVarParams ep;
    ep.variables = {{"value", "value", Estimator::Semivariogram, 0.0}};
    ep.directions = {{90.0, 22.5, 1e21, 0.0, 90.0, 1e21}, {0.0, 22.5, 1e21, 0.0, 90.0, 1e21}};
    ep.lag_spacing = 8.0;   // sample spacing 4 cells × 2
    ep.lag_tol = 4.0;
    ep.nlags = 4;
    auto data_ev = dir_engine->compute(ds, ep, job);
    REQUIRE(data_ev.has_value());
    for (auto& c : data_ev->curves)   // drop the lag-0 bin
        c.lags.erase(std::remove_if(c.lags.begin(), c.lags.end(), [](const LagBin& b) { return b.lag_center <= 0; }),
                     c.lags.end());

    // The check, stored in a project with its inputs.
    Project p;
    const ObjectId sid = gwtest::add(p, *stack, "sgsim synthetic");
    const ObjectId did = gwtest::add(p, ds, "samples");
    const ObjectId eid = gwtest::add(p, *data_ev, "data variogram", {{did, p.revision_of(did)}});
    VariogramModel model;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 2.0 * kW * 1.2;   // spherical close to the triangular variogram
    model.structures = {s};
    const ObjectId mid = gwtest::add(p, model, "model");

    reproduction::CheckInputs in;
    in.stack = p.get(Ref<GridStack>{sid});
    in.data = p.get(Ref<Dataset>{did});
    in.variable = "value";
    in.weight_set = "declus";
    in.data_variogram = p.get(Ref<ExperimentalVariogram>{eid});
    auto chk = reproduction::build_check(in, job);
    REQUIRE(chk.has_value());
    REQUIRE(chk->realization_variograms.size() == kReal);
    REQUIRE(chk->p50.size() == 2);
    REQUIRE(chk->p50[0].size() == data_ev->curves[0].lags.size());
    const auto stats = reproduction::summarize(*chk, &model);
    for (const auto& c : stats.curves) {
        INFO(c.label);
        CHECK(c.inside_fraction >= 0.75);   // samples of realization 1 lie in the ensemble envelope
        CHECK(c.model_rms < 0.2);
    }
    CHECK(stats.hist_inside_fraction >= 0.6);   // 144 samples: the extreme levels scatter
    CHECK(stats.hist_max_abs_dev < 0.25);
    CHECK(stats.realization_median == Approx(5.0).margin(0.15));

    const ObjectId cid = gwtest::add(p, *chk, "reproduction",
                                     {{sid, p.revision_of(sid)}, {did, p.revision_of(did)}, {eid, p.revision_of(eid)},
                                      {mid, p.revision_of(mid)}});
    // Saved and re-opened, the check gives the same statistics.
    const fs::path proj = dir / "link2.gwproj";
    fs::remove_all(proj);
    REQUIRE(p.save_as(proj).has_value());
    auto reopened = Project::open(proj);
    REQUIRE(reopened.has_value());
    const auto* chk2 = reopened->get(Ref<ReproductionCheck>{cid});
    REQUIRE(chk2);
    const auto* m2 = reopened->get(Ref<VariogramModel>{mid});
    REQUIRE(m2);
    const auto stats2 = reproduction::summarize(*chk2, m2);
    CHECK(stats2.curves[0].inside_fraction == stats.curves[0].inside_fraction);
    CHECK(stats2.hist_max_abs_dev == Approx(stats.hist_max_abs_dev));
    // The stack survives the round trip and still feeds the gridded engine.
    const auto* st2 = reopened->get(Ref<GridStack>{sid});
    REQUIRE(st2);
    CHECK(st2->realizations() == kReal);
}

TEST_CASE("link2_realization_reproduction: GSLIB sgsim ensemble on cluster.dat", "[links][link2][live]") {
    if (!gwtest::gslib_available("sgsim")) SKIP("GSLIB executables not available");
    gslib::ensure_qt_application();
    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    VariogramModel m = gwtest::unit_sill_model();
    for (auto& s : m.structures) s.aniso.dip = 0.0;
    const ObjectId model = gwtest::add(p, m, "model");
    const ObjectId grid = gwtest::add(p, gwtest::cluster_grid(), "grid");
    gslib::BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.model = Ref<VariogramModel>{model};
    ctx.grid = Ref<GridDef>{grid};
    ctx.realizations = 10;
    ctx.seed = 69069;
    ctx.weight_set = "file";   // cluster.dat's declustering weights (link 3: iwt)

    auto op = gwtest::op("sgsim");
    auto b = gslib::Binder{}.bind(op, ctx, p, nlohmann::json::object(), {});
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    gslib::GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    gslib::RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    REQUIRE(r->state == RunRecord::State::Succeeded);
    const GridStack* st = nullptr;
    for (const auto& id : r->outputs)
        if (const auto* x = p.get(Ref<GridStack>{id})) st = x;
    REQUIRE(st);
    REQUIRE(st->realizations() == 10);

    reproduction::CheckInputs in;
    in.stack = st;
    in.data = p.get(Ref<Dataset>{ds});
    in.variable = "Primary";
    in.weight_set = "file";    // declustered histogram
    in.gridded.nlags = 10;
    auto chk = reproduction::build_check(in, job);
    REQUIRE(chk.has_value());
    CHECK(chk->realization_variograms.size() == 10);
    const auto stats = reproduction::summarize(*chk, nullptr);
    INFO("data median " << stats.data_median << " realization median " << stats.realization_median
                        << " max dev " << stats.hist_max_abs_dev << " par:\n" << p.get(Ref<RunRecord>{r->run})->par_text);
    for (std::size_t k = 0; k < chk->quantile_levels.size(); ++k)
        UNSCOPED_INFO(chk->quantile_levels[k] << ": data " << chk->data_quantiles[k] << " real0 " << chk->realization_quantiles[0][k]);
    // sgsim transforms with the declustered data distribution, so the
    // realizations reproduce the declustered quantiles (the naive ones are
    // biased high by the clustered high values).
    CHECK(stats.hist_max_abs_dev < 0.2);
    REQUIRE(std::isfinite(stats.data_median));
    CHECK(std::abs(stats.realization_median - stats.data_median) < 0.5 * stats.data_median + 0.5);
    // Variogram envelopes are ordered and finite at short lags.
    for (std::size_t c = 0; c < chk->p50.size(); ++c) {
        CHECK(std::isfinite(chk->p50[c][0]));
        CHECK(chk->p05[c][0] <= chk->p95[c][0]);
    }
}
