// Neon review fix round (n1): gwb argument parsing and option plumbing.
//   N-20/N-24  bad numbers in data import-csv fail with a usage error, no abort
//   N-23       a UUID of the wrong kind is "not found", no null dereference
//   N-56       --gslib-bin reaches the gslib.* services of gwb krige
//   N-57       gwb krige --xvalid --grid <unknown> fails
//   N-58       inf / nan / fractions / junk in numeric options are refused
//   N-75       sill-policy flags: the last one given wins
#include "gslib_test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

#include <fstream>

using namespace gw;
using namespace gw::gslib;
namespace fs = std::filesystem;

namespace {

#ifdef GW_GWB_EXE
struct Cli {
    int code = -1;
    bool crashed = false;
    std::string out;
};

Cli gwb(const QStringList& args) {
    QProcess proc;
    proc.setProgram(QString::fromUtf8(GW_GWB_EXE));
    proc.setArguments(args);
    proc.start();
    Cli c;
    if (!proc.waitForFinished(180000)) return c;
    c.crashed = proc.exitStatus() == QProcess::CrashExit;
    c.code = proc.exitCode();
    c.out = proc.readAllStandardOutput().toStdString() + proc.readAllStandardError().toStdString();
    return c;
}
#endif

QString qpath(const fs::path& p) { return QString::fromStdWString(p.wstring()); }

struct Made {
    fs::path dir;
    ObjectId model;
};

Made make_project(const std::string& name) {
    const fs::path dir = gwtest::work_dir(name) / "p.gwproj";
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
    return {dir, m};
}

}  // namespace

TEST_CASE("neon n1: gwb rejects malformed options instead of crashing", "[links][gwb][neon]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const Made made = make_project("neon_n1_cli");
    const QString P = qpath(made.dir);
    const fs::path csv = made.dir.parent_path() / "pts.csv";
    {
        std::ofstream out(csv);
        out << "x,y,v\n1,2,3\n4,5,6\n7,8,9\n";
    }
    // N-24 / N-20
    auto c = gwb({"data", "import-csv", "--project", P, "--file", qpath(csv), "--skip", "abc"});
    INFO(c.out);
    CHECK_FALSE(c.crashed);
    CHECK(c.code == 2);
    c = gwb({"data", "import-csv", "--project", P, "--file", qpath(csv), "--skip", "-1"});
    CHECK(c.code == 2);
    c = gwb({"data", "import-csv", "--project", P, "--file", qpath(csv), "--variables", "99999999999999999999",
             "--no-save"});
    CHECK_FALSE(c.crashed);
    CHECK(c.code == 3);
    // N-23: a variogram model's UUID passed as --dataset
    c = gwb({"grid", "create", "--project", P, "--dataset", QString::fromStdString(made.model.to_string()),
             "--cell-size", "5", "--no-save"});
    CHECK_FALSE(c.crashed);
    CHECK(c.code == 3);
    c = gwb({"gslib", "bind", "kt3d", "--project", P, "--dataset", QString::fromStdString(made.model.to_string())});
    CHECK_FALSE(c.crashed);
    CHECK(c.code == 3);
    // N-57
    c = gwb({"krige", "--project", P, "--xvalid", "--grid", "no_such_grid", "--no-save"});
    CHECK(c.code == 3);
    // N-58
    CHECK(gwb({"grid", "create", "--project", P, "--counts", "inf,10", "--no-save"}).code == 2);
    CHECK(gwb({"grid", "create", "--project", P, "--counts", "2.5,10", "--no-save"}).code == 2);
    CHECK(gwb({"grid", "create", "--project", P, "--def", "2.7,10,1,0,0,0,1,1,1", "--no-save"}).code == 2);
    CHECK(gwb({"grid", "create", "--project", P, "--cell-size", "nan", "--no-save"}).code == 2);
    CHECK(gwb({"krige", "--project", P, "--disc", "nan,1,1", "--no-save"}).code == 2);
    CHECK(gwb({"krige", "--project", P, "--ndmax", "abc", "--no-save"}).code == 2);
    CHECK(gwb({"krige", "--project", P, "--mean", "1,5", "--no-save"}).code == 2);
    CHECK(gwb({"simulate", "--project", P, "--realizations", "1e9", "--no-save"}).code == 2);
    CHECK(gwb({"gslib", "run", "sgsim", "--project", P, "--threads", "x", "--no-save"}).code == 2);
    // Still accepted: plain numbers.
    c = gwb({"grid", "create", "--project", P, "--counts", "+10,10", "--margin", "0.5", "--no-save"});
    CHECK(c.code == 0);
#endif
}

TEST_CASE("neon n1: --gslib-bin reaches gslib.kt3d; the last sill flag wins", "[links][gwb][neon]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    ensure_qt_application();
    const Made made = make_project("neon_n1_cli2");
    const QString P = qpath(made.dir);
    // N-56: an empty GSLIB directory is used, so the run fails to find kt3d.
    const fs::path empty = made.dir.parent_path() / "empty_bin";
    fs::create_directories(empty);
    auto c = gwb({"krige", "--project", P, "--service", "gslib.kt3d", "--gslib-bin", qpath(empty), "--no-save"});
    INFO(c.out);
    CHECK(c.code != 0);
    CHECK(c.out.find("empty_bin") != std::string::npos);
    // N-75: --sill-policy require then --rescale-sill: rescale is used (noted as a binding option).
    c = gwb({"gslib", "bind", "sgsim", "--project", P, "--sill-policy", "require", "--rescale-sill"});
    INFO(c.out);
    CHECK(c.out.find("sill policy rescale") != std::string::npos);
    c = gwb({"gslib", "bind", "sgsim", "--project", P, "--rescale-sill", "--sill-policy", "require"});
    CHECK(c.out.find("sill policy rescale") == std::string::npos);
#endif
}
