// gw/gslib/services.hpp — GslibGamv engine and registration.
#include "gw/gslib/services.hpp"

#include "gw/gslib/exchange.hpp"
#include "gw/gslib/importers.hpp"
#include "gw/model/geoeas.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <string_view>

namespace gw::gslib {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

int ivtype_of(Estimator e) {
    switch (e) {
        case Estimator::Semivariogram: return 1;
        case Estimator::CrossSemivariogram: return 2;
        case Estimator::Covariance: return 3;
        case Estimator::Correlogram: return 4;
        case Estimator::GeneralRelative: return 5;
        case Estimator::PairwiseRelative: return 6;
        case Estimator::Logarithmic: return 7;
        case Estimator::Madogram: return 8;
        default: return 0;
    }
}

// The data file of a standalone run: the same export rule as the orchestrator
// (gw/gslib/exchange.hpp, D-15): automatic origin shift, NaN -> 1e30.
StagedFile data_file(const Dataset& ds) {
    return StagedFile{"data.dat", [&ds](const fs::path& path) -> Result<void> {
                          return exchange::write_points(path, ds, {}, exchange::export_shift(ds));
                      }};
}

// A failed start, a timeout or a cancellation is an error of the engine, not a
// missing output file (M5).
std::optional<Error> process_error(const ProcessOutcome& o, std::string_view program) {
    const std::string p(program);
    if (o.cancelled) return cancelled_error(p);
    if (!o.start_error.empty())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.start_failed", p + " failed to start: " + o.start_error);
    if (o.timed_out) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.timeout", p + " timed out");
    return std::nullopt;
}

}  // namespace

