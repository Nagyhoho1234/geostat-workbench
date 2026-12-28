// Wave 4 (gaps), headless:
//   gwb_native_cli      gwb grid create/list, declus, nscore, krige (both std-dev
//                       conventions), krige --xvalid, export on a saved cluster.dat project
//   gwb_block_rule      gwb krige --block-rule (gs.kriging2d block weights, V-F8):
//                       recorded in the parameters and as a run note
//   ed4_override_cli    gwb gslib run sgsim --set nx=20 imports the 20-column
//                       realizations (E-D-4); skipped without the executables
//   ed4_override_pins   the Toolbox path: Binder pins on nx (a typed form value)
//                       + RunOrchestrator; skipped without the executables
#include "gslib_test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

#include <map>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

#ifdef GW_GWB_EXE
struct Cli {
    int code = -1;
    std::string out;
};

Cli gwb(const QStringList& args) {
    QProcess proc;
    proc.setProgram(QString::fromUtf8(GW_GWB_EXE));
    proc.setArguments(args);
    proc.start();
    Cli c;
    if (!proc.waitForFinished(180000)) return c;
    c.code = proc.exitCode();
    c.out = proc.readAllStandardOutput().toStdString() + proc.readAllStandardError().toStdString();
    return c;
}
#endif

QString qpath(const fs::path& p) { return QString::fromStdWString(p.wstring()); }

// cluster.dat + a unit-sill model (normal-score SGSIM) + the 50 x 50 grid, all active.
fs::path make_project(const std::string& name) {
    const fs::path dir = gwtest::work_dir(name) / "p.gwproj";
    Project p;
    const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const auto m = gwtest::add(p, gwtest::unit_sill_model(), "model");
    const auto g = gwtest::add(p, gwtest::cluster_grid(), "grid");
    ActiveSelection a;
    a.dataset = Ref<Dataset>{ds};
    a.variables = {"Primary"};
    a.model = Ref<VariogramModel>{m};
    a.grid = Ref<GridDef>{g};
    p.set_active(a);
    REQUIRE(p.save_as(dir).has_value());
    return dir;
}

}  // namespace

