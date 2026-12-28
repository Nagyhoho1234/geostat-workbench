// Leftovers round (gw_app / gwb):
//   E-D-3  gwb vario / gwb fit: the Variogram Studio's computations through the
//          registered engines and fitters, recorded as RunRecords (and re-runnable)
//   M10    gwb krige --type kt --drift, --tmin / --tmax reach the RunRecord
//   M7     gwb krige uses the three kriging steps: a refused run is one finished
//          Failed record, never a Running one
#include "gslib_test_support.hpp"

#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vario_ops.hpp"

#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
namespace fs = std::filesystem;

namespace {

#ifdef GW_GWB_EXE
struct Cli {
    int code = -1;
    bool crashed = false;
    std::string out;
};

Cli gwb(const QStringList& args) {
    QProcess proc;
    proc.setProgram(QString::fromUtf8(GW_GWB_EXE));
    proc.setArguments(args);
    proc.start();
    Cli c;
    if (!proc.waitForFinished(180000)) return c;
    c.crashed = proc.exitStatus() == QProcess::CrashExit;
    c.code = proc.exitCode();
    c.out = proc.readAllStandardOutput().toStdString() + proc.readAllStandardError().toStdString();
    return c;
}
#endif

QString qpath(const fs::path& p) { return QString::fromStdWString(p.wstring()); }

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

[[maybe_unused]] std::optional<ObjectId> last_run_id(const Project& p, std::string_view op) {
    std::optional<ObjectId> found;
    for (auto r : p.runs())
        if (const RunRecord* rec = p.get(Ref<RunRecord>{r}); rec && rec->operation == op) found = r;
    return found;
}
[[maybe_unused]] const RunRecord* last_run_of(const Project& p, std::string_view op) {
    const auto id = last_run_id(p, op);
    return id ? p.get(Ref<RunRecord>{*id}) : nullptr;
}

}  // namespace

