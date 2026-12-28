// contracts-v3 (integration I2): additive contract changes.
//   * Project delivers events after the undo stack is updated
//   * Project::finish_run(RunCompletion): exit code and run notes
//   * IEstimator::run_notes() and cross_validate(..., const GridDef*)
//   * IVariogramMapEngine (gs.polar_grid.map default) and rasterize_sector_curves
//   * gw::model_curve / model_curves_like
//   * gw::app::register_all_services
#include "gw/app/services.hpp"
#include "gw/engines/services.hpp"
#include "gw/model/model_curve.hpp"
#include "gw/model/project.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <random>

using Catch::Approx;
using namespace gw;
using namespace gw::engines;

namespace {

Dataset random_dataset(std::size_t n, std::uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 100.0);
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (std::size_t i = 0; i < n; ++i) {
        const double xi = u(rng), yi = u(rng);
        x.values.push_back(xi);
        y.values.push_back(yi);
        v.values.push_back(std::sin(xi / 15.0) + std::cos(yi / 25.0) + 0.1 * u(rng) / 100.0);
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

VariogramModel sph(double sill, double range, double nugget_error = 0.0) {
    VariogramModel m;
    m.nugget_error = nugget_error;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures.push_back(s);
    return m;
}

}  // namespace

TEST_CASE("contracts-v3: listeners see the updated undo stack", "[contracts][v3]") {
    Project p;
    bool can_undo_seen = false, can_redo_seen = true;
    std::string label;
    const int tok = p.subscribe([&](std::span<const ChangeEvent>) {
        can_undo_seen = p.can_undo();
        can_redo_seen = p.can_redo();
        label = p.undo_label();
    });
    const ObjectId id = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, id, ObjectValue{GridDef{}}, "grid")));
    CHECK(can_undo_seen);
    CHECK_FALSE(can_redo_seen);
    CHECK_FALSE(label.empty());
    REQUIRE(p.undo());
    CHECK_FALSE(can_undo_seen);
    CHECK(can_redo_seen);
    REQUIRE(p.redo());
    CHECK(can_undo_seen);
    CHECK_FALSE(can_redo_seen);
    p.unsubscribe(tok);
}

TEST_CASE("contracts-v3: finish_run records exit code and run notes", "[contracts][v3]") {
    Project p;
    RunRecord rec;
    rec.operation = "native.krige3d";
    rec.notes = {"binding note"};
    const ObjectId run = p.begin_run(rec);
    Project::RunCompletion c;
    c.state = RunRecord::State::Succeeded;
    c.exit_code = 7;
    c.notes = {"block kriging: no error nugget"};
    c.log_tail = "done";
    REQUIRE(p.finish_run(run, std::move(c)));
    const auto* r = p.get(Ref<RunRecord>{run});
    REQUIRE(r);
    CHECK(r->state == RunRecord::State::Succeeded);
    CHECK(r->exit_code == 7);
    REQUIRE(r->notes.size() == 2);
    CHECK(r->notes[0] == "binding note");
    CHECK(r->notes[1] == "block kriging: no error nugget");
    CHECK(r->log_tail == "done");
    // The old overload still works and keeps the exit code.
    const ObjectId run2 = p.begin_run(rec);
    REQUIRE(p.finish_run(run2, RunRecord::State::Failed, {}, "x"));
    CHECK(p.get(Ref<RunRecord>{run2})->exit_code == 0);
}

TEST_CASE("contracts-v3: register_all_services registers every library", "[contracts][v3]") {
    ServiceRegistry reg;
    app::register_all_services(reg);
    app::register_all_services(reg);   // twice is harmless
    CHECK(reg.info(ids::kPolarGrid));
    CHECK(reg.info(ids::kDirectional));
    CHECK(reg.info(ids::kPolarGridMap));
    CHECK(reg.default_id(ServiceKind::VariogramMapEngine) == std::string(ids::kPolarGridMap));
    if (app::have_estim_services()) CHECK(reg.info(ids::kKrige3D));
    if (app::have_gslib_services()) {
        CHECK(reg.info(ids::kGslibGamv));
        CHECK(reg.info(ids::kGslibVarmap));
    }
    CHECK(service_kind_name(ServiceKind::VariogramMapEngine) == "variogram_map_engine");
}

