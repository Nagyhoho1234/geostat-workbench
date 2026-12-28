// Importers on the committed GSLIB oracle outputs (tests/oracle/v1).
#include "gslib_test_support.hpp"

#include "gw/gslib/importers.hpp"
#include "gw/model/convention/par_variogram.hpp"

#include "core/ParFile.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <sstream>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
namespace imp = gw::gslib::importers;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
// Form values of a fixture's .par through its schema (WinGslib reader).
json par_values(const std::string& program, const fs::path& par) {
    ensure_qt_application();
    auto op = gwtest::op(program);
    QString err;
    auto m = readParFile(op.schema, QString::fromStdWString(par.wstring()), &err);
    REQUIRE(m.has_value());
    return from_variant_map(*m);
}
}  // namespace

TEST_CASE("gamv importer: oracle gamv_2d, omni pair counts halved except cross semivariogram", "[gslib][import]") {
    const fs::path dir = gwtest::oracle_dir() / "gamv_2d";
    json v = par_values("gamv", dir / "gamv.par");
    auto setup = imp::gamv_setup(v);
    REQUIRE(setup.has_value());
    // The gamv schema carries one variable column (nvar 2 in the fixture uses two);
    // the 10 variograms and 5 directions come from the fixture.
    REQUIRE(setup->directions.size() == 5);
    REQUIRE(setup->variograms.size() == 10);
    setup->variable_names = {"Primary", "Secondary"};
    auto ev = imp::gamv(dir / "gamv.out", *setup);
    REQUIRE(ev.has_value());
    CHECK(ev->engine == ExperimentalVariogram::Engine::GslibGamv);
    REQUIRE(ev->curves.size() == 50);
    CHECK(ev->nlags == 10);
    CHECK(ev->lag_spacing == 2.5);
    const auto& omni = ev->curves[0];
    CHECK(omni.est == Estimator::Semivariogram);
    CHECK(omni.head == "Primary");
    CHECK(omni.dir.az_tol == 90.0);
    // h = 0 bin dropped; first kept bin is GSLIB lag 2 (92 counted → 46 distinct pairs).
    REQUIRE_FALSE(omni.lags.empty());
    CHECK(omni.lags[0].mean_distance == Approx(1.0));
    CHECK(omni.lags[0].pairs == 46);
    CHECK(omni.lags[0].value == Approx(41.41442));
    CHECK(omni.lags[0].tail_mean == Approx(9.60065));
    CHECK(std::isnan(omni.lags[0].head_var));
    std::int64_t total = 0;
    for (const auto& b : omni.lags) total += b.pairs;
    CHECK(total <= 140 * 139 / 2);
    // Directional curve: counts unchanged (direction 2, GSLIB lag 2: 23 pairs).
    const auto& north = ev->curves[1];
    CHECK(north.dir.azimuth == 0.0);
    CHECK(north.dir.az_tol == 22.5);
    CHECK(north.lags[0].pairs == 23);
    // Cross semivariogram (variogram 3) omni: gamv counts each pair once (46).
    const auto& cross = ev->curves[10];
    CHECK(cross.est == Estimator::CrossSemivariogram);
    CHECK(cross.tail == "Primary");
    CHECK(cross.head == "Secondary");
    CHECK(cross.lags[0].pairs == 46);
    CHECK(cross.lags[0].tail_mean == Approx(9.60065));
    CHECK(cross.lags[0].head_mean == Approx(8.68359));
    // Correlogram rows carry head/tail variances.
    CHECK(ev->curves[20].est == Estimator::Correlogram);
    CHECK_FALSE(std::isnan(ev->curves[20].lags[0].head_var));
    CHECK(ev->curves[45].est == Estimator::Indicator);
}

TEST_CASE("gamv importer: 3D fixture and malformed input", "[gslib][import]") {
    const fs::path dir = gwtest::oracle_dir() / "gamv_3d";
    json v = par_values("gamv", dir / "gamv.par");
    auto setup = imp::gamv_setup(v);
    REQUIRE(setup.has_value());
    auto ev = imp::gamv(dir / "gamv.out", *setup);
    REQUIRE(ev.has_value());
    REQUIRE(ev->curves.size() == setup->directions.size() * setup->variograms.size());
    CHECK(ev->curves[4].dir.dip == 20.0);
    CHECK(ev->curves[5].dir.dip == -20.0);

    imp::GamvSetup s2 = *setup;
    s2.directions.pop_back();   // block count no longer matches
    auto bad = imp::gamv(dir / "gamv.out", s2);
    REQUIRE_FALSE(bad.has_value());
    CHECK(detail_code(bad.error()) == imp::kBadOutput);
    auto missing = imp::gamv(dir / "nope.out", *setup);
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == ErrorCode::FileNotFound);
    auto truncated = imp::gamv_text("Semivariogram tail:a head:a direction 1\n 1 0.0 0.0\n", *setup);
    CHECK_FALSE(truncated.has_value());
}

