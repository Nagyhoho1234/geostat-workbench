// Fix round B (engine requests): one request type for native and GSLIB
// estimators/simulators, one "search from model" rule, the modelling settings
// in the Project (sill policy, fold error nugget, seed mode, std-dev and angle
// conventions), and the record/re-run path of service-based GSLIB runs.
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/engines/search.hpp"
#include "gw/model/persistence.hpp"

#include <nlohmann/json.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>

using Catch::Approx;
using namespace gw;
namespace fs = std::filesystem;

namespace {

// The build's GSLIB executables (as the other live tests): the default
// directory otherwise depends on QCoreApplication::applicationDirPath().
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

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 11;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 40.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 5000)) * 40.0);
        v.values.push_back(1.0 + 2.0 * hash01(static_cast<std::uint64_t>(i + 77)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

Structure structure(StructureType t, double sill, double length, double azimuth = 0.0, double anis1 = 1.0) {
    Structure s;
    s.type = t;
    s.sill = sill;
    s.length = length;
    s.aniso.azimuth = azimuth;
    s.aniso.anis1 = anis1;
    return s;
}

VariogramModel sph(double sill, double range, double nugget_error = 0.0, double nugget_micro = 0.0) {
    VariogramModel m;
    m.nugget_error = nugget_error;
    m.nugget_micro = nugget_micro;
    m.structures = {structure(StructureType::Spherical, sill, range)};
    return m;
}

GridDef grid(int n, double size) {
    GridDef g;
    g.nx = g.ny = n;
    g.xmn = g.ymn = size / 2;
    g.xsiz = g.ysiz = size;
    return g;
}

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds, model, grid_id;
    app::Executor exec;
    explicit Fixture(VariogramModel m = sph(1.0, 15.0)) {
        app::register_all_services(reg);
        ds = ObjectId::generate();
        model = ObjectId::generate();
        grid_id = ObjectId::generate();
        REQUIRE(p.execute(add_object(p, ds, ObjectValue{points(50)}, "pts")).has_value());
        REQUIRE(p.execute(add_object(p, model, ObjectValue{std::move(m)}, "m")).has_value());
        REQUIRE(p.execute(add_object(p, grid_id, ObjectValue{grid(8, 5.0)}, "g")).has_value());
        exec = [this](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    }
    app::SimJob sgsim(std::string service = std::string(engines::ids::kSgsim)) const {
        app::SimJob j;
        j.dataset = ds;
        j.grid = grid_id;
        j.model = model;
        j.variable = "v";
        j.service = std::move(service);
        j.params.realizations = 1;
        j.params.seed = 69069;
        j.params.kriging.search.max_data = 12;
        app::apply_project_settings(p, j.params);
        (void)app::fill_search_from_model(j.params.kriging.search, *p.get(Ref<VariogramModel>{model}));
        return j;
    }
    app::KrigeJob krige(std::string service) const {
        app::KrigeJob j;
        j.dataset = ds;
        j.model = model;
        j.grid = grid_id;
        j.variable = "v";
        j.service = std::move(service);
        j.params.search.max_data = 12;
        app::apply_project_settings(p, j.params);
        (void)app::fill_search_from_model(j.params.search, *p.get(Ref<VariogramModel>{model}));
        return j;
    }
};

bool has_note(const std::vector<std::string>& notes, std::string_view what) {
    for (const auto& n : notes)
        if (n.find(what) != std::string::npos) return true;
    return false;
}

fs::path scratch(const char* name) {
    const fs::path d = fs::temp_directory_path() / "gw_fix_b" / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

}  // namespace

// ---- services M6: one "search from model" rule ----------------------------------------------

TEST_CASE("search from model: the longest bounded structure, unbounded and NaN skipped", "[fix_b][search]") {
    VariogramModel m;
    // A power structure first (practical range NaN/unbounded) used to give NaN radii in the GUI copy.
    m.structures = {structure(StructureType::Power, 0.1, 1.0), structure(StructureType::Spherical, 0.5, 10.0, 30.0, 0.5),
                    structure(StructureType::Spherical, 0.4, 25.0, 60.0, 0.4)};
    const auto s = engines::search_from_model(m);
    REQUIRE(s.bounded);
    CHECK(s.radii[0] == Approx(25.0));
    CHECK(s.radii[1] == Approx(10.0));
    CHECK(s.angles[0] == Approx(60.0));
    for (double r : s.radii) CHECK(std::isfinite(r));

    engines::SearchParams sp;
    sp.radii = {7.0, 0.0, 0.0};
    sp.angles = {11.0, 0.0, 0.0};
    CHECK(engines::fill_search_from_model(sp, m, /*keep_angles=*/true).empty());
    CHECK(sp.radii[0] == 7.0);   // given radius kept
    CHECK(sp.radii[1] == Approx(10.0));
    CHECK(sp.angles[0] == 11.0);   // kept on request (gwb --search-angles)
    (void)engines::fill_search_from_model(sp, m);
    CHECK(sp.angles[0] == Approx(60.0));

    VariogramModel unbounded;
    unbounded.structures = {structure(StructureType::Power, 1.0, 1.0)};
    engines::SearchParams su;
    CHECK_FALSE(engines::fill_search_from_model(su, unbounded).empty());   // a note, no NaN radius
    for (double r : su.radii) CHECK_FALSE(std::isnan(r));

    // Indicator models (SISIM): the longest over every model, as the GSLIB binder.
    const VariogramModel a = sph(0.2, 6.0), b = sph(0.2, 18.0);
    const VariogramModel* both[] = {&a, &b};
    CHECK(engines::search_from_models(both).radii[0] == Approx(18.0));
}

// ---- UI H5: sill policy and error nugget, one rule for native and GSLIB sgsim ----------------

TEST_CASE("normal-score policy: require refuses, rescale rescales with a note, as-is warns", "[fix_b][policy]") {
    std::vector<std::string> notes;
    const VariogramModel two = sph(1.5, 10.0, 0.0, 0.5);
    auto req = engines::apply_normal_score_policy(two, SillPolicy::Require, false, notes);
    REQUIRE_FALSE(req.has_value());
    CHECK(req.error().message.find("sill") != std::string::npos);
    notes.clear();
    auto res = engines::apply_normal_score_policy(two, SillPolicy::Rescale, false, notes);
    REQUIRE(res.has_value());
    CHECK(res->total_sill() == Approx(1.0));
    CHECK(res->nugget_micro == Approx(0.25));
    CHECK(has_note(notes, "approximation"));
    notes.clear();
    auto asis = engines::apply_normal_score_policy(two, SillPolicy::AsIs, false, notes);
    REQUIRE(asis.has_value());
    CHECK(asis->total_sill() == Approx(2.0));
    CHECK(has_note(notes, "warning"));

    const VariogramModel err = sph(0.8, 10.0, 0.2);
    notes.clear();
    CHECK_FALSE(engines::apply_normal_score_policy(err, SillPolicy::Require, false, notes).has_value());
    notes.clear();
    auto folded = engines::apply_normal_score_policy(err, SillPolicy::Require, true, notes);
    REQUIRE(folded.has_value());
    CHECK(folded->nugget_error == 0.0);
    CHECK(folded->nugget_micro == Approx(0.2));
}

TEST_CASE("native sgsim applies the project's sill policy (it used the sills as given)", "[fix_b][policy][sgsim]") {
    Fixture f(sph(1.5, 15.0, 0.0, 0.5));
    JobContext ctx;
    auto refused = app::run_simulation(f.p, f.reg, f.sgsim(), f.exec, ctx);
    CHECK_FALSE(refused.ok);
    CHECK(refused.message.find("sill") != std::string::npos);

    auto st = f.p.settings();
    st.sill_policy = SillPolicy::Rescale;
    f.p.set_settings(st);
    auto ok = app::run_simulation(f.p, f.reg, f.sgsim(), f.exec, ctx);
    REQUIRE(ok.ok);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*ok.run});
    CHECK(rec->parameters.at("sill_policy") == "rescale");
    CHECK(has_note(rec->notes, "approximation"));

    // An error nugget is refused unless folded, as GSLIB sgsim.
    Fixture e(sph(0.8, 15.0, 0.2));
    auto no_fold = app::run_simulation(e.p, e.reg, e.sgsim(), e.exec, ctx);
    CHECK_FALSE(no_fold.ok);
    auto s2 = e.p.settings();
    s2.fold_error_nugget = true;
    e.p.set_settings(s2);
    CHECK(app::run_simulation(e.p, e.reg, e.sgsim(), e.exec, ctx).ok);
}

