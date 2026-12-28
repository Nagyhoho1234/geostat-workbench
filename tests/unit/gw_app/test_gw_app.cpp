// gw_app (wave 4): grid builder, native operations as commands, registry defaults.
#include "gw/app/grid_builder.hpp"
#include "gw/app/grid_export.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

using Catch::Approx;
using namespace gw;

namespace {

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

// Clustered 2D points: half of them in one corner.
Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        const double s = i % 2 == 0 ? 20.0 : 5.0;
        x.values.push_back(10.0 + hash01(static_cast<std::uint64_t>(i)) * s);
        y.values.push_back(100.0 + hash01(static_cast<std::uint64_t>(i + 1000)) * s);
        v.values.push_back(i % 2 == 0 ? 1.0 + hash01(static_cast<std::uint64_t>(i + 7))
                                      : 3.0 + hash01(static_cast<std::uint64_t>(i + 9)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph(double sill, double range, double nugget_error = 0.0) {
    VariogramModel m;
    m.nugget_error = nugget_error;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures = {s};
    return m;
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

}  // namespace

TEST_CASE("dataset_extent and grid_from_extent", "[gw_app][grid]") {
    Dataset ds = points(30);
    auto e = app::dataset_extent(ds);
    REQUIRE(e.has_value());
    CHECK_FALSE(e->has_z);
    CHECK(e->min[0] >= 10.0);
    CHECK(e->max[0] <= 30.0);

    app::Extent3 ext;
    ext.min = {0.0, 0.0, 5.0};
    ext.max = {10.0, 4.0, 7.0};
    ext.has_z = true;
    app::GridSpec s;   // cell size 1: cells cover the extent, centred
    s.cell_size = {2.0, 1.5, 1.0};
    auto g = app::grid_from_extent(ext, s);
    REQUIRE(g.has_value());
    CHECK(g->nx == 5);           // 10 / 2 exactly
    CHECK(g->xmn == Approx(1.0));
    CHECK(g->ny == 3);           // ceil(4 / 1.5)
    CHECK(g->ymn + static_cast<double>(g->ny - 1) * g->ysiz / 2.0 == Approx(2.0));   // centred on the extent
    CHECK(g->nz == 1);
    CHECK(g->zmn == Approx(6.0));   // 2D: the middle of the data's Z range
    s.three_d = true;
    s.margin = 1.0;
    g = app::grid_from_extent(ext, s);
    REQUIRE(g.has_value());
    CHECK(g->nx == 6);
    CHECK(g->nz == 4);
    CHECK(g->zmn == Approx(4.5));

    app::GridSpec c;
    c.mode = app::GridSpec::Mode::Counts;
    c.counts = {10, 4, 1};
    g = app::grid_from_extent(ext, c);
    REQUIRE(g.has_value());
    CHECK(g->xsiz == Approx(1.0));
    CHECK(g->xmn == Approx(0.5));
    CHECK(g->ysiz == Approx(1.0));

    c.counts = {0, 4, 1};
    auto bad = app::grid_from_extent(ext, c);
    REQUIRE_FALSE(bad.has_value());
    CHECK(detail_code(bad.error()) == "gw.app.bad_grid_spec");
    Dataset none;
    CHECK(detail_code(app::dataset_extent(none).error()) == "gw.app.no_coordinates");
}

TEST_CASE("prepare_grid_def adds one undoable GridDef", "[gw_app][grid]") {
    Fixture f;
    GridDef g;
    g.nx = 7;
    auto r = app::prepare_grid_def(f.p, g, "g7");
    REQUIRE(r.has_value());
    const ObjectId id = r->outputs.front();
    REQUIRE(f.p.execute(std::move(r->command)).has_value());
    REQUIRE(f.p.get(Ref<GridDef>{id}));
    CHECK(f.p.get(Ref<GridDef>{id})->nx == 7);
    REQUIRE(f.p.undo().has_value());
    CHECK_FALSE(f.p.contains(id));
    GridDef bad;
    bad.nx = 0;
    CHECK_FALSE(app::prepare_grid_def(f.p, bad, "bad").has_value());
}

TEST_CASE("declustering adds a weight set and a fresh summary in one undo entry", "[gw_app][declus]") {
    Fixture f;
    engines::DeclusParams dp;
    dp.variable = "v";
    dp.cmin = 1.0;
    dp.cmax = 10.0;
    dp.ncell = 10;
    JobContext ctx;
    auto run = app::commit_native(f.p, "vw.declus.cell",
                                  app::prepare_declustering(f.p, f.reg, "vw.declus.cell", f.ds, dp, ctx), f.exec);
    REQUIRE(run.ok);
    REQUIRE(run.run);
    const Dataset* ds = f.p.get(Ref<Dataset>{f.ds});
    REQUIRE(ds->weights.size() == 1);
    CHECK(ds->weights.front().name == "declus");
    double mean = 0;
    for (double w : ds->weights.front().w) mean += w;
    CHECK(mean / static_cast<double>(ds->weights.front().w.size()) == Approx(1.0));
    const auto results = f.p.list(ObjectKind::DeclusterResult);
    REQUIRE(results.size() == 1);
    CHECK_FALSE(f.p.is_stale(results.front()));   // depends on the updated dataset
    CHECK(ds->weights.front().producer == std::optional<ObjectId>(results.front()));
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*run.run});
    CHECK(rec->state == RunRecord::State::Succeeded);
    CHECK(rec->operation == "vw.declus.cell");
    CHECK(rec->outputs.size() == 2);
    // The clustered (high) values get less weight: declustered mean < naive mean.
    const auto* summary = f.p.get(Ref<DeclusterResult>{results.front()});
    CHECK(summary->declustered_mean < summary->naive_mean);
    // One undo entry removes both; redo restores both, still fresh.
    REQUIRE(f.p.undo().has_value());
    CHECK(f.p.get(Ref<Dataset>{f.ds})->weights.empty());
    CHECK(f.p.list(ObjectKind::DeclusterResult).empty());
    REQUIRE(f.p.redo().has_value());
    REQUIRE(f.p.list(ObjectKind::DeclusterResult).size() == 1);
    CHECK_FALSE(f.p.is_stale(f.p.list(ObjectKind::DeclusterResult).front()));
    // A second run gets a unique weight-set name.
    auto again = app::commit_native(f.p, "vw.declus.cell",
                                    app::prepare_declustering(f.p, f.reg, "vw.declus.cell", f.ds, dp, ctx), f.exec);
    REQUIRE(again.ok);
    CHECK(f.p.get(Ref<Dataset>{f.ds})->weights.back().name == "declus (2)");
}

TEST_CASE("a failed preparation is recorded as a failed run", "[gw_app]") {
    Fixture f;
    engines::DeclusParams dp;
    dp.variable = "nope";
    JobContext ctx;
    auto run = app::commit_native(f.p, "vw.declus.cell",
                                  app::prepare_declustering(f.p, f.reg, "vw.declus.cell", f.ds, dp, ctx), f.exec);
    CHECK_FALSE(run.ok);
    REQUIRE(run.run);
    CHECK(f.p.get(Ref<RunRecord>{*run.run})->state == RunRecord::State::Failed);
    CHECK(f.p.get(Ref<Dataset>{f.ds})->weights.empty());
}

TEST_CASE("normal score, then back-transform of a grid band", "[gw_app][nscore]") {
    Fixture f;
    engines::NscoreParams np;
    np.variable = "v";
    JobContext ctx;
    auto run = app::commit_native(f.p, "vw.nscore",
                                  app::prepare_normal_score(f.p, f.reg, "vw.nscore", f.ds, np, ctx), f.exec);
    REQUIRE(run.ok);
    const Dataset* ds = f.p.get(Ref<Dataset>{f.ds});
    const Column* ns = ds->column("v_ns");
    REQUIRE(ns);
    double m = 0;
    for (double y : ns->values) m += y;
    CHECK(m / static_cast<double>(ns->values.size()) == Approx(0.0).margin(0.05));
    REQUIRE(ds->transforms.size() == 1);
    const ObjectId tid = ds->transforms.front().id;
    REQUIRE(f.p.get(Ref<TransformTable>{tid}));
    CHECK_FALSE(f.p.is_stale(tid));
    CHECK(f.p.get(Ref<TransformTable>{tid})->source_variable == "v");

    // A grid whose band holds the scores of the data back-transforms to the data.
    Grid g;
    g.def.nx = static_cast<std::int64_t>(ns->values.size());
    g.band_names = {"estimate"};
    g.bands = {ns->values};
    g.bands.front().push_back(std::nan(""));
    g.def.nx += 1;
    const ObjectId gid = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, gid, ObjectValue{g}, "scores")).has_value());
    auto bt = app::commit_native(f.p, "vw.nscore.back",
                                 app::prepare_back_transform(f.p, f.reg, "vw.nscore", tid, gid, {}, ctx), f.exec);
    REQUIRE(bt.ok);
    const Grid* out = f.p.get(Ref<Grid>{bt.outputs.front()});
    REQUIRE(out);
    const auto& z = out->bands.front();
    const Column* v = ds->column("v");
    for (std::size_t i = 0; i < v->values.size(); ++i) CHECK(z[i] == Approx(v->values[i]).epsilon(1e-6));
    CHECK(std::isnan(z.back()));
}

