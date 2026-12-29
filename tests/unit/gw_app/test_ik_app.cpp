// D46: the indicator-kriging request through the service layer
// (gw/app/ik_ops.hpp): RunRecord, parameters round trip, dependencies and
// staleness (model set, dataset, grid), re-run, declustered global cdf, refusals.
#include "gw/app/ik_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace gw;
using engines::IndicatorKrigeParams;
using Catch::Approx;

namespace {

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"V", {}};
    for (int i = 0; i < n; ++i) {
        const double xx = hash01(std::uint64_t(i)) * 50.0, yy = hash01(std::uint64_t(i + 1000)) * 50.0;
        x.values.push_back(xx);
        y.values.push_back(yy);
        v.values.push_back(std::exp(std::sin(xx / 9.0) + std::cos(yy / 7.0)) + 0.1 * hash01(std::uint64_t(i + 7)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    WeightSet w{"declus", std::vector<double>(std::size_t(n), 1.0), std::nullopt};
    w.w[0] = 5.0;
    ds.weights.push_back(w);
    return ds;
}

VariogramModel sph(double c0, double cc, double a) {
    VariogramModel m;
    m.nugget_micro = c0;
    m.structures.push_back({StructureType::Spherical, cc, a, 1.5, {}});
    return m;
}

template <class T>
ObjectId add(Project& p, T v, const std::string& name) {
    const ObjectId id = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, id, ObjectValue{std::move(v)}, name, {})));
    return id;
}

app::Executor exec_on(Project& p) {
    return [&p](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
}

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds, set, grid;
    Fixture() {
        app::register_all_services(reg);
        ds = add(p, points(80), "pts");
        IndicatorModelSet s;
        s.cutoffs = {1.0, 2.0, 3.0};
        s.models = {sph(0.1, 0.15, 20.0), sph(0.1, 0.15, 25.0), sph(0.05, 0.1, 20.0)};
        set = add(p, s, "V indicators");
        GridDef gd;
        gd.nx = 10;
        gd.ny = 10;
        gd.xmn = 2.5;
        gd.ymn = 2.5;
        gd.xsiz = 5;
        gd.ysiz = 5;
        grid = add(p, gd, "grid");
    }
    app::IndicatorKrigeJob job() const {
        app::IndicatorKrigeJob j;
        j.dataset = ds;
        j.models = set;
        j.grid = grid;
        j.params.variable = "V";
        j.params.search.radii = {30.0, 30.0, 30.0};
        j.params.search.max_data = 12;
        return j;
    }
};

}  // namespace

TEST_CASE("indicator kriging request: run record, staleness and re-run", "[gw_app][ik]") {
    Fixture f;
    REQUIRE(f.reg.info(engines::ids::kIk3D));
    REQUIRE(f.reg.info(engines::ids::kGslibIk3d));
    app::IndicatorKrigeJob job = f.job();
    job.params.type = IndicatorKrigeParams::Type::Simple;
    job.params.weight_set = "declus";
    JobContext ctx;
    auto run = app::commit_native(f.p, job.service, app::prepare_ik(f.p, f.reg, job, ctx), exec_on(f.p));
    REQUIRE(run.ok);
    REQUIRE(run.outputs.size() == 1);
    const ObjectId out = run.outputs[0];
    const Grid* g = f.p.get(Ref<Grid>{out});
    REQUIRE(g);
    CHECK(g->band_names == std::vector<std::string>{"prob_le_1", "prob_le_2", "prob_le_3"});
    CHECK(g->band_note("prob_le_2").find("P(Z <= 2)") == 0);
    CHECK(g->band_note("prob_le_2").find("native.ik3d") != std::string::npos);
    for (std::size_t i = 0; i < g->bands[0].size(); ++i) {
        REQUIRE(std::isfinite(g->bands[0][i]));
        CHECK(g->bands[0][i] >= 0.0);
        CHECK(g->bands[2][i] <= 1.0);
        CHECK(g->bands[1][i] >= g->bands[0][i]);
        CHECK(g->bands[2][i] >= g->bands[1][i]);
    }
    CHECK(f.p.name_of(out) == "V IK probabilities (native.ik3d)");
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*run.run});
    REQUIRE(rec);
    CHECK(rec->operation == "native.ik3d");
    CHECK(rec->state == RunRecord::State::Succeeded);
    CHECK(rec->parameters["method"] == "indicator_kriging");
    CHECK(rec->parameters["type"] == "simple");
    CHECK(rec->parameters["weight_set"] == "declus");
    CHECK(rec->parameters["cutoffs"].size() == 3);
    CHECK(rec->bindings["indicator_models"]["source"] == f.set.to_string());
    bool cdf_note = false;
    for (const auto& n : rec->notes) cdf_note = cdf_note || n.find("declustering weights 'declus'") != std::string::npos;
    CHECK(cdf_note);
    auto back = app::ik_params_from_json(rec->parameters);
    REQUIRE(back);
    CHECK(back->type == IndicatorKrigeParams::Type::Simple);
    CHECK(back->search.max_data == 12);
    CHECK(back->weight_set == std::optional<std::string>("declus"));
    CHECK(back->order_relations);

    // The indicator model set is an input: editing it makes the result stale ...
    CHECK_FALSE(f.p.is_stale(out));
    IndicatorModelSet edited = *f.p.get(Ref<IndicatorModelSet>{f.set});
    edited.models[1].structures[0].sill = 0.2;
    REQUIRE(f.p.execute(replace_object(f.p, f.set, ObjectValue{edited}, {})));
    CHECK(f.p.is_stale(out));
    // ... and the stale result re-runs from its record (same object, fresh again).
    const auto plan = app::plan_rerun(f.p, f.reg, *run.run);
    INFO(plan.reason);
    REQUIRE(plan.supported);
    auto again = app::rerun(f.p, f.reg, *run.run, exec_on(f.p), ctx);
    REQUIRE(again.ok);
    CHECK(again.outputs == run.outputs);
    CHECK_FALSE(f.p.is_stale(out));
    // The grid definition and the dataset are inputs too.
    GridDef gd = *f.p.get(Ref<GridDef>{f.grid});
    gd.xsiz = 4.0;
    REQUIRE(f.p.execute(replace_object(f.p, f.grid, ObjectValue{gd}, {})));
    CHECK(f.p.is_stale(out));
}

