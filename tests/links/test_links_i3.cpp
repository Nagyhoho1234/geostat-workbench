// Integration I3 headless links (docs/plan.md §2.5, §8.3; label links, the
// GSLIB parts gslib_live):
//
//   2D data on grids with zmn != 0 (conventions.md §4, E-WS11-6 / E-WS12-6):
//     native.krige3d, native.sgsim and GSLIB kt3d (through the binder, which
//     exports z = zmn) all place data without Z on the grid's first layer, so
//     kriging without nugget interpolates exactly at nodes holding a datum.
//   link 2 with NATIVE realizations: cluster.dat → weighted native nscore →
//     native.sgsim (20 realizations, through the registry, run notes via
//     ISimulator::run_notes) → reproduction check (contracts-v4: realizations
//     recorded) → postsim E-type → project save / reopen.
//
// Native SGSIM ensemble parity against GSLIB is covered by WS11's
// tests/parity/sim/test_parity_sim.cpp ("sgsim 3D ensemble matches the GSLIB
// sgsim summaries", "sgsim 2D declustered ensemble matches the GSLIB
// realizations", "unconditional sgsim reproduces the variogram model").
#include "gslib_test_support.hpp"

#include "gw/app/services.hpp"
#include "gw/engines/reproduction.hpp"
#include "gw/engines/services.hpp"
#include "gw/estim/sim.hpp"
#include "gw/gslib/binder.hpp"
#include "gw/gslib/orchestrator.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>

using Catch::Approx;
using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

// Nine data at node centres of a 9 x 9 grid (cell 2, origin 1, zmn 0.5).
Dataset node_data() {
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) {
            x.values.push_back(1.0 + 2.0 * (1 + 3 * i));
            y.values.push_back(1.0 + 2.0 * (1 + 3 * j));
            v.values.push_back(10.0 + i + 2.0 * j + 0.5 * i * j);
        }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

GridDef node_grid(double zmn) {
    GridDef g;
    g.nx = g.ny = 9;
    g.nz = 1;
    g.xmn = g.ymn = 1.0;
    g.zmn = zmn;
    g.xsiz = g.ysiz = 2.0;
    g.zsiz = 1.0;
    return g;
}

// No nugget; a short vertical range, so a z offset of half a cell between
// data and nodes would visibly break exact interpolation.
VariogramModel exact_model() {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 12.0;
    s.aniso.anis2 = 0.05;   // vertical range 0.6
    m.structures.push_back(s);
    return m;
}

std::int64_t node_of(const GridDef& g, double x, double y) {
    const auto ix = static_cast<std::int64_t>(std::llround((x - g.xmn) / g.xsiz));
    const auto iy = static_cast<std::int64_t>(std::llround((y - g.ymn) / g.ysiz));
    return ix + g.nx * iy;
}