TEST_CASE("kriging records the std-dev convention (E-D-2)", "[gw_app][krige]") {
    Fixture f;
    const ObjectId mid = ObjectId::generate(), gid = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, mid, ObjectValue{sph(1.0, 15.0, 0.25)}, "m")).has_value());
    GridDef g;
    g.nx = g.ny = 6;
    g.xmn = 10.0;
    g.ymn = 100.0;
    g.xsiz = g.ysiz = 4.0;
    REQUIRE(f.p.execute(add_object(f.p, gid, ObjectValue{g}, "g")).has_value());
    app::KrigeJob job;
    job.dataset = f.ds;
    job.model = mid;
    job.grid = gid;
    job.variable = "v";
    job.params.search.radii = {0, 0, 0};
    job.params.search.max_data = 12;
    app::fill_search_from_model(job.params.search, *f.p.get(Ref<VariogramModel>{mid}));
    CHECK(job.params.search.radii[0] == Approx(15.0));
    JobContext ctx;
    auto surfer = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(surfer.ok);
    job.params.variance_includes_error_nugget = false;
    auto nf = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(nf.ok);
    const Grid* a = f.p.get(Ref<Grid>{surfer.outputs.front()});
    const Grid* b = f.p.get(Ref<Grid>{nf.outputs.front()});
    const auto* va = a->band("variance");
    const auto* vb = b->band("variance");
    REQUIRE((va && vb));
    for (std::size_t i = 0; i < va->size(); ++i) CHECK((*va)[i] == Approx((*vb)[i] + 0.25));
    const RunRecord* ra = f.p.get(Ref<RunRecord>{*surfer.run});
    const RunRecord* rb = f.p.get(Ref<RunRecord>{*nf.run});
    REQUIRE_FALSE(ra->notes.empty());
    CHECK(ra->notes.front().find("Surfer") != std::string::npos);
    CHECK(rb->notes.front().find("noise-free") != std::string::npos);
    CHECK(ra->parameters["variance_includes_error_nugget"] == true);
    CHECK(rb->parameters["variance_includes_error_nugget"] == false);

    auto cv = app::commit_native(f.p, job.service, app::prepare_cross_validation(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(cv.ok);
    const CrossValidation* x = f.p.get(Ref<CrossValidation>{cv.outputs.front()});
    REQUIRE(x);
    CHECK(x->rows.size() == 60);
    CHECK(f.p.get(Ref<RunRecord>{*cv.run})->parameters["mode"] == "cross-validation");
}

TEST_CASE("registry defaults: experimental engine and estimator (E-G-1)", "[gw_app][services]") {
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    CHECK(reg.default_id(engines::ServiceKind::ExperimentalEngine) == std::string(engines::ids::kDirectional));
    CHECK(reg.create_default<engines::IExperimentalEngine>() != nullptr);
    if (app::have_estim_services()) {
        CHECK(reg.default_id(engines::ServiceKind::Estimator) == std::string(engines::ids::kKrige3D));
        CHECK(reg.create_default<engines::IEstimator>() != nullptr);
    }
    // One default per kind.
    using K = engines::ServiceKind;
    for (K k : {K::ExperimentalEngine, K::VariogramMapEngine, K::VariogramFitter, K::Declusterer, K::Transform,
                K::Estimator, K::Simulator}) {
        int n = 0;
        for (const auto& s : reg.list(k)) n += s.is_default ? 1 : 0;
        CHECK(n <= 1);
    }
}

TEST_CASE("grid export: GeoEAS round trip, other formats by extension", "[gw_app][export]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "gw_app_export_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    Grid g;
    g.def.nx = 4;
    g.def.ny = 3;
    g.def.xmn = 100.5;
    g.def.ymn = 200.5;
    g.band_names = {"estimate", "variance"};
    for (int k = 0; k < 2; ++k) {
        std::vector<double> b;
        for (int i = 0; i < 12; ++i) b.push_back(k * 10.0 + i);
        g.bands.push_back(b);
    }
    g.bands[0][5] = std::nan("");
    REQUIRE(app::export_grid(g, dir / "g.dat").has_value());
    geoeas::ReadOptions ro;
    ro.unest = {-999.0};   // NaN is written as -999 (geoeas::WriteOptions)
    auto back = geoeas::read_grid(dir / "g.dat", g.def, ro);
    REQUIRE(back.has_value());
    REQUIRE(back->bands.size() == 2);
    CHECK(back->bands[1][11] == Approx(21.0));
    CHECK(std::isnan(back->bands[0][5]));

    CHECK(app::export_format_for("a.GRD").value() == app::GridExportFormat::SurferGrd);
    CHECK(app::export_format_for("a.tif").value() == app::GridExportFormat::GeoTiff);
    CHECK(detail_code(app::export_format_for("a.xyz").error()) == "gw.app.unknown_format");
    for (const char* name : {"g.grd", "g.asc", "g.tif", "g.vtk"}) {
        const auto f = app::export_format_for(name).value();
        if (!app::export_format_available(f)) continue;
        INFO(name);
        auto r = app::export_grid(g, dir / name, "variance");
        REQUIRE(r.has_value());
        CHECK(fs::file_size(dir / name) > 0);
    }
    Grid g3 = g;
    g3.def.nz = 2;
    for (auto& b : g3.bands) b.resize(24, 1.0);
    if (app::export_format_available(app::GridExportFormat::SurferGrd))
        CHECK(detail_code(app::export_grid(g3, dir / "g3.grd").error()) == "gw.app.export_not_2d");
    CHECK(app::export_grid(g3, dir / "g3.dat").has_value());
    CHECK(detail_code(app::export_grid(g, dir / "nob.grd", "nope").error()) ==
          (app::export_format_available(app::GridExportFormat::SurferGrd) ? "gw.app.missing_input" : std::string(kNotImplemented)));
    fs::remove_all(dir);
}

// N-53: a Surfer grid under a path outside the ANSI code page.
TEST_CASE("grid export to a non-ANSI path (N-53)", "[gw_app][export][unicode]") {
    if (!app::export_format_available(app::GridExportFormat::SurferGrd)) SKIP("no Surfer support in this build");
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / fs::path(u8"gw_export_Δοκιμή_őű");
    fs::create_directories(dir);
    Grid g;
    g.def.nx = 4;
    g.def.ny = 3;
    g.band_names = {"estimate"};
    g.bands = {std::vector<double>(12, 2.5)};
    const auto path = dir / fs::path(u8"Müller_Δ.grd");
    auto r = app::export_grid(g, path);
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
    CHECK(fs::exists(path));
    CHECK(fs::file_size(path) > 0);
    fs::remove_all(dir);
}

// ---- re-run of stale results (gw/app/rerun.hpp) ---------------------------------------------------
namespace {

ObjectId add_model_and_grid(Fixture& f, ObjectId& gid) {
    const ObjectId mid = ObjectId::generate();
    gid = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, mid, ObjectValue{sph(1.0, 15.0)}, "m")).has_value());
    GridDef g;
    g.nx = g.ny = 5;
    g.xmn = 10.0;
    g.ymn = 100.0;
    g.xsiz = g.ysiz = 4.0;
    REQUIRE(f.p.execute(add_object(f.p, gid, ObjectValue{g}, "g")).has_value());
    return mid;
}

