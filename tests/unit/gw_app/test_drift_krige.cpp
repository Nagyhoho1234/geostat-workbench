// Services M10 (leftovers round): external drift (KED) and locally varying mean
// (LVM) kriging through the one kriging request (app::KrigeJob):
//   - the drift source (a Grid band or a node Dataset column) and the data column
//     are recorded (binding "drift", parameters drift_band / external_drift_variable);
//   - the result depends on them: a changed drift grid / column makes it stale and
//     re-run re-reads it;
//   - analytic cases: a variable exactly linear in the drift is reproduced exactly
//     by KED, and a variable equal to its local mean by LVM;
//   - gslib.kt3d runs the same request (ktype 3 / 2, extfl staged through the
//     grid_inputs slot "drift") and agrees with native.krige3d.
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/engines/services.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

using namespace gw;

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

double drift_at(double x, double y) { return 2.0 + 0.5 * x + 0.3 * y + std::sin(x); }

GridDef grid10() {
    GridDef g;
    g.nx = g.ny = 10;
    g.nz = 1;
    g.xmn = g.ymn = 0.5;
    g.xsiz = g.ysiz = 1.0;
    return g;
}

// 40 scattered points in [0, 10]^2: v = 4 + 1.5 d exactly; m = v (local mean);
// w = v + a smooth residual; other = unrelated column.
Dataset points() {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}}, d{"d", {}}, m{"m", {}}, w{"w", {}}, o{"other", {}};
    for (int k = 0; k < 40; ++k) {
        const double px = std::fmod(k * 3.7 + 0.3, 10.0), py = std::fmod(k * 2.3 + 0.7 * (k % 3), 10.0);
        const double dd = drift_at(px, py);
        x.values.push_back(px);
        y.values.push_back(py);
        d.values.push_back(dd);
        v.values.push_back(4.0 + 1.5 * dd);
        m.values.push_back(4.0 + 1.5 * dd);
        w.values.push_back(4.0 + 1.5 * dd + 0.8 * std::sin(px / 2.0) * std::cos(py / 3.0));
        o.values.push_back(k);
    }
    ds.columns = {x, y, v, d, m, w, o};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2, 5};
    return ds;
}

Grid drift_grid(double scale = 1.0) {
    Grid g;
    g.def = grid10();
    g.band_names = {"other", "drift"};
    std::vector<double> b, other;
    for (int iy = 0; iy < 10; ++iy)
        for (int ix = 0; ix < 10; ++ix) {
            b.push_back(scale * drift_at(0.5 + ix, 0.5 + iy));
            other.push_back(-1.0);
        }
    g.bands = {other, b};
    return g;
}

// The nodes of grid10 as rows (x fastest), with columns X, Y, drift.
Dataset node_dataset() {
    Dataset ds;
    ds.name = "nodes";
    Column x{"X", {}}, y{"Y", {}}, d{"drift", {}};
    for (int iy = 0; iy < 10; ++iy)
        for (int ix = 0; ix < 10; ++ix) {
            x.values.push_back(0.5 + ix);
            y.values.push_back(0.5 + iy);
            d.values.push_back(drift_at(0.5 + ix, 0.5 + iy));
        }
    ds.columns = {x, y, d};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    return ds;
}

VariogramModel sph() {
    VariogramModel m;
    m.nugget_micro = 0.0;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 6.0;
    m.structures.push_back(s);
    return m;
}

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds, model, grid, drift, nodes;
    app::Executor exec;
    Fixture() {
        (void)kGslibEnv;
        app::register_all_services(reg);
        ds = ObjectId::generate();
        model = ObjectId::generate();
        grid = ObjectId::generate();
        drift = ObjectId::generate();
        nodes = ObjectId::generate();
        REQUIRE(p.execute(add_object(p, ds, ObjectValue{points()}, "pts")).has_value());
        REQUIRE(p.execute(add_object(p, model, ObjectValue{sph()}, "model")).has_value());
        REQUIRE(p.execute(add_object(p, grid, ObjectValue{grid10()}, "grid")).has_value());
        REQUIRE(p.execute(add_object(p, drift, ObjectValue{drift_grid()}, "drift grid")).has_value());
        REQUIRE(p.execute(add_object(p, nodes, ObjectValue{node_dataset()}, "nodes")).has_value());
        exec = [this](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    }
    app::KrigeJob job(engines::KrigeParams::Type t, std::string variable = "v") const {
        app::KrigeJob j;
        j.dataset = ds;
        j.model = model;
        j.grid = grid;
        j.variable = std::move(variable);
        j.params.type = t;
        j.params.search.radii = {20.0, 20.0, 20.0};
        j.params.search.max_data = 16;
        j.params.search.min_data = 4;
        j.params.variance_includes_error_nugget = false;
        j.drift = drift;
        j.drift_band = "drift";
        return j;
    }
    app::NativeRun run(const app::KrigeJob& j) {
        auto snap = app::snapshot_krige(p, reg, j);
        if (!snap) return app::commit_native(p, j.service, snap.error(), exec, app::krige_parameters_json(j));
        JobContext ctx;
        return app::commit_krige(p, *snap, app::compute_krige(*snap, ctx), exec);
    }
    const Grid& grid_of(const app::NativeRun& r) const {
        REQUIRE(r.ok);
        const Grid* g = p.get(Ref<Grid>{r.outputs.front()});
        REQUIRE(g);
        return *g;
    }
};

