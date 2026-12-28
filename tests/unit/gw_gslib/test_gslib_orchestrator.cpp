// RunOrchestrator edge cases against fake_gslib (tests/unit/gw_gslib/fake_gslib.cpp):
// argv/stdin, exit-0-on-error, malformed/missing outputs, non-zero exit with
// valid outputs, conditional outputs, 40-character paths, origin shift on
// points, cancellation, timeout, missing executable, refusals.
#include "gslib_test_support.hpp"

#include "gw/model/geoeas.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QThread>
#include <QTimer>

#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

Operation fake(const std::string& name) {
    auto o = find_operation(fs::path(GW_FAKE_SCHEMAS_DIR), name);
    REQUIRE(o.has_value());
    return std::move(*o);
}

struct Fixture {
    Project p;
    ObjectId grid;
    BindingContext ctx;
    GslibEnvironment env;
    Fixture() {
        ensure_qt_application();
        GridDef g;
        g.nx = 3;
        g.ny = 2;
        g.xmn = 10.5;
        g.ymn = 20.5;
        grid = gwtest::add(p, g, "grid 3x2");
        ctx.grid = Ref<GridDef>{grid};
        env.bin_dir = fs::path(GW_FAKE_BIN_DIR);
        env.stage_root = gwtest::work_dir("stage_" + std::to_string(QCoreApplication::applicationPid()) + "_" +
                                        std::to_string(reinterpret_cast<std::uintptr_t>(this) & 0xffff));
        // The pid keeps concurrent ctest processes (one per test case) out of each other's stage.
    }
    BoundParameters bind(const Operation& op, json user = json::object(), std::set<std::string> pins = {}) {
        auto b = Binder{}.bind(op, ctx, p, user, std::move(pins));
        REQUIRE(b.has_value());
        return std::move(*b);
    }
    RunResult run(const Operation& op, const BoundParameters& b, JobContext* job = nullptr) {
        RunOrchestrator orch(env);
        JobContext local;
        auto r = orch.run(p, op, b, job ? *job : local);
        REQUIRE(r.has_value());
        return std::move(*r);
    }
};

const RunRecord& record(const Project& p, ObjectId id) {
    const auto* r = p.get(Ref<RunRecord>{id});
    REQUIRE(r);
    return *r;
}

}  // namespace

TEST_CASE("orchestrator: argv and stdin programs succeed and import their grid", "[gslib][orchestrator]") {
    for (const char* name : {"fake_argv", "fake_stdin"}) {
        INFO(name);
        Fixture f;
        auto op = fake(name);
        auto b = f.bind(op, {{"mode", 0}});
        REQUIRE(b.seed_deferred);
        auto r = f.run(op, b);
        CHECK(r.state == RunRecord::State::Succeeded);
        CHECK(r.message.empty());
        REQUIRE(r.outputs.size() == 1);
        const auto* g = f.p.get(Ref<Grid>{r.outputs[0]});
        REQUIRE(g);
        CHECK(g->def.nx == 3);
        CHECK(g->def.xmn == 10.5);
        CHECK(std::isnan(g->bands[0][0]));   // UNEST -999 → NaN
        CHECK(g->bands[0][5] == 5.0);
        // Dependencies: the grid definition at the bound revision.
        const auto deps = f.p.dependencies_of(r.outputs[0]);
        REQUIRE(deps.size() == 1);
        CHECK(deps[0].id == f.grid);
        // Run record.
        const auto& rec = record(f.p, r.run);
        CHECK(rec.state == RunRecord::State::Succeeded);
        CHECK(rec.operation == std::string("gslib.") + name);
        CHECK(rec.backend == RunRecord::Backend::Gslib);
        CHECK(rec.par_text.find("START OF PARAMETERS") != std::string::npos);
        REQUIRE(rec.seeds.size() == 1);
        CHECK(rec.seeds[0] % 2 == 1);
        CHECK(rec.parameters["seed"] == rec.seeds[0]);
        CHECK(rec.bindings.contains("nx"));
        CHECK(rec.outputs == r.outputs);
        CHECK(rec.log_tail.find(std::string("via ") + (std::string(name) == "fake_stdin" ? "stdin" : "argv")) !=
              std::string::npos);
        // Work directory: par, output, console log.
        CHECK(fs::exists(r.workdir / (op.program() + ".par")));
        CHECK(fs::exists(r.workdir / "fake.out"));
        CHECK(fs::exists(r.workdir / "console.log"));
        // The temporary stage is removed.
        std::size_t left = 0;
        for (const auto& e : fs::directory_iterator(f.env.stage_root)) { (void)e; ++left; }
        CHECK(left == 0);
    }
}