// Edits the dataset (all values + 1): every object depending on it turns stale.
void touch_dataset(Fixture& f) {
    Dataset d = *f.p.get(Ref<Dataset>{f.ds});
    for (auto& v : d.column("v") ? d.columns[2].values : d.columns[0].values) v += 1.0;
    REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{std::move(d)})).has_value());
}

}  // namespace

TEST_CASE("rerun: declustering and normal score update their results in place", "[gw_app][rerun]") {
    Fixture f;
    JobContext ctx;
    engines::DeclusParams dp;
    dp.variable = "v";
    dp.ncell = 6;
    auto d1 = app::commit_native(f.p, "vw.declus.cell",
                                 app::prepare_declustering(f.p, f.reg, "vw.declus.cell", f.ds, dp, ctx), f.exec);
    REQUIRE(d1.ok);
    engines::NscoreParams np;
    np.variable = "v";
    auto n1 = app::commit_native(f.p, "vw.nscore", app::prepare_normal_score(f.p, f.reg, "vw.nscore", f.ds, np, ctx),
                                 f.exec);
    REQUIRE(n1.ok);
    ObjectId summary, table;
    for (auto id : d1.outputs)
        if (f.p.get(Ref<DeclusterResult>{id})) summary = id;
    for (auto id : n1.outputs)
        if (f.p.get(Ref<TransformTable>{id})) table = id;
    // Review UI H1: the normal score added a column to the dataset after the
    // declustering, but the summary depends on coordinates and 'v' only: not stale.
    CHECK_FALSE(f.p.is_stale(summary));
    CHECK(f.p.get(Ref<RunRecord>{*n1.run})->parameters["column"] == "v_ns");
    touch_dataset(f);
    CHECK(f.p.is_stale(table));

    // Datasets are inputs, objects without a run cannot be re-run.
    CHECK_FALSE(app::plan_rerun_for(f.p, f.reg, f.ds).supported);
    CHECK_FALSE(app::producing_run(f.p, f.ds).has_value());

    const auto runs = app::stale_runs(f.p);
    REQUIRE(runs.size() == 2);
    CHECK(app::producing_run(f.p, summary) == d1.run);
    const auto plan = app::plan_rerun_for(f.p, f.reg, table);
    REQUIRE(plan.supported);
    CHECK(plan.kind == app::RerunKind::NativeOperation);
    CHECK(plan.outputs == std::vector<ObjectId>{table});

    const std::size_t cols = f.p.get(Ref<Dataset>{f.ds})->columns.size();
    auto r = app::rerun(f.p, f.reg, *n1.run, f.exec, ctx);
    REQUIRE(r.ok);
    CHECK(std::find(r.outputs.begin(), r.outputs.end(), table) != r.outputs.end());
    CHECK_FALSE(f.p.is_stale(table));
    const Dataset* ds = f.p.get(Ref<Dataset>{f.ds});
    CHECK(ds->columns.size() == cols);   // the score column was overwritten, not added
    CHECK(ds->transforms.size() == 1);
    CHECK(f.p.list(ObjectKind::TransformTable).size() == 1);
    CHECK(f.p.undo_label().rfind("Re-run normal score", 0) == 0);
    CHECK(app::producing_run(f.p, table) == r.run);

    auto rd = app::rerun(f.p, f.reg, *d1.run, f.exec, ctx);
    REQUIRE(rd.ok);
    CHECK_FALSE(f.p.is_stale(summary));
    CHECK(f.p.get(Ref<Dataset>{f.ds})->weights.size() == 1);   // the weight set was overwritten
    CHECK(f.p.list(ObjectKind::DeclusterResult).size() == 1);
}

