// Integration I1 headless chain (docs/plan.md §8.3): on cluster.dat,
// cell declustering -> weighted normal scores -> directional variograms ->
// variogram fit -> project save/load, every step through the service
// registry and every result stored in a gw::Project with dependencies.
#include "gw/engines/services.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/project.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>

using Catch::Approx;
using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

template <class T>
ObjectId add(Project& p, T value, std::string name, std::vector<Dependency> deps = {}) {
    const ObjectId id = ObjectId::generate();
    auto r = p.execute(add_object(p, id, ObjectValue{std::move(value)}, std::move(name), std::move(deps)));
    REQUIRE(r.has_value());
    return id;
}

Dependency dep(const Project& p, ObjectId id) { return Dependency{id, p.revision_of(id)}; }

}  // namespace

TEST_CASE("I1: declus -> nscore -> variogram -> fit -> save/load on cluster.dat", "[links][i1]") {
    ServiceRegistry reg;
    register_engine_services(reg);
    JobContext ctx;

    // ---- data -------------------------------------------------------------------------------
    geoeas::PointSpec spec;
    spec.x = 0;
    spec.y = 1;
    spec.variables = {2, 3};
    auto ds = geoeas::read_points(fs::path(GW_REPO_ROOT) / "third_party/gslib/data/cluster.dat", spec);
    REQUIRE(ds.has_value());
    REQUIRE(ds->row_count() == 140);
    REQUIRE(ds->column("Primary") != nullptr);

    // ---- cell declustering (default declusterer) --------------------------------------------
    auto declus = reg.create_default<IDeclusterer>();
    if (!declus) declus = reg.create<IDeclusterer>(ids::kCellDeclus);
    REQUIRE(declus);
    DeclusParams dp;
    dp.variable = "Primary";
    dp.ncell = 24;
    dp.cmin = 1.0;
    dp.cmax = 25.0;
    dp.noff = 5;
    dp.minimize_mean = true;
    auto dout = declus->run(*ds, dp, ctx);
    REQUIRE(dout.has_value());
    REQUIRE(dout->weights.w.size() == 140);
    // GSLIB declus on cluster.dat: naive mean 4.35, declustered mean ~2.5 (GSLIB book).
    CHECK(dout->summary.naive_mean == Approx(4.3501).epsilon(1e-3));
    CHECK(dout->summary.declustered_mean < 0.7 * dout->summary.naive_mean);
    double wmean = 0.0;
    for (double w : dout->weights.w) wmean += w;
    CHECK(wmean / 140.0 == Approx(1.0).epsilon(1e-9));
    ds->weights.push_back(dout->weights);

    // ---- weighted normal scores -------------------------------------------------------------
    auto nscore = reg.create<ITransform>(ids::kNormalScore);
    REQUIRE(nscore);
    NscoreParams np;
    np.variable = "Primary";
    np.weight_set = dout->weights.name;
    auto nout = nscore->forward(*ds, np, ctx);
    REQUIRE(nout.has_value());
    REQUIRE(nout->scores.values.size() == 140);
    double wm = 0.0;
    for (std::size_t i = 0; i < 140; ++i) wm += dout->weights.w[i] * nout->scores.values[i];
    CHECK(std::abs(wm / 140.0) < 0.05);   // weighted mean of the scores ~ 0
    const std::string ns_name = nout->scores.name.empty() ? "Primary_ns" : nout->scores.name;
    nout->scores.name = ns_name;
    ds->columns.push_back(nout->scores);
    ds->roles[ColumnRole::Variable].push_back(ds->columns.size() - 1);

    // ---- directional variograms -------------------------------------------------------------
    auto engine = reg.create<IExperimentalEngine>(ids::kDirectional);
    REQUIRE(engine);
    ExpVarParams vp;
    vp.variables = {{ns_name, ns_name}};
    vp.directions = {Direction3{0.0, 90.0, 1e21, 0.0, 90.0, 1e21},    // omni
                     Direction3{0.0, 22.5, 1e21, 0.0, 90.0, 1e21},
                     Direction3{90.0, 22.5, 1e21, 0.0, 90.0, 1e21}};
    vp.lag_spacing = 5.0;
    vp.lag_tol = 2.5;
    vp.nlags = 8;
    auto ev = engine->compute(*ds, vp, ctx);
    REQUIRE(ev.has_value());
    REQUIRE(ev->curves.size() == 3);
    // LagBin.pairs = distinct pairs (contracts-v2): the omni curve never exceeds n(n-1)/2.
    std::int64_t omni_pairs = 0;
    for (const auto& b : ev->curves[0].lags) omni_pairs += b.pairs;
    CHECK(omni_pairs > 0);
    CHECK(omni_pairs <= 140 * 139 / 2);

    // ---- fit (default fitter) ---------------------------------------------------------------
    auto fitter = reg.create_default<IVariogramFitter>();
    REQUIRE(fitter);
    VariogramModel start;
    start.nugget_micro = 0.2;
    start.structures = {Structure{StructureType::Spherical, 0.8, 10.0}};
    FitSpec fs_;
    fs_.curves = {0};
    auto fit = fitter->fit(*ev, start, fs_, ctx);
    REQUIRE(fit.has_value());
    REQUIRE(fit->model.validate().has_value());
    CHECK(fit->model.total_sill() > 0.3);
    CHECK(fit->model.total_sill() < 2.0);
    // The fitted model converts to GSLIB with a unit sill for normal-score simulation.
    convention::ToGslibOptions go;
    go.rescale_to_unit_sill = true;
    auto g = convention::to_gslib(fit->model, go);
    REQUIRE(g.has_value());

    // ---- project: store with dependencies, save, reopen -------------------------------------
    const fs::path work = fs::path(GW_TEST_WORK_DIR) / "i1";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work);

    Project p;
    const ObjectId ds_id = add(p, *ds, "cluster");
    const ObjectId dr_id = add(p, dout->summary, "declus", {dep(p, ds_id)});
    const ObjectId tt_id = add(p, nout->table, "nscore Primary", {dep(p, ds_id)});
    const ObjectId ev_id = add(p, *ev, "vario ns", {dep(p, ds_id)});
    const ObjectId vm_id = add(p, fit->model, "fit ns", {dep(p, ev_id)});
    REQUIRE(p.save_as(work / "I1.gwproj").has_value());

    auto q = Project::open(work / "I1.gwproj");
    REQUIRE(q.has_value());
    for (ObjectId id : {ds_id, dr_id, tt_id, ev_id, vm_id}) {
        CHECK(q->contains(id));
        CHECK_FALSE(q->is_stale(id));
    }
    const auto* m2 = q->get(Ref<VariogramModel>{vm_id});
    REQUIRE(m2 != nullptr);
    CHECK(*m2 == fit->model);
    const auto* d2 = q->get(Ref<Dataset>{ds_id});
    REQUIRE(d2 != nullptr);
    REQUIRE(d2->weight_set(dout->weights.name) != nullptr);
    CHECK(d2->weight_set(dout->weights.name)->w == dout->weights.w);
    const auto* c2 = d2->column(ns_name);
    REQUIRE(c2 != nullptr);
    CHECK(c2->values == nout->scores.values);
    const auto* e2 = q->get(Ref<ExperimentalVariogram>{ev_id});
    REQUIRE(e2 != nullptr);
    REQUIRE(e2->curves.size() == 3);
    CHECK(e2->curves[0].lags.size() == ev->curves[0].lags.size());

    // Editing the dataset makes everything downstream stale (StalenessChanged).
    std::vector<ChangeEvent> seen;
    const int tok = q->subscribe([&](std::span<const ChangeEvent> evs) { seen.insert(seen.end(), evs.begin(), evs.end()); });
    Dataset edited = *d2;
    edited.name = "cluster (edited)";
    REQUIRE(q->execute(replace_object(*q, ds_id, ObjectValue{edited})).has_value());
    q->unsubscribe(tok);
    CHECK(q->is_stale(ev_id));
    CHECK_FALSE(q->is_stale(vm_id));   // depends on ev, whose revision did not change
    std::size_t flips = 0;
    for (const auto& e : seen) flips += e.change == ChangeKind::StalenessChanged ? 1 : 0;
    CHECK(flips == 3);   // declus, nscore table, variogram
}
