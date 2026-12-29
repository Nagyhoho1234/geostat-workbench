#include "gw/app/rerun.hpp"

#include "gw/app/cokrige_ops.hpp"
#include "gw/app/ik_ops.hpp"

#include "gw/app/vario_ops.hpp"

#if defined(GW_APP_HAVE_ESTIM)
#include "gw/estim/sim.hpp"
#endif
#if defined(GW_APP_HAVE_GSLIB)
#include "gw/gslib/rerun.hpp"
#include "gw/gslib/services.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

namespace gw::app {

using nlohmann::json;

namespace {

constexpr std::string_view kPostsimOperation = "native.postsim";

Error bad_record(const std::string& what) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.app.rerun", "the run record " + what);
}

std::optional<ObjectId> source_of(const RunRecord& rec, const char* field) {
    if (!rec.bindings.is_object() || !rec.bindings.contains(field)) return std::nullopt;
    const json& b = rec.bindings[field];
    if (!b.is_object()) return std::nullopt;
    return ObjectId::parse(b.value("source", std::string()));
}

double num(const json& j, const char* key, double def) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return def;
    return j[key].get<double>();
}
int inum(const json& j, const char* key, int def) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return def;
    return static_cast<int>(j[key].get<double>());
}
bool flag(const json& j, const char* key, bool def) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_boolean()) return def;
    return j[key].get<bool>();
}
std::string text(const json& j, const char* key, std::string def = {}) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_string()) return def;
    return j[key].get<std::string>();
}
std::optional<double> opt_num(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return std::nullopt;
    return j[key].get<double>();
}
std::optional<std::string> opt_text(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_string()) return std::nullopt;
    return j[key].get<std::string>();
}
template <std::size_t N, class T>
void array_into(const json& j, const char* key, std::array<T, N>& out) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_array()) return;
    const json& a = j[key];
    for (std::size_t i = 0; i < N && i < a.size(); ++i)
        if (a[i].is_number()) out[i] = static_cast<T>(a[i].get<double>());
}

void search_from(const json& j, engines::SearchParams& s) {
    if (!j.is_object() || !j.contains("search")) return;
    const json& o = j["search"];
    array_into(o, "radii", s.radii);
    array_into(o, "angles", s.angles);
    s.min_data = inum(o, "min_data", s.min_data);
    s.max_data = inum(o, "max_data", s.max_data);
    s.max_per_octant = inum(o, "max_per_octant", s.max_per_octant);
}

TransformTable::Tail tail_from(const json& j, const char* key, TransformTable::Tail def) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_object()) return def;
    return TransformTable::Tail{inum(j[key], "option", def.option), num(j[key], "param", def.param)};
}

bool is_declus(std::string_view op) { return op == engines::ids::kCellDeclus || op == engines::ids::kPolygonDeclus; }
bool is_nscore(std::string_view op) { return op == engines::ids::kNormalScore; }
bool is_backtr(const std::string& op) { return op == std::string(engines::ids::kNormalScore) + ".back"; }
bool is_krige(std::string_view op) {
    return op == engines::ids::kKrige3D || op == engines::ids::kGsKriging || op == engines::ids::kGslibKt3d;
}
// Leftovers round, item 3: cokriging requests (gw/app/cokrige_ops.hpp).
bool is_cokrige(std::string_view op) { return op == engines::ids::kCokrige3D || op == engines::ids::kGslibCokb3d; }
bool is_cokrige_record(const RunRecord& rec) {
    return is_cokrige(rec.operation) && rec.parameters.is_object() && rec.parameters.contains("primary");
}
Result<CokrigeJob> cokrige_job_from_run(const RunRecord& rec) {
    CokrigeJob job;
    job.service = rec.operation;
    auto params = cokrige_params_from_json(rec.parameters);
    if (!params) return params.error();
    job.params = std::move(*params);
    const auto ds = source_of(rec, "data");
    const auto g = source_of(rec, "grid");
    if (!ds || !g) return bad_record("has no dataset or grid binding");
    job.dataset = *ds;
    job.grid = *g;
    job.lmc = source_of(rec, "coregionalization");
    job.primary_model = source_of(rec, "variogram");
    job.secondary_grid = source_of(rec, "secondary");
    job.secondary_band = rec.parameters.value("secondary_band", std::string());
    return job;
}
// D46: indicator-kriging requests (gw/app/ik_ops.hpp).
bool is_ik_record(const RunRecord& rec) {
    return is_ik_service(rec.operation) && rec.parameters.is_object() &&
           rec.parameters.value("method", std::string()) == "indicator_kriging";
}
Result<IndicatorKrigeJob> ik_job_from_run(const RunRecord& rec) {
    IndicatorKrigeJob job;
    job.service = rec.operation;
    auto params = ik_params_from_json(rec.parameters);
    if (!params) return params.error();
    job.params = std::move(*params);
    const auto ds = source_of(rec, "data");
    const auto m = source_of(rec, "indicator_models");
    const auto g = source_of(rec, "grid");
    if (!ds || !m || !g) return bad_record("has no dataset, indicator model or grid binding");
    job.dataset = *ds;
    job.models = *m;
    job.grid = *g;
    return job;
}
bool is_sim(std::string_view op) {
    return op == engines::ids::kSgsim || op == engines::ids::kSisim || op == engines::ids::kGslibSgsim ||
           op == engines::ids::kGslibSisim;
}
bool is_gaussian_sim(std::string_view op) { return op == engines::ids::kSgsim || op == engines::ids::kGslibSgsim; }

