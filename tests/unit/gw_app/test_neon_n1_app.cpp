// Neon review fix round (n1): gw_app regressions. Each TEST_CASE names its finding.
#include "gw/app/grid_builder.hpp"
#include "gw/app/grid_export.hpp"
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"

#include <nlohmann/json.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>

using Catch::Approx;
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

}  // namespace

TEST_CASE("N-22: a Studio gslib.gamv run re-runs through the Studio path", "[gw_app][rerun][neon]") {
    Fixture f;
    if (!f.reg.info(engines::ids::kGslibGamv)) SKIP("gslib.gamv not registered");
    engines::ExpVarParams ep;
    ep.variables = {engines::VariablePair{"v", "v"}};
    ep.lag_spacing = 4.0;
    ep.lag_tol = 2.0;
    ep.nlags = 5;
    JobContext ctx;
    auto r = app::commit_native(f.p, std::string(engines::ids::kGslibGamv),
                                app::prepare_experimental(f.p, f.reg, engines::ids::kGslibGamv, f.ds, ep, ctx, "gamv"),
                                f.exec);
    INFO(r.message);
    if (!r.ok && r.message.find("not found") != std::string::npos) SKIP("GSLIB executables not available");
    REQUIRE(r.ok);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
    REQUIRE(rec);
    CHECK(rec->backend == RunRecord::Backend::Gslib);
    CHECK(app::is_studio_vario_record(*rec));
    const auto plan = app::plan_rerun(f.p, f.reg, *r.run);
    CHECK(plan.kind == app::RerunKind::NativeOperation);
    // The Studio may replace the result it made with the same inputs.
    CHECK(app::same_experimental_inputs(f.p, r.outputs.front(), f.ds, ep));
    // A Toolbox gamv record (form values) still goes to the GSLIB binder.
    RunRecord tool = *rec;
    tool.parameters = nlohmann::json{{"nlag", 5}, {"xlag", 4.0}};
    CHECK_FALSE(app::is_studio_vario_record(tool));
}

TEST_CASE("N-55: a non-stationary simple kriging record is refused up front", "[gw_app][rerun][neon]") {
    RunRecord rec;
    rec.operation = "native.krige3d";
    rec.parameters = nlohmann::json{{"variable", "v"}, {"type", "non-stationary simple"}, {"search", nlohmann::json::object()}};
    rec.bindings = nlohmann::json{{"data", {{"source", ObjectId::generate().to_string()}}},
                                  {"variogram", {{"source", ObjectId::generate().to_string()}}},
                                  {"grid", {{"source", ObjectId::generate().to_string()}}}};
    auto job = app::krige_job_from_run(rec);
    REQUIRE_FALSE(job.has_value());
    CHECK(job.error().message.find("non-stationary simple") != std::string::npos);
}

TEST_CASE("N-54: an absurd cell size is refused, not cast to INT64_MIN", "[gw_app][grid][neon]") {
    app::Extent3 e;
    e.max = {1000.0, 1000.0, 0.0};
    app::GridSpec s;
    s.cell_size = {1e-17, 1.0, 1.0};
    auto g = app::grid_from_extent(e, s);
    REQUIRE_FALSE(g.has_value());
    CHECK(g.error().message.find("too many cells") != std::string::npos);
    s.mode = app::GridSpec::Mode::Counts;
    s.counts = {100000000, 10, 1};
    CHECK_FALSE(app::grid_from_extent(e, s).has_value());
    s.counts = {100, 10, 1};
    CHECK(app::grid_from_extent(e, s).has_value());
}

TEST_CASE("N-52/N-53: Esri ASCII needs GDAL; Surfer export keeps a non-ASCII path", "[gw_app][grid][neon]") {
    if (!app::export_format_available(app::GridExportFormat::GeoTiff))
        CHECK_FALSE(app::export_format_available(app::GridExportFormat::EsriAscii));
    if (!app::export_format_available(app::GridExportFormat::SurferGrd)) SKIP("no gs_io in this build");
    Grid g;
    g.def.nx = 3;
    g.def.ny = 2;
    g.band_names = {"estimate"};
    g.bands = {{1, 2, 3, 4, 5, 6}};
    const fs::path dir = fs::temp_directory_path() / "gw_neon_n53";
    fs::create_directories(dir);
    const fs::path out = dir / fs::path(u8"M\u00fcller_\u0151\u03b1.grd");
    std::error_code ec;
    fs::remove(out, ec);
    auto r = app::export_grid(g, out, "estimate", app::GridExportFormat::SurferGrd);
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
    CHECK(fs::exists(out));
    CHECK(fs::file_size(out) > 0);
    fs::remove_all(dir, ec);
}