bool has_note(const std::vector<std::string>& notes, const std::string& text) {
    for (const auto& n : notes)
        if (n.find(text) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("I3: 2D data lie on the grid's first layer for native kriging and simulation", "[links][i3][zmn]") {
    ServiceRegistry reg;
    app::register_all_services(reg);
    const Dataset d = node_data();
    const VariogramModel m = exact_model();
    const GridDef g = node_grid(0.5);
    JobContext ctx;

    SECTION("native.krige3d") {
        auto est = reg.create<IEstimator>(ids::kKrige3D);
        REQUIRE(est);
        KrigeParams kp;
        kp.type = KrigeParams::Type::Ordinary;
        kp.variable = "v";
        kp.search.radii = {50, 50, 50};
        kp.search.max_data = 9;
        auto grid = est->run(d, m, kp, g, ctx);
        REQUIRE(grid);
        const auto& e = grid->bands.front();
        for (std::size_t i = 0; i < d.row_count(); ++i)
            CHECK(e[static_cast<std::size_t>(node_of(g, d.columns[0].values[i], d.columns[1].values[i]))] ==
                  Approx(d.columns[2].values[i]).margin(1e-9));
        CHECK(has_note(est->run_notes(), "first layer"));
        // zmn = 0: no note (nothing to place).
        auto g0 = est->run(d, m, kp, node_grid(0.0), ctx);
        REQUIRE(g0);
        CHECK_FALSE(has_note(est->run_notes(), "first layer"));
    }
    SECTION("native.sgsim") {
        auto sim = reg.create<ISimulator>(ids::kSgsim);
        REQUIRE(sim);
        SimInputs in;
        in.data = &d;
        in.model = &m;
        SimParams p;
        p.kriging.type = KrigeParams::Type::Simple;
        p.kriging.variable = "v";
        p.kriging.search.radii = {50, 50, 50};
        p.kriging.search.max_data = 9;
        p.realizations = 2;
        p.seed = 1234567;
        const fs::path dir = gwtest::work_dir("i3_zmn_sgsim");
        auto st = sim->run(in, p, g, dir / "r.gwgrid", ctx);
        REQUIRE(st);
        auto r0 = st->read(0);
        REQUIRE(r0);
        for (std::size_t i = 0; i < d.row_count(); ++i)
            CHECK((*r0)[static_cast<std::size_t>(node_of(g, d.columns[0].values[i], d.columns[1].values[i]))] ==
                  Approx(d.columns[2].values[i]).epsilon(1e-6));
        CHECK_FALSE(sim->run_notes().empty());   // contracts-v4 notes channel through the interface
    }
}

TEST_CASE("I3: GSLIB kt3d on 2D data and a grid at zmn = 0.5 interpolates exactly (binder z = zmn)",
          "[links][i3][zmn][live]") {
    gslib::ensure_qt_application();
    Project p;
    const ObjectId ds = gwtest::add(p, node_data(), "nodes");
    const ObjectId model = gwtest::add(p, exact_model(), "model");
    const GridDef g = node_grid(0.5);
    const ObjectId grid = gwtest::add(p, g, "grid");
    gslib::BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.model = Ref<VariogramModel>{model};
    ctx.grid = Ref<GridDef>{grid};
    auto op = gwtest::op("kt3d");
    auto b = gslib::Binder{}.bind(op, ctx, p, nlohmann::json{{"ndmax", 9}, {"ktype", 1}}, {});
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    REQUIRE(b->data_export);
    CHECK(b->data_export->constant_z == std::optional<double>(0.5));
    CHECK(b->values_json["izl"] == 4);   // x, y, v, z (grid zmn)

    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    gslib::GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    gslib::RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    REQUIRE(r->state == RunRecord::State::Succeeded);
    const Grid* out = nullptr;
    for (const auto& id : r->outputs)
        if (const auto* x = p.get(Ref<Grid>{id})) out = x;
    REQUIRE(out);
    const Dataset& d = *p.get(Ref<Dataset>{ds});
    const auto& e = out->bands.front();
    for (std::size_t i = 0; i < d.row_count(); ++i)
        CHECK(e[static_cast<std::size_t>(node_of(g, d.columns[0].values[i], d.columns[1].values[i]))] ==
              Approx(d.columns[2].values[i]).epsilon(1e-5));
    const RunRecord* rec = p.get(Ref<RunRecord>{r->run});
    REQUIRE(rec);
    CHECK(rec->bindings.contains("izl"));
}

TEST_CASE("I3 link 2: native SGSIM realizations of cluster.dat reproduce the data (check saved and reopened)",
          "[links][i3][link2]") {
    ServiceRegistry reg;
    app::register_all_services(reg);
    JobContext ctx;
    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const Dataset& data = *p.get(Ref<Dataset>{ds});

    // Weighted normal scores (cluster.dat's own declustering weights, link 3).
    auto ns = reg.create<ITransform>(ids::kNormalScore);
    REQUIRE(ns);
    NscoreParams np;
    np.variable = "Primary";
    np.weight_set = "file";
    auto nout = ns->forward(data, np, ctx);
    REQUIRE(nout);
    const ObjectId table = gwtest::add(p, nout->table, "nscore Primary", {{ds, p.revision_of(ds)}});

    VariogramModel m = gwtest::unit_sill_model();
    for (auto& s : m.structures) s.aniso.dip = 0.0;
    const ObjectId model = gwtest::add(p, m, "ns model");
    const GridDef g = gwtest::cluster_grid();
    const ObjectId grid = gwtest::add(p, g, "grid");

    auto sim = reg.create_default<ISimulator>();
    REQUIRE(sim);
    CHECK(sim->id() == ids::kSgsim);
    SimInputs in;
    in.data = &data;
    in.model = p.get(Ref<VariogramModel>{model});
    in.transform = p.get(Ref<TransformTable>{table});
    SimParams sp;
    sp.kriging.type = KrigeParams::Type::Simple;
    sp.kriging.variable = "Primary";
    sp.kriging.search.radii = {45, 27, 13.5};
    sp.kriging.search.angles = {30, 0, 0};
    sp.kriging.search.max_data = 16;
    sp.max_previous_nodes = 12;
    sp.realizations = 20;
    (void)estim::take_project_seed(sp, p);
    const fs::path dir = gwtest::work_dir("i3_link2_native");
    auto st = sim->run(in, sp, g, dir / "sgsim.gwgrid", ctx);
    REQUIRE(st);
    REQUIRE(st->realizations() == 20);
    const ObjectId stack = gwtest::add(p, *st, "native sgsim",
                                       {{ds, p.revision_of(ds)}, {model, p.revision_of(model)},
                                        {table, p.revision_of(table)}, {grid, p.revision_of(grid)}});

    reproduction::CheckInputs ci;
    ci.stack = p.get(Ref<GridStack>{stack});
    ci.data = &data;
    ci.variable = "Primary";
    ci.weight_set = "file";
    ci.gridded.nlags = 10;
    auto chk = reproduction::build_check(ci, ctx);
    REQUIRE(chk);
    REQUIRE(chk->realizations.size() == 20);
    for (std::int64_t r = 0; r < 20; ++r) CHECK(chk->realizations[static_cast<std::size_t>(r)] == r);
    const auto stats = reproduction::summarize(*chk, nullptr);
    INFO("data median " << stats.data_median << " realization median " << stats.realization_median << " max dev "
                        << stats.hist_max_abs_dev);
    // The realizations are back-transformed with the declustered table: they
    // reproduce the declustered distribution.
    CHECK(stats.hist_max_abs_dev < 0.2);
    CHECK(std::abs(stats.realization_median - stats.data_median) < 0.5 * stats.data_median + 0.5);
    for (std::size_t c = 0; c < chk->p50.size(); ++c) {
        CHECK(std::isfinite(chk->p50[c][0]));
        CHECK(chk->p05[c][0] <= chk->p95[c][0]);
    }
    const ObjectId check = gwtest::add(p, *chk, "reproduction", {{stack, p.revision_of(stack)}, {model, p.revision_of(model)}});

    // Subset of realizations: recorded as chosen.
    ci.realizations = {3, 5, 7};
    auto sub = reproduction::build_check(ci, ctx);
    REQUIRE(sub);
    CHECK(sub->realizations == std::vector<std::int64_t>{3, 5, 7});

    // postsim E-type of the native ensemble: conditional mean near the data at data nodes.
    estim::PostsimParams pp;
    auto et = estim::postsim(*p.get(Ref<GridStack>{stack}), pp, ctx);
    REQUIRE(et);
    REQUIRE(et->band_names.front() == "etype");
    const ObjectId etype = gwtest::add(p, *et, "E-type", {{stack, p.revision_of(stack)}});

    const fs::path proj = dir / "i3.gwproj";
    REQUIRE(p.save_as(proj));
    auto q = Project::open(proj);
    REQUIRE(q);
    const auto* back = q->get(Ref<ReproductionCheck>{check});
    REQUIRE(back);
    CHECK(back->realizations.size() == 20);
    const auto again = reproduction::summarize(*back, nullptr);
    CHECK(again.hist_max_abs_dev == Approx(stats.hist_max_abs_dev));
    const auto* qs = q->get(Ref<GridStack>{stack});
    REQUIRE(qs);
    CHECK(qs->realizations() == 20);
    CHECK(q->get(Ref<Grid>{etype}));
    CHECK_FALSE(q->is_stale(check));
}