// Fix round B: runs of the estimator / simulator services (native or GSLIB)
// record the request (variable + search); Toolbox runs of the same programs
// record the program's form values instead.
bool is_request_record(const RunRecord& rec) {
    return rec.parameters.is_object() && rec.parameters.contains("variable") && rec.parameters.contains("search");
}

RerunKind kind_of_run(const RunRecord& rec) {
    const std::string& op = rec.operation;
    const bool request = is_request_record(rec);
    if (request && is_krige(op))
        return is_cross_validation(rec) ? RerunKind::NativeOperation : RerunKind::NativeKrige;
    if (request && is_sim(op)) return RerunKind::NativeSimulation;
    // N-22: Studio runs of gslib.gamv / gslib.varmap are recorded with Backend::Gslib
    // but hold ExpVarParams; they re-run through the Studio path, not the gamv binder.
    if (is_studio_vario_record(rec)) return RerunKind::NativeOperation;
    if (is_interpolation_service(op)) return RerunKind::NativeOperation;   // E-G-10
    if (is_cokrige_record(rec)) return RerunKind::NativeOperation;
    if (is_ik_record(rec)) return RerunKind::NativeOperation;
    if (rec.backend == RunRecord::Backend::Gslib) return RerunKind::Gslib;
    if (is_declus(op) || is_nscore(op) || is_backtr(op)) return RerunKind::NativeOperation;
    // Review services H4: Variogram Studio runs.
    if (is_experimental_operation(op) || is_variogram_map_operation(op) || is_fit_operation(op))
        return RerunKind::NativeOperation;
    if (is_krige(op)) return is_cross_validation(rec) ? RerunKind::NativeOperation : RerunKind::NativeKrige;
    if (is_sim(op)) return RerunKind::NativeSimulation;
    if (op == kPostsimOperation) return RerunKind::NativePostsim;
    return RerunKind::None;
}

std::vector<ObjectId> live_outputs(const Project& p, const RunRecord& rec) {
    std::vector<ObjectId> out;
    for (ObjectId id : rec.outputs)
        if (p.contains(id) && !p.get(Ref<Dataset>{id})) out.push_back(id);
    return out;
}

NativeRun failed(std::string message) {
    NativeRun r;
    r.message = std::move(message);
    return r;
}

}  // namespace

// ---- lookup -----------------------------------------------------------------------------------------
std::optional<ObjectId> producing_run(const Project& p, ObjectId object) {
    if (!p.contains(object) || p.get(Ref<Dataset>{object}) || p.get(Ref<RunRecord>{object})) return std::nullopt;
    const auto runs = p.runs();
    for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
        const RunRecord* rec = p.get(Ref<RunRecord>{*it});
        if (!rec || rec->state != RunRecord::State::Succeeded) continue;
        if (std::find(rec->outputs.begin(), rec->outputs.end(), object) != rec->outputs.end()) return *it;
    }
    return std::nullopt;
}