// ---- UI H5 / M3 / L4: settings in the Project, saved, migrated, reset ------------------------

TEST_CASE("modelling settings: saved in .gwproj, defaults for old projects and new projects", "[fix_b][settings]") {
    Project p;
    CHECK(p.settings() == ModellingSettings{});
    ModellingSettings st;
    st.sill_policy = SillPolicy::AsIs;
    st.fold_error_nugget = true;
    st.fixed_seed = 4242;
    st.variance_includes_error_nugget = false;
    st.azimuth_angles = true;
    int events = 0;
    const auto token = p.subscribe([&](std::span<const ChangeEvent> es) {
        for (const auto& e : es) events += e.change == ChangeKind::SettingsChanged ? 1 : 0;
    });
    p.set_settings(st);
    CHECK(events == 1);
    CHECK(p.is_dirty());
    p.unsubscribe(token);
    CHECK(p.draw_seed() == 4242);
    CHECK(p.draw_seed() == 4242);   // fixed: the same seed every run

    const fs::path dir = scratch("settings") / "s.gwproj";
    REQUIRE(p.save_as(dir).has_value());
    auto back = Project::open(dir);
    REQUIRE(back.has_value());
    CHECK(back->settings() == st);

    // A version-1 project.json written before the key existed opens with the defaults.
    const fs::path pj = dir / "project.json";
    nlohmann::json j;
    {
        std::ifstream in(pj);
        in >> j;
    }
    REQUIRE(j.contains("settings"));
    j.erase("settings");
    {
        std::ofstream out(pj, std::ios::trunc);
        out << j.dump(2);
    }
    auto old = Project::open(dir);
    REQUIRE(old.has_value());
    CHECK(old->settings() == ModellingSettings{});

    // A bad value is a decode error, not a silent default.
    j["settings"] = {{"sill_policy", "sometimes"}};
    {
        std::ofstream out(pj, std::ios::trunc);
        out << j.dump(2);
    }
    CHECK_FALSE(Project::open(dir).has_value());

    // Seed sequence when no fixed seed.
    Project q;
    const auto s1 = q.draw_seed(), s2 = q.draw_seed();
    CHECK(s1 != s2);
}

