// D47: CRS text through PROJ (gw/app/crs_tools.hpp), CRS written on grid export
// and read on import, results of a run inheriting the dataset's CRS.
#include "gw/app/crs_tools.hpp"
#include "gw/app/grid_export.hpp"
#include "gw/app/grid_import.hpp"
#include "gw/app/ik_ops.hpp"
#include "gw/app/services.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <random>

using namespace gw;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("gw_crs_app_" + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

Grid small_grid() {
    Grid g;
    g.def.nx = 4;
    g.def.ny = 3;
    g.def.xmn = 500.0;
    g.def.ymn = 200.0;
    g.def.xsiz = 10.0;
    g.def.ysiz = 10.0;
    g.band_names = {"value"};
    g.bands = {std::vector<double>(12)};
    for (std::size_t i = 0; i < 12; ++i) g.bands[0][i] = double(i);
    return g;
}

app::Executor exec_on(Project& p) {
    return [&p](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
}

}  // namespace

TEST_CASE("parse_crs reads EPSG codes, WKT and PROJ strings", "[gw_app][crs]") {
    auto none = app::parse_crs("  none ");
    REQUIRE(none);
    CHECK(none->empty());
    CHECK(app::parse_crs("")->empty());
    auto bad = app::parse_crs("not a crs at all");
    REQUIRE_FALSE(bad);
    CHECK(detail_code(bad.error()) == "gw.app.bad_crs");
    if (!app::crs_tools_available()) {
        auto code = app::parse_crs("EPSG:23700");
        REQUIRE(code);
        CHECK(code->epsg == 23700);
        return;
    }
    auto eov = app::parse_crs("EPSG:23700");
    REQUIRE(eov);
    CHECK(eov->epsg == 23700);
    CHECK(eov->name.find("EOV") != std::string::npos);
    CHECK(eov->wkt.find("PROJCRS") == 0);
    auto bare = app::parse_crs("23700");
    REQUIRE(bare);
    CHECK(bare->epsg == 23700);
    // The WKT of a code is identified back to the code.
    const Crs from_wkt = app::crs_from_wkt(eov->wkt);
    CHECK(from_wkt.epsg == 23700);
    CHECK(from_wkt.wkt == eov->wkt);
    auto utm = app::parse_crs("+proj=utm +zone=34 +datum=WGS84 +units=m +no_defs");
    REQUIRE(utm);
    CHECK_FALSE(utm->wkt.empty());
    // Equivalence: a code alone and its WKT are the same CRS; EOV and UTM are not.
    CHECK(app::crs_equivalent(*eov, Crs{"", 23700, ""}));
    CHECK(app::crs_equivalent(Crs{"", std::nullopt, eov->wkt}, Crs{"", 23700, ""}));
    CHECK_FALSE(app::crs_equivalent(*eov, *utm));
    CHECK(app::crs_export_wkt(Crs{"", 23700, ""}).find("PROJCRS") == 0);
    CHECK(app::crs_export_wkt(Crs{}).empty());
    // An unreadable WKT from a file is kept as read.
    const Crs odd = app::crs_from_wkt("FOO[\"bar\"]");
    CHECK(odd.wkt == "FOO[\"bar\"]");
    CHECK_FALSE(odd.epsg);
}

TEST_CASE("grid export writes the CRS and import reads it back", "[gw_app][crs]") {
    if (!app::crs_tools_available()) SKIP("no PROJ in this build");
    TempDir tmp;
    Grid g = small_grid();
    auto eov = app::parse_crs("EPSG:23700");
    REQUIRE(eov);
    g.crs = *eov;
    if (app::export_format_available(app::GridExportFormat::GeoTiff)) {
        const fs::path tif = tmp.path / "g.tif";
        REQUIRE(app::export_grid(g, tif));
        CHECK_FALSE(fs::exists(tmp.path / "g.prj"));   // embedded, no sidecar
        auto imp = app::import_grid(tif);
        REQUIRE(imp);
        CHECK(imp->grid.crs.epsg == 23700);
        CHECK(app::crs_equivalent(imp->grid.crs, *eov));
    }
    if (app::export_format_available(app::GridExportFormat::EsriAscii)) {
        const fs::path asc = tmp.path / "g.asc";
        REQUIRE(app::export_grid(g, asc));
        CHECK(fs::exists(tmp.path / "g.prj"));
        auto imp = app::import_grid(asc);
        REQUIRE(imp);
        CHECK(app::crs_equivalent(imp->grid.crs, *eov));
    }
    if (app::export_format_available(app::GridExportFormat::SurferGrd)) {
        const fs::path grd = tmp.path / "s.grd";
        REQUIRE(app::export_grid(g, grd));
        CHECK(fs::exists(tmp.path / "s.prj"));
        CHECK(fs::exists(tmp.path / "s.gsr2"));
        CHECK_FALSE(fs::exists(tmp.path / "s.grd.aux.xml"));
        auto imp = app::import_grid(grd);
        REQUIRE(imp);
        CHECK(app::crs_equivalent(imp->grid.crs, *eov));
    }
    // A grid without a CRS writes none.
    Grid plain = small_grid();
    if (app::export_format_available(app::GridExportFormat::GeoTiff)) {
        const fs::path tif = tmp.path / "plain.tif";
        REQUIRE(app::export_grid(plain, tif));
        auto imp = app::import_grid(tif);
        REQUIRE(imp);
        CHECK(imp->grid.crs.empty());
    }
}

TEST_CASE("a run's output grid takes the dataset's CRS (indicator kriging)", "[gw_app][crs]") {
    Project p;
    engines::ServiceRegistry reg;
    app::register_all_services(reg);
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"V", {}};
    for (int i = 0; i < 30; ++i) {
        x.values.push_back(double((i * 7) % 30));
        y.values.push_back(double((i * 11) % 30));
        v.values.push_back(double(i % 5));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.crs = Crs{"HD72 / EOV", 23700, ""};
    const ObjectId did = ObjectId::generate(), sid = ObjectId::generate(), gid = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, did, ObjectValue{ds}, "pts")));
    IndicatorModelSet set;
    set.cutoffs = {1.5, 3.5};
    VariogramModel m;
    m.nugget_micro = 0.05;
    m.structures.push_back({StructureType::Spherical, 0.2, 15.0, 1.5, {}});
    set.models = {m};
    set.median_ik = true;
    REQUIRE(p.execute(add_object(p, sid, ObjectValue{set}, "set")));
    GridDef gd;
    gd.nx = gd.ny = 6;
    gd.xmn = gd.ymn = 2.5;
    gd.xsiz = gd.ysiz = 5.0;
    REQUIRE(p.execute(add_object(p, gid, ObjectValue{gd}, "grid")));
    app::IndicatorKrigeJob job;
    job.dataset = did;
    job.models = sid;
    job.grid = gid;
    job.params.variable = "V";
    job.params.search.radii = {30.0, 30.0, 30.0};
    JobContext ctx;
    auto run = app::commit_native(p, job.service, app::prepare_ik(p, reg, job, ctx), exec_on(p));
    INFO(run.message);
    REQUIRE(run.ok);
    const Grid* out = p.get(Ref<Grid>{run.outputs.at(0)});
    REQUIRE(out);
    CHECK(out->crs.epsg == 23700);
    // One input CRS: no warning note.
    for (const auto& n : p.get(Ref<RunRecord>{*run.run})->notes) CHECK(n.find("coordinate reference") == std::string::npos);
    // The CRS is a dependency part of the result: changing it makes the result stale.
    Dataset moved = *p.get(Ref<Dataset>{did});
    moved.crs = Crs{"", 32634, ""};
    REQUIRE(p.execute(replace_object(p, did, ObjectValue{moved})));
    CHECK(p.is_stale(run.outputs.at(0)));
}
