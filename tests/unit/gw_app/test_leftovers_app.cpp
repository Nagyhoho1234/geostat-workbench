// Leftovers round (gw_app / engines):
//   M7  kriging in three steps: snapshot (writes nothing), compute (any thread),
//       commit (one finished RunRecord); failed / cancelled computes leave no
//       half-begun run.
//   L2  every registered service reports cancellation with gw::kCancelled.
//   E-D-3  the default start model of a fit (gwb fit, Variogram Studio).
//   D-20   the parameter writers and the re-run readers agree on every field.
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

using namespace gw;
namespace fs = std::filesystem;

namespace {

const bool kGslibEnv = [] {
#if defined(GW_GSLIB_BIN_TEST)
    if (const char* e = std::getenv("GW_GSLIB_BIN_DIR"); (!e || !*e) && std::string(GW_GSLIB_BIN_TEST).size() > 0)
#if defined(_WIN32)
        _putenv_s("GW_GSLIB_BIN_DIR", GW_GSLIB_BIN_TEST);
#else
        setenv("GW_GSLIB_BIN_DIR", GW_GSLIB_BIN_TEST, 1);
#endif
#endif
    return true;
}();

// 8 x 8 points on a unit lattice (regular, so the gridded engine accepts it too).
Dataset lattice() {
    Dataset ds;
    ds.name = "lattice";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) {
            x.values.push_back(i * 1.0);
            y.values.push_back(j * 1.0);
            v.values.push_back(1.0 + std::sin(0.7 * i) + std::cos(0.5 * j));
        }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph(double sill = 1.0, double range = 4.0) {
    VariogramModel m;
    m.nugget_micro = 0.05;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures.push_back(s);
    return m;
}

GridDef grid2d(int n) {
    GridDef g;
    g.nx = n;
    g.ny = n;
    g.nz = 1;
    g.xmn = 0.25;
    g.ymn = 0.25;
    g.xsiz = 0.5;
    g.ysiz = 0.5;
    return g;
}

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds, model, grid;
    app::Executor exec;
    Fixture() {
        (void)kGslibEnv;
        app::register_all_services(reg);
        ds = ObjectId::generate();
        model = ObjectId::generate();
        grid = ObjectId::generate();
        REQUIRE(p.execute(add_object(p, ds, ObjectValue{lattice()}, "pts")).has_value());
        REQUIRE(p.execute(add_object(p, model, ObjectValue{sph()}, "model")).has_value());
        REQUIRE(p.execute(add_object(p, grid, ObjectValue{grid2d(12)}, "grid")).has_value());
        exec = [this](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    }
    app::KrigeJob job() const {
        app::KrigeJob j;
        j.dataset = ds;
        j.model = model;
        j.grid = grid;
        j.variable = "v";
        j.params.search.radii = {10.0, 10.0, 10.0};
        j.params.search.max_data = 12;
        return j;
    }
    [[nodiscard]] std::size_t running() const {
        std::size_t n = 0;
        for (ObjectId r : p.runs())
            if (p.get(Ref<RunRecord>{r})->state == RunRecord::State::Running) ++n;
        return n;
    }
};

}  // namespace

