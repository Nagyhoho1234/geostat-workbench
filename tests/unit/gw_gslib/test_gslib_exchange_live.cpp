// Live checks of the integration review fixes in the GSLIB exchange layer, with
// the real executables (label gslib_live; skipped when they are absent).
//   D-01  a missing value in a second variable is trimmed by gamv's pair loop (.gt. tmax)
//   H1    gam on a project GridStack equals native.gridded (directions, pairs, lags)
//   H2    kt3d koption=1 gives a CrossValidation; the dataset and earlier results stay current
//   M1    gslib.gamv and vw.directional report the same lag centres
//   M9    kt3d grids have the bands estimate/variance and a convention note
//   D-18  gslib.gamv computes one omnidirectional curve when no direction is given
//   M5    a timed-out gslib.gamv run is an error, not a missing output
#include "gslib_test_support.hpp"

#include "gw/engines/gridded.hpp"
#include "gw/engines/services.hpp"
#include "gw/gslib/exchange.hpp"
#include "gw/gslib/importers.hpp"
#include "gw/gslib/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <limits>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
namespace imp = gw::gslib::importers;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

GslibEnvironment live_env() {
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    return env;
}

RunResult run_live(Project& p, const std::string& program, const BindingContext& ctx, json user = json::object(),
                   std::set<std::string> pins = {}) {
    auto op = gwtest::op(program);
    auto b = Binder{}.bind(op, ctx, p, user, std::move(pins));
    REQUIRE(b.has_value());
    INFO(program << ": " << (b->refusals.empty() ? std::string() : b->refusals.front().error.message));
    REQUIRE(b->runnable());
    RunOrchestrator orch(live_env());
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    std::string tail;
    for (const auto& l : r->console) tail += l + "\n";
    INFO(program << " " << r->message << "\n" << tail);
    REQUIRE(r->state == RunRecord::State::Succeeded);
    return std::move(*r);
}

// Runs gamv on 'data' (already written in 'dir') with a hand-written .par:
// nvar variables at 'cols', one omnidirectional direction, semivariograms per variable.
ExperimentalVariogram gamv_par(const fs::path& dir, const std::vector<int>& cols) {
    std::ofstream par(dir / "gamv.par");
    par << "Parameters for GAMV\n*******************\n\nSTART OF PARAMETERS:\n"
        << "data.dat\n1 2 0\n" << cols.size();
    for (int c : cols) par << " " << c;
    par << "\n-1.0e21 1.0e21\ngamv.out\n8\n5.0\n2.5\n1\n0.0 90.0 50.0 0.0 90.0 50.0\n0\n" << cols.size() << "\n";
    for (std::size_t i = 0; i < cols.size(); ++i) par << i + 1 << " " << i + 1 << " 1\n";
    par.close();
    JobContext job;
    auto out = run_process(live_env().executable("gamv"), InvocationMode::Stdin, "gamv.par", dir, live_env(), job);
    REQUIRE(out.has_value());
    imp::GamvSetup s;
    s.directions = {Direction3{0.0, 90.0, 50.0, 0.0, 90.0, 50.0}};
    s.xlag = 5.0;
    s.xltol = 2.5;
    s.nlag = 8;
    for (std::size_t i = 0; i < cols.size(); ++i)
        s.variograms.push_back({static_cast<int>(i) + 1, static_cast<int>(i) + 1, 1, 0.0});
    auto ev = imp::gamv(dir / "gamv.out", s);
    REQUIRE(ev.has_value());
    return std::move(*ev);
}

}  // namespace