TEST_CASE("orchestrator: success is decided by outputs, never by the exit code", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_argv");
    SECTION("GSLIB-style error with exit code 0 → Failed") {
        auto r = f.run(op, f.bind(op, {{"mode", 1}}));
        CHECK(r.exit_code == 0);
        CHECK(r.state == RunRecord::State::Failed);
        CHECK(r.message.find("was not written") != std::string::npos);
        CHECK(r.message.find("reported an error") != std::string::npos);
        CHECK(r.outputs.empty());
        CHECK(record(f.p, r.run).state == RunRecord::State::Failed);
        CHECK(f.p.list(ObjectKind::Grid).empty());
    }
    SECTION("malformed output → Failed") {
        auto r = f.run(op, f.bind(op, {{"mode", 2}}));
        CHECK(r.state == RunRecord::State::Failed);
        CHECK(f.p.list(ObjectKind::Grid).empty());
    }
    SECTION("missing output without a message → Failed") {
        auto r = f.run(op, f.bind(op, {{"mode", 6}}));
        CHECK(r.state == RunRecord::State::Failed);
    }
    SECTION("non-zero exit code with valid outputs → Succeeded") {
        auto r = f.run(op, f.bind(op, {{"mode", 3}}));
        CHECK(r.exit_code == 3);
        CHECK(r.state == RunRecord::State::Succeeded);
        CHECK(record(f.p, r.run).log_tail.find("[exit code 3]") != std::string::npos);
    }
    SECTION("a missing input file is a GSLIB error → Failed") {
        auto r = f.run(op, f.bind(op, {{"mode", 0}, {"infile", "does_not_exist.dat"}}));
        CHECK(r.state == RunRecord::State::Failed);
    }
}

TEST_CASE("orchestrator: conditional outputs", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_stdin");
    auto r5 = f.run(op, f.bind(op, {{"mode", 5}}));
    CHECK(r5.state == RunRecord::State::Succeeded);
    CHECK(r5.outputs.size() == 2);
    auto r0 = f.run(op, f.bind(op, {{"mode", 0}}));
    CHECK(r0.state == RunRecord::State::Succeeded);
    CHECK(r0.outputs.size() == 1);   // "extra" only when mode==5
}

TEST_CASE("orchestrator: paths longer than 40 characters never reach the .par", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_argv");
    const fs::path dir = gwtest::work_dir("long_path_input_directory_with_a_long_name");
    const fs::path input = dir / "an_input_file_with_a_rather_long_name_for_gslib.dat";
    { std::ofstream(input) << "x\n"; }
    REQUIRE(input.string().size() > 40);
    json user = {{"mode", 0},
                 {"infile", input.string()},
                 {"dbgfl", "C:/debug/output/with/a/path/that/is/longer/than/forty/characters.dbg"},
                 {"outfile", "a_pinned_output_file_name_that_is_too_long_for_gslib.out"}};
    auto b = f.bind(op, user, {"outfile", "dbgfl", "infile"});
    auto r = f.run(op, b);
    CHECK(r.state == RunRecord::State::Succeeded);   // the fake checked that the copied input exists
    const auto& rec = record(f.p, r.run);
    for (const char* field : {"infile", "dbgfl", "outfile"}) {
        INFO(field);
        const std::string v = rec.parameters[field].get<std::string>();
        CHECK(v.size() <= kMaxParPath);
        CHECK(v.find('/') == std::string::npos);
        CHECK(v.find('\\') == std::string::npos);
    }
    CHECK(fs::exists(r.workdir / rec.parameters["infile"].get<std::string>()));
}

