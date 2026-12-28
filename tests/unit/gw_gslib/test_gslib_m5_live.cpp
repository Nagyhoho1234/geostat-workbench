// Live (label gslib_live): M5 (integration-ui-project) — GSLIB programs with
// gridded inputs run on a project GridStack: gtsim (categorical realizations
// imported as a GridStack on the input geometry), pixelplt and addcoord (the
// stack written as their gridded input). Skipped without the executables.
#include "gslib_test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <map>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

double u01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return (static_cast<double>(x % 1000003) + 0.5) / 1000003.0;
}

// 12 x 10 x 1 grid, 2 realizations of (approximately) standard normal scores.
GridStack gaussian_stack(const fs::path& storage) {
    GridDef g;
    g.nx = 12;
    g.ny = 10;
    g.nz = 1;
    g.xmn = 2.5;
    g.ymn = 7.5;
    g.zmn = 0.0;
    g.xsiz = 5.0;
    g.ysiz = 5.0;
    g.zsiz = 1.0;
    auto st = GridStack::create(g, 2, storage);
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < 2; ++r) {
        std::vector<float> v(static_cast<std::size_t>(g.cell_count()));
        for (std::size_t i = 0; i < v.size(); ++i) {
            // Box-Muller on two hashed uniforms.
            const double a = u01(i * 977 + static_cast<std::uint64_t>(r) * 31), b = u01(i * 613 + 5 + static_cast<std::uint64_t>(r));
            v[i] = static_cast<float>(std::sqrt(-2.0 * std::log(a)) * std::cos(6.283185307179586 * b));
        }
        REQUIRE(st->write(r, v).has_value());
    }
    return std::move(*st);
}

RunResult run_on_stack(Project& p, const std::string& program, json user = json::object(), std::set<std::string> pins = {}) {
    auto op = gwtest::op(program);
    auto b = Binder{}.bind(op, BindingContext::from_active(p), p, user, std::move(pins));
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    REQUIRE(b->realizations_export);
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    std::string tail;
    for (const auto& l : r->console) tail += l + "\n";
    INFO(program << " " << r->message << "\n" << tail);
    REQUIRE(r->state == RunRecord::State::Succeeded);
    return std::move(*r);
}

}  // namespace

TEST_CASE("live M5: gtsim truncates a project GridStack into categorical realizations", "[gslib][live][M5]") {
    if (!gwtest::gslib_available("gtsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_gtsim");
    Project p;
    const ObjectId sid = gwtest::add(p, gaussian_stack(dir / "g.gwgrid"), "gaussian");
    const GridStack& in = *p.get(Ref<GridStack>{sid});

    const json cats = json::array({json{{"category", 1}, {"proportion", 0.25}}, json{{"category", 2}, {"proportion", 0.25}},
                                   json{{"category", 3}, {"proportion", 0.5}}});
    auto r = run_on_stack(p, "gtsim", json{{"ncat", 3}, {"categories", cats}}, {"ncat", "categories"});
    REQUIRE(r.outputs.size() == 1);
    const GridStack* out = p.get(Ref<GridStack>{r.outputs.front()});
    REQUIRE(out);
    CHECK(out->def() == in.def());
    CHECK(out->realizations() == 2);
    for (std::int64_t k = 0; k < 2; ++k) {
        auto z = in.read(k);
        auto c = out->read(k);
        REQUIRE((z.has_value() && c.has_value()));
        std::map<int, int> counts;
        for (std::size_t i = 0; i < c->size(); ++i) {
            const double v = (*c)[i];
            REQUIRE((v == 1.0 || v == 2.0 || v == 3.0));
            ++counts[static_cast<int>(v)];
            // Thresholds of the standard normal at cdf 0.25 and 0.5: -0.6745 and 0.
            const double g = (*z)[i];
            if (g < -0.70) CHECK(v == 1.0);
            if (g > -0.64 && g < -0.03) CHECK(v == 2.0);
            if (g > 0.03) CHECK(v == 3.0);
        }
        CHECK(counts[3] > counts[1]);
    }
}

TEST_CASE("live M5: pixelplt and addcoord read a project GridStack", "[gslib][live][M5]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_plot");
    Project p;
    const ObjectId sid = gwtest::add(p, gaussian_stack(dir / "g.gwgrid"), "gaussian");
    const GridDef g = p.get(Ref<GridStack>{sid})->def();
    for (const char* program : {"pixelplt", "addcoord"}) {
        if (!gwtest::gslib_available(program)) continue;
        INFO(program);
        const bool plot = std::string(program) == "pixelplt";
        auto r = plot ? run_on_stack(p, program, json{{"gmin", -3.0}, {"gmax", 3.0}, {"ginc", 0.5}, {"ireal", 2}},
                                     {"gmin", "gmax", "ginc", "ireal"})
                      : run_on_stack(p, program, json{{"realization", 2}}, {"realization"});
        CHECK(r.outputs.empty());   // PostScript / points stay in the run directory
        const auto* rec = p.get(Ref<RunRecord>{r.run});
        REQUIRE(rec);
        CHECK(rec->parameters["nx"] == g.nx);
        CHECK(rec->parameters["xmn"].get<double>() == Approx(g.xmn));
        // The PostScript plot / the points with coordinates are in the run directory.
        const fs::path outf = r.workdir / rec->parameters["outfile"].get<std::string>();
        REQUIRE(fs::is_regular_file(outf));
        CHECK(fs::file_size(outf) > 1000);
    }
}
