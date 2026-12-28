// Live (label gslib_live): GSLIB postsim / postsim2 run on a GridStack of the
// project and their output bound back as a Grid with the native postsim band
// names, compared with gw::estim::postsim (E-G-10 / E18, E-WS11-7).
// Skipped when the executables are absent.
#include "gslib_test_support.hpp"

#include "gw/estim/sim.hpp"
#include "gw/gslib/importers.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 11;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

// 6 x 5 x 2 grid, 20 realizations; values on a 1/64 lattice (exact in float32 and in GSLIB's g14.7 output).
GridStack stack(const fs::path& storage) {
    GridDef g;
    g.nx = 6;
    g.ny = 5;
    g.nz = 2;
    g.xmn = 1005.0;
    g.ymn = 2010.0;
    g.zmn = 1.0;
    g.xsiz = 10.0;
    g.ysiz = 20.0;
    g.zsiz = 2.0;
    auto st = GridStack::create(g, 20, storage);
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < 20; ++r) {
        std::vector<float> v(static_cast<std::size_t>(g.cell_count()));
        for (std::size_t i = 0; i < v.size(); ++i)
            v[i] = static_cast<float>(std::round((1.0 + 3.0 * hash01(i * 131 + static_cast<std::uint64_t>(r))) * 64.0) / 64.0);
        REQUIRE(st->write(r, v).has_value());
    }
    return std::move(*st);
}

}  // namespace

TEST_CASE("live: gslib postsim on a GridStack is imported as a Grid with native band names", "[gslib][live][postsim]") {
    if (!gwtest::gslib_available("postsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("postsim_live");
    Project p;
    const ObjectId sid = gwtest::add(p, stack(dir / "s.gwgrid"), "realizations");
    const GridStack& st = *p.get(Ref<GridStack>{sid});
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);

    struct Case {
        const char* program;
        int iout;
        double outpar;
        estim::PostsimParams::Output native;
    };
    using O = estim::PostsimParams::Output;
    const Case cases[] = {{"postsim", 1, 0.0, O::EtypeVariance}, {"postsim", 2, 2.51, O::Probability},
                          {"postsim", 3, 0.5, O::Quantile},      {"postsim", 4, 0.8, O::Interval},
                          {"postsim2", 1, 0.0, O::EtypeVariance}, {"postsim2", 2, 2.51, O::Probability}};
    for (const Case& c : cases) {
        if (!gwtest::gslib_available(c.program)) continue;
        INFO(c.program << " iout " << c.iout);
        auto op = gwtest::op(c.program);
        auto b = Binder{}.bind(op, BindingContext::from_active(p), p, json{{"iout", c.iout}, {"outpar", c.outpar}}, {});
        REQUIRE(b.has_value());
        REQUIRE(b->runnable());
        JobContext job;
        auto r = orch.run(p, op, *b, job);
        REQUIRE(r.has_value());
        INFO(r->message);
        REQUIRE(r->state == RunRecord::State::Succeeded);
        REQUIRE(r->outputs.size() == 1);
        const Grid* g = p.get(Ref<Grid>{r->outputs.front()});
        REQUIRE(g);
        CHECK(g->def == st.def());   // geometry of the GridStack, not unit cells
        CHECK(g->band_names == importers::postsim_band_names(c.program, c.iout));

        estim::PostsimParams pp;
        pp.output = c.native;
        pp.param = c.outpar;
        JobContext ctx;
        auto native = estim::postsim(st, pp, ctx);
        REQUIRE(native.has_value());
        for (const auto& name : g->band_names) {
            INFO("band " << name);
            const auto* a = g->band(name);
            const auto* n = native->band(name);
            REQUIRE((a && n));
            for (std::size_t i = 0; i < a->size(); ++i) {
                if (name == "prob_above" || name == "mean_above" || name == "mean_below") {
                    // GSLIB counts z >= cutoff, native z > cutoff; no lattice value equals 2.51.
                    if (std::isnan((*n)[i])) CHECK(std::isnan((*a)[i]));
                    else CHECK((*a)[i] == Approx((*n)[i]).margin(2e-4));
                } else if (name == "variance") {
                    CHECK((*a)[i] == Approx((*n)[i]).margin(2e-4));
                } else {
                    CHECK((*a)[i] == Approx((*n)[i]).epsilon(1e-5).margin(2e-4));
                }
            }
        }
    }
}