RerunPlan plan_rerun(const Project& p, const engines::ServiceRegistry& reg, ObjectId run) {
    RerunPlan plan;
    const RunRecord* rec = p.get(Ref<RunRecord>{run});
    if (!rec) {
        plan.reason = "no such run record";
        return plan;
    }
    plan.run = run;
    plan.operation = rec->operation;
    plan.kind = kind_of_run(*rec);
    plan.outputs = live_outputs(p, *rec);
    auto refuse = [&](std::string why) {
        plan.supported = false;
        plan.reason = std::move(why);
        return plan;
    };
    if (plan.kind == RerunKind::None) return refuse("there is no re-run for " + rec->operation + " runs");
    if (rec->state != RunRecord::State::Succeeded) return refuse("the run did not succeed");
    if (plan.outputs.empty()) return refuse("the run's results are no longer in the project");
    if (rec->bindings.is_object())
        for (const auto& [field, b] : rec->bindings.items()) {
            if (!b.is_object()) continue;
            const auto id = ObjectId::parse(b.value("source", std::string()));
            if (id && !p.contains(*id))
                return refuse("input '" + field + "' of the run was removed from the project");
        }
    switch (plan.kind) {
        case RerunKind::NativeOperation:
        case RerunKind::NativeKrige:
            if (is_krige(rec->operation)) {
                auto job = krige_job_from_run(*rec);
                if (!job) return refuse(job.error().message);
                if (!reg.info(rec->operation)) return refuse(rec->operation + " is not available in this build");
            } else if (is_cokrige_record(*rec)) {
                auto job = cokrige_job_from_run(*rec);
                if (!job) return refuse(job.error().message);
                if (!reg.info(rec->operation)) return refuse(rec->operation + " is not available in this build");
            } else if (is_ik_record(*rec)) {
                auto job = ik_job_from_run(*rec);
                if (!job) return refuse(job.error().message);
                if (!reg.info(rec->operation)) return refuse(rec->operation + " is not available in this build");
            } else if (is_interpolation_service(rec->operation)) {
                auto job = interpolate_job_from_run(*rec);
                if (!job) return refuse(job.error().message);
                if (!reg.info(rec->operation)) return refuse(rec->operation + " is not available in this build");
            } else {
                const std::string svc = is_backtr(rec->operation) ? std::string(engines::ids::kNormalScore) : rec->operation;
                if (!reg.info(svc)) return refuse(svc + " is not available in this build");
            }
            break;
        case RerunKind::NativeSimulation: {
            auto job = sim_job_from_run(*rec);
            if (!job) return refuse(job.error().message);
            if (!reg.info(rec->operation)) return refuse(rec->operation + " is not available in this build");
            break;
        }
        case RerunKind::NativePostsim: {
            auto job = postsim_job_from_run(*rec);
            if (!job) return refuse(job.error().message);
#if !defined(GW_APP_HAVE_ESTIM)
            return refuse("postsim is not available in this build");
#endif
            break;
        }
        case RerunKind::Gslib:
#if !defined(GW_APP_HAVE_GSLIB)
            return refuse("GSLIB runs are not available in this build");
#endif
            break;
        case RerunKind::None: break;
    }
    plan.supported = true;
    return plan;
}

RerunPlan plan_rerun_for(const Project& p, const engines::ServiceRegistry& reg, ObjectId object) {
    if (auto run = producing_run(p, object)) return plan_rerun(p, reg, *run);
    RerunPlan plan;
    plan.reason = p.get(Ref<Dataset>{object}) ? "datasets are inputs, not results of a run"
                                               : "not produced by a recorded run; recompute it in its tool";
    return plan;
}

namespace {
// Review UI H1: objects that produce a dataset part (a weight set, a derived
// column), so a result reading that part is ordered after them.
std::vector<ObjectId> part_producers(const Project& p, const Dependency& dep) {
    std::vector<ObjectId> out;
    const auto* ds = p.get(Ref<Dataset>{dep.id});
    if (!ds || dep.part.empty()) return out;
    auto add_run_outputs = [&](ObjectId run) {
        if (const auto* rec = p.get(Ref<RunRecord>{run}))
            for (ObjectId o : rec->outputs)
                if (o != dep.id && p.contains(o)) out.push_back(o);
    };
    if (dep.part.rfind("weights:", 0) == 0) {
        if (const auto* w = ds->weight_set(dep.part.substr(8)); w && w->producer) {
            if (p.get(Ref<RunRecord>{*w->producer})) add_run_outputs(*w->producer);
            else if (p.contains(*w->producer)) out.push_back(*w->producer);
        }
    } else if (dep.part.rfind("column:", 0) == 0) {
        const std::string col = dep.part.substr(7);
        for (ObjectId run : p.runs())
            if (const auto* rec = p.get(Ref<RunRecord>{run});
                rec && rec->state == RunRecord::State::Succeeded &&
                std::find(rec->outputs.begin(), rec->outputs.end(), dep.id) != rec->outputs.end() &&
                text(rec->parameters, "column") == col)
                add_run_outputs(run);
    }
    return out;
}
}  // namespace

