// Live GSLIB tests (label gslib_live): the GslibGamv engine and the
// orchestrator with the real executables. Skipped when they are absent.
#include "gslib_test_support.hpp"

#include "gw/gslib/importers.hpp"
#include "gw/gslib/services.hpp"

#include "core/ParFile.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

TEST_CASE("live: GslibGamv engine reproduces the gamv oracle on cluster.dat", "[gslib][live]") {
    if (!gwtest::gslib_available("gamv")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    engines::ServiceRegistry reg;
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    register_gslib_services(reg, env, gwtest::schemas_dir());
    auto engine = reg.create<engines::IExperimentalEngine>(engines::ids::kGslibGamv);
    REQUIRE(engine);
    engines::ExpVarParams p;
    p.variables = {{"Primary", "Primary", Estimator::Semivariogram}};
    p.directions = {Direction3{0.0, 90.0, 50.0, 0.0, 90.0, 50.0}, Direction3{0.0, 22.5, 10.0, 0.0, 90.0, 50.0},
                    Direction3{45.0, 22.5, 10.0, 0.0, 90.0, 50.0}, Direction3{90.0, 22.5, 10.0, 0.0, 90.0, 50.0},
                    Direction3{135.0, 22.5, 10.0, 0.0, 90.0, 50.0}};
    p.lag_spacing = 2.5;
    p.lag_tol = 1.25;
    p.nlags = 10;
    JobContext job;
    auto ev = engine->compute(gwtest::cluster_dataset(), p, job);
    REQUIRE(ev.has_value());
    REQUIRE(ev->curves.size() == 5);

    // Oracle: the same request, first variogram of gamv_2d.
    auto op = gwtest::op("gamv");
    QString err;
    const fs::path dir = gwtest::oracle_dir() / "gamv_2d";
    auto m = readParFile(op.schema, QString::fromStdWString((dir / "gamv.par").wstring()), &err);
    REQUIRE(m.has_value());
    auto setup = importers::gamv_setup(from_variant_map(*m));
    REQUIRE(setup.has_value());
    auto oracle = importers::gamv(dir / "gamv.out", *setup);
    REQUIRE(oracle.has_value());
    for (std::size_t d = 0; d < 5; ++d) {
        INFO("direction " << d);
        REQUIRE(ev->curves[d].lags.size() == oracle->curves[d].lags.size());
        for (std::size_t k = 0; k < ev->curves[d].lags.size(); ++k) {
            CHECK(ev->curves[d].lags[k].pairs == oracle->curves[d].lags[k].pairs);
            CHECK(ev->curves[d].lags[k].value == Approx(oracle->curves[d].lags[k].value).epsilon(1e-5));
        }
        CHECK(ev->curves[d].head == "Primary");
    }
    // Unsupported requests are refused, not approximated.
    engines::ExpVarParams w = p;
    w.weight_set = "file";
    auto refused = engine->compute(gwtest::cluster_dataset(), w, job);
    REQUIRE_FALSE(refused.has_value());
    CHECK(detail_code(refused.error()) == gw::kNotImplemented);
}

TEST_CASE("live: cancelling a long sgsim kills it", "[gslib][live]") {
    if (!gwtest::gslib_available("sgsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    BindingContext ctx;
    ctx.data = Ref<Dataset>{gwtest::add(p, gwtest::cluster_dataset(), "cluster")};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, gwtest::unit_sill_model(), "unit")};
    GridDef g;
    g.nx = 400;
    g.ny = 400;
    g.nz = 10;
    g.xsiz = g.ysiz = 0.125;
    ctx.grid = Ref<GridDef>{gwtest::add(p, g, "fine grid")};
    ctx.realizations = 50;
    auto op = gwtest::op("sgsim");
    auto b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    JobContext job;
    std::thread canceller([&job] {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        job.request_cancel();
    });
    const auto t0 = std::chrono::steady_clock::now();
    auto r = orch.run(p, op, *b, job);
    canceller.join();
    REQUIRE(r.has_value());
    CHECK(r->state == RunRecord::State::Cancelled);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 20.0);
}
