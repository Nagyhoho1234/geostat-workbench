// Leftovers round (Variogram Studio computation): gw::app::VarioJob (E-WS9-2,
// services M5), the same-service replace rule and dropped weight sets (services
// M4 / data D-06), engine notes and gs.polar_grid refusals (services L1), the
// engine recorded per object (services L4).
#include "gw/app/native_ops.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>

using namespace gw;

namespace {

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back((i * 37 % 41) * 1.0);
        y.values.push_back((i * 17 % 43) * 1.0);
        v.values.push_back(1.0 + std::sin(0.3 * i));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    ds.weights.push_back(WeightSet{"declus", std::vector<double>(static_cast<std::size_t>(n), 1.0), std::nullopt});
    return ds;
}

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds;
    app::Executor exec;
    Fixture() {
        app::register_all_services(reg);
        ds = ObjectId::generate();
        REQUIRE(p.execute(add_object(p, ds, ObjectValue{points(60)}, "pts")).has_value());
        exec = [this](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    }
};

engines::ExpVarParams params() {
    engines::ExpVarParams ep;
    ep.variables = {engines::VariablePair{"v", "v"}};
    ep.lag_spacing = 4.0;
    ep.lag_tol = 0.0;
    ep.nlags = 5;
    return ep;
}

bool has_note(const std::vector<std::string>& notes, const std::string& part) {
    return std::any_of(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("VarioJob: begin on the UI thread, compute without the project, finish as one command",
          "[gw_app][vario][leftovers]") {
    Fixture f;
    auto job = app::begin_experimental(f.p, f.reg, engines::ids::kDirectional, f.ds, params(), "ev");
    REQUIRE(job);
    const Revision before = f.p.revision_of(f.ds);
    JobContext ctx;
    REQUIRE((*job)->compute(ctx));
    // The data changes while the job runs: the result depends on the revision it read.
    Dataset edited = *f.p.get(Ref<Dataset>{f.ds});
    edited.columns[2].values[0] += 1.0;
    REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{edited})).has_value());
    REQUIRE(f.p.revision_of(f.ds) > before);
    auto run = app::commit_native(f.p, (*job)->service(), (*job)->finish(f.p), f.exec);
    REQUIRE(run.ok);
    REQUIRE(run.outputs.size() == 1);
    CHECK(f.p.is_stale(run.outputs[0]));
    CHECK(app::producing_service(f.p, run.outputs[0]) == std::string(engines::ids::kDirectional));
}

TEST_CASE("VarioJob: a cancelled compute discards the result; deleted inputs fail finish()",
          "[gw_app][vario][leftovers]") {
    Fixture f;
    auto job = app::begin_experimental(f.p, f.reg, engines::ids::kDirectional, f.ds, params(), "ev");
    REQUIRE(job);
    JobContext cancelled;
    cancelled.request_cancel();
    auto c = (*job)->compute(cancelled);
    REQUIRE_FALSE(c);
    CHECK(c.error().code == ErrorCode::Cancelled);
    CHECK_FALSE((*job)->finish(f.p));

    JobContext ctx;
    REQUIRE((*job)->compute(ctx));
    REQUIRE(f.p.execute(remove_object(f.p, f.ds)).has_value());
    auto fin = (*job)->finish(f.p);
    REQUIRE_FALSE(fin);
    CHECK(fin.error().message.find("deleted") != std::string::npos);
}