std::vector<ObjectId> stale_runs(const Project& p) {
    std::map<ObjectId, int> memo;
    std::function<int(ObjectId)> depth = [&](ObjectId id) -> int {
        if (auto it = memo.find(id); it != memo.end()) return it->second;
        memo[id] = 0;   // cycle guard
        int d = 0;
        for (const auto& dep : p.dependencies_of(id)) {
            if (p.contains(dep.id)) d = std::max(d, depth(dep.id) + 1);
            for (ObjectId prod : part_producers(p, dep))
                if (prod != id) d = std::max(d, depth(prod) + 1);
        }
        memo[id] = d;
        return d;
    };
    std::map<ObjectId, int> run_depth;   // run -> smallest depth of its stale outputs
    std::vector<ObjectId> order;
    for (ObjectId id : p.list_all()) {
        if (!p.is_stale(id)) continue;
        auto run = producing_run(p, id);
        if (!run) continue;
        const int d = depth(id);
        auto [it, inserted] = run_depth.emplace(*run, d);
        if (inserted) order.push_back(*run);
        else it->second = std::min(it->second, d);
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](ObjectId a, ObjectId b) { return run_depth[a] < run_depth[b]; });
    return order;
}

// ---- parsing ----------------------------------------------------------------------------------------
Result<InterpolateJob> interpolate_job_from_run(const RunRecord& rec) {
    const json& j = rec.parameters;
    InterpolateJob job;
    job.service = rec.operation;
    job.variable = text(j, "variable");
    if (job.variable.empty()) return bad_record("names no variable");
    const auto ds = source_of(rec, "data");
    const auto g = source_of(rec, "grid");
    if (!ds || !g) return bad_record("has no dataset or grid binding");
    if (!j.contains("options") || !j["options"].is_object()) return bad_record("has no method options");
    job.dataset = *ds;
    job.grid = *g;
    job.params.tmin = num(j, "tmin", job.params.tmin);
    job.params.tmax = num(j, "tmax", job.params.tmax);
    job.params.options = j["options"];
    return job;
}

bool is_cross_validation(const RunRecord& rec) { return text(rec.parameters, "mode") == "cross-validation"; }

Result<KrigeJob> krige_job_from_run(const RunRecord& rec) {
    const json& j = rec.parameters;
    KrigeJob job;
    job.service = rec.operation;
    job.variable = text(j, "variable");
    if (job.variable.empty()) return bad_record("names no variable");
    const auto ds = source_of(rec, "data");
    const auto vm = source_of(rec, "variogram");
    const auto g = source_of(rec, "grid");
    if (!ds || !vm) return bad_record("has no dataset or variogram model binding");
    if (!g && !is_cross_validation(rec)) return bad_record("has no grid binding");
    job.dataset = *ds;
    job.model = *vm;
    if (g) job.grid = *g;
    auto& kp = job.params;
    const std::string type = text(j, "type", "ordinary");
    using T = engines::KrigeParams::Type;
    if (type == "simple") kp.type = T::Simple;
    else if (type == "ordinary") kp.type = T::Ordinary;
    else if ((type == "universal" || type == "universal drift") && j.contains("drift_terms") &&
             j["drift_terms"].is_array()) {
        kp.type = T::UniversalDrift;
        for (std::size_t i = 0; i < 9 && i < j["drift_terms"].size(); ++i)
            kp.drift_terms[i] = j["drift_terms"][i].is_boolean() && j["drift_terms"][i].get<bool>();
    } else if ((type == "external drift" || type == "non-stationary simple") && j.contains("drift_band")) {
        // services M10: the drift / local mean source is binding "drift" (re-read now);
        // records written before it (no drift_band) are refused below (N-55).
        kp.type = type == "external drift" ? T::ExternalDrift : T::NonStationarySimple;
        if (j.contains("drift_terms") && j["drift_terms"].is_array())
            for (std::size_t i = 0; i < 9 && i < j["drift_terms"].size(); ++i)
                kp.drift_terms[i] = j["drift_terms"][i].is_boolean() && j["drift_terms"][i].get<bool>();
        job.drift = source_of(rec, "drift");
        job.drift_band = text(j, "drift_band");
        if (j.contains("external_drift_variable") && j["external_drift_variable"].is_string())
            kp.external_drift_variable = j["external_drift_variable"].get<std::string>();
        if (!job.drift && !(is_cross_validation(rec) && kp.external_drift_variable))
            return bad_record("has no drift binding");
    } else return bad_record("does not keep the drift settings of " + type + " kriging; run it again from the dialog");
    kp.simple_mean = num(j, "simple_mean", kp.simple_mean);
    search_from(j, kp.search);
    array_into(j, "block_discretization", kp.block_discretization);
    if (j.contains("block_rule")) {   // absent in records older than the option: Gauss-Legendre
        const auto rule = parse_block_rule(text(j, "block_rule"));
        if (!rule) return bad_record("has an unknown block rule '" + text(j, "block_rule") + "'");
        kp.block_rule = *rule;
    }
    kp.tmin = num(j, "tmin", kp.tmin);
    kp.tmax = num(j, "tmax", kp.tmax);
    kp.output_variance = flag(j, "output_variance", kp.output_variance);
    kp.report_stddev = flag(j, "report_stddev", kp.report_stddev);
    kp.variance_includes_error_nugget = flag(j, "variance_includes_error_nugget", kp.variance_includes_error_nugget);
    kp.fold_error_nugget = flag(j, "fold_error_nugget", kp.fold_error_nugget);
    kp.variable = job.variable;
    return job;
}

