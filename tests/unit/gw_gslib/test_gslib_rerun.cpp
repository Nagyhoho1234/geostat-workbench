// Re-run of a recorded GSLIB run (gw/gslib/rerun.hpp) against fake_gslib:
// context from the recorded bindings, the recorded seed, outputs updated in
// place (grid outputs and dataset columns), removed inputs refused.
#include "gslib_test_support.hpp"

#include "gw/gslib/rerun.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>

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
    GslibEnvironment env;
    Fixture() {
        ensure_qt_application();
        GridDef g;
        g.nx = 3;
        g.ny = 2;
        g.xmn = 10.5;
        g.ymn = 20.5;
        grid = gwtest::add(p, g, "grid 3x2");
        env.bin_dir = fs::path(GW_FAKE_BIN_DIR);
        env.stage_root = gwtest::work_dir("rerun_stage_" + std::to_string(QCoreApplication::applicationPid()) + "_" +
                                        std::to_string(reinterpret_cast<std::uintptr_t>(this) & 0xffff));
        // The pid keeps concurrent ctest processes (one per test case) out of each other's stage.
    }
    RunResult run(const Operation& op, const BindingContext& ctx, json user) {
        auto b = Binder{}.bind(op, ctx, p, user, {});
        REQUIRE(b.has_value());
        RunOrchestrator orch(env);
        JobContext job;
        auto r = orch.run(p, op, *b, job);
        REQUIRE(r.has_value());
        REQUIRE(r->state == RunRecord::State::Succeeded);
        return std::move(*r);
    }
    RunResult rerun(ObjectId run, const Operation& op) {
        RunOrchestrator orch(env);
        auto prep = prepare_rerun(p, run, op, orch);
        REQUIRE(prep.has_value());
        JobContext job;
        auto outcome = orch.execute(*prep, job);
        auto r = orch.complete(p, std::move(*prep), std::move(outcome));
        REQUIRE(r.has_value());
        return std::move(*r);
    }
};

}  // namespace

TEST_CASE("gslib rerun: a stale grid is updated in place on the current inputs", "[gslib][rerun]") {
    Fixture f;
    auto op = fake("fake_argv");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{f.grid};
    auto first = f.run(op, ctx, {{"mode", 0}});
    REQUIRE(first.outputs.size() == 1);
    const ObjectId out = first.outputs[0];
    const std::string name = f.p.name_of(out);
    const auto seed = f.p.get(Ref<RunRecord>{first.run})->seeds.at(0);

    // The grid definition changes: the output turns stale.
    GridDef g = *f.p.get(Ref<GridDef>{f.grid});
    g.nx = 4;
    REQUIRE(f.p.execute(replace_object(f.p, f.grid, ObjectValue{g})).has_value());
    REQUIRE(f.p.is_stale(out));

    const RunRecord* rec = f.p.get(Ref<RunRecord>{first.run});
    auto rb = rerun_binding(f.p, *rec, op);
    CHECK(rb.missing.empty());
    REQUIRE(rb.context.grid);
    CHECK(rb.context.grid->id == f.grid);
    CHECK(rb.context.seed == seed);

    auto again = f.rerun(first.run, op);
    CHECK(again.state == RunRecord::State::Succeeded);
    REQUIRE(again.outputs.size() == 1);
    CHECK(again.outputs[0] == out);              // same object, same name
    CHECK(f.p.name_of(out) == name);
    CHECK_FALSE(f.p.is_stale(out));
    const Grid* grid = f.p.get(Ref<Grid>{out});
    REQUIRE(grid);
    CHECK(grid->def.nx == 4);
    CHECK(grid->bands[0].size() == 8);
    CHECK(f.p.list(ObjectKind::Grid).size() == 1);
    const RunRecord* rec2 = f.p.get(Ref<RunRecord>{again.run});
    REQUIRE(rec2);
    CHECK(rec2->seeds == std::vector<std::int64_t>{seed});   // the recorded seed is reused
    // One undo entry brings the earlier grid back.
    REQUIRE(f.p.undo().has_value());
    CHECK(f.p.get(Ref<Grid>{out})->def.nx == 3);
}