TEST_CASE("gwb_native_cli", "[links][gwb][w4]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("w4_cli");
    const QString P = qpath(dir);

    auto c = gwb({"grid", "create", "--project", P, "--cell-size", "2", "--margin", "1", "--name", "g2", "--activate"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"grid", "create", "--project", P, "--def", "10,10,1,0.5,0.5,0,5,5,1", "--name", "typed"});
    REQUIRE(c.code == 0);
    CHECK(gwb({"grid", "create", "--project", P, "--counts", "0,3"}).code == 3);   // bad spec
    CHECK(gwb({"grid", "create", "--project", P}).code == 2);                     // no mode
    c = gwb({"grid", "list", "--project", P});
    CHECK(c.out.find("g2") != std::string::npos);
    CHECK(c.out.find("(active)") != std::string::npos);
    {
        auto q = Project::open(dir);
        REQUIRE(q.has_value());
        REQUIRE(q->list(ObjectKind::GridDef).size() == 3);
        const auto g2 = q->list(ObjectKind::GridDef)[1];
        const GridDef* g = q->get(Ref<GridDef>{g2});
        CHECK(g->xsiz == 2.0);
        CHECK(g->nz == 1);
        REQUIRE(q->active().grid);
        CHECK(q->active().grid->id == g2);
        CHECK(q->runs().empty());   // grid definitions are edits, not runs
    }

    c = gwb({"declus", "--project", P, "--variable", "Primary"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"nscore", "--project", P, "--variable", "Primary", "--weights", "declus"});
    REQUIRE(c.code == 0);
    c = gwb({"krige", "--project", P, "--variable", "Primary", "--name", "surfer"});
    REQUIRE(c.code == 0);
    CHECK(c.out.find("std-dev convention: Surfer") != std::string::npos);
    c = gwb({"krige", "--project", P, "--variable", "Primary", "--stddev", "--stddev-convention", "noise-free",
             "--name", "noise-free"});
    REQUIRE(c.code == 0);
    CHECK(c.out.find("noise-free") != std::string::npos);
    CHECK(gwb({"krige", "--project", P, "--stddev-convention", "bogus"}).code == 2);
    c = gwb({"krige", "--project", P, "--variable", "Primary", "--xvalid"});
    REQUIRE(c.code == 0);

    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    const auto dsid = q->list(ObjectKind::Dataset).front();
    const Dataset* ds = q->get(Ref<Dataset>{dsid});
    REQUIRE(ds->weight_set("declus"));
    REQUIRE(ds->column("Primary_ns"));
    REQUIRE(ds->transforms.size() == 1);
    CHECK(q->get(Ref<TransformTable>{ds->transforms.front().id})->weight_set == std::optional<std::string>("declus"));
    CHECK(q->list(ObjectKind::DeclusterResult).size() == 1);
    CHECK(q->list(ObjectKind::CrossValidation).size() == 1);
    REQUIRE(q->list(ObjectKind::Grid).size() == 2);
    const Grid* noise_free = nullptr;
    for (auto id : q->list(ObjectKind::Grid))
        if (q->name_of(id) == "noise-free") noise_free = q->get(Ref<Grid>{id});
    REQUIRE(noise_free);
    CHECK(noise_free->band("stddev") != nullptr);
    CHECK(noise_free->def.xsiz == 2.0);   // the active grid (g2)
    // Runs: declus, nscore, krige x2, xvalid; every one succeeded with a convention note for kriging.
    int krige_runs = 0;
    for (auto r : q->runs()) {
        const RunRecord* rec = q->get(Ref<RunRecord>{r});
        CHECK(rec->state == RunRecord::State::Succeeded);
        if (rec->operation == "native.krige3d") {
            ++krige_runs;
            REQUIRE_FALSE(rec->notes.empty());
            CHECK(rec->notes.front().rfind("std-dev convention", 0) == 0);
        }
    }
    CHECK(krige_runs == 3);

    // gwb export: GeoEAS (every band) and Surfer .grd (one band).
    const fs::path out = gwtest::work_dir("w4_cli_export");
    c = gwb({"export", "--project", P, "--grid", "noise-free", "--out", qpath(out / "k.dat")});
    INFO(c.out);
    CHECK(c.code == 0);
    CHECK(fs::file_size(out / "k.dat") > 0);
    c = gwb({"export", "--project", P, "--grid", "noise-free", "--band", "stddev", "--out", qpath(out / "k.grd")});
    CHECK(c.code == 0);
    CHECK(gwb({"export", "--project", P, "--grid", "nope", "--out", qpath(out / "x.dat")}).code == 3);
#endif
}

