// m8 integration checks between the three fix rounds of the integration review
// (docs/review/integration-*.md):
//   B x A  the gslib.* services write data by the exchange.hpp rule: a missing
//          value is trimmed, the request's trimming limits are used (pinned,
//          clamped to +/-kTrimLimit so the 1e30 sentinel stays trimmed);
//   B x C  gslib.* and native runs from the shared request record per-part
//          dataset dependencies (a new column does not stale them);
//   C x A  Variogram Studio run records state the result's bin layout and
//          standardisation, and an auto-fit the layout of its lags.
#include "gw/app/native_ops.hpp"
#include "gw/app/services.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"
#include "gw/gslib/exchange.hpp"

#include <nlohmann/json.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <string>

using Catch::Approx;
using namespace gw;

namespace {

const bool kGslibEnv = [] {
#if defined(GW_GSLIB_BIN_TEST)
    if (const char* e = std::getenv("GW_GSLIB_BIN_DIR"); (!e || !*e) && std::string(GW_GSLIB_BIN_TEST).size() > 0)
#if defined(_WIN32)
        _putenv_s("GW_GSLIB_BIN_DIR", GW_GSLIB_BIN_TEST);
#else
        setenv("GW_GSLIB_BIN_DIR", GW_GSLIB_BIN_TEST, 1);
#endif
#endif
    return true;
}();

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 11;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}}, u{"u", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 40.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 5000)) * 40.0);
        v.values.push_back(1.0 + 2.0 * hash01(static_cast<std::uint64_t>(i + 77)));
        u.values.push_back(hash01(static_cast<std::uint64_t>(i + 999)));
    }
    v.values[3] = std::numeric_limits<double>::quiet_NaN();   // a missing value
    ds.columns = {x, y, v, u};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2, 3};
    return ds;
}

VariogramModel sph(double sill, double range) {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures = {s};
    return m;
}

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds, model, grid_id;
    app::Executor exec;
    Fixture() {
        app::register_all_services(reg);
        ds = ObjectId::generate();
        model = ObjectId::generate();
        grid_id = ObjectId::generate();
        GridDef g;
        g.nx = g.ny = 8;
        g.xmn = g.ymn = 2.5;
        g.xsiz = g.ysiz = 5.0;
        REQUIRE(p.execute(add_object(p, ds, ObjectValue{points(50)}, "pts")).has_value());
        REQUIRE(p.execute(add_object(p, model, ObjectValue{sph(1.0, 15.0)}, "m")).has_value());
        REQUIRE(p.execute(add_object(p, grid_id, ObjectValue{g}, "g")).has_value());
        exec = [this](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    }
    app::KrigeJob krige(std::string service) const {
        app::KrigeJob j;
        j.dataset = ds;
        j.model = model;
        j.grid = grid_id;
        j.variable = "v";
        j.service = std::move(service);
        j.params.search.max_data = 12;
        app::apply_project_settings(p, j.params);
        (void)app::fill_search_from_model(j.params.search, *p.get(Ref<VariogramModel>{model}));
        return j;
    }
    app::SimJob sgsim(std::string service) const {
        app::SimJob j;
        j.dataset = ds;
        j.grid = grid_id;
        j.model = model;
        j.variable = "v";
        j.service = std::move(service);
        j.params.realizations = 1;
        j.params.seed = 69069;
        j.params.kriging.search.max_data = 12;
        app::apply_project_settings(p, j.params);
        (void)app::fill_search_from_model(j.params.kriging.search, *p.get(Ref<VariogramModel>{model}));
        return j;
    }
    // Replaces column 'name' of the dataset with 'values' (or adds it).
    void set_column(const std::string& name, double add) {
        Dataset d = *p.get(Ref<Dataset>{ds});
        bool found = false;
        for (auto& c : d.columns)
            if (c.name == name) {
                for (double& x : c.values) x += add;
                found = true;
            }
        if (!found) d.columns.push_back(Column{name, std::vector<double>(d.row_count(), add)});
        REQUIRE(p.execute(replace_object(p, ds, ObjectValue{d})).has_value());
    }
};

