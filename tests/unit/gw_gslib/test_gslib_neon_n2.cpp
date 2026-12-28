// Regression tests of the Neon review fix round n2 (docs/review/neon-verdicts.md),
// the gw_gslib side of two n2 findings:
//   N-12  gslib.kt3d with a drift and the default (unlimited) search radius
//         (live; skipped without the GSLIB executables)
//   N-69  the declus summary names the cell size declus.f really used
#include "gslib_test_support.hpp"

#include "gw/gslib/importers.hpp"
#include "gw/gslib/orchestrator.hpp"
#include "gw/gslib/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;

TEST_CASE("N-12: gslib.kt3d linear drift with the unlimited default radius reproduces a plane",
          "[gslib][live][neon][n2]") {
    if (!gwtest::gslib_available("kt3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    auto est = reg.create<engines::IEstimator>(engines::ids::kGslibKt3d);
    REQUIRE(est);
    // v = 1 + 0.2 x + 0.3 y: universal kriging with a linear drift is exact for it.
    std::mt19937 rng(17);
    std::uniform_real_distribution<double> u(0.0, 100.0);
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (int i = 0; i < 40; ++i) {
        const double xi = u(rng), yi = u(rng);
        x.values.push_back(xi);
        y.values.push_back(yi);
        v.values.push_back(1.0 + 0.2 * xi + 0.3 * yi);
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 60.0;
    m.structures = {s};
    engines::KrigeParams p;
    p.type = engines::KrigeParams::Type::UniversalDrift;
    p.variable = "v";
    p.drift_terms = {true, true, false, false, false, false, false, false, false};
    p.search.max_data = 16;
    p.search.min_data = 4;   // radii stay at their 1e21 default
    GridDef g;
    g.nx = g.ny = 5;
    g.xmn = g.ymn = 10.0;
    g.xsiz = g.ysiz = 20.0;
    JobContext ctx;
    auto r = est->run(d, m, p, g, ctx);
    REQUIRE(r);
    const auto* e = r->band("estimate");
    REQUIRE(e);
    for (std::int64_t iy = 0; iy < g.ny; ++iy)
        for (std::int64_t ix = 0; ix < g.nx; ++ix) {
            const double xc = g.xmn + static_cast<double>(ix) * g.xsiz, yc = g.ymn + static_cast<double>(iy) * g.ysiz;
            const double z = (*e)[static_cast<std::size_t>(g.index(ix, iy))];
            INFO("node " << ix << "," << iy);
            REQUIRE(std::isfinite(z));   // was -999 (unestimated) everywhere
            CHECK(z == Approx(1.0 + 0.2 * xc + 0.3 * yc).margin(1e-3));
        }
    bool noted = false;
    for (const auto& n : est->run_notes()) noted = noted || n.find("unlimited search radius") != std::string::npos;
    CHECK(noted);
}

TEST_CASE("N-69: declus optimum follows declus.f (strictly better than naive; ncell = 1 takes the last)",
          "[gslib][neon][n2]") {
    DeclusterResult r;
    r.naive_mean = 2.0;
    r.cell_sizes = {5.0, 10.0, 15.0};
    r.declustered_means = {2.3, 2.1, 2.2};
    importers::declus_choose_optimum(r, /*maximize*/ false, 3);
    // No size lowers the mean: declus keeps equal weights (size 0).
    CHECK(r.chosen_cell_size == 0.0);
    CHECK(r.declustered_mean == 2.0);
    importers::declus_choose_optimum(r, /*maximize*/ true, 3);
    CHECK(r.chosen_cell_size == 5.0);
    CHECK(r.declustered_mean == 2.3);
    r.declustered_means = {1.9, 1.8, 1.8};   // a tie keeps the first
    importers::declus_choose_optimum(r, false, 3);
    CHECK(r.chosen_cell_size == 10.0);
    r.cell_sizes = {5.0, 10.0};
    r.declustered_means = {1.5, 2.5};
    importers::declus_choose_optimum(r, false, 1);   // ncell = 1: the last size tried wins
    CHECK(r.chosen_cell_size == 10.0);
    CHECK(r.declustered_mean == 2.5);
    // The GSLIB oracle summary (declus_2d, minimising): its optimum lowers the naive mean.
    auto o = importers::declus_summary(gwtest::oracle_dir() / "declus_2d" / "declus.sum");
    REQUIRE(o);
    importers::declus_choose_optimum(*o, false, static_cast<int>(o->cell_sizes.size()) - 1);
    CHECK(o->declustered_mean <= o->naive_mean);
    for (std::size_t i = 0; i < o->cell_sizes.size(); ++i)
        if (o->cell_sizes[i] == o->chosen_cell_size) CHECK(o->declustered_means[i] == o->declustered_mean);
}