Result<SimJob> sim_job_from_run(const RunRecord& rec) {
    const json& j = rec.parameters;
    SimJob job;
    job.service = rec.operation;
    job.variable = text(j, "variable");
    if (job.variable.empty()) return bad_record("names no variable");
    const auto ds = source_of(rec, "data");
    const auto g = source_of(rec, "grid");
    if (!ds || !g) return bad_record("has no dataset or grid binding");
    job.dataset = *ds;
    job.grid = *g;
    job.model = source_of(rec, "variogram");
    job.indicator_models = source_of(rec, "indicator_models");
    job.transform = source_of(rec, "transform");
    auto& sp = job.params;
    const bool sgs = is_gaussian_sim(rec.operation);
    sp.method = sgs ? engines::SimParams::Method::SequentialGaussian : engines::SimParams::Method::SequentialIndicator;
    if (sgs && !job.model) return bad_record("has no variogram model binding");
    if (!sgs && !job.indicator_models) return bad_record("has no indicator model set binding");
    sp.kriging.type = text(j, "kriging_type", "simple") == "ordinary" ? engines::KrigeParams::Type::Ordinary
                                                                       : engines::KrigeParams::Type::Simple;
    sp.kriging.simple_mean = num(j, "simple_mean", sp.kriging.simple_mean);
    sp.kriging.variable = job.variable;
    search_from(j, sp.kriging.search);
    sp.realizations = static_cast<std::int64_t>(num(j, "realizations", 1));
    sp.seed = rec.seeds.empty() ? static_cast<std::int64_t>(num(j, "seed", static_cast<double>(sp.seed))) : rec.seeds.front();
    sp.assign_data_to_nodes = flag(j, "assign_data_to_nodes", sp.assign_data_to_nodes);
    sp.multiple_grid_levels = inum(j, "multiple_grid_levels", sp.multiple_grid_levels);
    sp.back_transform = flag(j, "back_transform", sp.back_transform);
    sp.max_previous_nodes = inum(j, "max_previous_nodes", sp.max_previous_nodes);
    sp.categorical = flag(j, "categorical", sp.categorical);
    if (j.contains("global_distribution") && j["global_distribution"].is_array())
        for (const auto& v : j["global_distribution"])
            if (v.is_number()) sp.global_distribution.push_back(v.get<double>());
    sp.zmin = opt_num(j, "zmin");
    sp.zmax = opt_num(j, "zmax");
    sp.lower_tail = tail_from(j, "lower_tail", sp.lower_tail);
    sp.middle_tail = tail_from(j, "middle_tail", sp.middle_tail);
    sp.upper_tail = tail_from(j, "upper_tail", sp.upper_tail);
    sp.weight_set = opt_text(j, "weight_set");
    // Records older than the Project settings (fix round B) used the native
    // behaviour of that time: sills as given, error nugget simulated.
    if (auto pol = opt_text(j, "sill_policy")) {
        auto sp_pol = sill_policy_from_name(*pol);
        if (!sp_pol) return bad_record("has an unknown sill policy '" + *pol + "'");
        sp.sill_policy = *sp_pol;
    } else {
        sp.sill_policy = SillPolicy::AsIs;
    }
    sp.kriging.fold_error_nugget = flag(j, "fold_error_nugget", !j.contains("sill_policy"));
    return job;
}

