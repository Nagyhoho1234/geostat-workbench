// D46: gwb ik — the indicator-kriging request from the command line
// (native.ik3d, and gslib.ik3d when the executables are present), recorded
// with the indicator model set as an input; the two engines agree.
#include "gslib_test_support.hpp"

#include "gw/gslib/orchestrator.hpp"
#include "gw/model/project.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QStringList>

#include <cmath>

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

VariogramModel sph(double c0, double cc, double a) {
    VariogramModel m;
    m.nugget_micro = c0;
    m.structures.push_back({StructureType::Spherical, cc, a, 1.5, {}});
    return m;
}

}  // namespace

TEST_CASE("gwb ik: indicator kriging from the command line", "[links][gwb][ik]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    gslib::ensure_qt_application();
    const fs::path dir = gwtest::work_dir("ik_cli") / "p.gwproj";
    ObjectId sid;
    {
        Project p;
        const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
        const auto gid = gwtest::add(p, gwtest::cluster_grid(), "grid");
        IndicatorModelSet s;
        s.cutoffs = {0.5, 1.0, 2.5, 5.0, 10.0};
        s.models = std::vector<VariogramModel>(5, sph(0.1, 0.9, 15.0));
        sid = gwtest::add(p, s, "indicators");
        ActiveSelection a;
        a.dataset = Ref<Dataset>{ds};
        a.variables = {"Primary"};
        a.grid = Ref<GridDef>{gid};
        a.indicator_models = Ref<IndicatorModelSet>{sid};
        p.set_active(a);
        REQUIRE(p.save_as(dir).has_value());
    }
    const QString P = qpath(dir);
    auto c = gwb({"ik", "--project", P, "--type", "sk", "--global-cdf", "0.299,0.470,0.725,0.874,0.959", "--radii",
                  "25", "--ndmax", "16", "--name", "ik native"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // Usage errors exit 2, a refused request 1 (recorded as a failed run).
    CHECK(gwb({"ik", "--project", P, "--type", "kt"}).code == 2);
    CHECK(gwb({"ik", "--project", P, "--global-cdf", "x"}).code == 2);
    CHECK(gwb({"ik", "--project", P, "--global-cdf", "0.1,0.2", "--radii", "25"}).code == 1);
    CHECK(gwb({"ik", "--help"}).code == 0);
    const bool live = gwtest::gslib_available("ik3d");
    if (live) {
        c = gwb({"ik", "--project", P, "--type", "sk", "--global-cdf", "0.299,0.470,0.725,0.874,0.959", "--radii",
                 "25", "--ndmax", "16", "--service", "gslib.ik3d", "--gslib-bin", qpath(gwtest::gslib_bin()), "--name",
                 "ik gslib"});
        INFO(c.out);
        CHECK(c.code == 0);
        CHECK(gwb({"ik", "--project", P, "--radii", "25", "--service", "gslib.ik3d", "--no-order-relations",
                   "--gslib-bin", qpath(gwtest::gslib_bin())}).code == 1);
    }

    auto q = Project::open(dir);
    REQUIRE(q);
    const Grid* native = nullptr;
    const Grid* gslib = nullptr;
    for (ObjectId id : q->list(ObjectKind::Grid)) {
        const std::string n = q->name_of(id);
        if (n == "ik native") {
            native = q->get(Ref<Grid>{id});
            const auto info = q->info(id);
            REQUIRE(info);
            bool dep = false;
            for (const auto& d : info->dependencies) dep = dep || d.id == sid;
            CHECK(dep);   // the indicator model set is an input of the result
        }
        if (n == "ik gslib") gslib = q->get(Ref<Grid>{id});
    }
    REQUIRE(native);
    REQUIRE(native->bands.size() == 5);
    CHECK(native->band_names[2] == "prob_le_2.5");
    std::size_t finite = 0;
    for (double v : native->bands[2]) finite += std::isfinite(v) ? 1u : 0u;
    CHECK(finite > 2000);
    if (live) {
        REQUIRE(gslib);
        REQUIRE(gslib->bands.size() == 5);
        // Ties at max_data are broken differently by the native order: most nodes agree.
        std::size_t agree = 0, both = 0;
        for (std::size_t i = 0; i < native->bands[0].size(); ++i) {
            if (!std::isfinite(native->bands[0][i]) || !std::isfinite(gslib->bands[0][i])) continue;
            ++both;
            bool ok = true;
            for (std::size_t k = 0; k < 5; ++k) ok = ok && std::abs(native->bands[k][i] - gslib->bands[k][i]) <= 1e-3;
            agree += ok ? 1u : 0u;
        }
        CHECK(both > 2000);
        CHECK(double(agree) >= 0.8 * double(both));
    }
#endif
}
