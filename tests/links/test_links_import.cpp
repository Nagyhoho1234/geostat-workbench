// Leftovers round (import), headless through gwb:
//   gwb_import_vector   gwb data import-vector: --list, a GeoJSON point layer as a
//                       dataset (Z, numeric fields, text field left out), --no-z /
//                       --variables / --name, polygons refused (E-G-10, E-D-3)
//   gwb_import_grid     gwb data import-grid: a Surfer 6 ASCII grid as a Grid with
//                       blanks as NaN and --add-griddef; a GeoEAS grid with
//                       --griddef; errors (review D-10)
#include "gw/model/project.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

#include <cmath>
#include <filesystem>
#include <fstream>

using Catch::Approx;
using namespace gw;
namespace fs = std::filesystem;

namespace {

#ifdef GW_GWB_EXE
struct Cli {
    int code = -1;
    std::string out;
};

Cli gwb(const QStringList& args) {
    QProcess proc;
    proc.setProgram(QString::fromUtf8(GW_GWB_EXE));
    proc.setArguments(args);
    proc.start();
    Cli c;
    if (!proc.waitForFinished(180000)) return c;
    c.code = proc.exitCode();
    c.out = proc.readAllStandardOutput().toStdString() + proc.readAllStandardError().toStdString();
    return c;
}
#endif

QString qpath(const fs::path& p) { return QString::fromStdWString(p.wstring()); }

fs::path fresh_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void write_text(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
}

}  // namespace

TEST_CASE("gwb_import_vector", "[links][gwb][vector]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    const fs::path work = fresh_dir("gw_links_import_vector");
    const fs::path file = work / "wells.geojson";
    write_text(file, R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"id":"W1","au":1.5},"geometry":{"type":"Point","coordinates":[100.5,200.0,5.0]}},
{"type":"Feature","properties":{"id":"W2","au":2.5},"geometry":{"type":"Point","coordinates":[110.0,210.0,6.0]}}
]})");
    auto c = gwb({"data", "import-vector", "--file", qpath(file), "--list"});
    INFO(c.out);
    if (c.code == 1 && c.out.find("needs GDAL") != std::string::npos) SKIP("no GDAL in this build");
    REQUIRE(c.code == 0);
    CHECK(c.out.find("2 point(s), 0 other, 3D") != std::string::npos);
    CHECK(c.out.find("numeric: au") != std::string::npos);

    const fs::path dir = work / "p.gwproj";
    c = gwb({"data", "import-vector", "--project", qpath(dir), "--file", qpath(file)});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("text field left out: id") != std::string::npos);
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        REQUIRE(p->list(ObjectKind::Dataset).size() == 1);
        const ObjectId id = p->list(ObjectKind::Dataset).front();
        const Dataset* ds = p->get(Ref<Dataset>{id});
        CHECK(ds->name == "wells");
        CHECK(ds->is3d());
        CHECK(ds->row_count() == 2);
        CHECK(ds->column("au")->values[1] == Approx(2.5));
        REQUIRE(p->active().dataset);
        CHECK(p->active().dataset->id == id);
    }
    c = gwb({"data", "import-vector", "--project", qpath(dir), "--file", qpath(file), "--no-z", "--variables", "au",
             "--name", "flat"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    REQUIRE(p->list(ObjectKind::Dataset).size() == 2);
    const Dataset* flat = p->get(Ref<Dataset>{p->list(ObjectKind::Dataset).back()});
    CHECK(flat->name == "flat");
    CHECK_FALSE(flat->is3d());

    write_text(work / "zones.geojson", R"({"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"k":1},"geometry":{"type":"Polygon","coordinates":[[[0,0],[1,0],[1,1],[0,0]]]}}
]})");
    c = gwb({"data", "import-vector", "--project", qpath(dir), "--file", qpath(work / "zones.geojson")});
    CHECK(c.code == 3);
    CHECK(c.out.find("no point features") != std::string::npos);
    CHECK(gwb({"data", "import-vector", "--project", qpath(dir), "--file", qpath(file), "--variables", "id"}).code == 3);
    CHECK(gwb({"data", "import-vector", "--project", qpath(dir)}).code == 2);
    fs::remove_all(work);
#endif
}

TEST_CASE("gwb_import_grid", "[links][gwb][grid]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    const fs::path work = fresh_dir("gw_links_import_grid");
    // Surfer 6 ASCII: 3 columns x 2 rows, rows from ymin upwards; one blank node.
    write_text(work / "dem.grd", "DSAA\n3 2\n10 14\n20 23\n1 6\n1 2 3\n4 1.70141e38 6\n");
    const fs::path dir = work / "p.gwproj";
    auto c = gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(work / "dem.grd"), "--add-griddef"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("3 x 2 x 1, 1 band(s), 1 blank") != std::string::npos);
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        REQUIRE(p->list(ObjectKind::Grid).size() == 1);
        const Grid* g = p->get(Ref<Grid>{p->list(ObjectKind::Grid).front()});
        CHECK(g->def.xmn == Approx(10.0));
        CHECK(g->def.ymn == Approx(20.0));
        CHECK(g->def.xsiz == Approx(2.0));
        CHECK(g->def.ysiz == Approx(3.0));
        REQUIRE(g->band_names == std::vector<std::string>{"value"});
        CHECK(g->bands[0][2] == Approx(3.0));
        CHECK(std::isnan(g->bands[0][4]));
        CHECK(g->band_note("value").find("dem.grd") != std::string_view::npos);
        REQUIRE(p->list(ObjectKind::GridDef).size() == 1);
        CHECK(*p->get(Ref<GridDef>{p->list(ObjectKind::GridDef).front()}) == g->def);
    }
    // GeoEAS: the geometry from --griddef, the band names from the file.
    write_text(work / "est.dat", "est\n2\nestimate\nvariance\n1 0.1\n2 0.2\n3 0.3\n4 0.4\n5 0.5\n6 0.6\n");
    CHECK(gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(work / "est.dat")}).code == 3);
    CHECK(gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(work / "est.dat"), "--griddef", "nope"})
              .code == 3);
    c = gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(work / "est.dat"), "--griddef", "dem grid",
             "--name", "est"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    REQUIRE(p->list(ObjectKind::Grid).size() == 2);
    const Grid* e = p->get(Ref<Grid>{p->list(ObjectKind::Grid).back()});
    CHECK(e->band_names == std::vector<std::string>{"estimate", "variance"});
    CHECK(e->bands[1][5] == Approx(0.6));
    CHECK(gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(work / "x.xyz")}).code == 2);
    CHECK(gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(work / "missing.grd")}).code == 3);
    fs::remove_all(work);
#endif
}