Result<PostsimJob> postsim_job_from_run(const RunRecord& rec) {
    PostsimJob job;
    const auto st = source_of(rec, "stack");
    if (!st) return bad_record("has no realization stack binding");
    job.stack = *st;
    const std::string out = text(rec.parameters, "output", "etype");
    if (out == "etype") job.output = 0;
    else if (out == "probability") job.output = 1;
    else if (out == "quantile") job.output = 2;
    else if (out == "interval") job.output = 3;
    else return bad_record("names an unknown postsim output '" + out + "'");
    job.param = num(rec.parameters, "param", 0.0);
    job.tmin = num(rec.parameters, "tmin", -1e21);
    job.tmax = num(rec.parameters, "tmax", 1e21);
    return job;
}

// ---- synchronous re-run --------------------------------------------------------------------------------
NativeRun rerun_native_operation(Project& p, const engines::ServiceRegistry& reg, ObjectId run, const Executor& exec,
                                 JobContext& ctx) {
    const RerunPlan plan = plan_rerun(p, reg, run);
    if (!plan.supported) return failed(plan.reason);
    if (plan.kind != RerunKind::NativeOperation && plan.kind != RerunKind::NativeKrige)
        return failed(plan.operation + " is not a native data operation");
    const RunRecord rec = *p.get(Ref<RunRecord>{run});   // copy: begin_run adds records
    const json& j = rec.parameters;
    ReplaceSpec replace;
    replace.outputs = plan.outputs;
    const std::string& op = rec.operation;
    if (is_declus(op)) {
        const auto ds = source_of(rec, "data");
        if (!ds) return failed("the run record has no dataset binding");
        engines::DeclusParams d;
        d.method = op == engines::ids::kPolygonDeclus ? engines::DeclusParams::Method::Polygon
                                                      : engines::DeclusParams::Method::Cell;
        d.variable = text(j, "variable");
        d.weight_set_name = text(j, "weight_set", d.weight_set_name);
        d.tmin = num(j, "tmin", d.tmin);
        d.tmax = num(j, "tmax", d.tmax);
        d.anis_y = num(j, "anis_y", d.anis_y);
        d.anis_z = num(j, "anis_z", d.anis_z);
        d.ncell = inum(j, "ncell", d.ncell);
        d.cmin = num(j, "cmin", d.cmin);
        d.cmax = num(j, "cmax", d.cmax);
        d.noff = inum(j, "noff", d.noff);
        d.minimize_mean = flag(j, "minimize_mean", d.minimize_mean);
        d.fixed_cell_size = num(j, "fixed_cell_size", d.fixed_cell_size);
        return commit_native(p, op, prepare_declustering(p, reg, op, *ds, d, ctx, replace), exec, j);
    }
    if (is_nscore(op)) {
        const auto ds = source_of(rec, "data");
        if (!ds) return failed("the run record has no dataset binding");
        engines::NscoreParams n;
        n.variable = text(j, "variable");
        n.weight_set = opt_text(j, "weight_set");
        n.output_column = text(j, "output_column");
        n.tmin = num(j, "tmin", n.tmin);
        n.tmax = num(j, "tmax", n.tmax);
        n.lower = {inum(j, "ltail", n.lower.option), num(j, "ltpar", n.lower.param)};
        n.upper = {inum(j, "utail", n.upper.option), num(j, "utpar", n.upper.param)};
        n.zmin = opt_num(j, "zmin");
        n.zmax = opt_num(j, "zmax");
        replace.column = text(j, "column", n.output_column.empty() ? n.variable + "_ns" : n.output_column);
        return commit_native(p, op, prepare_normal_score(p, reg, op, *ds, n, ctx, replace), exec, j);
    }
    if (is_backtr(op)) {
        const auto t = source_of(rec, "transform");
        const auto g = source_of(rec, "grid");
        if (!t || !g) return failed("the run record has no transform or grid binding");
        std::vector<std::string> bands;
        if (j.contains("bands") && j["bands"].is_array())
            for (const auto& b : j["bands"])
                if (b.is_string()) bands.push_back(b.get<std::string>());
        const std::string svc(engines::ids::kNormalScore);
        return commit_native(p, op, prepare_back_transform(p, reg, svc, *t, *g, bands, ctx, {}, replace), exec, j);
    }
    if (is_cokrige_record(rec)) {
        auto job = cokrige_job_from_run(rec);
        if (!job) return failed(job.error().message);
        job->output_name = plan.outputs.empty() ? std::string() : p.name_of(plan.outputs.front());
        return commit_native(p, op, prepare_cokrige(p, reg, *job, ctx, replace), exec, j);
    }
    if (is_ik_record(rec)) {
        auto job = ik_job_from_run(rec);
        if (!job) return failed(job.error().message);
        job->output_name = plan.outputs.empty() ? std::string() : p.name_of(plan.outputs.front());
        return commit_native(p, op, prepare_ik(p, reg, *job, ctx, replace), exec, j);
    }
    if (is_interpolation_service(op)) {
        auto job = interpolate_job_from_run(rec);
        if (!job) return failed(job.error().message);
        job->output_name = plan.outputs.empty() ? std::string() : p.name_of(plan.outputs.front());
        return commit_native(p, op, prepare_interpolation(p, reg, *job, ctx, replace), exec, j);
    }
    if (is_krige(op)) {
        auto job = krige_job_from_run(rec);
        if (!job) return failed(job.error().message);
        if (is_cross_validation(rec))
            return commit_native(p, op, prepare_cross_validation(p, reg, *job, ctx, replace), exec, j);
        return commit_native(p, op, prepare_krige(p, reg, *job, ctx, replace), exec, j);
    }
    if (is_experimental_operation(op) || is_variogram_map_operation(op)) {
        const auto ds = source_of(rec, "data");
        if (!ds) return failed("the run record has no dataset binding");
        auto params = exp_var_params_from_json(j);
        if (!params) return failed(params.error().message);
        const std::string name = plan.outputs.empty() ? std::string("Variogram") : p.name_of(plan.outputs.front());
        if (is_experimental_operation(op))
            return commit_native(p, op, prepare_experimental(p, reg, op, *ds, *params, ctx, name, replace), exec, j);
        return commit_native(p, op, prepare_variogram_map(p, reg, op, *ds, *params, ctx, name, replace), exec, j);
    }
    if (is_fit_operation(op)) {
        const auto ev = source_of(rec, "experimental");
        if (!ev) return failed("the run record has no experimental variogram binding");
        // The fit starts from the model as it is now (the earlier fit, possibly edited).
        const VariogramModel* start = nullptr;
        for (ObjectId o : plan.outputs)
            if (const auto* m = p.get(Ref<VariogramModel>{o})) start = m;
        if (!start)
            if (const auto sm = source_of(rec, "start_model")) start = p.get(Ref<VariogramModel>{*sm});
        if (!start) return failed("the fitted model is no longer in the project");
        const VariogramModel start_copy = *start;
        const std::string name = plan.outputs.empty() ? std::string("Model") : p.name_of(plan.outputs.front());
        return commit_native(p, op,
                             prepare_fit(p, reg, op, *ev, start_copy, fit_spec_from_json(j), ctx, name, replace,
                                         plan.outputs.empty() ? std::nullopt : std::optional(plan.outputs.front())),
                             exec, j);
    }
    return failed("there is no re-run for " + op + " runs");
}