// The dataset parts 'id' depends on ("" = the whole dataset).
std::vector<std::string> dataset_parts(const Project& p, ObjectId id, ObjectId ds) {
    std::vector<std::string> parts;
    if (auto info = p.info(id))
        for (const auto& d : info->dependencies)
            if (d.id == ds) parts.push_back(d.part);
    return parts;
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

}  // namespace

TEST_CASE("m8 B x A: gslib.kt3d trims a missing value and uses the request's trimming limits", "[m8][gslib][kt3d]") {
    Fixture f;
    if (!app::service_runnable(f.reg, engines::ids::kGslibKt3d)) SKIP("GSLIB kt3d not available");
    JobContext ctx;
    auto r = app::commit_native(f.p, "gslib.kt3d", app::prepare_krige(f.p, f.reg, f.krige("gslib.kt3d"), ctx), f.exec);
    INFO(r.message);
    REQUIRE(r.ok);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
    REQUIRE(rec);
    const auto& g = rec->parameters.at("gslib");
    CHECK(g.at("tmin").get<double>() == Approx(-gslib::exchange::kTrimLimit));
    CHECK(g.at("tmax").get<double>() == Approx(gslib::exchange::kTrimLimit));
    const Grid* out = f.p.get(Ref<Grid>{r.outputs.front()});
    REQUIRE(out);
    const auto* est = out->band("estimate");
    REQUIRE(est);
    for (double e : *est) {   // the 1e30 sentinel never reaches an estimate
        REQUIRE(std::isfinite(e));
        CHECK(e > 0.0);
        CHECK(e < 4.0);
    }

    // A narrower limit of the request is used, not replaced by the binder's +/-1e21.
    auto job = f.krige("gslib.kt3d");
    job.params.tmax = 2.0;
    auto r2 = app::commit_native(f.p, "gslib.kt3d", app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    INFO(r2.message);
    REQUIRE(r2.ok);
    const RunRecord* rec2 = f.p.get(Ref<RunRecord>{*r2.run});
    CHECK(rec2->parameters.at("gslib").at("tmax").get<double>() == Approx(2.0));
    CHECK(rec2->parameters.at("gslib").at("tmin").get<double>() == Approx(-gslib::exchange::kTrimLimit));

    // A wider limit is clamped, so the sentinel stays outside it, with a note.
    job.params.tmax = 1e35;
    job.params.tmin = -5.0;
    auto r3 = app::commit_native(f.p, "gslib.kt3d", app::prepare_krige(f.p, f.reg, job, ctx), f.exec);
    INFO(r3.message);
    REQUIRE(r3.ok);
    const RunRecord* rec3 = f.p.get(Ref<RunRecord>{*r3.run});
    CHECK(rec3->parameters.at("gslib").at("tmax").get<double>() == Approx(gslib::exchange::kTrimLimit));
    CHECK(rec3->parameters.at("gslib").at("tmin").get<double>() == Approx(-5.0));
    bool clamped = false;
    for (const auto& n : rec3->notes) clamped = clamped || n.find("clamped") != std::string::npos;
    CHECK(clamped);
}

TEST_CASE("m8 B x C: service runs from the shared request depend on dataset parts", "[m8][gslib][integrity]") {
    Fixture f;
    auto st = f.p.settings();
    st.sill_policy = SillPolicy::AsIs;
    f.p.set_settings(st);
    JobContext ctx;
    std::vector<std::pair<std::string, ObjectId>> outputs;
    {
        auto r = app::commit_native(f.p, "native.krige3d",
                                    app::prepare_krige(f.p, f.reg, f.krige(std::string(engines::ids::kKrige3D)), ctx),
                                    f.exec);
        INFO(r.message);
        REQUIRE(r.ok);
        outputs.emplace_back("native.krige3d", r.outputs.front());
    }
    {
        auto r = app::run_simulation(f.p, f.reg, f.sgsim(std::string(engines::ids::kSgsim)), f.exec, ctx);
        INFO(r.message);
        REQUIRE(r.ok);
        outputs.emplace_back("native.sgsim", r.outputs.front());
    }
    if (app::service_runnable(f.reg, engines::ids::kGslibKt3d)) {
        auto r = app::commit_native(f.p, "gslib.kt3d", app::prepare_krige(f.p, f.reg, f.krige("gslib.kt3d"), ctx),
                                    f.exec);
        INFO(r.message);
        REQUIRE(r.ok);
        outputs.emplace_back("gslib.kt3d", r.outputs.front());
    }
    if (app::service_runnable(f.reg, engines::ids::kGslibSgsim)) {
        auto r = app::run_simulation(f.p, f.reg, f.sgsim(std::string(engines::ids::kGslibSgsim)), f.exec, ctx);
        INFO(r.message);
        REQUIRE(r.ok);
        outputs.emplace_back("gslib.sgsim", r.outputs.front());
    }
    for (const auto& [service, id] : outputs) {
        INFO(service);
        const auto parts = dataset_parts(f.p, id, f.ds);
        CHECK(contains(parts, column_part("v")));
        CHECK_FALSE(contains(parts, column_part("u")));
        CHECK_FALSE(contains(parts, std::string()));
    }
    f.set_column("u", 1.0);       // another variable changes
    f.set_column("v_ns", 0.0);    // a derived column is added
    for (const auto& [service, id] : outputs) {
        INFO(service);
        CHECK_FALSE(f.p.is_stale(id));
    }
    f.set_column("v", 0.5);
    for (const auto& [service, id] : outputs) {
        INFO(service);
        CHECK(f.p.is_stale(id));
    }
}

TEST_CASE("m8 C x A: Variogram Studio run records state the bin layout", "[m8][vario]") {
    Fixture f;
    JobContext ctx;
    engines::ExpVarParams ep;
    ep.variables = {engines::VariablePair{"u", "u"}};
    ep.directions = {Direction3{0.0, 90.0, 1e21, 0.0, 90.0, 1e21}};
    ep.lag_spacing = 4.0;
    ep.lag_tol = 2.0;
    ep.nlags = 6;
    for (std::string_view service : {engines::ids::kDirectional, engines::ids::kPolarGrid}) {
        INFO(service);
        auto r = app::commit_native(f.p, std::string(service),
                                    app::prepare_experimental(f.p, f.reg, service, f.ds, ep, ctx, std::string(service)),
                                    f.exec);
        INFO(r.message);
        REQUIRE(r.ok);
        const auto* ev = f.p.get(Ref<ExperimentalVariogram>{r.outputs.front()});
        REQUIRE(ev);
        const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
        REQUIRE(rec);
        CHECK(rec->parameters.at("bin_layout").get<std::string>() == bin_layout_name(ev->bin_layout));
        CHECK(rec->parameters.at("standardized").get<bool>() == ev->standardized);
        if (service == engines::ids::kPolarGrid) {
            CHECK(ev->bin_layout == BinLayout::HalfOpenFromZero);
            engines::FitSpec spec;
            auto fit = app::commit_native(f.p, "gs.powell",
                                          app::prepare_fit(f.p, f.reg, "gs.powell", r.outputs.front(), sph(0.08, 15.0),
                                                           spec, ctx, "fit"),
                                          f.exec);
            INFO(fit.message);
            REQUIRE(fit.ok);
            const RunRecord* frec = f.p.get(Ref<RunRecord>{*fit.run});
            REQUIRE(frec);
            CHECK(frec->parameters.at("experimental_bin_layout").get<std::string>() == "half_open_from_zero");
        } else {
            CHECK(ev->bin_layout == BinLayout::CentredOnMultiples);
        }
    }
}
