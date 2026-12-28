// gw/app/vario_ops.hpp — Variogram Studio computations as recorded runs
// (review services H4, UI H4 / M2).
#include "gw/app/vario_ops.hpp"

#include "gw/app/rerun.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <utility>

namespace gw::app {
namespace {

using json = nlohmann::json;

Error missing(const std::string& what) { return make_gw_error(ErrorCode::InvalidArgument, "gw.app.missing_input", what); }

json binding(const Project& p, const char* role, ObjectId id) {
    return json{{"role", role},
                {"source", id.to_string()},
                {"rev", p.revision_of(id)},
                {"overridden", false},
                {"notes", json::array()}};
}

// One labelled undo entry; the macro also keeps consecutive computations from
// merging into one ReplaceObject entry.
std::unique_ptr<gs::core::ICommand> add_or_replace(Project& p, std::optional<ObjectId> old, ObjectId id,
                                                   ObjectValue value, std::string name, std::vector<Dependency> deps,
                                                   std::string label) {
    std::vector<std::unique_ptr<gs::core::ICommand>> v;
    if (old) v.push_back(replace_object(p, *old, std::move(value), std::move(deps)));
    else v.push_back(add_object(p, id, std::move(value), std::move(name), std::move(deps)));
    return make_macro_command(std::move(label), std::move(v));
}

double num(const json& j, const char* key, double def) {
    auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : def;
}
int inum(const json& j, const char* key, int def) {
    auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<int>() : def;
}
bool flag(const json& j, const char* key, bool def) {
    auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : def;
}

std::set<std::pair<std::string, std::string>> pairs_of(const engines::ExpVarParams& p) {
    std::set<std::pair<std::string, std::string>> out;
    for (const auto& v : p.variables) out.emplace(v.head, v.tail);
    return out;
}

std::vector<std::string> variable_columns(const engines::ExpVarParams& p) {
    std::vector<std::string> cols;
    for (const auto& v : p.variables)
        for (const auto* c : {&v.head, &v.tail})
            if (!c->empty() && std::find(cols.begin(), cols.end(), *c) == cols.end()) cols.push_back(*c);
    return cols;
}

Result<void> check_columns(const Dataset& ds, const engines::ExpVarParams& p) {
    if (p.variables.empty()) return missing("choose a variable");
    for (const auto& c : variable_columns(p))
        if (!ds.column(c)) return missing("the dataset has no column '" + c + "'");
    if (p.weight_set && !ds.weight_set(*p.weight_set)) return missing("the dataset has no weight set '" + *p.weight_set + "'");
    return {};
}

}  // namespace

// ---- JSON images -------------------------------------------------------------------------------
json exp_var_parameters_json(const engines::ExpVarParams& p) {
    json vars = json::array();
    for (const auto& v : p.variables)
        vars.push_back(json{{"head", v.head}, {"tail", v.tail}, {"estimator", static_cast<int>(v.est)}, {"cutoff", v.cutoff}});
    json dirs = json::array();
    for (const auto& d : p.directions)
        dirs.push_back(json{{"azimuth", d.azimuth},
                            {"az_tol", d.az_tol},
                            {"bandh", d.bandh},
                            {"dip", d.dip},
                            {"dip_tol", d.dip_tol},
                            {"bandv", d.bandv}});
    return json{{"variables", std::move(vars)},
                {"directions", std::move(dirs)},
                {"lag_spacing", p.lag_spacing},
                {"lag_tol", p.lag_tol},
                {"nlags", p.nlags},
                {"weight_set", p.weight_set ? json(*p.weight_set) : json(nullptr)},
                {"tmin", p.tmin},
                {"tmax", p.tmax},
                {"standardize_sill", p.standardize_sill},
                {"polar_angle_sectors", p.polar_angle_sectors}};
}

Result<engines::ExpVarParams> exp_var_params_from_json(const json& j) {
    engines::ExpVarParams p;
    if (!j.is_object()) return missing("the run has no variogram parameters");
    if (auto it = j.find("variables"); it != j.end() && it->is_array())
        for (const auto& v : *it) {
            engines::VariablePair vp;
            vp.head = v.value("head", std::string());
            vp.tail = v.value("tail", vp.head);
            vp.est = static_cast<Estimator>(inum(v, "estimator", 0));
            vp.cutoff = num(v, "cutoff", 0.0);
            p.variables.push_back(std::move(vp));
        }
    if (p.variables.empty()) return missing("the run names no variable");
    if (auto it = j.find("directions"); it != j.end() && it->is_array())
        for (const auto& d : *it) {
            Direction3 dir;
            dir.azimuth = num(d, "azimuth", dir.azimuth);
            dir.az_tol = num(d, "az_tol", dir.az_tol);
            dir.bandh = num(d, "bandh", dir.bandh);
            dir.dip = num(d, "dip", dir.dip);
            dir.dip_tol = num(d, "dip_tol", dir.dip_tol);
            dir.bandv = num(d, "bandv", dir.bandv);
            p.directions.push_back(dir);
        }
    p.lag_spacing = num(j, "lag_spacing", p.lag_spacing);
    p.lag_tol = num(j, "lag_tol", p.lag_tol);
    p.nlags = inum(j, "nlags", p.nlags);
    if (auto it = j.find("weight_set"); it != j.end() && it->is_string()) p.weight_set = it->get<std::string>();
    p.tmin = num(j, "tmin", p.tmin);
    p.tmax = num(j, "tmax", p.tmax);
    p.standardize_sill = flag(j, "standardize_sill", p.standardize_sill);
    p.polar_angle_sectors = inum(j, "polar_angle_sectors", p.polar_angle_sectors);
    return p;
}

json fit_spec_json(const engines::FitSpec& s) {
    static constexpr const char* kWeighting[] = {"equal", "pairs", "pairs_over_distance", "cressie"};
    json curves = json::array();
    for (std::size_t c : s.curves) curves.push_back(c);
    return json{{"weighting", kWeighting[static_cast<int>(s.weighting) & 3]},
                {"curves", std::move(curves)},
                {"max_lag", s.max_lag},
                {"fix_nugget", s.fix_nugget},
                {"fix_angles", s.fix_angles},
                {"fix_anisotropy_ratios", s.fix_anisotropy_ratios},
                {"fix_types", s.fix_types},
                {"max_iterations", s.max_iterations},
                {"tolerance", s.tolerance}};
}

engines::FitSpec fit_spec_from_json(const json& j) {
    engines::FitSpec s;
    const std::string w = j.value("weighting", std::string("pairs"));
    using W = engines::FitSpec::Weighting;
    s.weighting = w == "equal" ? W::Equal : w == "pairs_over_distance" ? W::PairsOverDistance : w == "cressie" ? W::Cressie : W::Pairs;
    if (auto it = j.find("curves"); it != j.end() && it->is_array())
        for (const auto& c : *it)
            if (c.is_number_unsigned()) s.curves.push_back(c.get<std::size_t>());
    s.max_lag = num(j, "max_lag", s.max_lag);
    s.fix_nugget = flag(j, "fix_nugget", s.fix_nugget);
    s.fix_angles = flag(j, "fix_angles", s.fix_angles);
    s.fix_anisotropy_ratios = flag(j, "fix_anisotropy_ratios", s.fix_anisotropy_ratios);
    s.fix_types = flag(j, "fix_types", s.fix_types);
    s.max_iterations = inum(j, "max_iterations", s.max_iterations);
    s.tolerance = num(j, "tolerance", s.tolerance);
    return s;
}

bool is_experimental_operation(std::string_view op) {
    using namespace engines::ids;
    return op == kPolarGrid || op == kDirectional || op == kGslibGamv || op == kGridded;
}
bool is_variogram_map_operation(std::string_view op) {
    return op == engines::ids::kPolarGridMap || op == engines::ids::kGslibVarmap;
}
bool is_studio_vario_record(const RunRecord& rec) {
    return (is_experimental_operation(rec.operation) || is_variogram_map_operation(rec.operation)) &&
           rec.parameters.is_object() && rec.parameters.contains("variables") && rec.parameters.contains("lag_spacing");
}
bool is_fit_operation(std::string_view op) {
    return op == engines::ids::kPowell || op == engines::ids::kLevenbergMarquardt;
}

const RunRecord* producing_record(const Project& p, ObjectId object) {
    auto run = producing_run(p, object);
    return run ? p.get(Ref<RunRecord>{*run}) : nullptr;
}

bool same_experimental_inputs(const Project& p, ObjectId object, ObjectId dataset, const engines::ExpVarParams& params) {
    if (const RunRecord* rec = producing_record(p, object); rec && is_studio_vario_record(*rec)) {
        const auto b = rec->bindings.find("data");
        if (b == rec->bindings.end() || !b->is_object() || b->value("source", std::string()) != dataset.to_string())
            return false;
        auto recorded = exp_var_params_from_json(rec->parameters);
        if (!recorded) return false;
        if (pairs_of(*recorded) != pairs_of(params)) return false;
        return recorded->weight_set == params.weight_set;
    }
    // Objects of an older project or an import: by their variables and dataset dependency.
    bool on_dataset = false;
    for (const auto& d : p.dependencies_of(object)) on_dataset = on_dataset || d.id == dataset;
    if (!on_dataset) return false;
    std::set<std::pair<std::string, std::string>> have;
    if (const auto* ev = p.get(Ref<ExperimentalVariogram>{object}))
        for (const auto& c : ev->curves) have.emplace(c.head, c.tail);
    else if (const auto* vm = p.get(Ref<VariogramMap>{object}))
        have.emplace(vm->head, vm->tail);
    else
        return false;
    return have == pairs_of(params) && !params.weight_set;
}

// ---- experimental variogram ----------------------------------------------------------------------
Result<NativeResult> prepare_experimental(Project& p, const engines::ServiceRegistry& reg, std::string_view service,
                                          ObjectId dataset, const engines::ExpVarParams& params, JobContext& ctx,
                                          std::string name, const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{dataset});
    if (!ds) return missing("choose a dataset");
    if (auto c = check_columns(*ds, params); !c) return c.error();
    auto engine = reg.create<engines::IExperimentalEngine>(service);
    if (!engine)
        return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                             "experimental variogram engine " + std::string(service) + " is not available");
    auto ev = engine->compute(*ds, params, ctx);
    if (!ev) return ev.error();
    NativeResult r;
    r.parameters = exp_var_parameters_json(params);
    r.parameters["service"] = std::string(service);
    // The result's bin layout and standardisation (D-04, M2), so a run record says
    // how its lags were binned without re-deriving it from the engine.
    r.parameters["bin_layout"] = bin_layout_name(ev->bin_layout);
    r.parameters["standardized"] = ev->standardized;
    r.bindings["data"] = binding(p, "dataset", dataset);
    if (service == engines::ids::kGslibGamv)
        r.notes.push_back("computed through the gslib.gamv service (no .par file is kept with this record)");
    const std::size_t ncurves = ev->curves.size();
    const std::size_t nlags = ncurves ? ev->curves.front().lags.size() : 0;
    r.summary = std::string(service) + ": " + std::to_string(ncurves) + " curve(s), " + std::to_string(nlags) + " lags";
    const auto old = replace.find(p, ObjectKind::ExperimentalVariogram);
    const ObjectId id = old ? *old : ObjectId::generate();
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(*ev)}, std::move(name),
                               dataset_dependencies(p, dataset, variable_columns(params), params.weight_set),
                               "Compute variogram");
    r.outputs = {id};
    return r;
}