GslibGamvEngine::GslibGamvEngine(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<ExperimentalVariogram> GslibGamvEngine::compute(const Dataset& ds, const engines::ExpVarParams& p,
                                                       JobContext& ctx) {
    if (p.variables.empty())
        return make_gw_error(ErrorCode::InvalidArgument, kBadParams, "no variable pair requested");
    if (p.weight_set) return not_implemented("declustering weights in GSLIB gamv");
    const std::string var = p.variables.front().head;
    for (const auto& vp : p.variables) {
        if (vp.head != var || vp.tail != var) return not_implemented("more than one variable in the gamv schema");
        if (ivtype_of(vp.est) == 0) return not_implemented("this estimator in GSLIB gamv");
    }
    auto col = ds.column_index(var);
    if (!col) return make_gw_error(ErrorCode::InvalidArgument, kBadParams, "no column '" + var + "'");
    auto op = find_operation(schemas_dir_.empty() ? default_schemas_dir() : schemas_dir_, "gamv");
    if (!op) return op.error();

    json v = default_values(*op);
    v["datafl"] = "data.dat";
    auto role1 = [&](ColumnRole r) -> std::int64_t {
        auto it = ds.roles.find(r);
        return it == ds.roles.end() || it->second.empty() ? 0 : static_cast<std::int64_t>(it->second.front() + 1);
    };
    v["ixl"] = role1(ColumnRole::X);
    v["iyl"] = role1(ColumnRole::Y);
    v["izl"] = role1(ColumnRole::Z);
    v["nvar"] = 1;
    v["column"] = static_cast<std::int64_t>(*col + 1);
    // N-42: clamp like trim_values so the 1e30 missing-value sentinel stays trimmed.
    v["tmin"] = std::max(p.tmin, -exchange::kTrimLimit);
    v["tmax"] = std::min(p.tmax, exchange::kTrimLimit);
    v["outfile"] = "gamv.out";
    v["nlag"] = p.nlags;
    v["xlag"] = p.lag_spacing;
    v["xltol"] = p.lag_tol > 0 ? p.lag_tol : 0.5 * p.lag_spacing;
    // D-18: no direction requested = one omnidirectional direction, as in the native engines.
    const std::vector<Direction3> directions = p.directions.empty() ? std::vector<Direction3>{Direction3{}} : p.directions;
    v["ndir"] = static_cast<std::int64_t>(directions.size());
    json dirs = json::array();
    for (const auto& d : directions)
        dirs.push_back({{"azm", d.azimuth}, {"atol", d.az_tol}, {"bandwh", d.bandh},
                        {"dip", d.dip}, {"dtol", d.dip_tol}, {"bandwd", d.bandv}});
    v["directions"] = dirs;
    v["isill"] = p.standardize_sill ? 1 : 0;
    v["nvarg"] = static_cast<std::int64_t>(p.variables.size());
    json vgs = json::array();
    for (const auto& vp : p.variables) vgs.push_back({{"tailVar", 1}, {"headVar", 1}, {"variogramType", ivtype_of(vp.est)}});
    v["variograms"] = vgs;

    // Review L2: a job cancelled before the start is not started (a short run could
    // otherwise finish before the runner polls the flag).
    if (ctx.is_cancelled()) return cancelled_error(op->program());
    auto run = run_standalone(*op, v, {data_file(ds)}, env_, ctx);
    if (!run) return run.error();
    struct Cleanup {
        fs::path d;
        bool keep;
        ~Cleanup() {
            std::error_code ec;
            if (!keep) fs::remove_all(d, ec);
        }
    } cleanup{run->dir, env_.keep_stage};
    if (auto e = process_error(run->outcome, "gamv")) return *e;
    auto setup = importers::gamv_setup(run->values);
    if (!setup) return setup.error();
    setup->variable_names = {var};
    const std::string out = run->values["outfile"].get<std::string>();
    auto ev = importers::gamv(run->dir / out, *setup);
    if (!ev) {
        Error e = ev.error();
        if (!run->outcome.console.empty()) e.message += " (console: " + run->outcome.console.back() + ")";
        return e;
    }
    return ev;
}

GslibVarmapEngine::GslibVarmapEngine(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<VariogramMap> GslibVarmapEngine::compute(const Dataset& ds, const engines::ExpVarParams& p, JobContext& ctx) {
    if (p.variables.empty())
        return make_gw_error(ErrorCode::InvalidArgument, kBadParams, "no variable requested");
    if (p.weight_set) return not_implemented("declustering weights in GSLIB varmap");
    const auto& vp = p.variables.front();
    if (vp.head != vp.tail || p.variables.size() > 1) return not_implemented("more than one variable in GSLIB varmap");
    if (vp.est != Estimator::Semivariogram) return not_implemented("this estimator in gslib.varmap");
    auto col = ds.column_index(vp.head);
    if (!col) return make_gw_error(ErrorCode::InvalidArgument, kBadParams, "no column '" + vp.head + "'");
    auto op = find_operation(schemas_dir_.empty() ? default_schemas_dir() : schemas_dir_, "varmap");
    if (!op) return op.error();
    auto role1 = [&](ColumnRole r) -> std::int64_t {
        auto it = ds.roles.find(r);
        return it == ds.roles.end() || it->second.empty() ? 0 : static_cast<std::int64_t>(it->second.front() + 1);
    };
    json v = default_values(*op);
    v["datafl"] = "data.dat";
    v["nvar"] = 1;
    v["column"] = static_cast<std::int64_t>(*col + 1);
    // N-42: clamp like trim_values so the 1e30 missing-value sentinel stays trimmed.
    v["tmin"] = std::max(p.tmin, -exchange::kTrimLimit);
    v["tmax"] = std::min(p.tmax, exchange::kTrimLimit);
    v["igrid"] = 0;
    v["icolx"] = role1(ColumnRole::X);
    v["icoly"] = role1(ColumnRole::Y);
    v["icolz"] = role1(ColumnRole::Z);
    v["outfile"] = "varmap.out";
    v["nxlag"] = p.nlags;
    v["nylag"] = p.nlags;
    v["nzlag"] = 0;
    v["dxlag"] = p.lag_spacing;
    v["dylag"] = p.lag_spacing;
    v["dzlag"] = p.lag_spacing;
    v["minnp"] = 1;
    v["isill"] = p.standardize_sill ? 1 : 0;
    v["nvarg"] = 1;
    v["variograms"] = json::array({{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 1}}});
    // Review L2: a job cancelled before the start is not started (a short run could
    // otherwise finish before the runner polls the flag).
    if (ctx.is_cancelled()) return cancelled_error(op->program());
    auto run = run_standalone(*op, v, {data_file(ds)}, env_, ctx);
    if (!run) return run.error();
    struct Cleanup {
        fs::path d;
        bool keep;
        ~Cleanup() {
            std::error_code ec;
            if (!keep) fs::remove_all(d, ec);
        }
    } cleanup{run->dir, env_.keep_stage};
    if (auto e = process_error(run->outcome, "varmap")) return *e;
    auto setup = importers::varmap_setup(run->values);
    if (!setup) return setup.error();
    setup->variable_names = {vp.head};
    auto maps = importers::varmap(run->dir / run->values["outfile"].get<std::string>(), *setup);
    if (!maps) return maps.error();
    if (maps->empty()) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_output", "varmap wrote no map");
    return std::move(maps->front());
}

void register_gslib_services(engines::ServiceRegistry& reg, GslibEnvironment env, fs::path schemas_dir) {
    engines::ServiceInfo info;
    info.id = std::string(engines::ids::kGslibGamv);
    info.kind = engines::ServiceKind::ExperimentalEngine;
    info.title = "GSLIB gamv";
    (void)reg.add(info, [env, schemas_dir]() -> std::unique_ptr<engines::IService> {
        return std::make_unique<GslibGamvEngine>(env, schemas_dir);
    });
    engines::ServiceInfo vm;
    vm.id = std::string(engines::ids::kGslibVarmap);
    vm.kind = engines::ServiceKind::VariogramMapEngine;
    vm.title = "GSLIB varmap";
    (void)reg.add(vm, [env, schemas_dir]() -> std::unique_ptr<engines::IService> {
        return std::make_unique<GslibVarmapEngine>(env, schemas_dir);
    });
    // Fix round B: kriging and simulation programs behind the native request types.
    auto add = [&](std::string_view id, engines::ServiceKind kind, const char* title, auto make) {
        engines::ServiceInfo si;
        si.id = std::string(id);
        si.kind = kind;
        si.title = title;
        (void)reg.add(si, [env, schemas_dir, make]() -> std::unique_ptr<engines::IService> { return make(env, schemas_dir); });
    };
    add(engines::ids::kGslibKt3d, engines::ServiceKind::Estimator, "GSLIB kt3d",
        [](const GslibEnvironment& e, const fs::path& d) -> std::unique_ptr<engines::IService> {
            return std::make_unique<GslibKt3dEstimator>(e, d);
        });
    add(engines::ids::kGslibSgsim, engines::ServiceKind::Simulator, "GSLIB sgsim",
        [](const GslibEnvironment& e, const fs::path& d) -> std::unique_ptr<engines::IService> {
            return std::make_unique<GslibSgsimSimulator>(e, d);
        });
    add(engines::ids::kGslibSisim, engines::ServiceKind::Simulator, "GSLIB sisim",
        [](const GslibEnvironment& e, const fs::path& d) -> std::unique_ptr<engines::IService> {
            return std::make_unique<GslibSisimSimulator>(e, d);
        });
}

}  // namespace gw::gslib