TEST_CASE("indicator kriging request: median IK, ordinary, explicit global cdf", "[gw_app][ik]") {
    Fixture f;
    IndicatorModelSet m;
    m.cutoffs = {1.0, 2.0, 3.0};
    m.median_ik = true;
    m.models = {sph(0.1, 0.9, 25.0)};
    const ObjectId mid = add(f.p, m, "median");
    app::IndicatorKrigeJob job = f.job();
    job.models = mid;
    job.params.global_cdf = {0.2, 0.5, 0.8};
    job.output_name = "median probs";
    JobContext ctx;
    auto r = app::prepare_ik(f.p, f.reg, job, ctx);
    REQUIRE(r);
    CHECK(r->summary.find("ordinary median indicator kriging, 3 cutoffs") != std::string::npos);
    CHECK(r->parameters["median_ik"] == true);
    CHECK(r->parameters["global_cdf"] == nlohmann::json::array({0.2, 0.5, 0.8}));
    auto run = app::commit_native(f.p, job.service, std::move(r), exec_on(f.p));
    REQUIRE(run.ok);
    CHECK(f.p.name_of(run.outputs[0]) == "median probs");
}

TEST_CASE("indicator kriging request: refusals are recorded as failed runs", "[gw_app][ik]") {
    Fixture f;
    JobContext ctx;
    app::IndicatorKrigeJob job = f.job();
    job.params.variable = "nope";
    CHECK_FALSE(app::snapshot_ik(f.p, f.reg, job));
    job = f.job();
    job.params.weight_set = "missing";
    CHECK_FALSE(app::snapshot_ik(f.p, f.reg, job));
    job = f.job();
    job.service = "native.nothing";
    CHECK_FALSE(app::snapshot_ik(f.p, f.reg, job));
    // A model set with descending cutoffs is refused.
    IndicatorModelSet bad = *f.p.get(Ref<IndicatorModelSet>{f.set});
    std::swap(bad.cutoffs[0], bad.cutoffs[2]);
    job = f.job();
    job.models = add(f.p, bad, "bad");
    auto refused = app::prepare_ik(f.p, f.reg, job, ctx);
    REQUIRE_FALSE(refused);
    CHECK(detail_code(refused.error()) == engines::kBadIndicatorModels);
    auto run = app::commit_native(f.p, job.service, std::move(refused), exec_on(f.p), app::ik_parameters_json(job));
    CHECK_FALSE(run.ok);
    REQUIRE(run.run);
    CHECK(f.p.get(Ref<RunRecord>{*run.run})->state == RunRecord::State::Failed);
    CHECK(app::is_ik_service("gslib.ik3d"));
    CHECK_FALSE(app::is_ik_service("native.krige3d"));
}