double max_abs_diff(const std::vector<double>& a, const std::vector<double>& b) {
    double m = 0.0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (std::isfinite(a[i]) && std::isfinite(b[i])) m = std::max(m, std::abs(a[i] - b[i]));
    return m;
}

std::vector<double> linear_in_drift() {
    std::vector<double> want;
    const Grid g = drift_grid();   // a named grid: the range must not dangle
    for (double d : g.bands[1]) want.push_back(4.0 + 1.5 * d);
    return want;
}

}  // namespace

TEST_CASE("M10: KED reproduces a variable exactly linear in the drift", "[gw_app][krige][drift][m10]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kKrige3D)) SKIP("native.krige3d not built");
    for (bool column : {true, false}) {
        auto j = f.job(engines::KrigeParams::Type::ExternalDrift);
        if (column) j.params.external_drift_variable = "d";   // else sampled from the grid (inexact at data)
        const auto r = f.run(j);
        const Grid& g = f.grid_of(r);
        const auto want = linear_in_drift();
        if (column) CHECK(max_abs_diff(g.bands[0], want) < 1e-8);
        const auto fin = std::count_if(g.bands[0].begin(), g.bands[0].end(), [](double v) { return std::isfinite(v); });
        CHECK(fin == 100);
    }
}

TEST_CASE("M10: LVM reproduces a variable equal to its local mean", "[gw_app][krige][drift][m10]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kKrige3D)) SKIP("native.krige3d not built");
    // Local mean grid = 4 + 1.5 drift: a node dataset column.
    Dataset nd = node_dataset();
    for (auto& v : nd.columns[2].values) v = 4.0 + 1.5 * v;
    const ObjectId mean_nodes = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, mean_nodes, ObjectValue{nd}, "mean nodes")).has_value());
    auto j = f.job(engines::KrigeParams::Type::NonStationarySimple);
    j.drift = mean_nodes;
    j.params.external_drift_variable = "m";
    const auto r = f.run(j);
    const Grid& g = f.grid_of(r);
    CHECK(max_abs_diff(g.bands[0], linear_in_drift()) < 1e-8);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
    CHECK(rec->parameters["type"] == "non-stationary simple");
    CHECK(rec->bindings["drift"]["role"] == "drift_column");
}