TEST_CASE("rerun: kriging and cross-validation on a changed model, one undo entry", "[gw_app][rerun]") {
    Fixture f;
    ObjectId gid;
    const ObjectId mid = add_model_and_grid(f, gid);
    app::KrigeJob job;
    job.dataset = f.ds;
    job.model = mid;
    job.grid = gid;
    job.variable = "v";
    job.params.search.max_data = 12;
    app::fill_search_from_model(job.params.search, *f.p.get(Ref<VariogramModel>{mid}));
    JobContext ctx;
    auto k = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(k.ok);
    auto cv = app::commit_native(f.p, job.service, app::prepare_cross_validation(f.p, f.reg, job, ctx), f.exec,
                                 app::krige_parameters_json(job));
    REQUIRE(cv.ok);
    const ObjectId grid = k.outputs.front();
    const std::string name = f.p.name_of(grid);
    const std::vector<double> before = f.p.get(Ref<Grid>{grid})->bands.front();

    REQUIRE(f.p.execute(replace_object(f.p, mid, ObjectValue{sph(1.0, 25.0)})).has_value());
    REQUIRE(f.p.is_stale(grid));
    REQUIRE(f.p.is_stale(cv.outputs.front()));
    const auto job2 = app::krige_job_from_run(*f.p.get(Ref<RunRecord>{*k.run}));
    REQUIRE(job2.has_value());
    CHECK(job2->params.search.max_data == 12);
    CHECK(job2->grid == gid);
    CHECK(app::plan_rerun_for(f.p, f.reg, grid).kind == app::RerunKind::NativeKrige);
    CHECK(app::plan_rerun_for(f.p, f.reg, cv.outputs.front()).kind == app::RerunKind::NativeOperation);

    auto r = app::rerun(f.p, f.reg, *k.run, f.exec, ctx);
    REQUIRE(r.ok);
    CHECK(r.outputs == std::vector<ObjectId>{grid});
    CHECK(f.p.name_of(grid) == name);
    CHECK_FALSE(f.p.is_stale(grid));
    CHECK(f.p.list(ObjectKind::Grid).size() == 1);
    CHECK(f.p.get(Ref<Grid>{grid})->bands.front() != before);   // the longer range changes the estimate
    REQUIRE(f.p.undo().has_value());
    CHECK(f.p.get(Ref<Grid>{grid})->bands.front() == before);
    CHECK(f.p.is_stale(grid));
    REQUIRE(f.p.redo().has_value());

    auto rc = app::rerun(f.p, f.reg, *cv.run, f.exec, ctx);
    REQUIRE(rc.ok);
    CHECK(rc.outputs == cv.outputs);
    CHECK(f.p.list(ObjectKind::CrossValidation).size() == 1);
    CHECK(app::stale_runs(f.p).empty());
}