TEST_CASE("M7: kriging snapshot / compute / commit", "[gw_app][krige][leftovers]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kKrige3D)) SKIP("native.krige3d not built");
    const auto grids_before = f.p.list(ObjectKind::Grid).size();

    SECTION("snapshot writes nothing; compute runs on another thread; commit writes one finished run") {
        auto snap = app::snapshot_krige(f.p, f.reg, f.job());
        REQUIRE(snap.has_value());
        CHECK(f.p.runs().empty());
        CHECK(snap->parameters == app::krige_parameters_json(snap->job));
        CHECK(snap->bindings.contains("grid"));
        JobContext ctx;
        app::KrigeOutput out;
        std::thread worker([&] { out = app::compute_krige(*snap, ctx); });
        worker.join();
        REQUIRE(out.value.has_value());
        CHECK(f.p.runs().empty());   // still nothing recorded
        const auto r = app::commit_krige(f.p, *snap, std::move(out), f.exec);
        REQUIRE(r.ok);
        REQUIRE(r.run);
        REQUIRE(f.p.runs().size() == 1);
        const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
        CHECK(rec->state == RunRecord::State::Succeeded);
        CHECK(rec->outputs == r.outputs);
        CHECK(rec->parameters == snap->parameters);
        CHECK_FALSE(rec->notes.empty());
        CHECK(f.p.list(ObjectKind::Grid).size() == grids_before + 1);
        // The output depends on the revisions read at the snapshot.
        bool on_model = false;
        for (const auto& d : f.p.dependencies_of(r.outputs.front())) on_model = on_model || d.id == f.model;
        CHECK(on_model);
    }

    SECTION("a cancelled compute is recorded once, finished, with nothing added") {
        auto snap = app::snapshot_krige(f.p, f.reg, f.job());
        REQUIRE(snap.has_value());
        JobContext ctx;
        ctx.request_cancel();
        auto out = app::compute_krige(*snap, ctx);
        REQUIRE_FALSE(out.value.has_value());
        CHECK(out.value.error().code == ErrorCode::Cancelled);
        CHECK(detail_code(out.value.error()) == kCancelled);
        const auto r = app::commit_krige(f.p, *snap, std::move(out), f.exec);
        CHECK_FALSE(r.ok);
        REQUIRE(r.run);
        CHECK(f.p.get(Ref<RunRecord>{*r.run})->state == RunRecord::State::Cancelled);
        CHECK(f.p.runs().size() == 1);
        CHECK(f.running() == 0);
        CHECK(f.p.list(ObjectKind::Grid).size() == grids_before);
    }

    SECTION("a failed compute is recorded as Failed with the service's notes") {
        auto job = f.job();
        auto snap = app::snapshot_krige(f.p, f.reg, job);
        REQUIRE(snap.has_value());
        // Services M10: snapshot_krige refuses KED without a drift source, so the
        // compute failure is forced on the snapshot (no drift column or grid).
        snap->job.params.type = engines::KrigeParams::Type::ExternalDrift;
        JobContext ctx;
        const auto r = app::commit_krige(f.p, *snap, app::compute_krige(*snap, ctx), f.exec);
        CHECK_FALSE(r.ok);
        REQUIRE(r.run);
        CHECK(f.p.get(Ref<RunRecord>{*r.run})->state == RunRecord::State::Failed);
        CHECK(f.running() == 0);
        CHECK(f.p.list(ObjectKind::Grid).size() == grids_before);
    }

    SECTION("an input removed while computing fails the commit; nothing is added") {
        auto snap = app::snapshot_krige(f.p, f.reg, f.job());
        REQUIRE(snap.has_value());
        JobContext ctx;
        auto out = app::compute_krige(*snap, ctx);
        REQUIRE(out.value.has_value());
        REQUIRE(f.p.execute(remove_object(f.p, f.model)).has_value());
        const auto r = app::commit_krige(f.p, *snap, std::move(out), f.exec);
        CHECK_FALSE(r.ok);
        REQUIRE(r.run);
        CHECK(f.p.get(Ref<RunRecord>{*r.run})->state == RunRecord::State::Failed);
        CHECK(f.p.list(ObjectKind::Grid).size() == grids_before);
    }

    SECTION("unresolved inputs fail at the snapshot") {
        auto job = f.job();
        job.variable = "nope";
        CHECK_FALSE(app::snapshot_krige(f.p, f.reg, job).has_value());
        job = f.job();
        job.grid = ObjectId{};
        CHECK_FALSE(app::snapshot_krige(f.p, f.reg, job).has_value());
        CHECK(app::snapshot_krige(f.p, f.reg, job, /*cross_validation=*/true).has_value());
        job.service = "no.such.estimator";
        CHECK_FALSE(app::snapshot_krige(f.p, f.reg, job).has_value());
        CHECK(f.p.runs().empty());
    }

    SECTION("prepare_krige and prepare_cross_validation are the same steps") {
        JobContext ctx;
        auto a = app::prepare_krige(f.p, f.reg, f.job(), ctx);
        REQUIRE(a.has_value());
        auto snap = app::snapshot_krige(f.p, f.reg, f.job());
        REQUIRE(snap.has_value());
        CHECK(a->parameters == snap->parameters);
        CHECK(a->bindings == snap->bindings);
        auto cv = app::prepare_cross_validation(f.p, f.reg, f.job(), ctx);
        REQUIRE(cv.has_value());
        CHECK(cv->parameters.at("mode") == "cross-validation");
        const auto r = app::commit_native(f.p, f.job().service, std::move(cv), f.exec);
        CHECK(r.ok);
        CHECK(f.p.list(ObjectKind::CrossValidation).size() == 1);
    }
}