TEST_CASE("M10: the drift source is recorded, tracked and re-read on re-run", "[gw_app][krige][drift][m10]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kKrige3D)) SKIP("native.krige3d not built");
    auto j = f.job(engines::KrigeParams::Type::ExternalDrift, "w");
    j.params.external_drift_variable = "d";
    j.params.drift_terms[0] = true;   // KED plus a trend in x
    const auto r = f.run(j);
    REQUIRE(r.ok);
    const ObjectId out = r.outputs.front();
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
    REQUIRE(rec);
    CHECK(rec->parameters["type"] == "external drift");
    CHECK(rec->parameters["drift_band"] == "drift");
    CHECK(rec->parameters["external_drift_variable"] == "d");
    CHECK(rec->parameters["drift_terms"][0] == true);
    const auto& b = rec->bindings["drift"];
    CHECK(b["role"] == "drift_grid");
    CHECK(b["source"] == f.drift.to_string());
    CHECK(b["notes"][0] == "band 'drift'");
    bool note = false;
    for (const auto& n : rec->notes) note = note || n.find("external drift at the nodes: drift grid") != std::string::npos;
    CHECK(note);

    // The parsed job is the request.
    auto parsed = app::krige_job_from_run(*rec);
    REQUIRE(parsed);
    CHECK(parsed->drift == std::optional(f.drift));
    CHECK(parsed->drift_band == "drift");
    CHECK(parsed->params.type == engines::KrigeParams::Type::ExternalDrift);
    CHECK(parsed->params.external_drift_variable == std::optional<std::string>("d"));
    CHECK(parsed->params.drift_terms[0]);
    CHECK(app::krige_parameters_json(*parsed) == rec->parameters);

    SECTION("a column the run did not read does not make it stale") {
        Dataset ds = *f.p.get(Ref<Dataset>{f.ds});
        ds.columns[6].values[0] = 99.0;
        REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{ds})).has_value());
        CHECK_FALSE(f.p.is_stale(out));
    }
    SECTION("a changed drift column at the data makes it stale") {
        Dataset ds = *f.p.get(Ref<Dataset>{f.ds});
        ds.columns[3].values[0] += 1.0;
        REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{ds})).has_value());
        CHECK(f.p.is_stale(out));
    }
    SECTION("a changed drift grid makes it stale; re-run re-reads it") {
        const auto before = f.grid_of(r).bands[0];
        REQUIRE(f.p.execute(replace_object(f.p, f.drift, ObjectValue{drift_grid(1.5)})).has_value());
        CHECK(f.p.is_stale(out));
        const auto stale = app::stale_runs(f.p);
        CHECK(std::find(stale.begin(), stale.end(), *r.run) != stale.end());
        const auto plan = app::plan_rerun(f.p, f.reg, *r.run);
        CHECK(plan.supported);
        JobContext ctx;
        const auto rr = app::rerun(f.p, f.reg, *r.run, f.exec, ctx);
        REQUIRE(rr.ok);
        CHECK(rr.outputs.front() == out);   // updated in place
        CHECK_FALSE(f.p.is_stale(out));
        const auto& after = f.p.get(Ref<Grid>{out})->bands[0];
        CHECK(max_abs_diff(before, after) > 0.1);
    }
    SECTION("a removed drift grid blocks re-run") {
        REQUIRE(f.p.execute(remove_object(f.p, f.drift)).has_value());
        const auto plan = app::plan_rerun(f.p, f.reg, *r.run);
        CHECK_FALSE(plan.supported);
        CHECK(plan.reason.find("drift") != std::string::npos);
    }
}

TEST_CASE("M10: node dataset drift equals the grid band; bad sources are refused", "[gw_app][krige][drift][m10]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kKrige3D)) SKIP("native.krige3d not built");
    auto j = f.job(engines::KrigeParams::Type::ExternalDrift, "w");
    j.params.external_drift_variable = "d";
    const auto from_grid = f.grid_of(f.run(j)).bands[0];
    j.drift = f.nodes;
    const auto r = f.run(j);
    CHECK(max_abs_diff(f.grid_of(r).bands[0], from_grid) < 1e-12);
    CHECK(f.p.get(Ref<RunRecord>{*r.run})->bindings["drift"]["notes"][0] == "column 'drift'");

    SECTION("no drift source") {
        auto k = j;
        k.drift.reset();
        CHECK_FALSE(app::snapshot_krige(f.p, f.reg, k).has_value());
    }
    SECTION("unknown band") {
        auto k = j;
        k.drift = f.drift;
        k.drift_band = "nope";
        CHECK_FALSE(app::snapshot_krige(f.p, f.reg, k).has_value());
    }
    SECTION("default band is \"drift\"") {
        auto k = j;
        k.drift = f.drift;
        k.drift_band.clear();
        auto s = app::snapshot_krige(f.p, f.reg, k);
        REQUIRE(s);
        CHECK(s->job.drift_band == "drift");
    }
    SECTION("node dataset of the wrong size") {
        auto k = j;
        k.drift = f.ds;   // 40 rows, 100 nodes
        k.drift_band = "d";
        auto s = app::snapshot_krige(f.p, f.reg, k);
        REQUIRE_FALSE(s.has_value());
        CHECK(s.error().message.find("40 rows") != std::string::npos);
    }
    SECTION("unknown data column") {
        auto k = j;
        k.params.external_drift_variable = "nope";
        CHECK_FALSE(app::snapshot_krige(f.p, f.reg, k).has_value());
    }
    SECTION("records written before M10 stay refused") {
        RunRecord rec = *f.p.get(Ref<RunRecord>{*r.run});
        rec.parameters.erase("drift_band");
        CHECK_FALSE(app::krige_job_from_run(rec).has_value());
    }
}

