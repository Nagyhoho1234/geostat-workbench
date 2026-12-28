// Live regression tests for the Neon review fix round (n1): real GSLIB
// executables (skipped when they are absent).
#include "gslib_test_support.hpp"

#include "gw/gslib/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <limits>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

RunResult run_live(Project& p, const BindingContext& ctx, const std::string& program, json user,
                   std::set<std::string> pins = {}) {
    auto op = gwtest::op(program);
    auto b = Binder{}.bind(op, ctx, p, std::move(user), std::move(pins));
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    return std::move(*r);
}

const std::vector<double>& estimate_of(const Project& p, const RunResult& r) {
    REQUIRE(r.state == RunRecord::State::Succeeded);
    REQUIRE_FALSE(r.outputs.empty());
    const Grid* g = p.get(Ref<Grid>{r.outputs.front()});
    REQUIRE(g);
    const auto* est = g->band("estimate");
    REQUIRE(est);
    return *est;
}

}  // namespace

TEST_CASE("live N-12: kt3d with drift and an unlimited search estimates every node", "[gslib][live][neon]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    BindingContext ctx;
    ctx.data = Ref<Dataset>{gwtest::add(p, gwtest::cluster_dataset(), "cluster")};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, gwtest::unit_sill_model(), "unit")};
    GridDef g;
    g.nx = 10;
    g.ny = 10;
    g.xmn = 2.5;
    g.ymn = 2.5;
    g.xsiz = g.ysiz = 5.0;
    ctx.grid = Ref<GridDef>{gwtest::add(p, g, "grid 10x10")};
    ctx.session_search = SessionSearch{};   // 1e21 radii
    auto r = run_live(p, ctx, "kt3d", json{{"ktype", 1}, {"idrif1", 1}, {"idrif2", 1}, {"ndmax", 16}});
    const auto& est = estimate_of(p, r);
    REQUIRE(est.size() == 100);
    for (double v : est) CHECK(std::isfinite(v));
}

