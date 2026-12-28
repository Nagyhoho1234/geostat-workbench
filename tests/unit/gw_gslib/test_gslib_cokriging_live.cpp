// Leftovers round, item 3 (label gslib_live; skipped without the executables):
//   * experimental cross semivariogram: vw.directional (native, gamv semantics)
//     against GSLIB gamv (ivtype 2) on cluster.dat Primary/Secondary;
//   * gslib.cokb3d behind the cokriging request against the stored cokb3d
//     oracle (tests/oracle/v1/cokb3d_lmc_ok) and against native.cokrige3d.
#include "gslib_test_support.hpp"

#include "gw/estim/cokrige3d.hpp"
#include "gw/estim/krige3d.hpp"
#include "gw/gslib/services.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
namespace fs = std::filesystem;

namespace {

VariogramModel sph(double c0, double cc) {
    VariogramModel m;
    m.nugget_micro = c0;
    m.structures.push_back({StructureType::Spherical, cc, 15.0, 1.5, {}});
    return m;
}

// cokb3d_lmc_ok: nugget + spherical 15 for Primary, Secondary and the cross member.
CoregionalizationModel cluster_lmc() {
    CoregionalizationModel c;
    c.variables = {"Primary", "Secondary"};
    c.models = {{sph(15, 30), sph(5, 12)}, {sph(6, 14)}};
    return c;
}

double largest_abs(const std::vector<double>& v) {
    double m = 0.0;
    for (double x : v)
        if (std::isfinite(x)) m = std::max(m, std::abs(x));
    return m;
}

std::vector<double> oracle_estimates(const std::string& id) {
    std::ifstream in(gwtest::oracle_dir() / id / "cokb3d.out");
    std::string line;
    for (int k = 0; k < 4; ++k) std::getline(in, line);
    std::vector<double> e;
    double a = 0, b = 0;
    while (in >> a >> b) e.push_back(a == -999.0 ? std::nan("") : a);
    return e;
}

}  // namespace