TEST_CASE("VarioJob: a refused weight set is dropped with a note (M4, D-06)", "[gw_app][vario][leftovers]") {
    Fixture f;
    engines::ExpVarParams ep = params();
    ep.weight_set = "declus";
    // Without the option the refusal is an error (CLI, re-run).
    {
        auto job = app::begin_variogram_map(f.p, f.reg, engines::ids::kPolarGridMap, f.ds, ep, "map");
        REQUIRE(job);
        JobContext ctx;
        auto c = (*job)->compute(ctx);
        REQUIRE_FALSE(c);
        CHECK(detail_code(c.error()) == kNotImplemented);
    }
    auto job = app::begin_variogram_map(f.p, f.reg, engines::ids::kPolarGridMap, f.ds, ep, "map");
    REQUIRE(job);
    (*job)->set_drop_refused_weights(true);
    JobContext ctx;
    REQUIRE((*job)->compute(ctx));
    CHECK((*job)->dropped_weights());
    auto prepared = (*job)->finish(f.p);
    REQUIRE(prepared);
    CHECK(has_note(prepared->notes, "does not use declustering weights"));
    CHECK(has_note(prepared->notes, "not additive"));   // the polar raster's pairs meaning
    CHECK(prepared->parameters["weight_set"].is_null());
    CHECK(prepared->parameters["requested_weight_set"] == "declus");
    auto run = app::commit_native(f.p, (*job)->service(), std::move(prepared), f.exec);
    REQUIRE(run.ok);
    const ObjectId map = run.outputs.front();
    // No weight-set dependency (the weights were not read) ...
    for (const auto& d : f.p.dependencies_of(map)) CHECK(d.part.find("weights:") == std::string::npos);
    // ... the run notes are recorded ...
    const RunRecord* rec = app::producing_record(f.p, map);
    REQUIRE(rec);
    CHECK(has_note(rec->notes, "does not use declustering weights"));
    // ... and the same weighted request may replace the map, another engine may not.
    CHECK(app::replaceable_by_studio(f.p, map, f.ds, ep, engines::ids::kPolarGridMap));
    CHECK_FALSE(app::replaceable_by_studio(f.p, map, f.ds, ep, engines::ids::kGslibVarmap));
    engines::ExpVarParams unweighted = ep;
    unweighted.weight_set.reset();
    CHECK_FALSE(app::replaceable_by_studio(f.p, map, f.ds, unweighted, engines::ids::kPolarGridMap));
}

TEST_CASE("Studio replace rule: same service only; objects without a run by their Engine (D-06, L4)",
          "[gw_app][vario][leftovers]") {
    Fixture f;
    JobContext ctx;
    auto run = app::commit_native(
        f.p, std::string(engines::ids::kPolarGrid),
        app::prepare_experimental(f.p, f.reg, engines::ids::kPolarGrid, f.ds, params(), ctx, "polar"), f.exec);
    REQUIRE(run.ok);
    const ObjectId ev = run.outputs.front();
    CHECK(app::replaceable_by_studio(f.p, ev, f.ds, params(), engines::ids::kPolarGrid));
    CHECK_FALSE(app::replaceable_by_studio(f.p, ev, f.ds, params(), engines::ids::kDirectional));
    // services L1: the engine's notes reach the RunRecord.
    CHECK(has_note(f.p.get(Ref<RunRecord>{*run.run})->notes, "fixed lag bins"));

    // An imported curve (no run) on the dataset: by its recorded engine.
    ExperimentalVariogram imported = *f.p.get(Ref<ExperimentalVariogram>{ev});
    imported.engine = ExperimentalVariogram::Engine::GslibGamv;
    const ObjectId imp = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, imp, ObjectValue{imported}, "import", {Dependency{f.ds, f.p.revision_of(f.ds)}}))
                .has_value());
    CHECK(app::producing_service(f.p, imp) == std::string(engines::ids::kGslibGamv));
    CHECK(app::replaceable_by_studio(f.p, imp, f.ds, params(), engines::ids::kGslibGamv));
    CHECK_FALSE(app::replaceable_by_studio(f.p, imp, f.ds, params(), engines::ids::kDirectional));
    CHECK(app::engine_service_id(ExperimentalVariogram::Engine::GslibGam).empty());
}

TEST_CASE("gs.polar_grid refuses bandwidths and standardize_sill, notes the lag tolerance (L1)",
          "[gw_app][vario][leftovers]") {
    Fixture f;
    auto engine = f.reg.create<engines::IExperimentalEngine>(engines::ids::kPolarGrid);
    REQUIRE(engine);
    const Dataset& ds = *f.p.get(Ref<Dataset>{f.ds});
    JobContext ctx;
    engines::ExpVarParams ep = params();
    ep.standardize_sill = true;
    auto r = engine->compute(ds, ep, ctx);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == kNotImplemented);

    ep = params();
    Direction3 d;
    d.az_tol = 22.5;
    d.bandh = 3.0;
    ep.directions = {d};
    r = engine->compute(ds, ep, ctx);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == kNotImplemented);

    ep = params();
    ep.lag_tol = 1.0;   // not half the lag
    r = engine->compute(ds, ep, ctx);
    REQUIRE(r);
    CHECK(has_note(engine->run_notes(), "lag tolerance"));
    ep.lag_tol = 2.0;   // half the lag: the engine's own bins
    REQUIRE(engine->compute(ds, ep, ctx));
    CHECK_FALSE(has_note(engine->run_notes(), "lag tolerance"));
}