TEST_CASE("L2: every registered service reports cancellation with gw.cancelled", "[gw_app][services][leftovers]") {
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    const Dataset ds = lattice();
    const VariogramModel m = sph();
    const GridDef g = grid2d(6);
    engines::ExpVarParams ep;
    ep.variables = {{"v", "v"}};
    ep.lag_spacing = 1.0;
    ep.nlags = 4;
    ExperimentalVariogram ev;
    {
        auto e = reg.create<engines::IExperimentalEngine>(engines::ids::kDirectional);
        REQUIRE(e);
        JobContext ok;
        auto r = e->compute(ds, ep, ok);
        REQUIRE(r.has_value());
        ev = std::move(*r);
    }
    const fs::path dir = fs::temp_directory_path() / "gw_leftovers_l2";
    fs::create_directories(dir);
    using K = engines::ServiceKind;
    std::size_t checked = 0;
    const auto expect_cancel = [&](const std::string& id, const Error& e) {
        INFO(id << ": " << e.message << " [" << e.detail << "]");
        CHECK(e.code == ErrorCode::Cancelled);
        CHECK(detail_code(e) == kCancelled);
        ++checked;
    };
    for (K kind : {K::ExperimentalEngine, K::VariogramMapEngine, K::VariogramFitter, K::Declusterer, K::Transform,
                   K::Estimator, K::Simulator, K::Interpolator}) {
        for (const auto& info : reg.list(kind)) {
            if (!app::service_runnable(reg, info.id)) continue;   // gslib.* without the executable
            JobContext ctx;
            ctx.request_cancel();
            switch (kind) {
                case K::ExperimentalEngine: {
                    auto r = reg.create<engines::IExperimentalEngine>(info.id)->compute(ds, ep, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                case K::VariogramMapEngine: {
                    auto r = reg.create<engines::IVariogramMapEngine>(info.id)->compute(ds, ep, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                case K::VariogramFitter: {
                    auto r = reg.create<engines::IVariogramFitter>(info.id)->fit(ev, m, engines::FitSpec{}, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                case K::Declusterer: {
                    engines::DeclusParams dp;
                    dp.variable = "v";
                    if (info.id == engines::ids::kPolygonDeclus) dp.method = engines::DeclusParams::Method::Polygon;
                    dp.cmin = 1.0;
                    dp.cmax = 4.0;
                    dp.ncell = 4;
                    auto r = reg.create<engines::IDeclusterer>(info.id)->run(ds, dp, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                case K::Transform: {
                    engines::NscoreParams np;
                    np.variable = "v";
                    auto r = reg.create<engines::ITransform>(info.id)->forward(ds, np, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                case K::Estimator: {
                    engines::KrigeParams kp;
                    kp.variable = "v";
                    kp.search.radii = {10.0, 10.0, 10.0};
                    auto est = reg.create<engines::IEstimator>(info.id);
                    auto r = est->run(ds, m, kp, g, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    auto cv = est->cross_validate(ds, m, kp, ctx, &g);
                    REQUIRE_FALSE(cv.has_value());
                    if (detail_code(cv.error()) != kNotImplemented) expect_cancel(info.id + " (xvalid)", cv.error());
                    break;
                }
                case K::Simulator: {
                    engines::SimParams sp;
                    sp.sill_policy = SillPolicy::AsIs;   // the test model's sill is 1.05
                    sp.kriging.variable = "v";
                    sp.kriging.search.radii = {10.0, 10.0, 10.0};
                    IndicatorModelSet ims;
                    ims.cutoffs = {1.0, 2.0};
                    ims.models = {m, m};
                    engines::SimInputs in;
                    in.data = &ds;
                    const bool sis = info.id.find("sisim") != std::string::npos;
                    if (sis) {
                        sp.method = engines::SimParams::Method::SequentialIndicator;
                        in.indicator_models = &ims;
                    } else {
                        in.model = &m;
                    }
                    auto r = reg.create<engines::ISimulator>(info.id)->run(in, sp, g, dir / (info.id + ".gwgrid"), ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                case K::Interpolator: {
                    engines::InterpParams ip;
                    ip.variable = "v";
                    auto r = reg.create<engines::IInterpolator>(info.id)->run(ds, ip, g, ctx);
                    REQUIRE_FALSE(r.has_value());
                    expect_cancel(info.id, r.error());
                    break;
                }
                default: break;
            }
        }
    }
    CHECK(checked >= 8);   // gs.*, vw.* and (when built) native.* services were exercised
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("L2: the shared helpers", "[gw_app][services][leftovers]") {
    const Error e = cancelled_error("kt3d");
    CHECK(e.code == ErrorCode::Cancelled);
    CHECK(detail_code(e) == kCancelled);
    CHECK(e.message == "kt3d cancelled");
    // An imported library's cancellation without a code gets the shared one.
    const Error raw = gs::core::make_error(ErrorCode::Cancelled, "kriging evaluation cancelled");
    CHECK(detail_code(with_cancel_code(raw)) == kCancelled);
    const Error other = gs::core::make_error(ErrorCode::InvalidArgument, "bad");
    CHECK(with_cancel_code(other).detail.empty());
    Result<int> r = raw;
    CHECK(detail_code(with_cancel_code(std::move(r)).error()) == kCancelled);
}

TEST_CASE("E-D-3: the default start model of a fit", "[gw_app][vario][leftovers]") {
    ExperimentalVariogram ev;
    DirectionalCurve c;
    for (int k = 1; k <= 6; ++k) {
        LagBin b;
        b.lag_center = k;
        b.mean_distance = k;
        b.value = k < 4 ? 0.3 * k : 1.0;
        b.pairs = 10;
        c.lags.push_back(b);
    }
    ev.curves.push_back(c);
    const VariogramModel m = app::default_start_model(ev);
    REQUIRE(m.structures.size() == 1);
    CHECK(m.structures.front().type == StructureType::Spherical);
    CHECK(m.structures.front().length == 3.0);   // half the largest lag distance
    CHECK(std::abs(m.structures.front().sill - (0.9 + 1.0 + 1.0 + 1.0) / 4.0) < 1e-12);
}

// D-20: the writer (krige_parameters_json / sim_parameters_json) and the re-run reader
// (krige_job_from_run / sim_job_from_run) agree on every recorded field, so a field added
// to one and not the other fails here.
TEST_CASE("D-20: kriging and simulation parameters survive the run record", "[gw_app][rerun][leftovers]") {
    Fixture f;
    app::KrigeJob job = f.job();
    auto& kp = job.params;
    kp.variable = job.variable;
    kp.type = engines::KrigeParams::Type::UniversalDrift;
    kp.drift_terms = {true, true, false, true, true, false, true, false, false};
    kp.simple_mean = 2.5;
    kp.search.radii = {11.0, 7.0, 3.0};
    kp.search.angles = {30.0, 5.0, 1.0};
    kp.search.min_data = 3;
    kp.search.max_data = 9;
    kp.search.max_per_octant = 2;
    kp.block_discretization = {2, 3, 1};
    kp.block_rule = engines::KrigeParams::BlockRule::Surfer;
    kp.tmin = -5.0;
    kp.tmax = 99.0;
    kp.output_variance = false;
    kp.variance_includes_error_nugget = false;
    kp.report_stddev = true;
    kp.fold_error_nugget = true;
    RunRecord rec;
    rec.operation = job.service;
    rec.parameters = app::krige_parameters_json(job);
    auto snap = app::snapshot_krige(f.p, f.reg, job);
    REQUIRE(snap.has_value());
    rec.bindings = snap->bindings;
    auto back = app::krige_job_from_run(rec);
    REQUIRE(back.has_value());
    const auto& b = back->params;
    CHECK(back->dataset == job.dataset);
    CHECK(back->model == job.model);
    CHECK(back->grid == job.grid);
    CHECK(back->variable == job.variable);
    CHECK(b.type == kp.type);
    CHECK(b.drift_terms == kp.drift_terms);
    CHECK(b.simple_mean == kp.simple_mean);
    CHECK(b.search.radii == kp.search.radii);
    CHECK(b.search.angles == kp.search.angles);
    CHECK(b.search.min_data == kp.search.min_data);
    CHECK(b.search.max_data == kp.search.max_data);
    CHECK(b.search.max_per_octant == kp.search.max_per_octant);
    CHECK(b.block_discretization == kp.block_discretization);
    CHECK(b.block_rule == kp.block_rule);
    CHECK(b.tmin == kp.tmin);
    CHECK(b.tmax == kp.tmax);
    CHECK(b.output_variance == kp.output_variance);
    CHECK(b.variance_includes_error_nugget == kp.variance_includes_error_nugget);
    CHECK(b.report_stddev == kp.report_stddev);
    CHECK(b.fold_error_nugget == kp.fold_error_nugget);
    // The writer's own image of the parsed job is the same JSON.
    app::KrigeJob again = *back;
    again.service = job.service;
    CHECK(app::krige_parameters_json(again) == rec.parameters);

    app::SimJob sj;
    sj.dataset = f.ds;
    sj.grid = f.grid;
    sj.model = f.model;
    sj.variable = "v";
    sj.service = std::string(engines::ids::kSgsim);
    auto& sp = sj.params;
    sp.kriging.variable = "v";
    sp.kriging.type = engines::KrigeParams::Type::Ordinary;
    sp.kriging.simple_mean = 1.5;
    sp.kriging.search = kp.search;
    sp.kriging.fold_error_nugget = true;
    sp.realizations = 3;
    sp.seed = 12345;
    sp.assign_data_to_nodes = false;
    sp.multiple_grid_levels = 2;
    sp.back_transform = false;
    sp.max_previous_nodes = 7;
    sp.zmin = -1.0;
    sp.zmax = 9.0;
    sp.lower_tail = {2, 1.5};
    sp.upper_tail = {4, 2.5};
    sp.sill_policy = SillPolicy::Rescale;
    RunRecord srec;
    srec.operation = sj.service;
    srec.parameters = app::sim_parameters_json(sj);
    srec.bindings = app::sim_bindings_json(f.p, sj);
    srec.seeds = {sp.seed};
    auto sback = app::sim_job_from_run(srec);
    REQUIRE(sback.has_value());
    CHECK(app::sim_parameters_json(*sback) == srec.parameters);
    CHECK(sback->model == sj.model);
    CHECK(sback->params.seed == sp.seed);
}
