// m7 decision round, headless through gwb:
//   gwb_import_csv          gwb data import-csv creates a project, a second import
//                           with explicit columns / missing tokens, --activate
//   gwb_sgsim_postsim       gwb gslib run sgsim → gwb gslib run postsim: the newest
//                           GridStack is the postsim input and the output is a Grid
//                           with the stack's geometry and native band names
//                           (E-G-10 / E18); skipped without the executables
//   gwb_crs                 D47: import-csv --crs, import-grid --crs, set-crs (dataset,
//                           grid, none), refusals; the CRS is stored in the project
#include "gslib_test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

#include <cmath>
#include <fstream>

using namespace gw;
using namespace gw::gslib;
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

}  // namespace

TEST_CASE("gwb_import_csv", "[links][gwb][csv]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path work = gwtest::work_dir("dec_csv");
    const fs::path csv = work / "wells.csv";
    {
        std::ofstream out(csv, std::ios::binary);
        out << "Well;East;North;Depth;Au\nW1;100,5;200;5;1,5\nW2;110;210;6;NA\nW3;120;220;7;0,25\n";
    }
    const fs::path dir = work / "p.gwproj";
    auto c = gwb({"data", "import-csv", "--project", qpath(dir), "--file", qpath(csv)});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("delimiter semicolon, decimal comma, header yes") != std::string::npos);
    CHECK(c.out.find("text column left out: Well") != std::string::npos);
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        REQUIRE(p->list(ObjectKind::Dataset).size() == 1);
        const ObjectId id = p->list(ObjectKind::Dataset).front();
        const Dataset* ds = p->get(Ref<Dataset>{id});
        CHECK(ds->name == "wells");
        CHECK(ds->is3d());   // Depth detected as Z
        CHECK(ds->columns[0].values[0] == 100.5);
        CHECK(std::isnan(ds->columns[3].values[1]));
        REQUIRE(p->active().dataset);
        CHECK(p->active().dataset->id == id);   // the first dataset becomes active
    }
    c = gwb({"data", "import-csv", "--project", qpath(dir), "--file", qpath(csv), "--x", "East", "--y", "2", "--z",
             "none", "--variables", "Au", "--missing", "NA;0,25", "--name", "flat", "--activate"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    REQUIRE(p->list(ObjectKind::Dataset).size() == 2);
    const ObjectId id2 = p->list(ObjectKind::Dataset).back();
    const Dataset* ds2 = p->get(Ref<Dataset>{id2});
    CHECK(ds2->name == "flat");
    CHECK_FALSE(ds2->is3d());
    CHECK(ds2->roles.at(ColumnRole::Variable) == std::vector<std::size_t>{3});
    CHECK(std::isnan(ds2->columns[3].values[2]));   // "0,25" was a missing token
    CHECK(p->active().dataset->id == id2);

    CHECK(gwb({"data", "import-csv", "--project", qpath(dir), "--file", qpath(csv), "--x", "nope"}).code == 3);
    CHECK(gwb({"data", "import-csv", "--project", qpath(dir)}).code == 2);
    CHECK(gwb({"data", "import-csv", "--project", qpath(dir), "--file", qpath(csv), "--delimiter", "pipe"}).code == 2);
#endif
}

TEST_CASE("gwb_crs", "[links][gwb][crs]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path work = gwtest::work_dir("dec_crs");
    const fs::path csv = work / "pts.csv", grd = work / "dem.grd";
    {
        std::ofstream out(csv, std::ios::binary);
        out << "X,Y,V\n1,1,1\n2,3,2\n4,2,3\n";
        std::ofstream g(grd, std::ios::binary);
        g << "DSAA\n3 2\n10 14\n20 23\n1 6\n1 2 3\n4 5 6\n";
    }
    const fs::path dir = work / "p.gwproj";
    auto c = gwb({"data", "import-csv", "--project", qpath(dir), "--file", qpath(csv), "--crs", "EPSG:23700"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("CRS: ") != std::string::npos);
    CHECK(c.out.find("EPSG:23700") != std::string::npos);
    c = gwb({"data", "import-grid", "--project", qpath(dir), "--file", qpath(grd), "--crs", "EPSG:32634"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        const Dataset* ds = p->get(Ref<Dataset>{p->list(ObjectKind::Dataset).front()});
        CHECK(ds->crs.epsg == 23700);
        const Grid* g = p->get(Ref<Grid>{p->list(ObjectKind::Grid).front()});
        CHECK(g->crs.epsg == 32634);
    }
    c = gwb({"data", "set-crs", "--project", qpath(dir), "--object", "pts", "--crs", "EPSG:4326"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(c.out.find("EPSG:4326") != std::string::npos);
    c = gwb({"data", "set-crs", "--project", qpath(dir), "--object", "dem", "--crs", "none"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    {
        auto p = Project::open(dir);
        REQUIRE(p.has_value());
        CHECK(p->get(Ref<Dataset>{p->list(ObjectKind::Dataset).front()})->crs.epsg == 4326);
        CHECK(p->get(Ref<Grid>{p->list(ObjectKind::Grid).front()})->crs.empty());
    }
    CHECK(gwb({"data", "set-crs", "--project", qpath(dir), "--object", "nope", "--crs", "EPSG:4326"}).code == 3);
    CHECK(gwb({"data", "set-crs", "--project", qpath(dir), "--object", "pts", "--crs", "garbage text"}).code == 2);
    CHECK(gwb({"data", "set-crs", "--project", qpath(dir), "--object", "pts"}).code == 2);
    CHECK(gwb({"data", "import-csv", "--project", qpath(dir), "--file", qpath(csv), "--crs", "garbage text"}).code == 2);
#endif
}

TEST_CASE("gwb_sgsim_postsim", "[links][gwb][live][postsim]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    if (!gwtest::gslib_available("sgsim") || !gwtest::gslib_available("postsim"))
        SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("dec_postsim") / "p.gwproj";
    {
        Project p;
        const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
        const auto m = gwtest::add(p, gwtest::unit_sill_model(), "model");
        const auto g = gwtest::add(p, gwtest::cluster_grid(), "grid");
        ActiveSelection a;
        a.dataset = Ref<Dataset>{ds};
        a.variables = {"Primary"};
        a.model = Ref<VariogramModel>{m};
        a.grid = Ref<GridDef>{g};
        p.set_active(a);
        REQUIRE(p.save_as(dir).has_value());
    }
    const QString bin = qpath(gwtest::gslib_bin());
    auto c = gwb({"gslib", "run", "sgsim", "--project", qpath(dir), "--gslib-bin", bin, "--nsim", "4", "--quiet"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"gslib", "run", "postsim", "--project", qpath(dir), "--gslib-bin", bin, "--set", "iout=2", "--set",
             "outpar=1.0", "--quiet"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    REQUIRE(p->list(ObjectKind::GridStack).size() == 1);
    const GridStack* st = p->get(Ref<GridStack>{p->list(ObjectKind::GridStack).front()});
    REQUIRE(p->list(ObjectKind::Grid).size() == 1);
    const Grid* g = p->get(Ref<Grid>{p->list(ObjectKind::Grid).front()});
    CHECK(g->def == st->def());
    CHECK(g->band_names == std::vector<std::string>{"prob_above", "mean_above", "mean_below", "variance"});
    const auto* prob = g->band("prob_above");
    REQUIRE(prob);
    for (double v : *prob)
        if (std::isfinite(v)) CHECK((v >= 0.0 && v <= 1.0));
    // The run record names the stack as the source of datafl.
    bool found = false;
    for (auto id : p->list(ObjectKind::RunRecord))
        if (const auto* rec = p->get(Ref<RunRecord>{id}); rec && rec->operation.find("postsim") != std::string::npos)
            found = rec->bindings.contains("datafl") && rec->bindings["datafl"]["role"] == "realizations.file";
    CHECK(found);
#endif
}
