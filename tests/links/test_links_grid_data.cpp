// Leftovers round (E-G-10 / E-D-3): gwb grid data / gwb grid methods — the
// Gridding Studio interpolators (gs.idw, gs.rbf, …) from the command line, the
// same prepare_interpolation as the Grid data… dialog; the RunRecord keeps the
// resolved options and the run is re-runnable.
#include "gslib_test_support.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/gslib/orchestrator.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

using namespace gw;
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

}  // namespace

TEST_CASE("gwb grid data: interpolators from the command line", "[links][gwb][grid_data]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    gslib::ensure_qt_application();
    const fs::path dir = gwtest::work_dir("grid_data_cli") / "p.gwproj";
    {
        Project p;
        const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
        GridDef g = gwtest::cluster_grid();
        g.nx = g.ny = 20;
        g.xsiz = g.ysiz = 2.5;
        const auto gid = gwtest::add(p, g, "grid");
        ActiveSelection a;
        a.dataset = Ref<Dataset>{ds};
        a.variables = {"Primary"};
        a.grid = Ref<GridDef>{gid};
        p.set_active(a);
        REQUIRE(p.save_as(dir).has_value());
    }
    const QString P = qpath(dir);

    auto c = gwb({"grid", "methods"});
    REQUIRE(c.code == 0);
    for (const char* id : {"gs.idw", "gs.shepard", "gs.min_curvature", "gs.rbf", "gs.natural_neighbour",
                           "gs.nearest_neighbour", "gs.moving_average", "gs.polynomial", "gs.local_polynomial",
                           "gs.triangulation"})
        CHECK(c.out.find(id) != std::string::npos);
    CHECK(c.out.find("power = 2") != std::string::npos);

    c = gwb({"grid", "data", "--project", P, "--set", "power=3", "--set", "max_data=10", "--name", "idw3"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"grid", "data", "--project", P, "--method", "gs.rbf", "--set", "kernel=thin_plate_spline"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // Refused before anything runs.
    CHECK(gwb({"grid", "data", "--project", P, "--method", "gs.rbf", "--set", "kernel=gaussian"}).code == 2);
    CHECK(gwb({"grid", "data", "--project", P, "--set", "nonsense=1"}).code == 2);
    CHECK(gwb({"grid", "data", "--project", P, "--set", "power=abc"}).code == 2);
    CHECK(gwb({"grid", "data", "--project", P, "--method", "gs.nope"}).code == 2);

    auto p = Project::open(dir);
    REQUIRE(p);
    std::optional<ObjectId> idw_run;
    for (auto r : p->runs())
        if (p->get(Ref<RunRecord>{r})->operation == "gs.idw") idw_run = r;
    REQUIRE(idw_run);
    const RunRecord* rec = p->get(Ref<RunRecord>{*idw_run});
    CHECK(rec->state == RunRecord::State::Succeeded);
    CHECK(rec->parameters["options"]["power"].get<double>() == 3.0);
    CHECK(rec->parameters["options"]["max_data"].get<int>() == 10);
    REQUIRE(rec->outputs.size() == 1);
    const Grid* grid = p->get(Ref<Grid>{rec->outputs.front()});
    REQUIRE(grid);
    CHECK(p->name_of(rec->outputs.front()) == "idw3");

    // The same values as the service called in-process with the recorded options.
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    auto job = app::interpolate_job_from_run(*rec);
    REQUIRE(job);
    auto svc = reg.create<engines::IInterpolator>("gs.idw");
    engines::InterpParams ip = job->params;
    ip.variable = "Primary";
    JobContext ctx;
    auto direct = svc->run(*p->get(Ref<Dataset>{job->dataset}), ip, *p->get(Ref<GridDef>{job->grid}), ctx);
    REQUIRE(direct);
    CHECK(direct->bands.front() == grid->bands.front());
    // Re-runnable.
    const auto plan = app::plan_rerun(*p, reg, *idw_run);
    CHECK(plan.supported);
    CHECK(plan.kind == app::RerunKind::NativeOperation);
#endif
}

// D48 (m11): gs.min_curvature's use_outside_data option was removed. A
// RunRecord of an older project may still carry it in its options; the job
// built from such a record runs, the key is ignored and not recorded again.
TEST_CASE("grid data: an old min_curvature record with use_outside_data still runs", "[links][grid_data][D48]") {
    Project p;
    const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    GridDef g = gwtest::cluster_grid();
    g.nx = g.ny = 12;
    g.xsiz = g.ysiz = 4.0;
    const auto gid = gwtest::add(p, g, "grid");
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    app::InterpolateJob job;
    job.dataset = ds;
    job.grid = gid;
    job.variable = "Primary";
    job.service = "gs.min_curvature";
    JobContext ctx;
    auto plain = app::prepare_interpolation(p, reg, job, ctx);
    REQUIRE(plain);
    job.params.options = nlohmann::json{{"use_outside_data", true}};
    auto old = app::prepare_interpolation(p, reg, job, ctx);
    INFO((old ? std::string() : old.error().message));
    REQUIRE(old);
    CHECK_FALSE(old->parameters.at("options").contains("use_outside_data"));
    CHECK(old->parameters.at("options") == plain->parameters.at("options"));
}