TEST_CASE("varmap importer", "[gslib][import]") {
    const fs::path dir = gwtest::oracle_dir() / "varmap_2d_scattered";
    json v = par_values("varmap", dir / "varmap.par");
    auto setup = imp::varmap_setup(v);
    REQUIRE(setup.has_value());
    auto maps = imp::varmap(dir / "varmap.out", *setup);
    REQUIRE(maps.has_value());
    REQUIRE(maps->size() == 2);
    const auto& m = (*maps)[0];
    CHECK(m.lag_grid.nx == 21);
    CHECK(m.lag_grid.ny == 21);
    CHECK(m.lag_grid.nz == 1);
    CHECK(m.lag_grid.xmn == Approx(-25.0));
    CHECK(m.values.size() == 441);
    CHECK(m.pairs.size() == 441);
    CHECK(m.values[0] == Approx(30.88314));
    CHECK(m.pairs[0] == 31);
    CHECK((*maps)[1].est == Estimator::CrossSemivariogram);
    // Symmetric: cell(h) and cell(-h) hold the same value and pair count.
    CHECK(m.pairs[0] == m.pairs[440]);
}

TEST_CASE("grid and realization importers", "[gslib][import]") {
    GridDef g;   // the fixtures' 25 x 25 grid of 2 x 2 cells
    g.nx = g.ny = 25;
    g.xmn = g.ymn = 1.0;
    g.xsiz = g.ysiz = 2.0;
    auto grid = imp::grid(gwtest::oracle_dir() / "kt3d_2d_ok" / "kt3d.out", g, -999.0);
    REQUIRE(grid.has_value());
    CHECK(grid->band_names == std::vector<std::string>{"Estimate", "EstimationVariance"});
    CHECK(grid->bands[0][0] == Approx(4.751));
    auto wrong = imp::grid(gwtest::oracle_dir() / "kt3d_2d_ok" / "kt3d.out", GridDef{}, -999.0);
    REQUIRE_FALSE(wrong.has_value());
    CHECK(detail_code(wrong.error()) == imp::kBadOutput);

    const fs::path work = gwtest::work_dir("import_real");
    auto st = imp::realizations(gwtest::oracle_dir() / "sgsim_2d_10real" / "sgsim.out", g, 0, -99.0,
                                work / "stack.gwgrid");
    REQUIRE(st.has_value());
    CHECK(st->realizations() == 10);
    auto r0 = st->read(0);
    REQUIRE(r0.has_value());
    CHECK((*r0)[0] == Approx(2.7423f));
}

TEST_CASE("trn, declus summary, points and vmodel importers", "[gslib][import]") {
    auto t = imp::trn(gwtest::oracle_dir() / "nscore_cluster_wt" / "nscore.trn");
    REQUIRE(t.has_value());
    CHECK(t->table.front().first == Approx(0.06));
    CHECK(t->table.front().second == Approx(-2.52518));
    CHECK(std::is_sorted(t->table.begin(), t->table.end()));
    const fs::path work = gwtest::work_dir("import_misc");
    REQUIRE(imp::write_trn(work / "copy.trn", *t).has_value());
    auto t2 = imp::trn(work / "copy.trn");
    REQUIRE(t2.has_value());
    CHECK(t2->table == t->table);

    auto d = imp::declus_summary(gwtest::oracle_dir() / "declus_2d" / "declus.sum");
    REQUIRE(d.has_value());
    CHECK(d->naive_mean == Approx(4.350));
    CHECK(d->cell_sizes.size() == 25);
    CHECK(d->declustered_means[4] == Approx(2.524));

    const std::vector<std::string> exported = {"Xlocation", "Ylocation", "Primary", "Secondary", "Declustering Weight"};
    auto p = imp::points(gwtest::oracle_dir() / "declus_2d" / "declus.out", exported, 140, std::nullopt);
    REQUIRE(p.has_value());
    CHECK(p->prefix_matched);
    REQUIRE(p->columns.size() == 1);
    CHECK(p->columns[0].name == "Declustering Weight");
    CHECK(p->columns[0].values[0] == Approx(1.28130));
    auto rows = imp::points(gwtest::oracle_dir() / "declus_2d" / "declus.out", exported, 139, std::nullopt);
    CHECK_FALSE(rows.has_value());
    auto xv = imp::points(gwtest::oracle_dir() / "kt3d_2d_xval" / "kt3d.out", exported, 140, -999.0);
    REQUIRE(xv.has_value());
    CHECK_FALSE(xv->prefix_matched);
    CHECK(xv->columns.size() == 7);

    auto vm = imp::vmodel(gwtest::oracle_dir() / "vmodel_spherical" / "vmodel.var");
    REQUIRE(vm.has_value());
    REQUIRE(vm->size() == 4);
    CHECK((*vm)[0].lags[1].value == Approx(0.20001));
}