namespace {

// begin_run → compute → replace the output → finish_run (simulation, postsim).
[[maybe_unused]] NativeRun run_and_replace(Project& p, RunRecord rec, std::optional<ObjectId> old, const Executor& exec,
                          const std::function<Result<ObjectValue>(const std::filesystem::path& workdir)>& compute,
                          std::vector<Dependency> deps, std::string fallback_name,
                          const std::function<std::vector<std::string>()>& notes) {
    NativeRun out;
    const ObjectId run = p.begin_run(std::move(rec));
    out.run = run;
    const std::filesystem::path dir = p.runs_root() / run.to_string();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto value = compute(dir);
    Project::RunCompletion done;
    if (notes) done.notes = notes();
    if (!value) {
        done.state = value.error().code == ErrorCode::Cancelled ? RunRecord::State::Cancelled : RunRecord::State::Failed;
        done.log_tail = value.error().message;
        out.message = done.log_tail;
    } else {
        const ObjectId id = old ? *old : ObjectId::generate();
        auto cmd = old ? replace_object(p, id, std::move(*value), std::move(deps))
                       : add_object(p, id, std::move(*value), std::move(fallback_name), std::move(deps));
        if (auto r = exec(std::move(cmd)); !r) {
            done.state = RunRecord::State::Failed;
            done.log_tail = "could not store the result: " + r.error().message;
            out.message = done.log_tail;
        } else {
            done.state = RunRecord::State::Succeeded;
            done.outputs = {id};
            done.log_tail = "re-run of " + p.name_of(id);
            out.ok = true;
            out.outputs = {id};
            out.message = done.log_tail;
        }
    }
    (void)p.finish_run(run, std::move(done));
    return out;
}

[[maybe_unused]] RunRecord native_record(const RunRecord& from) {
    RunRecord rec;
    rec.operation = from.operation;
    rec.backend = RunRecord::Backend::Native;
    rec.backend_version = "geostat-workbench native";
    rec.parameters = from.parameters;
    rec.seeds = from.seeds;
    return rec;
}

[[maybe_unused]] json binding_json(const Project& p, const char* role, ObjectId id) {
    return json{{"role", role}, {"source", id.to_string()}, {"rev", p.revision_of(id)}, {"overridden", false},
                {"notes", json::array()}};
}

}  // namespace