TEST_CASE("apply_project_settings: one source for convention, fold and sill policy", "[fix_b][settings]") {
    Project p;
    ModellingSettings st;
    st.variance_includes_error_nugget = false;
    st.fold_error_nugget = true;
    st.sill_policy = SillPolicy::Rescale;
    p.set_settings(st);
    engines::KrigeParams kp;
    app::apply_project_settings(p, kp);
    CHECK_FALSE(kp.variance_includes_error_nugget);
    CHECK(kp.fold_error_nugget);
    engines::SimParams sp;
    app::apply_project_settings(p, sp);
    CHECK(sp.sill_policy == SillPolicy::Rescale);
    CHECK(sp.kriging.fold_error_nugget);
}

// ---- services H3 / data D-02: GSLIB services behind the native request types ------------------

TEST_CASE("gslib services are registered as estimator and simulators", "[fix_b][gslib]") {
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    if (!app::have_gslib_services()) SKIP("built without gw_gslib");
    CHECK(reg.info(engines::ids::kGslibKt3d).has_value());
    CHECK(reg.info(engines::ids::kGslibSgsim).has_value());
    CHECK(reg.info(engines::ids::kGslibSisim).has_value());
    CHECK(reg.create<engines::IEstimator>(engines::ids::kGslibKt3d) != nullptr);
    CHECK(reg.create<engines::ISimulator>(engines::ids::kGslibSgsim) != nullptr);
}

