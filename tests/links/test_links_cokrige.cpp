// Leftovers round, item 3: gwb cokrige — the cokriging request from the command
// line (native.cokrige3d, and gslib.cokb3d when the executables are present),
// recorded with the coregionalization model as an input.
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

VariogramModel sph(double c0, double cc) {
    VariogramModel m;
    m.nugget_micro = c0;
    m.structures.push_back({StructureType::Spherical, cc, 15.0, 1.5, {}});
    return m;
}

}  // namespace

TEST_CASE("gwb cokrige: full and collocated cokriging from the command line", "[links][gwb][cokriging]") {
#ifndef GW_GWB_EXE
    SKIP("gwb not built");
#else
    gslib::ensure_qt_application();
    const fs::path dir = gwtest::work_dir("cokrige_cli") / "p.gwproj";
    ObjectId lid;
    {
        Project p;
        const auto ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
        const auto gid = gwtest::add(p, gwtest::cluster_grid(), "grid");
        CoregionalizationModel lmc;
        lmc.variables = {"Primary", "Secondary"};
        lmc.models = {{sph(15, 30), sph(5, 12)}, {sph(6, 14)}};
        lid = gwtest::add(p, lmc, "lmc");
        gwtest::add(p, sph(15, 30), "primary model");
        Grid sec;
        sec.def = gwtest::cluster_grid();
        sec.band_names = {"secondary"};
        sec.bands = {std::vector<double>(2500, 0.0)};
        for (std::size_t i = 0; i < 2500; ++i) sec.bands[0][i] = 4.0 + std::sin(double(i % 50) / 7.0);
        gwtest::add(p, sec, "sec grid");
        ActiveSelection a;
        a.dataset = Ref<Dataset>{ds};
        a.variables = {"Primary"};
        a.grid = Ref<GridDef>{gid};
        a.coregionalization = Ref<CoregionalizationModel>{lid};
        p.set_active(a);
        REQUIRE(p.save_as(dir).has_value());
    }
    const QString P = qpath(dir);
    auto c = gwb({"cokrige", "--project", P, "--secondary", "Secondary", "--type", "ok", "--means", "4.35,4.14",
                  "--radii", "25", "--name", "cok"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"cokrige", "--project", P, "--collocated", "--mm1", "--model", "primary model", "--rho", "0.6",
             "--secondary-grid", "sec grid", "--type", "sk", "--name", "coloc"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    // Refusals: usage errors exit 2.
    CHECK(gwb({"cokrige", "--project", P, "--mm1", "--rho", "0.5"}).code == 2);
    CHECK(gwb({"cokrige", "--project", P, "--secondary", "Secondary", "--type", "kt"}).code == 2);
    CHECK(gwb({"cokrige", "--project", P, "--collocated", "--secondary-grid", "sec grid", "--secondary", "Secondary"}).code == 2);

    auto q = Project::open(dir);
    REQUIRE(q);
    const auto grids = q->list(ObjectKind::Grid);
    int found = 0;
    for (ObjectId id : grids) {
        const std::string n = q->name_of(id);
        if (n != "cok" && n != "coloc") continue;
        ++found;
        const Grid* g = q->get(Ref<Grid>{id});
        REQUIRE(g);
        std::size_t finite = 0;
        for (double v : g->bands[0]) finite += std::isfinite(v) ? 1u : 0u;
        CHECK(finite > 2000);
        if (n == "cok") {
            bool dep = false;
            const auto info = q->info(id);   // keep the optional alive for the loop
            REQUIRE(info);
            for (const auto& d : info->dependencies) dep = dep || d.id == lid;
            CHECK(dep);   // the LMC is an input of the result
        }
    }
    CHECK(found == 2);

    // vario (direct + cross) -> lmc fit -> cokrige with the fitted (now active) model.
    REQUIRE(gwb({"vario", "--project", P, "--variable", "Primary", "--lag", "2", "--nlags", "12", "--name", "vp"}).code == 0);
    REQUIRE(gwb({"vario", "--project", P, "--variable", "Secondary", "--lag", "2", "--nlags", "12", "--name", "vs"}).code == 0);
    c = gwb({"vario", "--project", P, "--variable", "Primary,Secondary", "--lag", "2", "--nlags", "12", "--name", "vps"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    c = gwb({"lmc", "fit", "--project", P, "--experimental", "vp,vs,vps", "--variables", "Primary,Secondary",
             "--structures", "spherical:10,spherical:25", "--name", "fitted"});
    INFO(c.out);
    REQUIRE(c.code == 0);
    CHECK(gwb({"lmc", "fit", "--project", P, "--experimental", "vp,vs", "--variables", "Primary,Secondary",
               "--structures", "spherical:10"}).code == 1);   // no cross curve: the run fails
    CHECK(gwb({"lmc", "fit", "--project", P, "--experimental", "vp", "--variables", "Primary,Secondary",
               "--structures", "nonsense:10"}).code == 2);
    c = gwb({"cokrige", "--project", P, "--secondary", "Secondary", "--radii", "25", "--name", "cok fitted"});
    INFO(c.out);
    REQUIRE(c.code == 0);

    if (gwtest::gslib_available("cokb3d")) {
        c = gwb({"cokrige", "--project", P, "--secondary", "Secondary", "--type", "ok", "--means", "4.35,4.14",
                 "--radii", "25", "--lmc", "lmc", "--service", "gslib.cokb3d", "--gslib-bin",
                 qpath(gwtest::gslib_bin()), "--name", "cok gslib"});
        INFO(c.out);
        CHECK(c.code == 0);
        // The fitted model has rank-1 coefficient matrices (PSD, on the boundary): cokb3d's own
        // check would stop at a console prompt, so the request is refused with the reason.
        c = gwb({"cokrige", "--project", P, "--secondary", "Secondary", "--radii", "25", "--service", "gslib.cokb3d",
                 "--gslib-bin", qpath(gwtest::gslib_bin())});
        CHECK(c.code == 1);
        CHECK(c.out.find("cokb3d refuses this coregionalization model") != std::string::npos);
    }
#endif
}