NativeRun rerun(Project& p, const engines::ServiceRegistry& reg, ObjectId run, const Executor& exec, JobContext& ctx,
                [[maybe_unused]] const RerunOptions& options) {
    const RerunPlan plan = plan_rerun(p, reg, run);
    if (!plan.supported) return failed(plan.reason);
    const RunRecord rec = *p.get(Ref<RunRecord>{run});
    switch (plan.kind) {
        case RerunKind::NativeOperation: return rerun_native_operation(p, reg, run, exec, ctx);
        case RerunKind::NativeKrige: {
            auto job = krige_job_from_run(rec);
            if (!job) return failed(job.error().message);
            ReplaceSpec replace;
            replace.outputs = plan.outputs;
            return commit_native(p, rec.operation, prepare_krige(p, reg, *job, ctx, replace), exec, rec.parameters);
        }
        case RerunKind::NativeSimulation: {
            auto job = sim_job_from_run(rec);
            if (!job) return failed(job.error().message);
            auto old = plan.outputs.empty() ? std::nullopt : std::optional(plan.outputs.front());
            return run_simulation(p, reg, *job, exec, ctx, old);
        }
        case RerunKind::NativePostsim: {
#if defined(GW_APP_HAVE_ESTIM)
            auto job = postsim_job_from_run(rec);
            if (!job) return failed(job.error().message);
            auto stack = p.snapshot(Ref<GridStack>{job->stack});
            if (!stack) return failed("the realization stack is not in the project");
            RunRecord nrec = native_record(rec);
            nrec.bindings["stack"] = binding_json(p, "grid_stack", job->stack);
            estim::PostsimParams pp;
            pp.output = static_cast<estim::PostsimParams::Output>(job->output);
            pp.param = job->param;
            pp.tmin = job->tmin;
            pp.tmax = job->tmax;
            auto old = plan.outputs.empty() ? std::nullopt : std::optional(plan.outputs.front());
            return run_and_replace(
                p, std::move(nrec), old, exec,
                [&](const std::filesystem::path&) -> Result<ObjectValue> {
                    auto g = estim::postsim(*stack, pp, ctx);
                    if (!g) return g.error();
                    return ObjectValue{std::move(*g)};
                },
                {{job->stack, p.revision_of(job->stack)}}, p.name_of(job->stack) + " postsim", {});
#else
            return failed("postsim is not available in this build");
#endif
        }
        case RerunKind::Gslib: {
#if defined(GW_APP_HAVE_GSLIB)
            gslib::ensure_qt_application();
            const auto dir = options.schemas_dir.empty() ? gslib::default_schemas_dir() : options.schemas_dir;
            auto op = gslib::find_operation(dir, rec.operation);
            if (!op) return failed(op.error().message);
            gslib::GslibEnvironment env;
            env.bin_dir = options.gslib_bin_dir;
            gslib::RunOrchestrator orch(env);
            auto prep = gslib::prepare_rerun(p, run, *op, orch);
            if (!prep) {
                std::string msg = prep.error().message;
                if (auto hint = gslib::refusal_hint(detail_code(prep.error()), true); !hint.empty()) msg += " (" + hint + ")";
                return failed(msg);
            }
            const ObjectId new_run = prep->run;
            gslib::ProcessOutcome outcome = orch.execute(*prep, ctx, [&](std::string_view line) {
                if (options.console) options.console(line);
            });
            auto res = orch.complete(p, std::move(*prep), std::move(outcome));
            NativeRun out;
            out.run = new_run;
            if (!res) {
                out.message = res.error().message;
                return out;
            }
            out.ok = res->state == RunRecord::State::Succeeded;
            out.outputs = res->outputs;
            out.message = out.ok ? "re-run of " + rec.operation : res->message;
            return out;
#else
            return failed("GSLIB runs are not available in this build");
#endif
        }
        case RerunKind::None: break;
    }
    return failed("there is no re-run for " + rec.operation + " runs");
}

}  // namespace gw::app