TEST_CASE("orchestrator: points output with origin shift adds a column to the dataset", "[gslib][orchestrator]") {
    Fixture f;
    Dataset d;
    d.name = "pts";
    d.columns = {Column{"X", {650010.0, 650020.0, 650030.0}}, Column{"Y", {5200001.0, 5200002.0, 5200003.0}},
                 Column{"v", {1.0, std::nan(""), 3.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    const ObjectId ds = gwtest::add(f.p, d, "pts");
    f.ctx.data = Ref<Dataset>{ds};
    auto op = fake("fake_argv");
    auto b = f.bind(op, {{"mode", 7}});
    CHECK(b.origin_shift[0] == 650000.0);
    CHECK(b.origin_shift[1] == 5200000.0);
    const Revision before = f.p.revision_of(ds);
    auto r = f.run(op, b);
    REQUIRE(r.state == RunRecord::State::Succeeded);
    REQUIRE(r.outputs.size() == 1);
    CHECK(r.outputs[0] == ds);
    CHECK(f.p.revision_of(ds) > before);
    const auto* out = f.p.get(Ref<Dataset>{ds});
    REQUIRE(out);
    const auto* col = out->column("fake value");
    REQUIRE(col);
    // The program saw shifted coordinates: x' + y' = (x - 650000) + (y - 5200000).
    CHECK(col->values[0] == Approx(11.0));
    CHECK(col->values[2] == Approx(33.0));
    // The exported file has the shift applied and NaN written as 1e21 (trimmed by GSLIB).
    geoeas::ReadOptions raw;
    raw.tmax = 1e300;
    auto t = geoeas::read(r.workdir / "data.dat", raw);
    REQUIRE(t.has_value());
    CHECK(t->columns[0][0] == Approx(10.0));
    CHECK(t->columns[2][1] >= 1e21);
}

TEST_CASE("orchestrator: cancellation kills the process and records Cancelled", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_stdin");
    auto b = f.bind(op, {{"mode", 0}, {"sleep_ms", 30000}});
    JobContext job;
    std::thread canceller([&job] {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        job.request_cancel();
    });
    const auto t0 = std::chrono::steady_clock::now();
    auto r = f.run(op, b, &job);
    canceller.join();
    const auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(r.state == RunRecord::State::Cancelled);
    CHECK(secs < 10.0);
    CHECK(record(f.p, r.run).state == RunRecord::State::Cancelled);
    CHECK(f.p.list(ObjectKind::Grid).empty());
}

TEST_CASE("orchestrator: timeout fails the run", "[gslib][orchestrator]") {
    Fixture f;
    f.env.timeout = std::chrono::milliseconds(300);
    auto op = fake("fake_argv");
    auto r = f.run(op, f.bind(op, {{"mode", 0}, {"sleep_ms", 30000}}));
    CHECK(r.state == RunRecord::State::Failed);
    CHECK(r.message.find("timed out") != std::string::npos);
}

TEST_CASE("orchestrator: preconditions fail without a run record", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_argv");
    SECTION("missing executable") {
        f.env.bin_dir = gwtest::work_dir("empty_bin");
        RunOrchestrator orch(f.env);
        JobContext job;
        auto r = orch.run(f.p, op, f.bind(op), job);
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == kNoExecutable);
    }
    SECTION("refusal blocks the run, keeping the converter's code") {
        auto b = f.bind(op);
        b.refusals.push_back(Refusal{RoleGroup::Variogram, {"nst"},
                                     make_gw_error(ErrorCode::InvalidArgument, "gw.convert.error_nugget", "x")});
        RunOrchestrator orch(f.env);
        JobContext job;
        auto r = orch.run(f.p, op, b, job);
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == "gw.convert.error_nugget");
    }
    CHECK(f.p.runs().empty());
}

TEST_CASE("orchestrator: run records persist with the project", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_argv");
    const fs::path dir = gwtest::work_dir("persist") / "p.gwproj";
    REQUIRE(f.p.save_as(dir).has_value());
    auto r = f.run(op, f.bind(op, {{"mode", 0}}));
    REQUIRE(r.state == RunRecord::State::Succeeded);
    CHECK(r.workdir.parent_path() == dir / "runs");
    REQUIRE(f.p.save().has_value());
    auto q = Project::open(dir);
    REQUIRE(q.has_value());
    const auto* rec = q->get(Ref<RunRecord>{r.run});
    REQUIRE(rec);
    CHECK(rec->state == RunRecord::State::Succeeded);
    CHECK(rec->outputs == r.outputs);
    CHECK(q->get(Ref<Grid>{r.outputs[0]}) != nullptr);
}

TEST_CASE("orchestrator: prepare / execute on a worker thread / complete (contracts-v3)", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_argv");
    auto b = f.bind(op, {{"mode", 3}});
    RunOrchestrator orch(f.env);
    auto prep = orch.prepare(f.p, op, b);
    REQUIRE(prep.has_value());
    const ObjectId run = prep->run;
    CHECK(record(f.p, run).state == RunRecord::State::Running);
    CHECK(fs::exists(prep->stage / (op.program() + ".par")));
    // The process phase never touches the project: run it on a QThread.
    ProcessOutcome outcome;
    std::vector<std::string> lines;
    JobContext job;
    QThread* worker = QThread::create([&] {
        outcome = orch.execute(*prep, job, [&](std::string_view l) { lines.emplace_back(l); });
    });
    worker->start();
    while (!worker->wait(10)) QCoreApplication::processEvents();
    delete worker;
    CHECK(outcome.started);
    CHECK(outcome.exit_code == 3);
    CHECK_FALSE(lines.empty());
    const fs::path stage = prep->stage;
    auto r = orch.complete(f.p, std::move(*prep), std::move(outcome));
    REQUIRE(r.has_value());
    CHECK(r->state == RunRecord::State::Succeeded);
    const auto& rec = record(f.p, run);
    CHECK(rec.state == RunRecord::State::Succeeded);
    CHECK(rec.exit_code == 3);   // contracts-v3: finish_run records the exit code
    CHECK(rec.outputs == r->outputs);
    CHECK_FALSE(fs::exists(stage));
}

TEST_CASE("orchestrator: a prepared run that is dropped removes its stage", "[gslib][orchestrator]") {
    Fixture f;
    auto op = fake("fake_argv");
    RunOrchestrator orch(f.env);
    fs::path stage;
    {
        auto prep = orch.prepare(f.p, op, f.bind(op, {{"mode", 0}}));
        REQUIRE(prep.has_value());
        stage = prep->stage;
        CHECK(fs::exists(stage));
    }
    CHECK_FALSE(fs::exists(stage));
}