TEST_CASE("rerun: the gs.kriging2d block rule is recorded and repeated", "[gw_app][rerun][block]") {
    using R = engines::KrigeParams::BlockRule;
    CHECK(std::string(app::block_rule_name(R::Surfer)) == "surfer");
    CHECK(app::parse_block_rule("gauss-legendre") == R::GaussLegendre);
    CHECK_FALSE(app::parse_block_rule("simpson").has_value());
    Fixture f;
    ObjectId gid;
    const ObjectId mid = add_model_and_grid(f, gid);
    app::KrigeJob job;
    job.dataset = f.ds;
    job.model = mid;
    job.grid = gid;
    job.variable = "v";
    job.service = std::string(engines::ids::kGsKriging);
    job.params.block_discretization = {3, 3, 1};
    app::fill_search_from_model(job.params.search, *f.p.get(Ref<VariogramModel>{mid}));
    JobContext ctx;
    auto gl = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(gl.ok);
    job.params.block_rule = R::Surfer;
    auto su = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(su.ok);
    const RunRecord* rgl = f.p.get(Ref<RunRecord>{*gl.run});
    const RunRecord* rsu = f.p.get(Ref<RunRecord>{*su.run});
    CHECK(rgl->parameters["block_rule"] == "gauss-legendre");
    CHECK(rsu->parameters["block_rule"] == "surfer");
    auto has_note = [](const RunRecord* r, const std::string& what) {
        return std::any_of(r->notes.begin(), r->notes.end(),
                           [&](const std::string& n) { return n.rfind("block rule: " + what, 0) == 0; });
    };
    CHECK(has_note(rgl, "Gauss-Legendre"));
    CHECK(has_note(rsu, "Surfer-compatible"));
    const std::vector<double> surfer = f.p.get(Ref<Grid>{su.outputs.front()})->bands.front();
    CHECK(f.p.get(Ref<Grid>{gl.outputs.front()})->bands.front() != surfer);   // the rule changes the estimate

    // Re-run reads the rule back: same parameters, same grid.
    const auto back = app::krige_job_from_run(*rsu);
    REQUIRE(back.has_value());
    CHECK(back->params.block_rule == R::Surfer);
    CHECK(app::krige_job_from_run(*rgl)->params.block_rule == R::GaussLegendre);
    auto r = app::rerun(f.p, f.reg, *su.run, f.exec, ctx);
    REQUIRE(r.ok);
    CHECK(r.outputs == su.outputs);
    CHECK(f.p.get(Ref<Grid>{su.outputs.front()})->bands.front() == surfer);
    CHECK(f.p.get(Ref<RunRecord>{*r.run})->parameters["block_rule"] == "surfer");

    // Records older than the option default to Gauss-Legendre; an unknown rule is refused.
    RunRecord old = *rsu;
    old.parameters.erase("block_rule");
    CHECK(app::krige_job_from_run(old)->params.block_rule == R::GaussLegendre);
    old.parameters["block_rule"] = "simpson";
    CHECK_FALSE(app::krige_job_from_run(old).has_value());

    // native.krige3d ignores the rule and says so.
    job.service = std::string(engines::ids::kKrige3D);
    auto nk = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(nk.ok);
    CHECK(has_note(f.p.get(Ref<RunRecord>{*nk.run}), "Surfer-compatible was chosen but native.krige3d ignores"));
}