TEST_CASE("leftovers: gwb vario and gwb fit write Studio-like runs", "[links][gwb][leftovers]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("leftovers_vario_fit");
    const QString P = qpath(dir);

    auto c = gwb({"vario", "--project", P, "--lag", "5", "--nlags", "8", "--directions", "0,22.5;90,22.5"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("succeeded") != std::string::npos);
    c = gwb({"vario", "--project", P, "--service", "gs.polar_grid", "--nlags", "6", "--name", "polar"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"vario", "--project", P, "--map", "--lag", "5", "--nlags", "5"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // Usage and binding errors.
    CHECK(gwb({"vario", "--project", P, "--estimator", "nope", "--no-save"}).code == 2);
    CHECK(gwb({"vario", "--project", P, "--directions", "0", "--no-save"}).code == 2);
    CHECK(gwb({"vario", "--project", P, "--service", "gs.powell", "--no-save"}).code == 2);
    CHECK(gwb({"vario", "--project", P, "--lag", "-1", "--no-save"}).code == 2);
    CHECK(gwb({"vario", "--project", P, "--variable", "nope", "--no-save"}).code == 1);   // failed run

    c = gwb({"fit", "--project", P, "--experimental", "polar", "--weighting", "cressie", "--activate"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // A fitter refusal (vw.lm always fits the nugget) is a failed run, as in the Studio.
    c = gwb({"fit", "--project", P, "--fitter", "vw.lm", "--fix-nugget", "--no-save"});
    CHECK(c.code == 1);
    CHECK(c.out.find("not_implemented") != std::string::npos);
    c = gwb({"fit", "--project", P, "--fitter", "vw.lm", "--start", "model", "--max-lag", "40", "--name", "lm fit"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(gwb({"fit", "--project", P, "--fitter", "vw.directional", "--no-save"}).code == 2);
    CHECK(gwb({"fit", "--project", P, "--experimental", "nope", "--no-save"}).code == 3);
    CHECK(gwb({"fit", "--project", P, "--curves", "7", "--no-save"}).code == 2);

    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    const RunRecord* vario = last_run_of(*q, "vw.directional");
    REQUIRE(vario);
    CHECK(vario->state == RunRecord::State::Succeeded);
    CHECK(vario->backend == RunRecord::Backend::Native);
    CHECK(vario->parameters.at("lag_spacing").get<double>() == Approx(5.0));
    CHECK(vario->parameters.at("directions").size() == 2);
    CHECK(app::is_studio_vario_record(*vario));
    REQUIRE(vario->outputs.size() == 1);
    REQUIRE(q->get(Ref<ExperimentalVariogram>{vario->outputs.front()}));
    CHECK(q->get(Ref<ExperimentalVariogram>{vario->outputs.front()})->curves.size() == 2);
    const RunRecord* polar = last_run_of(*q, "gs.polar_grid");
    REQUIRE(polar);
    CHECK(polar->parameters.at("lag_spacing").get<double>() > 0.0);   // from the data extent
    CHECK(last_run_of(*q, "gs.polar_grid.map"));
    const RunRecord* powell = last_run_of(*q, "gs.powell");
    REQUIRE(powell);
    CHECK(powell->state == RunRecord::State::Succeeded);
    CHECK(powell->parameters.at("weighting") == "cressie");
    CHECK(powell->parameters.at("start") == "default");
    CHECK(powell->bindings.at("experimental").at("source") == polar->outputs.front().to_string());
    REQUIRE(q->active().model);
    CHECK(q->active().model->id == powell->outputs.front());   // --activate
    const RunRecord* lm = last_run_of(*q, "vw.lm");
    REQUIRE(lm);
    CHECK(lm->state == RunRecord::State::Succeeded);
    CHECK(lm->bindings.contains("start_model"));
    CHECK(lm->parameters.at("max_lag").get<double>() == Approx(40.0));
    // The records re-run like the Studio's (gwb project rerun-stale uses the same plan).
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    const auto pv = app::plan_rerun(*q, reg, *last_run_id(*q, "vw.directional"));
    CHECK(pv.kind == app::RerunKind::NativeOperation);
    CHECK(pv.supported);
    const auto pf = app::plan_rerun(*q, reg, *last_run_id(*q, "gs.powell"));
    CHECK(pf.kind == app::RerunKind::NativeOperation);
    CHECK(pf.supported);
#endif
}

// Services M10: gwb krige --type ked|lvm with a drift grid / node dataset; the source is
// recorded, a changed drift grid makes the result stale and rerun-stale re-reads it.
TEST_CASE("leftovers: gwb krige external drift and local mean", "[links][gwb][leftovers][m10]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("leftovers_krige_ked");
    ObjectId drift;
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        Grid g;
        g.def = gwtest::cluster_grid();
        g.band_names = {"elev"};
        g.bands = {std::vector<double>(static_cast<std::size_t>(g.def.cell_count()))};
        for (std::size_t k = 0; k < g.bands[0].size(); ++k) g.bands[0][k] =
            0.5 + std::sin(0.13 * static_cast<double>(k % 50)) + 0.001 * std::pow(static_cast<double>(k / 50), 2.0);
        drift = gwtest::add(*p, g, "drift");
        REQUIRE(p->save().has_value());
    }
    const QString P = qpath(dir);
    auto c = gwb({"krige", "--project", P, "--type", "ked", "--drift-grid", "drift", "--drift-band", "elev",
                  "--drift-column", "Secondary", "--drift", "x,y", "--radii", "25", "--ndmax", "16", "--name", "ked"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"krige", "--project", P, "--type", "lvm", "--drift-grid", "drift", "--name", "lvm"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // Options and refusals.
    CHECK(gwb({"krige", "--project", P, "--drift-grid", "drift", "--no-save"}).code == 2);   // not ked/lvm
    CHECK(gwb({"krige", "--project", P, "--type", "lvm", "--drift-grid", "nope", "--no-save"}).code != 0);
    CHECK(gwb({"krige", "--project", P, "--type", "lvm", "--drift", "x", "--drift-grid", "drift", "--no-save"}).code == 2);
    CHECK(gwb({"krige", "--project", P, "--type", "ked", "--drift-grid", "drift", "--drift-dataset", "cluster",
               "--no-save"}).code == 2);
    CHECK(gwb({"krige", "--project", P, "--type", "ked", "--drift-grid", "drift", "--drift-band", "nope",
               "--no-save"}).code == 1);   // recorded as a failed run
    {
        auto q = Project::open(dir);
        REQUIRE(q.has_value());
        const RunRecord* ked = nullptr;
        const RunRecord* lvm = nullptr;
        for (auto r : q->runs()) {
            const RunRecord* rec = q->get(Ref<RunRecord>{r});
            if (rec->state != RunRecord::State::Succeeded) continue;
            if (rec->parameters.value("type", "") == "external drift") ked = rec;
            if (rec->parameters.value("type", "") == "non-stationary simple") lvm = rec;
        }
        REQUIRE(ked);
        REQUIRE(lvm);
        CHECK(ked->bindings.at("drift").at("source") == drift.to_string());
        CHECK(ked->parameters.at("drift_band") == "elev");
        CHECK(ked->parameters.at("external_drift_variable") == "Secondary");
        CHECK(ked->parameters.at("drift_terms")[0] == true);
        CHECK(lvm->parameters.at("external_drift_variable").is_null());   // sampled from the grid
        // Change the drift grid: both results are stale.
        Grid g = *q->get(Ref<Grid>{drift});
        for (double& v : g.bands[0]) v *= 2.0;
        REQUIRE(q->execute(replace_object(*q, drift, ObjectValue{g})).has_value());
        for (ObjectId o : ked->outputs) CHECK(q->is_stale(o));
        REQUIRE(q->save().has_value());
    }
    c = gwb({"project", "rerun-stale", "--project", P});
    INFO(c.out);
    CHECK(c.code == 0);
    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    for (ObjectId o : q->list(ObjectKind::Grid)) CHECK_FALSE(q->is_stale(o));
#endif
}

TEST_CASE("leftovers: gwb krige drift types and trimming limits", "[links][gwb][leftovers]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("leftovers_krige_drift");
    const QString P = qpath(dir);
    auto c = gwb({"krige", "--project", P, "--type", "kt", "--drift", "x,y", "--tmin", "-100", "--tmax", "1e6",
                  "--name", "kt"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(gwb({"krige", "--project", P, "--type", "kt", "--drift", "w", "--no-save"}).code == 2);
    CHECK(gwb({"krige", "--project", P, "--type", "kt", "--no-save"}).code == 2);       // no terms
    CHECK(gwb({"krige", "--project", P, "--drift", "x", "--no-save"}).code == 2);       // drift without kt
    // External drift / local mean need the values at the nodes (--drift-grid / --drift-dataset).
    CHECK(gwb({"krige", "--project", P, "--type", "ked", "--no-save"}).code == 2);
    // M7: a refused compute is one finished Failed record, never a Running one.
    c = gwb({"krige", "--project", P, "--service", "gs.kriging2d", "--type", "kt", "--drift", "x", "--name", "bad"});
    CHECK(c.code == 1);
    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    bool kt = false, failed = false;
    for (auto r : q->runs()) {
        const RunRecord* rec = q->get(Ref<RunRecord>{r});
        CHECK(rec->state != RunRecord::State::Running);
        if (rec->operation == "native.krige3d" && rec->state == RunRecord::State::Succeeded) {
            kt = true;
            CHECK(rec->parameters.at("type") == "universal");
            CHECK(rec->parameters.at("drift_terms")[0] == true);
            CHECK(rec->parameters.at("drift_terms")[1] == true);
            CHECK(rec->parameters.at("drift_terms")[3] == false);
            CHECK(rec->parameters.at("tmin").get<double>() == Approx(-100.0));
            CHECK(rec->parameters.at("tmax").get<double>() == Approx(1e6));
            // and the record re-runs with the same request
            auto job = app::krige_job_from_run(*rec);
            REQUIRE(job.has_value());
            CHECK(job->params.type == engines::KrigeParams::Type::UniversalDrift);
            CHECK(job->params.tmin == Approx(-100.0));
        }
        if (rec->operation == "gs.kriging2d") failed = rec->state == RunRecord::State::Failed;
    }
    CHECK(kt);
    CHECK(failed);
#endif
}