TEST_CASE("gslib rerun: dataset columns of the same name are overwritten", "[gslib][rerun]") {
    Fixture f;
    Dataset d;
    d.name = "pts";
    d.columns = {Column{"X", {1.0, 2.0, 3.0}}, Column{"Y", {10.0, 20.0, 30.0}}, Column{"v", {1.0, 2.0, 3.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    const ObjectId ds = gwtest::add(f.p, d, "pts");
    auto op = fake("fake_argv");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{f.grid};
    ctx.data = Ref<Dataset>{ds};
    ctx.variables = {"v"};
    auto first = f.run(op, ctx, {{"mode", 7}});
    const std::size_t ncols = f.p.get(Ref<Dataset>{ds})->columns.size();
    const RunRecord* rec = f.p.get(Ref<RunRecord>{first.run});
    auto rb = rerun_binding(f.p, *rec, op);
    REQUIRE(rb.context.data);
    CHECK(rb.context.data->id == ds);
    CHECK(rb.context.variables == std::vector<std::string>{"v"});

    auto again = f.rerun(first.run, op);
    CHECK(again.state == RunRecord::State::Succeeded);
    CHECK(f.p.get(Ref<Dataset>{ds})->columns.size() == ncols);   // no "fake value (2)"
}

TEST_CASE("gslib rerun: removed inputs and binding options", "[gslib][rerun]") {
    Fixture f;
    auto op = fake("fake_argv");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{f.grid};
    auto first = f.run(op, ctx, {{"mode", 0}});

    RunRecord rec = *f.p.get(Ref<RunRecord>{first.run});
    rec.notes.push_back("binding option: sill policy as-is");
    rec.notes.push_back("binding option: fold error nugget");
    auto rb = rerun_binding(f.p, rec, op);
    CHECK(rb.context.sill_policy == SillPolicy::AsIs);
    CHECK(rb.context.fold_error_nugget);

    REQUIRE(f.p.execute(remove_object(f.p, f.grid)).has_value());
    RunOrchestrator orch(f.env);
    auto prep = prepare_rerun(f.p, first.run, op, orch);
    REQUIRE_FALSE(prep.has_value());
    CHECK(detail_code(prep.error()) == kRerunInputRemoved);
}

// Review UI M10 / H1: a GSLIB run that adds dataset columns is one undo entry,
// and its results depend on the columns it read, not the ones it wrote.
TEST_CASE("gslib import: dataset update and results are one undo step", "[gslib][rerun][m10]") {
    Fixture f;
    Dataset d;
    d.name = "pts";
    d.columns = {Column{"X", {1.0, 2.0, 3.0}}, Column{"Y", {10.0, 20.0, 30.0}}, Column{"v", {1.0, 2.0, 3.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    const ObjectId ds = gwtest::add(f.p, d, "pts");
    auto op = fake("fake_argv");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{f.grid};
    ctx.data = Ref<Dataset>{ds};
    ctx.variables = {"v"};
    const auto objects_before = f.p.list_all().size();
    auto first = f.run(op, ctx, {{"mode", 7}});
    REQUIRE(first.state == RunRecord::State::Succeeded);
    REQUIRE(f.p.get(Ref<Dataset>{ds})->columns.size() > 3);
    for (ObjectId id : first.outputs) {
        INFO(f.p.name_of(id));
        CHECK_FALSE(f.p.is_stale(id));
        for (const auto& dep : f.p.dependencies_of(id))
            if (dep.id == ds) CHECK_FALSE(dep.part.empty());
    }
    REQUIRE(f.p.undo());
    CHECK(f.p.get(Ref<Dataset>{ds})->columns.size() == 3);
    std::size_t live = 0;
    for (ObjectId id : f.p.list_all()) live += f.p.get(Ref<RunRecord>{id}) ? 0u : 1u;
    CHECK(live == objects_before);   // the results went with the same undo step
}