TEST_CASE("rerun: what cannot be re-run says why", "[gw_app][rerun]") {
    Fixture f;
    ObjectId gid;
    const ObjectId mid = add_model_and_grid(f, gid);
    // No producing run.
    auto none = app::plan_rerun_for(f.p, f.reg, mid);
    CHECK_FALSE(none.supported);
    CHECK(none.reason.find("not produced by a recorded run") != std::string::npos);
    // Drift kriging: the record does not keep the drift settings.
    RunRecord rec;
    rec.operation = "native.krige3d";
    rec.parameters = {{"variable", "v"}, {"type", "external drift"}};
    rec.bindings["data"] = {{"source", f.ds.to_string()}};
    rec.bindings["variogram"] = {{"source", mid.to_string()}};
    rec.bindings["grid"] = {{"source", gid.to_string()}};
    auto job = app::krige_job_from_run(rec);
    REQUIRE_FALSE(job.has_value());
    CHECK(job.error().message.find("drift") != std::string::npos);
    // A removed input.
    app::KrigeJob kj;
    kj.dataset = f.ds;
    kj.model = mid;
    kj.grid = gid;
    kj.variable = "v";
    app::fill_search_from_model(kj.params.search, *f.p.get(Ref<VariogramModel>{mid}));
    JobContext ctx;
    auto k = app::commit_native(f.p, kj.service, app::prepare_krige(f.p, f.reg, kj, ctx), f.exec);
    REQUIRE(k.ok);
    REQUIRE(f.p.execute(remove_object(f.p, mid)).has_value());
    REQUIRE(f.p.is_stale(k.outputs.front()));
    auto plan = app::plan_rerun_for(f.p, f.reg, k.outputs.front());
    CHECK_FALSE(plan.supported);
    CHECK(plan.reason.find("removed") != std::string::npos);
    auto r = app::rerun(f.p, f.reg, *k.run, f.exec, ctx);
    CHECK_FALSE(r.ok);
}

