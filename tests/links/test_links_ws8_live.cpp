// Links 1 and 3 with real GSLIB runs (label gslib_live). Skipped when the
// executables are absent.
//   link1_live   the fitted model reaches vmodel (curves equal the unified
//                model's gamma), kt3d/kb2d/sgsim/ik3d/cokb3d run and import
//   link3_live   GSLIB declus -> WeightSet equals the native port; weighted
//                GSLIB nscore -> TransformTable equals native nscore; backtr
//                of the scores with that table recovers the data
//   gwb_cli_live gwb gslib run kt3d --project ... on a saved project
#include "gslib_test_support.hpp"

#include "gw/engines/services.hpp"
#include "gw/gslib/importers.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QProcess>

#include <cmath>
#include <numbers>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using namespace gw::engines;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

GslibEnvironment live_env() {
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    return env;
}

RunResult run_live(Project& p, const std::string& program, const BindingContext& ctx, json user = json::object(),
                   std::set<std::string> pins = {}) {
    auto op = gwtest::op(program);
    auto b = Binder{}.bind(op, ctx, p, user, std::move(pins));
    REQUIRE(b.has_value());
    INFO(program << ": " << (b->refusals.empty() ? std::string() : b->refusals.front().error.message));
    REQUIRE(b->runnable());
    RunOrchestrator orch(live_env());
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    std::string tail;
    for (const auto& l : r->console) tail += l + "\n";
    INFO(program << " " << r->message << "\n" << tail);
    REQUIRE(r->state == RunRecord::State::Succeeded);
    return std::move(*r);
}

VariogramModel horizontal_model() {
    VariogramModel m = gwtest::aniso_model();
    for (auto& s : m.structures) s.aniso.dip = 0.0;
    return m;
}

}  // namespace

TEST_CASE("link1_live", "[links][link1][live]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    BindingContext ctx;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const ObjectId model = gwtest::add(p, horizontal_model(), "model");
    ctx.data = Ref<Dataset>{ds};
    ctx.model = Ref<VariogramModel>{model};
    ctx.grid = Ref<GridDef>{gwtest::add(p, gwtest::cluster_grid(), "grid")};

    SECTION("vmodel curves equal the unified model") {
        json user = {{"ndir", 2},
                     {"nlag", 30},
                     {"directions", {{{"azm", 30.0}, {"dip", 0.0}, {"xlag", 1.5}}, {{"azm", 120.0}, {"dip", 0.0}, {"xlag", 1.5}}}}};
        auto r = run_live(p, "vmodel", ctx, user, {"ndir", "nlag", "directions"});
        const auto& rec = *p.get(Ref<RunRecord>{r.run});
        auto curves = importers::vmodel(r.workdir / rec.parameters["outfile"].get<std::string>());
        REQUIRE(curves.has_value());
        REQUIRE(curves->size() == 2);
        const VariogramModel m = horizontal_model();
        for (std::size_t d = 0; d < 2; ++d) {
            const double az = (d == 0 ? 30.0 : 120.0) * std::numbers::pi / 180.0;
            for (const auto& lag : (*curves)[d].lags) {
                if (lag.mean_distance <= 0) continue;
                const double h = lag.mean_distance;
                CHECK(lag.value == Approx(m.gamma(h * std::sin(az), h * std::cos(az), 0.0)).epsilon(1e-4));
            }
        }
    }
    SECTION("estimation and simulation programs run on the bound model") {
        auto k = run_live(p, "kt3d", ctx);
        REQUIRE(k.outputs.size() == 1);
        const auto* g = p.get(Ref<Grid>{k.outputs[0]});
        REQUIRE(g);
        CHECK(g->def.nx == 50);
        bool dep = false;
        for (const auto& d : p.dependencies_of(k.outputs[0])) dep = dep || (d.id == model && d.rev == p.revision_of(model));
        CHECK(dep);

        auto kb = run_live(p, "kb2d", ctx);
        const auto* g2 = p.get(Ref<Grid>{kb.outputs[0]});
        REQUIRE(g2);
        CHECK(g2->bands[0].size() == g->bands[0].size());

        BindingContext sim = ctx;
        sim.sill_policy = SillPolicy::Rescale;
        sim.realizations = 2;
        sim.seed = 69069;
        auto s = run_live(p, "sgsim", sim);
        const GridStack* st = nullptr;
        for (const auto& id : s.outputs)
            if (const auto* x = p.get(Ref<GridStack>{id})) st = x;
        REQUIRE(st);
        CHECK(st->realizations() == 2);

        auto ik = run_live(p, "ik3d", ctx);
        CHECK(p.get(Ref<Grid>{ik.outputs[0]}) != nullptr);

        auto ck = run_live(p, "cokb3d", ctx);
        CHECK(p.get(Ref<Grid>{ck.outputs[0]}) != nullptr);
    }
}

