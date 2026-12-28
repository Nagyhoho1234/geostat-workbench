// Leftovers round, item 3: the cokriging request through the service layer
// (gw/app/cokrige_ops.hpp): RunRecord, dependencies and staleness, collocated
// secondary grid, refusals.
#include "gw/app/cokrige_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/model/convention/convert.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace gw;
using engines::CokrigeParams;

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
    Column x{"X", {}}, y{"Y", {}}, p{"P", {}}, s{"S", {}};
    for (int i = 0; i < n; ++i) {
        const double xx = hash01(std::uint64_t(i)) * 50.0, yy = hash01(std::uint64_t(i + 1000)) * 50.0;
        x.values.push_back(xx);
        y.values.push_back(yy);
        const double v = std::sin(xx / 9.0) + std::cos(yy / 7.0);
        p.values.push_back(i % 3 == 0 ? std::nan("") : v + 0.1 * hash01(std::uint64_t(i + 7)));   // primary undersampled
        s.values.push_back(0.8 * v + 0.2 * hash01(std::uint64_t(i + 9)));
    }
    ds.columns = {x, y, p, s};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2, 3};
    return ds;
}

VariogramModel sph(double c0, double cc) {
    VariogramModel m;
    m.nugget_micro = c0;
    m.structures.push_back({StructureType::Spherical, cc, 20.0, 1.5, {}});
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

}  // namespace

TEST_CASE("cokrige request: run record, dependencies and staleness", "[gw_app][cokriging]") {
    Project p;
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    REQUIRE(reg.info(engines::ids::kCokrige3D));
    const ObjectId ds = add(p, points(90), "pts");
    CoregionalizationModel lmc;
    lmc.variables = {"P", "S"};
    lmc.models = {{sph(0.05, 1.0), sph(0.0, 0.7)}, {sph(0.05, 0.6)}};
    const ObjectId lid = add(p, lmc, "P/S LMC");
    GridDef gd;
    gd.nx = 10;
    gd.ny = 10;
    gd.xmn = 2.5;
    gd.ymn = 2.5;
    gd.xsiz = 5;
    gd.ysiz = 5;
    const ObjectId gid = add(p, gd, "grid");

    app::CokrigeJob job;
    job.dataset = ds;
    job.grid = gid;
    job.lmc = lid;
    job.params.primary = "P";
    job.params.secondaries = {"S"};
    job.params.type = CokrigeParams::Type::OrdinaryTraditional;
    job.params.search.max_data = 12;
    job.params.max_secondary = 12;
    JobContext ctx;
    auto run = app::commit_native(p, job.service, app::prepare_cokrige(p, reg, job, ctx), exec_on(p));
    REQUIRE(run.ok);
    REQUIRE(run.outputs.size() == 1);
    const Grid* g = p.get(Ref<Grid>{run.outputs[0]});
    REQUIRE(g);
    CHECK(g->band_names == std::vector<std::string>{"estimate", "variance"});
    std::size_t finite = 0;
    for (double v : g->bands[0]) finite += std::isfinite(v) ? 1u : 0u;
    CHECK(finite == 100);
    const RunRecord* rec = p.get(Ref<RunRecord>{*run.run});
    REQUIRE(rec);
    CHECK(rec->operation == "native.cokrige3d");
    CHECK(rec->parameters["type"] == "ordinary-traditional");
    CHECK(rec->parameters["secondaries"] == nlohmann::json::array({"S"}));
    CHECK(rec->bindings["coregionalization"]["source"] == lid.to_string());
    auto back = app::cokrige_params_from_json(rec->parameters);
    REQUIRE(back);
    CHECK(back->type == CokrigeParams::Type::OrdinaryTraditional);
    CHECK(back->max_secondary == 12);

    // The LMC is an input: editing it makes the result stale.
    CHECK_FALSE(p.is_stale(run.outputs[0]));
    CoregionalizationModel edited = lmc;
    edited.models[0][1].structures[0].sill = 0.6;
    REQUIRE(p.execute(replace_object(p, lid, ObjectValue{edited}, {})));
    CHECK(p.is_stale(run.outputs[0]));
    // ... and the stale result re-runs from its record (same output object, no longer stale).
    const auto plan = app::plan_rerun(p, reg, *run.run);
    INFO(plan.reason);
    REQUIRE(plan.supported);
    auto again = app::rerun(p, reg, *run.run, exec_on(p), ctx);
    REQUIRE(again.ok);
    CHECK(again.outputs == run.outputs);
    CHECK_FALSE(p.is_stale(run.outputs[0]));
    CHECK(p.name_of(run.outputs[0]) == "P cokriged (native.cokrige3d)");

    // A non-PSD LMC is refused before anything runs.
    CoregionalizationModel bad = lmc;
    bad.models[0][1].structures[0].sill = 0.9;   // 0.81 > 1.0 * 0.6
    const ObjectId bid = add(p, bad, "bad LMC");
    job.lmc = bid;
    auto refused = app::prepare_cokrige(p, reg, job, ctx);
    REQUIRE_FALSE(refused);
    CHECK(detail_code(refused.error()) == convention::kLmcNotPsd);
}