TEST_CASE("gwb_block_rule", "[links][gwb][w4][block]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("w4_block_rule");
    const QString P = qpath(dir);
    const QStringList base = {"krige", "--project", P, "--variable", "Primary", "--service", "gs.kriging2d",
                              "--disc", "3,3,1"};
    auto c = gwb(base + QStringList{"--name", "gl"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("block rule: Gauss-Legendre") != std::string::npos);
    c = gwb(base + QStringList{"--block-rule", "surfer", "--name", "surfer"});
    REQUIRE(c.code == 0);
    CHECK(c.out.find("block rule: Surfer-compatible") != std::string::npos);
    CHECK(gwb(base + QStringList{"--block-rule", "simpson"}).code == 2);
    c = gwb({"krige", "--help"});
    CHECK(c.out.find("--block-rule") != std::string::npos);

    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    std::map<std::string, std::string> rule_of;   // grid name -> recorded rule
    for (auto r : q->runs()) {
        const RunRecord* rec = q->get(Ref<RunRecord>{r});
        REQUIRE(rec->state == RunRecord::State::Succeeded);
        REQUIRE(rec->operation == "gs.kriging2d");
        REQUIRE(rec->outputs.size() == 1);
        rule_of[q->name_of(rec->outputs.front())] = rec->parameters.value("block_rule", "");
    }
    CHECK(rule_of["gl"] == "gauss-legendre");
    CHECK(rule_of["surfer"] == "surfer");
    const Grid* gl = nullptr;
    const Grid* su = nullptr;
    for (auto id : q->list(ObjectKind::Grid)) {
        if (q->name_of(id) == "gl") gl = q->get(Ref<Grid>{id});
        if (q->name_of(id) == "surfer") su = q->get(Ref<Grid>{id});
    }
    REQUIRE((gl && su));
    CHECK(gl->bands.front() != su->bands.front());
#endif
}

TEST_CASE("ed4_override_cli", "[links][gwb][live][e-d-4]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    if (!gwtest::gslib_available("sgsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = make_project("w4_ed4_cli");
    auto c = gwb({"gslib", "run", "sgsim", "--project", qpath(dir), "--gslib-bin", qpath(gwtest::gslib_bin()), "--set",
                  "nx=20", "--nsim", "2", "--quiet"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("effective grid 20 x 50") != std::string::npos);
    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    REQUIRE(q->list(ObjectKind::GridStack).size() == 1);
    const GridStack* st = q->get(Ref<GridStack>{q->list(ObjectKind::GridStack).front()});
    CHECK(st->def().nx == 20);
    CHECK(st->def().ny == 50);
    CHECK(st->realizations() == 2);
#endif
}

// Fix round B: gwb builds the same request as the dialogs for every engine;
// the modelling settings live in the project (gwb project settings).
TEST_CASE("gwb_fix_b_settings_and_simulate", "[links][gwb][w4][fix_b]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("w4_fix_b");
    const QString P = qpath(dir);
    auto c = gwb({"project", "settings", "--project", P});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("require") != std::string::npos);
    CHECK(gwb({"project", "settings", "--project", P, "--sill-policy", "sometimes"}).code == 2);
    c = gwb({"project", "settings", "--project", P, "--sill-policy", "rescale", "--seed", "777", "--angles", "azimuth",
             "--stddev-convention", "noise-free"});
    REQUIRE(c.code == 0);
    {
        auto q = Project::open(dir);
        REQUIRE(q.has_value());
        CHECK(q->settings().sill_policy == SillPolicy::Rescale);
        CHECK(q->settings().fixed_seed == std::optional<std::int64_t>(777));
        CHECK(q->settings().azimuth_angles);
        CHECK_FALSE(q->settings().variance_includes_error_nugget);
    }
    // gwb simulate: the project's seed and sill policy, the typed radius.
    c = gwb({"simulate", "--project", P, "--variable", "Primary", "--realizations", "2", "--radii", "20"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // gwb krige: partial radii (the rest from the model) and kept search angles.
    c = gwb({"krige", "--project", P, "--variable", "Primary", "--radii", "25", "--search-angles", "15,0,0", "--name",
             "k"});
    REQUIRE(c.code == 0);
    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    bool sim = false, krige = false;
    for (auto r : q->runs()) {
        const RunRecord* rec = q->get(Ref<RunRecord>{r});
        if (rec->operation == "native.sgsim") {
            sim = true;
            CHECK(rec->seeds == std::vector<std::int64_t>{777});
            CHECK(rec->parameters.at("sill_policy") == "rescale");
            CHECK(rec->parameters.at("search").at("radii")[0].get<double>() == Approx(20.0));
        }
        if (rec->operation == "native.krige3d") {
            krige = true;
            const auto& s = rec->parameters.at("search");
            CHECK(s.at("radii")[0].get<double>() == Approx(25.0));
            CHECK(s.at("radii")[1].get<double>() > 0.0);   // from the model
            CHECK(s.at("angles")[0].get<double>() == Approx(15.0));
            CHECK(rec->parameters.at("variance_includes_error_nugget") == false);   // project setting
        }
    }
    CHECK(sim);
    CHECK(krige);

    // gwb krige --service gslib.kt3d: the same request through the GSLIB estimator.
    if (gwtest::gslib_available("kt3d")) {
        qputenv("GW_GSLIB_BIN_DIR", QByteArray::fromStdString(gwtest::gslib_bin().string()));
        c = gwb({"krige", "--project", P, "--variable", "Primary", "--service", "gslib.kt3d", "--radii", "30,20",
                 "--ndmax", "10", "--name", "kt"});
        INFO(c.out);
        REQUIRE(c.code == 0);
        auto q2 = Project::open(dir);
        REQUIRE(q2.has_value());
        bool kt = false;
        for (auto r : q2->runs()) {
            const RunRecord* rec = q2->get(Ref<RunRecord>{r});
            if (rec->operation != "gslib.kt3d") continue;
            kt = true;
            CHECK(rec->backend == RunRecord::Backend::Gslib);
            CHECK(rec->parameters.at("gslib").at("radius").get<double>() == Approx(30.0));
            CHECK(rec->parameters.at("gslib").at("radius1").get<double>() == Approx(20.0));
            CHECK(rec->parameters.at("gslib").at("ndmax").get<int>() == 10);
            CHECK_FALSE(rec->par_text.empty());
        }
        CHECK(kt);
    }
#endif
}

TEST_CASE("ed4_override_pins", "[links][live][e-d-4]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    VariogramModel m = gwtest::aniso_model();
    for (auto& s : m.structures) s.aniso.dip = 0.0;
    const auto mid = gwtest::add(p, m, "model");
    const auto gid = gwtest::add(p, gwtest::cluster_grid(), "grid");
    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.model = Ref<VariogramModel>{mid};
    ctx.grid = Ref<GridDef>{gid};
    ctx.variables = {"Primary"};
    auto op = gwtest::op("kt3d");
    // A typed value in the Toolbox form pins the field (BoundFormWidget → pins).
    auto b = Binder{}.bind(op, ctx, p, json{{"nx", 20}, {"ny", 10}}, {"nx", "ny"});
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    INFO(r->message);
    REQUIRE(r->state == RunRecord::State::Succeeded);
    const Grid* g = nullptr;
    for (auto id : r->outputs)
        if (auto* x = p.get(Ref<Grid>{id})) g = x;
    REQUIRE(g);
    CHECK(g->def.nx == 20);
    CHECK(g->def.ny == 10);
    CHECK(g->def.xmn == gwtest::cluster_grid().xmn);
}

// Decision round (gui2): gwb project stale / rerun-stale, and the sill-policy
// options of gwb gslib run (E41 / WS8-4; the refusal names the option).
TEST_CASE("gwb_rerun_stale", "[links][gwb][rerun]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("w4_rerun");
    const QString P = qpath(dir);
    auto c = gwb({"krige", "--project", P, "--variable", "Primary", "--name", "k"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"project", "stale", "--project", P});
    CHECK(c.out.find("no stale objects") != std::string::npos);
    CHECK(gwb({"project", "bogus", "--project", P}).code == 2);

    // Edit the model: the kriged grid turns stale.
    ObjectId grid;
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        for (auto id : p->list(ObjectKind::Grid))
            if (p->name_of(id) == "k") grid = id;
        const auto m = p->list(ObjectKind::VariogramModel).front();
        VariogramModel vm = *p->get(Ref<VariogramModel>{m});
        vm.structures.front().length *= 2.0;
        REQUIRE(p->execute(replace_object(*p, m, ObjectValue{vm})).has_value());
        REQUIRE(p->is_stale(grid));
        REQUIRE(p->save().has_value());
    }
    c = gwb({"project", "stale", "--project", P});
    INFO(c.out);
    CHECK(c.out.find("can be re-run") != std::string::npos);
    c = gwb({"project", "rerun-stale", "--project", P});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("succeeded") != std::string::npos);
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        CHECK(p->contains(grid));
        CHECK_FALSE(p->is_stale(grid));
        CHECK(p->list(ObjectKind::Grid).size() == 1);
    }
    c = gwb({"project", "rerun-stale", "--project", P});
    CHECK(c.out.find("no stale results") != std::string::npos);
#endif
}

TEST_CASE("gwb_sill_policy", "[links][gwb][live][e41]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    if (!gwtest::gslib_available("sgsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = make_project("w4_sill");
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        const auto m = p->list(ObjectKind::VariogramModel).front();
        REQUIRE(p->execute(replace_object(*p, m, ObjectValue{gwtest::aniso_model()})).has_value());   // sill 2
        REQUIRE(p->save().has_value());
    }
    const QString P = qpath(dir), B = qpath(gwtest::gslib_bin());
    auto c = gwb({"gslib", "run", "sgsim", "--project", P, "--gslib-bin", B, "--set", "nsim=1", "--no-save"});
    INFO(c.out);
    CHECK(c.code == 3);
    CHECK(c.out.find("--sill-policy") != std::string::npos);   // the refusal names the option
    CHECK(gwb({"gslib", "run", "sgsim", "--project", P, "--sill-policy", "sometimes"}).code == 2);
    c = gwb({"gslib", "bind", "sgsim", "--project", P, "--sill-policy", "rescale"});
    INFO(c.out);
    CHECK(c.code == 0);
    CHECK(c.out.find("binding option: sill policy rescale") != std::string::npos);
#endif
}