TEST_CASE("live D-01: a missing value of the second variable is trimmed by gamv's pair loop", "[gslib][live][D-01]") {
    if (!gwtest::gslib_available("gamv")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Dataset ds = gwtest::cluster_dataset();   // X, Y, Primary, Secondary
    const auto sec = ds.column_index("Secondary");
    REQUIRE(sec);
    for (std::size_t r : {3u, 17u, 40u}) ds.columns[*sec].values[r] = std::numeric_limits<double>::quiet_NaN();

    // Both variables in one run (the row with a missing Secondary stays in memory for Primary).
    const fs::path both = gwtest::work_dir("d01_both");
    REQUIRE(exchange::write_points(both / "data.dat", ds, {}, exchange::export_shift(ds)).has_value());
    const ExperimentalVariogram ev = gamv_par(both, {3, 4});
    REQUIRE(ev.curves.size() == 2);

    // Reference: Secondary alone, rows with a missing value removed from the file.
    Dataset only = ds;
    for (auto& c : only.columns) {
        std::vector<double> keep;
        for (std::size_t r = 0; r < c.values.size(); ++r)
            if (std::isfinite(ds.columns[*sec].values[r])) keep.push_back(c.values[r]);
        c.values = std::move(keep);
    }
    only.weights.clear();
    const fs::path ref_dir = gwtest::work_dir("d01_ref");
    REQUIRE(exchange::write_points(ref_dir / "data.dat", only, {}, exchange::export_shift(only)).has_value());
    const ExperimentalVariogram ref = gamv_par(ref_dir, {4});

    const auto& got = ev.curves[1];
    REQUIRE(got.lags.size() == ref.curves[0].lags.size());
    for (std::size_t k = 0; k < got.lags.size(); ++k) {
        INFO("lag " << k);
        CHECK(std::isfinite(got.lags[k].value));
        CHECK(got.lags[k].pairs == ref.curves[0].lags[k].pairs);
        CHECK(got.lags[k].value == Approx(ref.curves[0].lags[k].value).epsilon(1e-5));
    }
}

TEST_CASE("live H1: gam on a GridStack equals native.gridded", "[gslib][live][H1]") {
    if (!gwtest::gslib_available("gam")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("h1_gam");
    GridDef g;
    g.nx = 20;
    g.ny = 20;
    g.xsiz = g.ysiz = 2.0;
    g.xmn = g.ymn = 1.0;
    auto st = GridStack::create(g, 1, dir / "s.gwgrid");
    REQUIRE(st.has_value());
    std::vector<float> v(400);
    for (std::size_t i = 0; i < v.size(); ++i)
        v[i] = static_cast<float>(std::sin(0.37 * static_cast<double>(i % 20)) + 0.05 * static_cast<double>(i / 20));
    REQUIRE(st->write(0, v).has_value());
    Project p;
    BindingContext ctx;
    ctx.realizations_input = Ref<GridStack>{gwtest::add(p, std::move(*st), "sgsim")};
    json user = {{"ndir", 2},
                 {"nlag", 5},
                 {"directions", {{{"ixd", 1}, {"iyd", 0}, {"izd", 0}}, {{"ixd", 0}, {"iyd", 1}, {"izd", 0}}}}};
    auto r = run_live(p, "gam", ctx, user, {"ndir", "nlag", "directions"});
    REQUIRE(r.outputs.size() == 1);
    const auto* ev = p.get(Ref<ExperimentalVariogram>{r.outputs[0]});
    REQUIRE(ev);
    CHECK(ev->engine == ExperimentalVariogram::Engine::GslibGam);
    CHECK(ev->bin_layout == BinLayout::GridSteps);
    CHECK_FALSE(ev->standardized);
    CHECK(ev->lag_spacing == 2.0);
    REQUIRE(ev->curves.size() == 2);
    CHECK(ev->curves[0].dir.azimuth == Approx(90.0));
    CHECK(ev->curves[1].dir.azimuth == Approx(0.0));
    CHECK(ev->curves[0].head == "sgsim");

    engines::gridded::GriddedParams gp;
    gp.nlags = 5;
    gp.steps = {{1, 0, 0}, {0, 1, 0}};
    JobContext job;
    auto native = engines::gridded::compute(g, std::span<const float>(v), gp, job);
    REQUIRE(native.has_value());
    for (std::size_t d = 0; d < 2; ++d) {
        REQUIRE(ev->curves[d].lags.size() == native->curves[d].lags.size());
        for (std::size_t k = 0; k < ev->curves[d].lags.size(); ++k) {
            INFO("direction " << d << " lag " << k);
            const auto& a = ev->curves[d].lags[k];
            const auto& b = native->curves[d].lags[k];
            CHECK(a.pairs == b.pairs);   // 380, 360, ... : not halved
            CHECK(a.lag_center == Approx(b.lag_center));
            CHECK(a.value == Approx(b.value).epsilon(1e-4));
        }
    }
    CHECK(ev->curves[0].lags[0].pairs == 380);
}

TEST_CASE("live H2: kt3d cross-validation is a CrossValidation and leaves the dataset alone", "[gslib][live][H2]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    BindingContext ctx;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    ctx.data = Ref<Dataset>{ds};
    VariogramModel m = gwtest::aniso_model();
    for (auto& s : m.structures) s.aniso.dip = 0.0;
    ctx.model = Ref<VariogramModel>{gwtest::add(p, m, "model")};
    ctx.grid = Ref<GridDef>{gwtest::add(p, gwtest::cluster_grid(), "grid")};
    ctx.variables = {"Primary"};

    auto grid_run = run_live(p, "kt3d", ctx);   // an earlier result that must not go stale
    REQUIRE(grid_run.outputs.size() == 1);
    const auto* g = p.get(Ref<Grid>{grid_run.outputs[0]});
    REQUIRE(g);
    CHECK(g->band_names == std::vector<std::string>{"estimate", "variance"});   // M9
    CHECK(g->band("variance") != nullptr);
    const auto* grec = p.get(Ref<RunRecord>{grid_run.run});
    REQUIRE(grec);
    bool note = false;
    for (const auto& n : grec->notes) note = note || n.find("std-dev convention: kt3d") != std::string::npos;
    CHECK(note);

    const Revision rev = p.revision_of(ds);
    const std::size_t ncols = p.get(Ref<Dataset>{ds})->columns.size();
    auto cv_run = run_live(p, "kt3d", ctx, json{{"koption", 1}}, {"koption"});
    CHECK(p.revision_of(ds) == rev);
    CHECK(p.get(Ref<Dataset>{ds})->columns.size() == ncols);
    CHECK_FALSE(p.is_stale(grid_run.outputs[0]));
    REQUIRE(cv_run.outputs.size() == 1);
    const auto* cv = p.get(Ref<CrossValidation>{cv_run.outputs[0]});
    REQUIRE(cv);
    CHECK(cv->rows.size() == 140);
    CHECK(cv->true_value[0] == p.get(Ref<Dataset>{ds})->column("Primary")->values[0]);
    std::size_t finite = 0;
    for (double e : cv->estimate) finite += std::isfinite(e) ? 1u : 0u;
    CHECK(finite > 100);
    CHECK(cv->mean_squared_error > 0.0);
    CHECK(p.name_of(cv_run.outputs[0]) == "Primary cross-validation (kt3d)");
}

TEST_CASE("live M1 / D-18 / M5: gslib.gamv lag centres, default direction, timeouts", "[gslib][live][M1]") {
    if (!gwtest::gslib_available("gamv")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    register_gslib_services(reg, live_env(), gwtest::schemas_dir());
    engines::register_vw_services(reg);
    auto gamv = reg.create<engines::IExperimentalEngine>(engines::ids::kGslibGamv);
    auto vw = reg.create<engines::IExperimentalEngine>(engines::ids::kDirectional);
    REQUIRE((gamv && vw));
    engines::ExpVarParams p;
    p.variables = {{"Primary", "Primary", Estimator::Semivariogram}};
    p.directions = {Direction3{0.0, 90.0, 50.0, 0.0, 90.0, 50.0}, Direction3{45.0, 22.5, 10.0, 0.0, 90.0, 50.0}};
    p.lag_spacing = 2.5;
    p.lag_tol = 1.25;
    p.nlags = 10;
    JobContext job;
    const Dataset ds = gwtest::cluster_dataset();
    auto a = gamv->compute(ds, p, job);
    auto b = vw->compute(ds, p, job);
    REQUIRE((a && b));
    CHECK(a->bin_layout == b->bin_layout);
    for (std::size_t d = 0; d < 2; ++d)
        for (const auto& la : a->curves[d].lags) {
            // vw.directional keeps empty bins; match by lag centre and compare the bin.
            const LagBin* lb = nullptr;
            for (const auto& x : b->curves[d].lags)
                if (std::abs(x.lag_center - la.lag_center) < 1e-9) lb = &x;
            INFO("direction " << d << " lag centre " << la.lag_center);
            REQUIRE(lb);
            CHECK(lb->pairs == la.pairs);
            CHECK(lb->mean_distance == Approx(la.mean_distance).margin(1e-3));
            CHECK(is_zero_lag(*lb) == is_zero_lag(la));
        }

    engines::ExpVarParams omni = p;
    omni.directions.clear();
    auto o = gamv->compute(ds, omni, job);
    REQUIRE(o.has_value());
    REQUIRE(o->curves.size() == 1);
    CHECK(o->curves[0].dir.az_tol == 90.0);

    // A run far longer than the 1 ms limit (20000 points: ~2e8 pairs) is killed at the first poll.
    Dataset big;
    big.name = "big";
    Column x{"x", {}}, y{"y", {}}, z{"Primary", {}};
    for (int i = 0; i < 20000; ++i) {
        x.values.push_back(std::fmod(i * 0.618033988749, 1.0) * 1000.0);
        y.values.push_back(std::fmod(i * 0.414213562373, 1.0) * 1000.0);
        z.values.push_back(std::sin(i * 0.01));
    }
    big.columns = {x, y, z};
    big.roles[ColumnRole::X] = {0};
    big.roles[ColumnRole::Y] = {1};
    big.roles[ColumnRole::Variable] = {2};
    engines::ExpVarParams bp = p;
    bp.lag_spacing = 50.0;
    bp.lag_tol = 25.0;
    GslibEnvironment slow = live_env();
    slow.timeout = std::chrono::milliseconds(1);
    engines::ServiceRegistry reg2;
    register_gslib_services(reg2, slow, gwtest::schemas_dir());
    auto t = reg2.create<engines::IExperimentalEngine>(engines::ids::kGslibGamv)->compute(big, bp, job);
    REQUIRE_FALSE(t.has_value());
    CHECK(detail_code(t.error()) == "gw.gslib.timeout");
}

// m8 integration (fix rounds A x C): the CrossValidation of a kt3d koption=1 run
// depends on the dataset parts kt3d reads, so a new column or weight set leaves
// it current and an edit of the variable makes it stale.
TEST_CASE("live m8: a kt3d CrossValidation has per-part dataset dependencies", "[gslib][live][H2][m8]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    BindingContext ctx;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    ctx.data = Ref<Dataset>{ds};
    VariogramModel m = gwtest::aniso_model();
    for (auto& s : m.structures) s.aniso.dip = 0.0;
    ctx.model = Ref<VariogramModel>{gwtest::add(p, m, "model")};
    ctx.grid = Ref<GridDef>{gwtest::add(p, gwtest::cluster_grid(), "grid")};
    ctx.variables = {"Primary"};
    auto cv_run = run_live(p, "kt3d", ctx, json{{"koption", 1}}, {"koption"});
    REQUIRE(cv_run.outputs.size() == 1);
    const ObjectId cv = cv_run.outputs[0];
    REQUIRE(p.get(Ref<CrossValidation>{cv}));
    const auto info = p.info(cv);
    REQUIRE(info.has_value());
    bool on_primary = false, whole_dataset = false;
    for (const auto& d : info->dependencies) {
        if (d.id != ds) continue;
        on_primary = on_primary || d.part == column_part("Primary");
        whole_dataset = whole_dataset || d.part.empty();
    }
    CHECK(on_primary);
    CHECK_FALSE(whole_dataset);

    Dataset d = *p.get(Ref<Dataset>{ds});   // declustering-like: a weight set and a new column
    d.weights.push_back(WeightSet{"w", std::vector<double>(d.row_count(), 1.0), std::nullopt});
    d.columns.push_back(Column{"extra", std::vector<double>(d.row_count(), 0.0)});
    REQUIRE(p.execute(replace_object(p, ds, ObjectValue{d})).has_value());
    CHECK_FALSE(p.is_stale(cv));

    Column* prim = nullptr;
    for (auto& c : d.columns)
        if (c.name == "Primary") prim = &c;
    REQUIRE(prim);
    prim->values[0] += 1.0;
    REQUIRE(p.execute(replace_object(p, ds, ObjectValue{d})).has_value());
    CHECK(p.is_stale(cv));
}
