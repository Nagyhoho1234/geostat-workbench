// D46 (label gslib_live; skipped without the executables): gslib.ik3d behind
// the indicator-kriging request against the stored ik3d oracle fixtures
// (tests/oracle/v1/ik3d_full_sk, ik3d_median_ok: same data, grid and models)
// and against native.ik3d on the same request. Tolerance 1e-3: the
// cross-compiler oracle tolerance (gfortran on Linux, tests/oracle/README.md);
// with the oracle compiler (ifx) the printed digits match (5e-5).
#include "gslib_test_support.hpp"

#include "gw/estim/ik3d.hpp"
#include "gw/estim/krige3d.hpp"
#include "gw/gslib/services.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>

using namespace gw;
using namespace gw::gslib;

namespace {

VariogramModel model(int it, double azimuth, double amax, double amin) {
    VariogramModel m;
    m.nugget_micro = 0.1;
    Structure s;
    s.type = it == 1 ? StructureType::Spherical : StructureType::Exponential;
    s.sill = 0.9;
    // GSLIB a is the practical range; the unified exponential length is a/3.
    s.length = it == 1 ? amax : amax / 3.0;
    s.aniso.azimuth = azimuth;
    s.aniso.anis1 = amin / amax;
    m.structures.push_back(s);
    return m;
}

GridDef ik_grid() {
    GridDef g;
    g.nx = 25;
    g.ny = 25;
    g.xmn = 1.0;
    g.ymn = 1.0;
    g.xsiz = 2.0;
    g.ysiz = 2.0;
    return g;
}

double worst_vs_oracle(const Grid& g, const std::string& id) {
    geoeas::ReadOptions ro;
    ro.unest = {-9.9999};
    auto t = geoeas::read(gwtest::oracle_dir() / id / "ik3d.out", ro);
    REQUIRE(t);
    REQUIRE(t->columns.size() == g.bands.size());
    double worst = 0.0;
    for (std::size_t k = 0; k < g.bands.size(); ++k)
        for (std::size_t i = 0; i < g.bands[k].size(); ++i) {
            CHECK(std::isnan(g.bands[k][i]) == std::isnan(t->columns[k][i]));
            if (std::isfinite(g.bands[k][i]) && std::isfinite(t->columns[k][i]))
                worst = std::max(worst, std::abs(g.bands[k][i] - t->columns[k][i]));
        }
    return worst;
}

}  // namespace

TEST_CASE("live: gslib.ik3d reproduces the ik3d oracle and native.ik3d", "[gslib][live][ik3d]") {
    if (!gwtest::gslib_available("ik3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    estim::register_estim_services(reg);
    auto g = reg.create<engines::IIndicatorKriger>(engines::ids::kGslibIk3d);
    auto n = reg.create<engines::IIndicatorKriger>(engines::ids::kIk3D);
    REQUIRE(g);
    REQUIRE(n);
    const Dataset ds = gwtest::cluster_dataset();
    struct Variant {
        const char* oracle;
        bool median;
        engines::IndicatorKrigeParams::Type type;
        VariogramModel m;
    };
    const Variant variants[] = {
        {"ik3d_full_sk", false, engines::IndicatorKrigeParams::Type::Simple, model(1, 0.0, 15.0, 15.0)},
        {"ik3d_median_ok", true, engines::IndicatorKrigeParams::Type::Ordinary, model(2, 45.0, 20.0, 10.0)},
    };
    for (const auto& v : variants) {
        INFO(v.oracle);
        IndicatorModelSet set;
        set.cutoffs = {0.5, 1.0, 2.5, 5.0, 10.0};
        set.median_ik = v.median;
        set.models = v.median ? std::vector<VariogramModel>{v.m} : std::vector<VariogramModel>(5, v.m);
        engines::IndicatorKrigeParams p;
        p.variable = "Primary";
        p.type = v.type;
        p.global_cdf = {0.299, 0.470, 0.725, 0.874, 0.959};
        p.search.min_data = 1;
        p.search.max_data = 16;
        p.search.radii = {25.0, 25.0, 25.0};
        JobContext job;
        auto r = g->run({&ds, &set}, p, ik_grid(), job);
        REQUIRE(r);
        REQUIRE(g->backend_run());
        CHECK(g->backend_run()->program == "ik3d");
        CHECK(r->band_names.front() == "prob_le_0.5");
        const double wo = worst_vs_oracle(*r, v.oracle);
        std::cout << "gslib.ik3d vs oracle " << v.oracle << ": max |diff| " << wo << "\n";
        CHECK(wo <= 1e-3);
        // native.ik3d with ik3d's neighbour order (cluster.dat has many data at equal
        // distance; the default order breaks those ties by data index instead).
        auto nr0 = n->run({&ds, &set}, p, ik_grid(), job);
        REQUIRE(nr0);
        estim::Ik3DOptions opt;
        opt.tie_order = estim::TieOrder::GslibKt3d;
        auto nr = estim::ik3d({&ds, &set}, p, ik_grid(), job, opt);
        REQUIRE(nr);
        double wn = 0.0;
        for (std::size_t k = 0; k < r->bands.size(); ++k)
            for (std::size_t i = 0; i < r->bands[k].size(); ++i) {
                CHECK(std::isnan(r->bands[k][i]) == std::isnan(nr->bands[k][i]));
                if (std::isfinite(r->bands[k][i]) && std::isfinite(nr->bands[k][i]))
                    wn = std::max(wn, std::abs(r->bands[k][i] - nr->bands[k][i]));
            }
        std::cout << "gslib.ik3d vs native.ik3d (" << v.oracle << "): max |diff| " << wn << "\n";
        CHECK(wn <= 1e-3);
    }
}

TEST_CASE("gslib.ik3d refuses what ik3d cannot run", "[gslib][ik3d]") {
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    auto g = reg.create<engines::IIndicatorKriger>(engines::ids::kGslibIk3d);
    REQUIRE(g);
    const Dataset ds = gwtest::cluster_dataset();
    IndicatorModelSet set;
    set.cutoffs = {1.0, 5.0};
    set.models = {model(1, 0, 15, 15), model(1, 0, 15, 15)};
    engines::IndicatorKrigeParams p;
    p.variable = "Primary";
    p.search.radii = {25.0, 25.0, 25.0};
    JobContext job;
    p.order_relations = false;
    auto r = g->run({&ds, &set}, p, ik_grid(), job);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == kNotImplemented);
    p.order_relations = true;
    set.models[1].structures[0].type = StructureType::Gaussian;
    CHECK_FALSE(g->run({&ds, &set}, p, ik_grid(), job));
    set.models[1] = model(1, 0, 15, 15);
    p.search.max_data = 300;
    CHECK_FALSE(g->run({&ds, &set}, p, ik_grid(), job));
}