TEST_CASE("collocated cokriging request with a secondary grid", "[gw_app][cokriging]") {
    Project p;
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    const ObjectId ds = add(p, points(60), "pts");
    const ObjectId mid = add(p, sph(0.05, 1.0), "P model");
    GridDef gd;
    gd.nx = 8;
    gd.ny = 8;
    gd.xmn = 3;
    gd.ymn = 3;
    gd.xsiz = 6;
    gd.ysiz = 6;
    const ObjectId gid = add(p, gd, "grid");
    Grid sec;
    sec.def = gd;
    sec.band_names = {"elev"};
    sec.bands = {std::vector<double>(64, 0.0)};
    for (std::int64_t iy = 0; iy < 8; ++iy)
        for (std::int64_t ix = 0; ix < 8; ++ix)
            sec.bands[0][std::size_t(gd.index(ix, iy))] = std::sin((3.0 + 6.0 * double(ix)) / 9.0);
    sec.bands[0][5] = std::nan("");
    const ObjectId sid = add(p, sec, "secondary");

    app::CokrigeJob job;
    job.dataset = ds;
    job.grid = gid;
    job.primary_model = mid;
    job.secondary_grid = sid;
    job.params.primary = "P";
    job.params.mode = CokrigeParams::Mode::Collocated;
    job.params.model = CokrigeParams::Model::MarkovModel1;
    job.params.type = CokrigeParams::Type::Simple;
    job.params.correlation = 0.7;
    JobContext ctx;
    auto r = app::prepare_cokrige(p, reg, job, ctx);
    REQUIRE(r);
    auto run = app::commit_native(p, job.service, std::move(r), exec_on(p));
    REQUIRE(run.ok);
    const Grid* g = p.get(Ref<Grid>{run.outputs[0]});
    REQUIRE(g);
    CHECK(std::isnan(g->bands[0][5]));   // no secondary value at that node
    CHECK(std::isfinite(g->bands[0][6]));
    const RunRecord* rec = p.get(Ref<RunRecord>{*run.run});
    CHECK(rec->parameters["secondary_band"] == "elev");
    CHECK(rec->parameters["model"] == "mm1");
    // The secondary grid is an input.
    Grid sec2 = sec;
    sec2.bands[0][0] += 1.0;
    REQUIRE(p.execute(replace_object(p, sid, ObjectValue{sec2}, {})));
    CHECK(p.is_stale(run.outputs[0]));

    // A secondary grid on another grid definition is refused.
    GridDef other = gd;
    other.nx = 7;
    job.grid = add(p, other, "other grid");
    auto refused = app::prepare_cokrige(p, reg, job, ctx);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("not on the chosen grid") != std::string::npos);
}

TEST_CASE("LMC fit request: experimental variograms to a coregionalization model", "[gw_app][cokriging][lmc]") {
    Project p;
    // Exact curves of a known LMC (P, S): nugget [[0.1,0],[0,0.2]], spherical 20 [[1,0.7],[0.7,0.8]].
    auto curve = [](const char* h, const char* t, double c0, double c) {
        DirectionalCurve dc;
        dc.head = h;
        dc.tail = t;
        dc.est = std::string(h) == t ? Estimator::Semivariogram : Estimator::CrossSemivariogram;
        VariogramModel u;
        u.structures.push_back({StructureType::Spherical, 1.0, 20.0, 1.5, {}});
        for (int l = 1; l <= 15; ++l) {
            const double d = 2.0 * l;
            dc.lags.push_back(LagBin{d, d, 80, 80.0, c0 + c * u.gamma(0.0, d, 0.0)});
        }
        return dc;
    };
    ExperimentalVariogram direct, cross;
    direct.curves = {curve("P", "P", 0.1, 1.0), curve("S", "S", 0.2, 0.8)};
    cross.curves = {curve("P", "S", 0.0, 0.7)};
    const ObjectId d = add(p, direct, "direct");
    const ObjectId c = add(p, cross, "cross");
    app::LmcFitJob job;
    job.experimentals = {d, c};
    job.variables = {"P", "S"};
    Structure sphs;
    sphs.length = 20.0;
    job.basic = {sphs};
    auto run = app::commit_native(p, app::kLmcFitOperation, app::prepare_lmc_fit(p, job), exec_on(p));
    INFO(run.message);
    REQUIRE(run.ok);
    const auto* lmc = p.get(Ref<CoregionalizationModel>{run.outputs[0]});
    REQUIRE(lmc);
    CHECK(p.name_of(run.outputs[0]) == "LMC P/S");
    CHECK(lmc->validate().has_value());
    auto m = lmc->matrices();
    REQUIRE(m);
    CHECK(std::abs(m->sills[0][0][1] - 0.7) < 1e-3);
    CHECK(std::abs(m->nugget_micro[1][1] - 0.2) < 1e-3);
    // The fitted model depends on the experimental variograms.
    ExperimentalVariogram cross2 = cross;
    cross2.curves[0].lags[0].value += 0.05;
    REQUIRE(p.execute(replace_object(p, c, ObjectValue{cross2}, {})));
    CHECK(p.is_stale(run.outputs[0]));
    // A missing cross curve is refused.
    job.experimentals = {d};
    auto refused = app::prepare_lmc_fit(p, job);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("P x S") != std::string::npos);
}
