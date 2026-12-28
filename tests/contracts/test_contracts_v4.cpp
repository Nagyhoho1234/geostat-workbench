// contracts-v4 (integration I3): additive contract changes.
//   * ISimulator::run_notes() (virtual; native.sgsim / native.sisim override it)
//   * SimParams: max_previous_nodes, categorical, global_distribution,
//     zmin/zmax, lower/middle/upper tails, weight_set — honoured by the
//     registered simulators (estim::effective_options)
//   * ReproductionCheck::realizations, .gwproj reproduction_check schema 2
//     (version-1 payloads read as 0 … n-1)
#include "gw/app/services.hpp"
#include "gw/engines/services.hpp"
#include "gw/model/persistence.hpp"
#include "gw/model/project.hpp"

#if GW_CONTRACTS_HAVE_ESTIM
#include "gw/estim/sim.hpp"
#endif

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>

using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

Dataset small_dataset(std::uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 20.0);
    Dataset d;
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (int i = 0; i < 30; ++i) {
        const double xi = u(rng), yi = u(rng);
        x.values.push_back(xi);
        y.values.push_back(yi);
        v.values.push_back(1.0 + std::sin(xi / 4.0) + 0.05 * yi);
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    WeightSet w;
    w.name = "declus";
    w.w.assign(30, 1.0);
    w.w[0] = 3.0;
    d.weights.push_back(w);
    return d;
}

VariogramModel sph(double sill, double range) {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures.push_back(s);
    return m;
}

GridDef grid10() {
    GridDef g;
    g.nx = g.ny = 10;
    g.nz = 1;
    g.xmn = g.ymn = 1.0;
    g.zmn = 0.5;
    g.xsiz = g.ysiz = 2.0;
    return g;
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("gw_contracts_v4_" + ObjectId::generate().to_string().substr(0, 8));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

bool contains_text(const std::vector<std::string>& notes, const std::string& text) {
    for (const auto& n : notes)
        if (n.find(text) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("contracts-v4: SimParams defaults keep the contracts-v3 behaviour", "[contracts][v4]") {
    SimParams p;
    CHECK(p.max_previous_nodes < 0);
    CHECK_FALSE(p.categorical);
    CHECK(p.global_distribution.empty());
    CHECK_FALSE(p.zmin);
    CHECK_FALSE(p.zmax);
    CHECK(p.lower_tail.option == 1);
    CHECK(p.middle_tail.option == 1);
    CHECK(p.upper_tail.option == 1);
    CHECK_FALSE(p.weight_set);

    struct NoNotes final : ISimulator {
        std::string_view id() const override { return "test.sim"; }
        Result<GridStack> run(const SimInputs&, const SimParams&, const GridDef&, const fs::path&,
                              JobContext&) override {
            return not_implemented("test");
        }
    } sim;
    const ISimulator& base = sim;
    CHECK(base.run_notes().empty());   // default notes channel
}

TEST_CASE("contracts-v4: ReproductionCheck records its realizations (schema 2, v1 read back)", "[contracts][v4]") {
    TempDir tmp;
    Project p;
    ReproductionCheck rc;
    rc.realization_variograms.resize(3);
    rc.realization_quantiles = {{1.0}, {2.0}, {3.0}};
    rc.quantile_levels = {0.5};
    rc.data_quantiles = {1.5};
    rc.realizations = {4, 7, 9};
    const ObjectId id = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, id, ObjectValue{rc}, "check")));
    const fs::path dir = tmp.path / "R.gwproj";
    REQUIRE(p.save_as(dir));
    const persistence::Layout L{dir};
    nlohmann::json obj;
    {
        std::ifstream in(L.object_json(id));
        in >> obj;
    }
    CHECK(obj["schema_version"] == 2);
    CHECK(obj["payload"]["realizations"] == nlohmann::json::array({4, 7, 9}));
    {
        auto q = Project::open(dir);
        REQUIRE(q);
        const auto* back = q->get(Ref<ReproductionCheck>{id});
        REQUIRE(back);
        CHECK(back->realizations == std::vector<std::int64_t>{4, 7, 9});
    }
    // A check written by WS12 (schema version 1, no "realizations").
    obj["schema_version"] = 1;
    obj["payload"].erase("realizations");
    {
        std::ofstream out(L.object_json(id), std::ios::trunc);
        out << obj.dump(1);
    }
    auto q = Project::open(dir);
    REQUIRE(q);
    const auto* old = q->get(Ref<ReproductionCheck>{id});
    REQUIRE(old);
    CHECK(old->realizations == std::vector<std::int64_t>{0, 1, 2});
}