TEST_CASE("live N-43: srchsupr keeps data inside a search ellipsoid whose minor radius is longer", "[gslib][live][neon]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    Dataset d;
    d.name = "one";
    d.columns = {Column{"X", {15.0, -15.0, 0.0}}, Column{"Y", {0.0, 0.0, 40.0}}, Column{"V", {5.0, 5.0, 9.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    BindingContext ctx;
    ctx.data = Ref<Dataset>{gwtest::add(p, d, "one")};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, gwtest::unit_sill_model(), "unit")};
    GridDef g;
    g.nx = 1;
    g.ny = 1;
    g.xmn = 0.0;
    g.ymn = 0.0;
    ctx.grid = Ref<GridDef>{gwtest::add(p, g, "one cell")};
    // Pinned: radius 10 along sang1 0 (north), radius1 20 (east). The data at
    // (+-15, 0) are inside the ellipse (OK needs two); the one at (0, 40) is not.
    const json user{{"ktype", 1}, {"ndmin", 1}, {"radius", 10.0}, {"radius1", 20.0}, {"radius2", 10.0},
                    {"sang1", 0.0}, {"sang2", 0.0}, {"sang3", 0.0}};
    auto r = run_live(p, ctx, "kt3d", user, {"radius", "radius1", "radius2", "sang1", "sang2", "sang3"});
    const auto& est = estimate_of(p, r);
    REQUIRE(est.size() == 1);
    INFO("workdir " << r.workdir.generic_string());
    CHECK(est[0] == Approx(5.0));
}

TEST_CASE("live N-42: gslib.gamv clamps tmax so missing values (1e30) stay trimmed", "[gslib][live][neon]") {
    if (!gwtest::gslib_available("gamv")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    auto engine = reg.create<engines::IExperimentalEngine>(engines::ids::kGslibGamv);
    REQUIRE(engine);
    Dataset ds = gwtest::cluster_dataset();
    const auto prim = *ds.column_index("Primary");
    ds.columns[prim].values[3] = std::numeric_limits<double>::quiet_NaN();
    engines::ExpVarParams p;
    p.variables = {{"Primary", "Primary", Estimator::Semivariogram}};
    p.lag_spacing = 5.0;
    p.lag_tol = 2.5;
    p.nlags = 5;
    JobContext job;
    auto ref = engine->compute(ds, p, job);
    REQUIRE(ref.has_value());
    p.tmax = 1e31;
    auto wide = engine->compute(ds, p, job);
    REQUIRE(wide.has_value());
    REQUIRE(wide->curves.size() == ref->curves.size());
    REQUIRE(wide->curves[0].lags.size() == ref->curves[0].lags.size());
    for (std::size_t k = 0; k < ref->curves[0].lags.size(); ++k) {
        CHECK(wide->curves[0].lags[k].pairs == ref->curves[0].lags[k].pairs);
        CHECK(wide->curves[0].lags[k].value == Approx(ref->curves[0].lags[k].value));
    }
}

TEST_CASE("live N-69: the declus summary names the size whose weights declus used", "[gslib][live][neon]") {
    if (!gwtest::gslib_available("declus")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    // Low values clustered: every cell size raises the mean, so with iminmax = 0
    // (minimise) declus keeps the naive weights (best size 0).
    Dataset d;
    d.name = "clustered";
    Column x{"X", {}}, y{"Y", {}}, v{"V", {}};
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j) {
            x.values.push_back(5.0 + 10.0 * i);
            y.values.push_back(5.0 + 10.0 * j);
            v.values.push_back(10.0);
        }
    for (int k = 0; k < 30; ++k) {
        x.values.push_back(1.0 + 0.1 * k);
        y.values.push_back(1.0 + 0.05 * k);
        v.values.push_back(0.0);
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    Project p;
    BindingContext ctx;
    ctx.data = Ref<Dataset>{gwtest::add(p, d, "clustered")};
    auto r = run_live(p, ctx, "declus", json{{"iminmax", 0}, {"ncell", 10}, {"cellmin", 5.0}, {"cellmax", 50.0}});
    REQUIRE(r.state == RunRecord::State::Succeeded);
    const DeclusterResult* res = nullptr;
    for (ObjectId id : r.outputs)
        if (const auto* x2 = p.get(Ref<DeclusterResult>{id})) res = x2;
    REQUIRE(res);
    CHECK(res->chosen_cell_size == 0.0);
    CHECK(res->declustered_mean == Approx(res->naive_mean));
    for (double m : res->declustered_means) CHECK(m > res->naive_mean);
}

TEST_CASE("live N-44: a pure-nugget model runs in kt3d (nst >= 1)", "[gslib][live][neon]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    VariogramModel nug;
    nug.nugget_micro = 1.0;
    BindingContext ctx;
    ctx.data = Ref<Dataset>{gwtest::add(p, gwtest::cluster_dataset(), "cluster")};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, nug, "nugget")};
    GridDef g;
    g.nx = 5;
    g.ny = 5;
    g.xmn = g.ymn = 5.0;
    g.xsiz = g.ysiz = 10.0;
    ctx.grid = Ref<GridDef>{gwtest::add(p, g, "grid")};
    SessionSearch s;
    s.radii = {25.0, 25.0, 25.0};
    ctx.session_search = s;
    auto r = run_live(p, ctx, "kt3d", json{{"ktype", 1}});
    const auto& est = estimate_of(p, r);
    std::size_t finite = 0;
    for (double e : est) finite += std::isfinite(e) ? 1u : 0u;
    CHECK(finite > 0);
}

TEST_CASE("live N-68: repeat-group file paths are staged (trans localfl)", "[gslib][live][neon]") {
    if (!gwtest::gslib_available("trans")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("neon_n68") / "a rather long directory name for the input file";
    fs::create_directories(dir);
    const fs::path local = dir / "local_variance_file_with_a_long_name.dat";
    {
        std::ofstream out(local);
        out << "t\n1\nv\n1\n";
    }
    Project p;
    BindingContext ctx;
    auto op = gwtest::op("trans");
    json user{{"ldata", 1}, {"localData", json::array({json{{"localfl", local.generic_string()}, {"icoll", 1},
                                                            {"wtfac", 0.5}, {"seed", 69069}}})}};
    auto b = Binder{}.bind(op, ctx, p, user, {});
    REQUIRE(b.has_value());
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    auto prep = orch.prepare(p, op, *b, std::nullopt);
    REQUIRE(prep.has_value());
    const std::string staged = prep->values["localData"][0]["localfl"].get<std::string>();
    CHECK(staged.size() <= 40);
    CHECK(staged.find('/') == std::string::npos);
    CHECK(fs::exists(prep->stage / staged));
}