TEST_CASE("live: cross semivariogram of vw.directional matches GSLIB gamv", "[gslib][live][cokriging]") {
    if (!gwtest::gslib_available("gamv")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    engines::register_engine_services(reg);
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    auto native = reg.create<engines::IExperimentalEngine>(engines::ids::kDirectional);
    auto gamv = reg.create<engines::IExperimentalEngine>(engines::ids::kGslibGamv);
    REQUIRE(native);
    REQUIRE(gamv);
    engines::ExpVarParams p;
    p.variables = {{"Primary", "Primary", Estimator::Semivariogram},
                   {"Secondary", "Primary", Estimator::CrossSemivariogram},
                   {"Secondary", "Secondary", Estimator::Semivariogram}};
    p.directions = {Direction3{0.0, 90.0, 50.0, 0.0, 90.0, 50.0}, Direction3{45.0, 22.5, 10.0, 0.0, 90.0, 50.0}};
    p.lag_spacing = 2.5;
    p.lag_tol = 1.25;
    p.nlags = 10;
    JobContext job;
    const Dataset ds = gwtest::cluster_dataset();
    auto a = native->compute(ds, p, job);
    REQUIRE(a);
    auto b = gamv->compute(ds, p, job);
    REQUIRE(b);
    REQUIRE(a->curves.size() == 6);
    REQUIRE(b->curves.size() == 6);
    double worst = 0.0;
    for (std::size_t c = 0; c < 6; ++c) {
        INFO("curve " << c);
        CHECK(a->curves[c].est == b->curves[c].est);
        CHECK(a->curves[c].head == b->curves[c].head);
        CHECK(a->curves[c].tail == b->curves[c].tail);
        for (const auto& lb : b->curves[c].lags) {   // gamv drops empty bins
            auto it = std::find_if(a->curves[c].lags.begin(), a->curves[c].lags.end(),
                                   [&](const LagBin& x) { return std::abs(x.lag_center - lb.lag_center) < 1e-9; });
            REQUIRE(it != a->curves[c].lags.end());
            CHECK(it->pairs == lb.pairs);
            CHECK(it->mean_distance == Approx(lb.mean_distance).margin(1e-3));   // gamv prints f.3
            // gamv prints 5 significant digits (g12.5 style); 1e-4 relative.
            CHECK(it->value == Approx(lb.value).epsilon(1e-4).margin(1e-6));
            worst = std::max(worst, std::abs(it->value - lb.value) / std::max(std::abs(lb.value), 1e-12));
        }
    }
    std::cout << "cross semivariogram vw.directional vs gamv: max relative difference " << worst << "\n";
    // The cross curve is the cross semivariogram (both variables at both ends).
    CHECK(a->curves[2].est == Estimator::CrossSemivariogram);
}

TEST_CASE("live: gslib.cokb3d behind the cokriging request reproduces the oracle and native.cokrige3d",
          "[gslib][live][cokriging]") {
    if (!gwtest::gslib_available("cokb3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    estim::register_estim_services(reg);
    auto g = reg.create<engines::ICokriger>(engines::ids::kGslibCokb3d);
    REQUIRE(g);
    const Dataset ds = gwtest::cluster_dataset();
    const CoregionalizationModel lmc = cluster_lmc();
    engines::CokrigeInputs in;
    in.data = &ds;
    in.lmc = &lmc;
    engines::CokrigeParams p;
    p.primary = "Primary";
    p.secondaries = {"Secondary"};
    p.type = engines::CokrigeParams::Type::OrdinaryStandardized;
    p.means = {4.35, 4.14};
    p.search.min_data = 1;
    p.search.max_data = 12;
    p.max_secondary = 12;
    p.search.radii = {25.0, 25.0, 25.0};
    const GridDef def = gwtest::cluster_grid();
    JobContext job;
    auto r = g->run(in, p, def, job);
    REQUIRE(r);
    REQUIRE(g->backend_run());
    CHECK(g->backend_run()->par_text.find("\n3\n") != std::string::npos);   // imodel 3 (LMC)
    const auto oracle = oracle_estimates("cokb3d_lmc_ok");
    REQUIRE(oracle.size() == r->bands[0].size());
    double worst = 0.0;
    for (std::size_t i = 0; i < oracle.size(); ++i) {
        if (std::isnan(oracle[i])) {
            CHECK(std::isnan(r->bands[0][i]));
            continue;
        }
        worst = std::max(worst, std::abs(r->bands[0][i] - oracle[i]));
    }
    std::cout << "gslib.cokb3d vs oracle cokb3d_lmc_ok: max |diff| " << worst << "\n";
    CHECK(worst <= gwtest::oracle_margin(1e-4, largest_abs(oracle)));

    // native.cokrige3d (GSLIB tie order) on the same request.
    estim::Cokrige3DOptions opt;
    opt.tie_order = estim::TieOrder::GslibKt3d;
    auto n = estim::cokrige3d(in, p, def, job, opt);
    REQUIRE(n);
    double wn = 0.0;
    for (std::size_t i = 0; i < oracle.size(); ++i)
        if (std::isfinite(oracle[i])) wn = std::max(wn, std::abs(n->bands[0][i] - r->bands[0][i]));
    std::cout << "native.cokrige3d vs gslib.cokb3d: max |est diff| " << wn << "\n";
    CHECK(wn <= 1e-4);

    // Collocated Markov model 1 with a secondary grid (the oracle's true.dat column 2).
    engines::CokrigeParams c = p;
    c.mode = engines::CokrigeParams::Mode::Collocated;
    c.model = engines::CokrigeParams::Model::MarkovModel1;
    c.type = engines::CokrigeParams::Type::Simple;
    c.secondaries.clear();
    c.correlation = 0.6;
    c.secondary_variance = 20.18;
    c.max_secondary = 1;
    c.search.max_data = 12;
    auto t = geoeas::read(gwtest::repo_root() / "third_party/gslib/data/true.dat");
    REQUIRE(t);
    auto sg = std::make_shared<Grid>();
    sg->def = def;
    sg->band_names = {"secondary"};
    sg->bands = {t->columns.at(1)};
    VariogramModel prim = sph(15, 30);
    engines::CokrigeInputs ci;
    ci.data = &ds;
    ci.primary_model = &prim;
    ci.secondary_grid = sg;
    auto rc = g->run(ci, c, def, job);
    REQUIRE(rc);
    const auto oc = oracle_estimates("cokb3d_coloc_mm1");
    double wc = 0.0;
    for (std::size_t i = 0; i < oc.size(); ++i)
        if (std::isfinite(oc[i])) wc = std::max(wc, std::abs(rc->bands[0][i] - oc[i]));
    std::cout << "gslib.cokb3d collocated MM1 vs oracle cokb3d_coloc_mm1: max |diff| " << wc << "\n";
    CHECK(wc <= gwtest::oracle_margin(1e-4, largest_abs(oc)));
}

TEST_CASE("live: gslib.cokb3d refuses an LMC that cokb3d's own check rejects", "[gslib][live][cokriging]") {
    if (!gwtest::gslib_available("cokb3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    estim::register_estim_services(reg);
    auto g = reg.create<engines::ICokriger>(engines::ids::kGslibCokb3d);
    REQUIRE(g);
    const Dataset ds = gwtest::cluster_dataset();
    // PSD (validate passes) but with zero nuggets: cokb3d would stop at its "proceed? (y/n)" prompt.
    CoregionalizationModel lmc = cluster_lmc();
    for (auto& row : lmc.models)
        for (auto& m : row) m.nugget_micro = 0.0;
    REQUIRE(lmc.validate().has_value());
    engines::CokrigeInputs in;
    in.data = &ds;
    in.lmc = &lmc;
    engines::CokrigeParams p;
    p.primary = "Primary";
    p.secondaries = {"Secondary"};
    p.search.radii = {25.0, 25.0, 25.0};
    JobContext job;
    auto r = g->run(in, p, gwtest::cluster_grid(), job);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.gslib.cokb3d_not_posdef");
    CHECK(r.error().message.find("nugget") != std::string::npos);
    // native.cokrige3d accepts the same model.
    auto n = estim::cokrige3d(in, p, gwtest::cluster_grid(), job, {});
    CHECK(n.has_value());
}