// Review UI H1: declustering and normal score write into the dataset; results
// built from other parts stay fresh, and re-running all stale results converges.
TEST_CASE("H1: krige, declus, nscore: unrelated results stay fresh; rerun-stale converges", "[gw_app][rerun][h1]") {
    Fixture f;
    JobContext ctx;
    const ObjectId mid = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, mid, ObjectValue{sph(1.0, 15.0)}, "m")).has_value());
    const ObjectId gid = ObjectId::generate();
    GridDef g;
    g.nx = g.ny = 6;
    g.xmn = 10.0;
    g.ymn = 100.0;
    g.xsiz = g.ysiz = 4.0;
    REQUIRE(f.p.execute(add_object(f.p, gid, ObjectValue{g}, "g")).has_value());
    app::KrigeJob job;
    job.dataset = f.ds;
    job.model = mid;
    job.grid = gid;
    job.variable = "v";
    job.params.search.radii = {30, 30, 30};
    job.params.search.max_data = 12;
    auto k = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(k.ok);
    const ObjectId kriged = k.outputs.front();

    engines::DeclusParams dp;
    dp.variable = "v";
    dp.ncell = 6;
    auto d = app::commit_native(f.p, "vw.declus.cell", app::prepare_declustering(f.p, f.reg, "vw.declus.cell", f.ds, dp, ctx),
                                f.exec);
    REQUIRE(d.ok);
    CHECK_FALSE(f.p.is_stale(kriged));   // kriging used no weights
    engines::NscoreParams np;
    np.variable = "v";
    np.weight_set = "declus";
    auto n = app::commit_native(f.p, "vw.nscore", app::prepare_normal_score(f.p, f.reg, "vw.nscore", f.ds, np, ctx), f.exec);
    REQUIRE(n.ok);
    for (ObjectId id : f.p.list_all()) {
        INFO(f.p.name_of(id));
        CHECK_FALSE(f.p.is_stale(id));
    }
    CHECK(app::stale_runs(f.p).empty());

    // The variable changes: everything built from it is stale; one upstream-first
    // pass of re-runs (declustering before the weighted normal score) refreshes all.
    touch_dataset(f);
    const auto runs = app::stale_runs(f.p);
    REQUIRE(runs.size() == 3);
    CHECK(runs.front() != *n.run);   // nscore reads the weights declus writes: it comes after declus
    const auto pos = [&](ObjectId r) { return std::find(runs.begin(), runs.end(), r) - runs.begin(); };
    CHECK(pos(*d.run) < pos(*n.run));
    for (ObjectId run : runs) {
        auto r = app::rerun(f.p, f.reg, run, f.exec, ctx);
        INFO(r.message);
        REQUIRE(r.ok);
    }
    for (ObjectId id : f.p.list_all()) {
        INFO(f.p.name_of(id));
        CHECK_FALSE(f.p.is_stale(id));
    }
    CHECK(app::stale_runs(f.p).empty());
}