// ---- variogram map -----------------------------------------------------------------------------------
Result<NativeResult> prepare_variogram_map(Project& p, const engines::ServiceRegistry& reg, std::string_view service,
                                           ObjectId dataset, const engines::ExpVarParams& params, JobContext& ctx,
                                           std::string name, const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{dataset});
    if (!ds) return missing("choose a dataset");
    if (auto c = check_columns(*ds, params); !c) return c.error();
    auto engine = reg.create<engines::IVariogramMapEngine>(service);
    if (!engine)
        return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                             "variogram map engine " + std::string(service) + " is not available");
    auto map = engine->compute(*ds, params, ctx);
    if (!map) return map.error();
    NativeResult r;
    r.parameters = exp_var_parameters_json(params);
    r.parameters["service"] = std::string(service);
    r.parameters["standardized"] = map->standardized;
    r.bindings["data"] = binding(p, "dataset", dataset);
    r.summary = std::string(service) + ": " + std::to_string(map->lag_grid.nx) + " x " + std::to_string(map->lag_grid.ny) + " lag cells";
    const auto old = replace.find(p, ObjectKind::VariogramMap);
    const ObjectId id = old ? *old : ObjectId::generate();
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(*map)}, std::move(name),
                               dataset_dependencies(p, dataset, variable_columns(params), params.weight_set),
                               "Compute variogram map");
    r.outputs = {id};
    return r;
}