TEST_CASE("contracts-v3: estimator run notes and cross-validation grid", "[contracts][v3]") {
    ServiceRegistry reg;
    app::register_all_services(reg);
    const Dataset d = random_dataset(120, 5);
    GridDef g;
    g.nx = 10;
    g.ny = 10;
    g.xmn = 5;
    g.ymn = 5;
    g.xsiz = 10;
    g.ysiz = 10;
    KrigeParams kp;
    kp.variable = "v";
    kp.block_discretization = {2, 2, 1};
    JobContext ctx;
    for (std::string_view id : {ids::kGsKriging, ids::kKrige3D}) {
        auto est = reg.create<IEstimator>(id);
        if (!est) continue;
        INFO(id);
        auto grid = est->run(d, sph(1.0, 40.0, 0.2), kp, g, ctx);
        REQUIRE(grid.has_value());
        bool block_note = false;
        for (const auto& n : est->run_notes()) block_note = block_note || n.find("error nugget") != std::string::npos;
        CHECK(block_note);
        KrigeParams pk = kp;
        pk.block_discretization = {1, 1, 1};
        auto cv = est->cross_validate(d, sph(1.0, 40.0), pk, ctx, &g);
        REQUIRE(cv.has_value());
        auto cv2 = est->cross_validate(d, sph(1.0, 40.0), pk, ctx);
        REQUIRE(cv2.has_value());
    }
}

TEST_CASE("contracts-v3: variogram map engine", "[contracts][v3]") {
    ServiceRegistry reg;
    app::register_all_services(reg);
    auto engine = reg.create_default<IVariogramMapEngine>();
    REQUIRE(engine);
    CHECK(engine->id() == ids::kPolarGridMap);
    ExpVarParams p;
    p.variables = {VariablePair{"v", "v", Estimator::Semivariogram, 0.0}};
    p.lag_spacing = 8.0;
    p.nlags = 5;
    p.polar_angle_sectors = 6;
    JobContext ctx;
    auto map = engine->compute(random_dataset(150, 9), p, ctx);
    REQUIRE(map.has_value());
    CHECK(map->lag_grid.nx == 21);
    CHECK(map->lag_grid.ny == 21);
    CHECK(map->values.size() == 441u);
    std::size_t finite = 0;
    for (double v : map->values) finite += std::isfinite(v) ? 1u : 0u;
    CHECK(finite > 100u);
    // Same as rasterising the polar-grid sectors directly.
    auto pg = reg.create<IExperimentalEngine>(ids::kPolarGrid);
    REQUIRE(pg);
    ExpVarParams q = p;
    q.polar_angle_sectors = 12;   // N-32: the map engine uses two angular bins per sector
    for (int k = 0; k < 6; ++k) {
        Direction3 dir;
        dir.azimuth = k * 30.0;
        dir.az_tol = 15.0;
        q.directions.push_back(dir);
    }
    auto ev = pg->compute(random_dataset(150, 9), q, ctx);
    REQUIRE(ev.has_value());
    const VariogramMap direct = rasterize_sector_curves(*ev, 6);
    REQUIRE(direct.values.size() == map->values.size());
    for (std::size_t i = 0; i < direct.values.size(); ++i) {
        if (std::isnan(direct.values[i])) CHECK(std::isnan(map->values[i]));
        else CHECK(map->values[i] == Approx(direct.values[i]));
    }
}

TEST_CASE("contracts-v3: model curves follow the model's gamma", "[contracts][v3]") {
    VariogramModel m = sph(2.0, 30.0, 0.5);
    m.structures[0].aniso.azimuth = 30.0;
    m.structures[0].aniso.anis1 = 0.5;
    Direction3 dir;
    dir.azimuth = 120.0;
    dir.dip = 10.0;
    const DirectionalCurve c = model_curve(m, dir, 2.5, 12);
    REQUIRE(c.lags.size() == 12u);
    const double deg = std::numbers::pi / 180.0;
    for (std::size_t k = 0; k < c.lags.size(); ++k) {
        const double h = 2.5 * static_cast<double>(k + 1);
        CHECK(c.lags[k].mean_distance == Approx(h));
        const double dx = h * std::cos(10 * deg) * std::sin(120 * deg);
        const double dy = h * std::cos(10 * deg) * std::cos(120 * deg);
        const double dz = h * std::sin(10 * deg);
        CHECK(c.lags[k].value == Approx(m.gamma(dx, dy, dz)));
    }
    ExperimentalVariogram ev;
    ev.lag_spacing = 4.0;
    ev.nlags = 3;
    DirectionalCurve e;
    e.head = e.tail = "v";
    e.dir.azimuth = 45.0;
    ev.curves = {e, e};
    const auto curves = model_curves_like(m, ev);
    REQUIRE(curves.size() == 2u);
    CHECK(curves[1].head == "v");
    CHECK(curves[1].lags.size() == 3u);
    CHECK(curves[1].lags[2].lag_center == Approx(12.0));
}