#if GW_CONTRACTS_HAVE_ESTIM
TEST_CASE("contracts-v4: registered simulators honour SimParams and report run notes", "[contracts][v4]") {
    ServiceRegistry reg;
    app::register_all_services(reg);
    TempDir tmp;
    const Dataset d = small_dataset(11);
    const VariogramModel m = sph(1.0, 8.0);
    const GridDef g = grid10();
    JobContext ctx;

    SECTION("native.sisim: categorical, global pdf and weight set from SimParams") {
        auto sim = reg.create<ISimulator>(ids::kSisim);
        REQUIRE(sim);
        IndicatorModelSet ims;
        ims.cutoffs = {1.0, 2.0};
        ims.models = {sph(0.2, 6.0), sph(0.2, 6.0)};
        Dataset cat = d;
        for (auto& v : cat.columns[2].values) v = v < 1.2 ? 1.0 : 2.0;
        SimInputs in;
        in.data = &cat;
        in.indicator_models = &ims;
        SimParams p;
        p.method = SimParams::Method::SequentialIndicator;
        p.kriging.type = KrigeParams::Type::Simple;
        p.kriging.variable = "v";
        p.kriging.search.radii = {20, 20, 20};
        p.kriging.search.max_data = 8;
        p.realizations = 2;
        p.categorical = true;
        p.weight_set = "declus";
        auto st = sim->run(in, p, g, tmp.path / "sisim.gwgrid", ctx);
        REQUIRE(st);
        // Every simulated value is a category code: the categorical flag reached sisim.
        for (std::int64_t r = 0; r < st->realizations(); ++r) {
            auto band = st->read(r);
            REQUIRE(band);
            bool codes = true;
            for (float v : *band) codes = codes && (v == 1.0f || v == 2.0f);
            CHECK(codes);
        }
        CHECK(contains_text(sim->run_notes(), "global pdf taken from the data (weighted)"));

        p.global_distribution = {0.5, 0.5};
        auto st2 = sim->run(in, p, g, tmp.path / "sisim2.gwgrid", ctx);
        REQUIRE(st2);
        CHECK_FALSE(contains_text(sim->run_notes(), "taken from the data"));
    }

    SECTION("native.sgsim: weight set and tails of its own normal-score table") {
        auto sim = reg.create<ISimulator>(ids::kSgsim);
        REQUIRE(sim);
        SimInputs in;
        in.data = &d;
        in.model = &m;
        SimParams p;
        p.kriging.type = KrigeParams::Type::Simple;
        p.kriging.variable = "v";
        p.kriging.search.radii = {20, 20, 20};
        p.kriging.search.max_data = 8;
        p.realizations = 1;
        p.max_previous_nodes = 4;
        p.zmin = -10.0;
        p.zmax = 10.0;
        p.lower_tail = {1, 1.0};
        p.upper_tail = {2, 1.5};
        p.weight_set = "declus";
        auto st = sim->run(in, p, g, tmp.path / "sgsim.gwgrid", ctx);
        REQUIRE(st);
        CHECK(contains_text(sim->run_notes(), "normal-score table built from the"));

        const auto o = estim::effective_options(estim::SgsimOptions{}, p);
        CHECK(o.max_previous_nodes == 4);
        CHECK(o.weight_set == std::optional<std::string>("declus"));
        CHECK(o.upper.option == 2);
        CHECK(o.upper.param == 1.5);
        CHECK(o.zmin == std::optional<double>(-10.0));
        // Defaults leave the simulator's own options alone.
        estim::SgsimOptions own;
        own.max_previous_nodes = 12;
        own.weight_set = "own";
        const auto kept = estim::effective_options(own, SimParams{});
        CHECK(kept.max_previous_nodes == 12);
        CHECK(kept.weight_set == std::optional<std::string>("own"));
    }
}
#endif
