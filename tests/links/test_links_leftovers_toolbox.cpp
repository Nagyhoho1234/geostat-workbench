// Leftovers round, GSLIB Toolbox (E-G-10 / E-D-3), headless through gwb:
//   gwb_gslib_par_bind   gwb gslib bind kt3d --par <kt3d.par>: the file's values
//                        are pinned, the data file and its columns stay bound to
//                        the project dataset, output names are kept; a file of
//                        another program is refused (exit 3) with the reason
//   gwb_gslib_par_run    gwb gslib run kt3d --par: the run uses the file's grid
//                        (live; skipped without the executables)
#include "gslib_test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

#ifdef GW_GWB_EXE
struct Cli {
    int code = -1;
    std::string out, err;
};

Cli gwb(const QStringList& args) {
    QProcess proc;
    proc.setProgram(QString::fromUtf8(GW_GWB_EXE));
    proc.setArguments(args);
    proc.start();
    Cli c;
    if (!proc.waitForFinished(180000)) return c;
    c.code = proc.exitCode();
    c.out = proc.readAllStandardOutput().toStdString();
    c.err = proc.readAllStandardError().toStdString();
    return c;
}
#endif

QString qpath(const fs::path& p) { return QString::fromStdWString(p.wstring()); }

fs::path make_project(const std::string& name) {
    const fs::path dir = gwtest::work_dir(name) / "p.gwproj";
    Project p;
    const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const auto m = gwtest::add(p, gwtest::aniso_model(), "model");
    const auto g = gwtest::add(p, gwtest::cluster_grid(), "grid");
    ActiveSelection a;
    a.dataset = Ref<Dataset>{ds};
    a.variables = {"Primary"};
    a.model = Ref<VariogramModel>{m};
    a.grid = Ref<GridDef>{g};
    p.set_active(a);
    REQUIRE(p.save_as(dir).has_value());
    return dir;
}

}  // namespace

TEST_CASE("gwb_gslib_par_bind", "[links][gwb][par]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const fs::path dir = make_project("leftovers_par_bind");
    const fs::path par = gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par";
    auto c = gwb({"gslib", "bind", "kt3d", "--project", qpath(dir), "--par", qpath(par)});
    INFO(c.out << c.err);
    REQUIRE(c.code == 0);
    const json out = json::parse(c.out);
    const json& v = out["values"];
    const json& b = out["bindings"];
    // The file's grid and variogram are pinned ...
    CHECK(v["nx"] == 25);
    CHECK(v["xsiz"].get<double>() == Approx(2.0));
    CHECK(b["nx"]["overridden"] == true);
    CHECK(v["c0"].get<double>() == Approx(20.0));
    CHECK(b["structures"]["overridden"] == true);
    CHECK(v["radius"].get<double>() == Approx(25.0));
    // ... the data file and its columns follow the project dataset ...
    CHECK(v["datafl"] == "data.dat");
    CHECK(b["datafl"]["overridden"] == false);
    CHECK(b["ivrl"]["overridden"] == false);
    CHECK(v["ixl"] == 1);
    // ... unbound fields and the output name come from the file.
    CHECK(v["jackfl"] == "nojack.dat");
    CHECK(v["outfile"] == "kt3d.out");
    CHECK(v["ktype"] == 1);

    auto bad = gwb({"gslib", "bind", "kt3d", "--project", qpath(dir), "--par",
                    qpath(gwtest::oracle_dir() / "sgsim_2d_1real/sgsim.par")});
    CHECK(bad.code == 3);
    CHECK(bad.err.find("parameter file for SGSIM, not for kt3d") != std::string::npos);
#endif
}

TEST_CASE("gwb_gslib_par_run", "[links][gwb][par][live]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = make_project("leftovers_par_run");
    const fs::path par = gwtest::oracle_dir() / "kt3d_2d_ok/kt3d.par";
    auto c = gwb({"gslib", "run", "kt3d", "--project", qpath(dir), "--par", qpath(par), "--gslib-bin",
                  qpath(gwtest::gslib_bin()), "--quiet"});
    INFO(c.out << c.err);
    REQUIRE(c.code == 0);
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    REQUIRE(p->list(ObjectKind::Grid).size() == 1);
    const Grid* g = p->get(Ref<Grid>{p->list(ObjectKind::Grid).front()});
    CHECK(g->def.nx == 25);
    CHECK(g->def.xsiz == Approx(2.0));
    CHECK(g->band_names == std::vector<std::string>{"estimate", "variance"});
#endif
}