TEST_CASE("gslib.kt3d refuses what kt3d cannot do, visibly", "[fix_b][gslib][kt3d]") {
    Fixture f;
    if (!app::service_runnable(f.reg, engines::ids::kGslibKt3d)) SKIP("GSLIB kt3d not available");
    auto job = f.krige(std::string(engines::ids::kGslibKt3d));
    job.params.type = engines::KrigeParams::Type::ExternalDrift;
    job.params.external_drift_variable = "v";
    JobContext ctx;
    auto r = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.message.empty());
}

TEST_CASE("gslib.kt3d honours the request's search radii and records the par file", "[fix_b][gslib][kt3d]") {
    Fixture f;
    if (!app::service_runnable(f.reg, engines::ids::kGslibKt3d)) SKIP("GSLIB kt3d not available");
    auto job = f.krige(std::string(engines::ids::kGslibKt3d));
    job.params.search.radii = {9.0, 6.0, 9.0};
    job.params.search.angles = {30.0, 0.0, 0.0};
    job.params.search.max_per_octant = 3;
    JobContext ctx;
    auto r = app::commit_native(f.p, job.service, app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    REQUIRE(r.ok);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
    CHECK(rec->operation == "gslib.kt3d");
    CHECK(rec->backend == RunRecord::Backend::Gslib);
    CHECK(rec->parameters.at("service") == "gslib.kt3d");
    const auto& g = rec->parameters.at("gslib");
    CHECK(g.at("radius").get<double>() == Approx(9.0));
    CHECK(g.at("radius1").get<double>() == Approx(6.0));
    CHECK(g.at("sang1").get<double>() == Approx(30.0));
    CHECK(g.at("noct").get<int>() == 3);
    CHECK(g.at("ndmax").get<int>() == 12);
    CHECK(rec->par_text.find("kt3d") != std::string::npos);
    const Grid* out = f.p.get(Ref<Grid>{r.outputs.front()});
    REQUIRE(out);
    CHECK(out->band("estimate") != nullptr);
    CHECK(out->band("variance") != nullptr);

    // The record is a request: re-run goes through the same service (services M10/gwb parity).
    auto plan = app::plan_rerun(f.p, f.reg, *r.run);
    CHECK(plan.kind == app::RerunKind::NativeKrige);
    auto back = app::krige_job_from_run(*rec);
    REQUIRE(back.has_value());
    CHECK(back->service == "gslib.kt3d");
    CHECK(back->params.search.radii[0] == Approx(9.0));
}

TEST_CASE("gslib.sgsim runs the native request; the same sill policy applies", "[fix_b][gslib][sgsim]") {
    Fixture f(sph(1.5, 15.0, 0.0, 0.5));
    if (!app::service_runnable(f.reg, engines::ids::kGslibSgsim)) SKIP("GSLIB sgsim not available");
    JobContext ctx;
    auto refused = app::run_simulation(f.p, f.reg, f.sgsim(std::string(engines::ids::kGslibSgsim)), f.exec, ctx);
    CHECK_FALSE(refused.ok);
    auto st = f.p.settings();
    st.sill_policy = SillPolicy::Rescale;
    f.p.set_settings(st);
    auto job = f.sgsim(std::string(engines::ids::kGslibSgsim));
    job.params.realizations = 2;
    job.params.kriging.search.radii = {12.0, 8.0, 12.0};
    auto ok = app::run_simulation(f.p, f.reg, job, f.exec, ctx);
    INFO(ok.message);
    REQUIRE(ok.ok);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*ok.run});
    CHECK(rec->backend == RunRecord::Backend::Gslib);
    CHECK(rec->parameters.at("gslib").at("nsim").get<int>() == 2);
    CHECK(rec->parameters.at("gslib").at("radius").get<double>() == Approx(12.0));
    CHECK(has_note(rec->notes, "approximation"));
    const GridStack* stack = f.p.get(Ref<GridStack>{ok.outputs.front()});
    REQUIRE(stack);
    CHECK(stack->realizations() == 2);
    CHECK(app::plan_rerun(f.p, f.reg, *ok.run).kind == app::RerunKind::NativeSimulation);
}