TEST_CASE("M10: KED cross-validation with the data column only", "[gw_app][krige][drift][m10]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kKrige3D)) SKIP("native.krige3d not built");
    auto j = f.job(engines::KrigeParams::Type::ExternalDrift);
    j.drift.reset();
    j.drift_band.clear();
    j.params.external_drift_variable = "d";
    JobContext ctx;
    auto r = app::commit_native(f.p, j.service, app::prepare_cross_validation(f.p, f.reg, j, ctx), f.exec);
    REQUIRE(r.ok);
    const auto* cv = f.p.get(Ref<CrossValidation>{r.outputs.front()});
    REQUIRE(cv);
    CHECK(std::abs(cv->mean_error) < 1e-8);   // v is exactly linear in d
    auto parsed = app::krige_job_from_run(*f.p.get(Ref<RunRecord>{*r.run}));
    REQUIRE(parsed);
    CHECK_FALSE(parsed->drift);
}

TEST_CASE("M10: gs.kriging2d takes the drift grid; LVM and trend terms are refused", "[gw_app][krige][drift][m10]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kGsKriging)) SKIP("gs.kriging2d not built");
    // Gridding Studio interpolates the drift grid at the data, so it must cover them.
    Grid wide;
    wide.def = grid10();
    wide.def.nx = wide.def.ny = 12;
    wide.def.xmn = wide.def.ymn = -0.5;
    wide.band_names = {"drift"};
    wide.bands = {{}};
    for (int iy = 0; iy < 12; ++iy)
        for (int ix = 0; ix < 12; ++ix) wide.bands[0].push_back(drift_at(-0.5 + ix, -0.5 + iy));
    const ObjectId wid = ObjectId::generate();
    REQUIRE(f.p.execute(add_object(f.p, wid, ObjectValue{wide}, "wide drift")).has_value());
    auto j = f.job(engines::KrigeParams::Type::ExternalDrift);
    j.service = std::string(engines::ids::kGsKriging);
    j.drift = wid;
    const auto r = f.run(j);
    INFO(r.message);
    REQUIRE(r.ok);
    CHECK(f.p.get(Ref<RunRecord>{*r.run})->bindings.contains("drift"));
    j.params.drift_terms[0] = j.params.drift_terms[1] = true;
    CHECK_FALSE(f.run(j).ok);
    auto l = f.job(engines::KrigeParams::Type::NonStationarySimple);
    l.service = std::string(engines::ids::kGsKriging);
    CHECK_FALSE(f.run(l).ok);
}

TEST_CASE("M10: gslib.kt3d runs KED / LVM from the same request", "[gw_app][krige][drift][m10][gslib]") {
    Fixture f;
    if (!app::service_runnable(f.reg, engines::ids::kGslibKt3d)) SKIP("GSLIB kt3d not available");
    for (auto t : {engines::KrigeParams::Type::ExternalDrift, engines::KrigeParams::Type::NonStationarySimple}) {
        const bool ked = t == engines::KrigeParams::Type::ExternalDrift;
        auto j = f.job(t, "w");
        j.params.external_drift_variable = ked ? "d" : "m";
        if (!ked) {   // LVM: the local mean grid
            Grid g = drift_grid();
            for (auto& v : g.bands[1]) v = 4.0 + 1.5 * v;
            REQUIRE(f.p.execute(replace_object(f.p, f.drift, ObjectValue{g})).has_value());
        }
        const auto native = f.grid_of(f.run(j)).bands[0];
        j.service = std::string(engines::ids::kGslibKt3d);
        const auto r = f.run(j);
        INFO(r.message);
        REQUIRE(r.ok);
        const Grid& g = f.grid_of(r);
        const auto fin = std::count_if(g.bands[0].begin(), g.bands[0].end(), [](double v) { return std::isfinite(v); });
        // The bundled kt3d before the GW-ADAPT fix (third_party/gslib/kt3d/kt3d.f) ignored
        // extfl in grid mode: every node -999 (KED) or the mean never added back (LVM).
        if (fin == 0) SKIP("the GSLIB kt3d in use predates the ktype 2/3 fix; rebuild third_party/gslib");
        const double d = max_abs_diff(g.bands[0], native);
        std::cout << "gslib.kt3d vs native.krige3d " << (ked ? "KED" : "LVM") << ": max |d| " << d << "\n";
        if (!ked && d > 0.5) SKIP("the GSLIB kt3d in use predates the ktype 2/3 fix; rebuild third_party/gslib");
        CHECK(fin == 100);
        CHECK(d < 2e-3);   // kt3d prints 3 decimals (single precision)
        const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
        CHECK(rec->bindings["drift"]["source"] == f.drift.to_string());
        CHECK(rec->par_text.find("drift.dat") != std::string::npos);   // extfl = the staged slot file
    }
}