// ---- fit ------------------------------------------------------------------------------------------------
Result<NativeResult> prepare_fit(Project& p, const engines::ServiceRegistry& reg, std::string_view fitter,
                                 ObjectId experimental, const VariogramModel& start, const engines::FitSpec& spec,
                                 JobContext& ctx, std::string name, const ReplaceSpec& replace,
                                 std::optional<ObjectId> start_model) {
    auto ev = p.snapshot(Ref<ExperimentalVariogram>{experimental});
    if (!ev || ev->curves.empty()) return missing("compute an experimental variogram first");
    auto f = reg.create<engines::IVariogramFitter>(fitter);
    if (!f)
        return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                             "variogram fitter " + std::string(fitter) + " is not available");
    auto fit = f->fit(*ev, start, spec, ctx);
    if (!fit) return fit.error();
    NativeResult r;
    r.parameters = fit_spec_json(spec);
    r.parameters["service"] = std::string(fitter);
    r.parameters["start"] = start_model ? "model" : "default";
    r.parameters["experimental_bin_layout"] = bin_layout_name(ev->bin_layout);   // what the fit's lags mean
    r.bindings["experimental"] = binding(p, "experimental_variogram", experimental);
    if (start_model && p.contains(*start_model)) r.bindings["start_model"] = binding(p, "variogram_model", *start_model);
    r.notes = fit->notes;
    char buf[200];
    std::snprintf(buf, sizeof buf, "%s: %s, objective %.6g, %d iterations", std::string(fitter).c_str(),
                  fit->converged ? "converged" : "stopped", fit->objective, fit->iterations);
    r.summary = buf;
    const auto old = replace.find(p, ObjectKind::VariogramModel);
    const ObjectId id = old ? *old : ObjectId::generate();
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(fit->model)}, std::move(name),
                               {Dependency{experimental, p.revision_of(experimental)}}, "Auto-fit variogram model");
    r.outputs = {id};
    return r;
}

}  // namespace gw::app