TEST_CASE("link3_live", "[links][link3][live]") {
    if (!gwtest::gslib_available("declus")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    ServiceRegistry reg;
    register_engine_services(reg);
    JobContext job;
    Project p;
    Dataset d0 = gwtest::cluster_dataset();
    d0.weights.clear();
    const ObjectId ds = gwtest::add(p, d0, "cluster");
    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};

    // GSLIB declus, oracle parameters (24 cells 1..25, 5 offsets).
    json user = {{"ncell", 24}, {"cmin", 1.0}, {"cmax", 25.0}, {"noff", 5}, {"iminmax", 0}};
    auto r = run_live(p, "declus", ctx, user, {"ncell", "cmin", "cmax", "noff", "iminmax"});
    const Dataset& after = *p.get(Ref<Dataset>{ds});
    const WeightSet* w = after.weight_set("declus");
    REQUIRE(w);
    bool have_summary = false;
    for (const auto& id : r.outputs)
        if (const auto* s = p.get(Ref<DeclusterResult>{id})) {
            have_summary = true;
            CHECK(s->method == DeclusterResult::Method::GslibDeclus);
            CHECK(s->naive_mean == Approx(4.350).margin(1e-3));
            CHECK(s->chosen_cell_size > 0.0);
        }
    CHECK(have_summary);

    auto native = reg.create<IDeclusterer>(ids::kCellDeclus);
    DeclusParams dp;
    dp.variable = "Primary";
    dp.ncell = 24;
    dp.cmin = 1.0;
    dp.cmax = 25.0;
    dp.noff = 5;
    auto nd = native->run(d0, dp, job);
    REQUIRE(nd.has_value());
    REQUIRE(nd->weights.w.size() == w->w.size());
    for (std::size_t i = 0; i < w->w.size(); ++i) CHECK(w->w[i] == Approx(nd->weights.w[i]).epsilon(1e-4));

    // Weighted GSLIB nscore with the imported weights → TransformTable.
    ctx.weight_set = "declus";
    auto n = run_live(p, "nscore", ctx);
    const TransformTable* table = nullptr;
    ObjectId table_id;
    for (const auto& id : n.outputs)
        if (const auto* t = p.get(Ref<TransformTable>{id})) {
            table = t;
            table_id = id;
        }
    REQUIRE(table);
    auto ns = reg.create<ITransform>(ids::kNormalScore);
    NscoreParams np;
    np.variable = "Primary";
    np.weight_set = "declus";
    auto nn = ns->forward(*p.get(Ref<Dataset>{ds}), np, job);
    REQUIRE(nn.has_value());
    // GSLIB keeps one entry per datum (ties get consecutive scores); the native
    // table merges ties. Every native entry lies within GSLIB's entries for that z.
    CHECK(table->table.size() == 140);
    CHECK(nn->table.table.size() <= 140);
    for (const auto& [z, y] : nn->table.table) {
        double lo = 1e300, hi = -1e300;
        for (const auto& [gz, gy] : table->table)
            if (std::abs(gz - z) <= 1e-6 * std::max(1.0, std::abs(z))) {
                lo = std::min(lo, gy);
                hi = std::max(hi, gy);
            }
        INFO("z = " << z);
        REQUIRE(lo <= hi);
        CHECK(y >= lo - 1e-4);
        CHECK(y <= hi + 1e-4);
    }

    // backtr of the GSLIB scores with that table recovers the data.
    const Dataset& with_ns = *p.get(Ref<Dataset>{ds});
    std::string score_col;
    for (const auto& c : with_ns.columns)
        if (c.name.find("nscore") != std::string::npos || c.name.find("Normal") != std::string::npos) score_col = c.name;
    REQUIRE_FALSE(score_col.empty());
    BindingContext bctx;
    bctx.data = Ref<Dataset>{ds};
    bctx.variables = {score_col};
    bctx.transform = Ref<TransformTable>{table_id};
    const std::size_t ncols = with_ns.columns.size();
    run_live(p, "backtr", bctx);
    const Dataset& back = *p.get(Ref<Dataset>{ds});
    REQUIRE(back.columns.size() == ncols + 1);
    const auto& primary = back.column("Primary")->values;
    const auto& bt = back.columns.back().values;
    for (std::size_t i = 0; i < primary.size(); ++i) CHECK(bt[i] == Approx(primary[i]).epsilon(1e-3).margin(1e-3));
}

TEST_CASE("gwb_cli_live", "[links][live][gwb]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("gwb_cli") / "cli.gwproj";
    ObjectId grid_def;
    {
        Project p;
        gwtest::add(p, gwtest::cluster_dataset(), "cluster");
        gwtest::add(p, horizontal_model(), "model");
        grid_def = gwtest::add(p, gwtest::cluster_grid(), "grid");
        ActiveSelection a;
        for (const auto& id : p.list(ObjectKind::Dataset)) a.dataset = Ref<Dataset>{id};
        for (const auto& id : p.list(ObjectKind::VariogramModel)) a.model = Ref<VariogramModel>{id};
        a.grid = Ref<GridDef>{grid_def};
        p.set_active(a);
        REQUIRE(p.save_as(dir).has_value());
    }
    QProcess proc;
    proc.setProgram(QString::fromUtf8(GW_GWB_EXE));
    proc.setArguments({"gslib", "run", "kt3d", "--project", QString::fromStdWString(dir.wstring()), "--gslib-bin",
                       QString::fromStdWString(gwtest::gslib_bin().wstring()), "--quiet"});
    proc.start();
    REQUIRE(proc.waitForFinished(120000));
    INFO(proc.readAllStandardOutput().toStdString() << proc.readAllStandardError().toStdString());
    CHECK(proc.exitCode() == 0);
    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    REQUIRE(q->runs().size() == 1);
    CHECK(q->list(ObjectKind::Grid).size() == 1);
    // A refused bind exits 3 without a run.
    proc.setArguments({"gslib", "run", "sgsim", "--project", QString::fromStdWString(dir.wstring()), "--gslib-bin",
                       QString::fromStdWString(gwtest::gslib_bin().wstring()), "--quiet"});
    proc.start();
    REQUIRE(proc.waitForFinished(60000));
    CHECK(proc.exitCode() == 3);
#endif
}
