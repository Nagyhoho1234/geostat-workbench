// gw/app/ik_ops.hpp — the indicator-kriging request (D46).
#include "gw/app/ik_ops.hpp"

#include "gw/model/number_text.hpp"

#include <cmath>

namespace gw::app {
namespace {

using nlohmann::json;
using engines::IndicatorKrigeParams;

json binding(const Project& p, const char* role, ObjectId id) {
    return json{{"role", role}, {"source", id.to_string()}, {"rev", p.revision_of(id)}, {"overridden", false},
                {"notes", json::array()}};
}
Error missing(const std::string& what) { return make_gw_error(ErrorCode::InvalidArgument, "gw.app.missing_input", what); }
Error bad(const std::string& what) { return make_gw_error(ErrorCode::InvalidArgument, "gw.app.bad_request", what); }

}  // namespace

bool is_ik_service(std::string_view s) noexcept { return s == engines::ids::kIk3D || s == engines::ids::kGslibIk3d; }

json ik_parameters_json(const IndicatorKrigeJob& job) {
    const IndicatorKrigeParams& p = job.params;
    json j{{"service", job.service},
           {"method", "indicator_kriging"},
           {"variable", p.variable},
           {"type", std::string(engines::indicator_krige_type_name(p.type))},
           {"global_cdf", p.global_cdf},
           {"search", {{"radii", p.search.radii}, {"angles", p.search.angles}, {"min_data", p.search.min_data},
                       {"max_data", p.search.max_data}, {"max_per_octant", p.search.max_per_octant}}},
           {"tmin", p.tmin},
           {"tmax", p.tmax},
           {"order_relations", p.order_relations}};
    if (p.weight_set) j["weight_set"] = *p.weight_set;
    return j;
}

Result<IndicatorKrigeParams> ik_params_from_json(const json& j) {
    try {
        IndicatorKrigeParams p;
        p.variable = j.value("variable", std::string());
        auto t = engines::indicator_krige_type_from_name(j.value("type", std::string("ordinary")));
        if (!t) return bad("unknown indicator kriging type '" + j.value("type", std::string()) + "'");
        p.type = *t;
        p.global_cdf = j.value("global_cdf", std::vector<double>{});
        if (auto w = j.find("weight_set"); w != j.end() && w->is_string()) p.weight_set = w->get<std::string>();
        if (auto s = j.find("search"); s != j.end()) {
            p.search.radii = s->value("radii", p.search.radii);
            p.search.angles = s->value("angles", p.search.angles);
            p.search.min_data = s->value("min_data", p.search.min_data);
            p.search.max_data = s->value("max_data", p.search.max_data);
            p.search.max_per_octant = s->value("max_per_octant", p.search.max_per_octant);
        }
        p.tmin = j.value("tmin", p.tmin);
        p.tmax = j.value("tmax", p.tmax);
        p.order_relations = j.value("order_relations", true);
        return p;
    } catch (const std::exception& e) {
        return bad(std::string("indicator kriging parameters: ") + e.what());
    }
}

Result<IkSnapshot> snapshot_ik(const Project& p, const engines::ServiceRegistry& reg, const IndicatorKrigeJob& job) {
    IkSnapshot s;
    s.job = job;
    const IndicatorKrigeParams& kp = job.params;
    s.data = p.snapshot(Ref<Dataset>{job.dataset});
    if (!s.data) return missing("choose a dataset");
    if (kp.variable.empty()) return missing("choose the variable");
    if (!s.data->column(kp.variable)) return missing("the dataset has no column '" + kp.variable + "'");
    if (kp.weight_set && !s.data->weight_set(*kp.weight_set))
        return missing("the dataset has no weight set '" + *kp.weight_set + "'");
    s.models = p.snapshot(Ref<IndicatorModelSet>{job.models});
    if (!s.models) return missing("choose an indicator model set");
    if (auto v = engines::validate_indicator_models(*s.models); !v) return v.error();
    if (!kp.global_cdf.empty() && kp.global_cdf.size() != s.models->cutoffs.size())
        return bad("give one global cdf value per cutoff (" + std::to_string(s.models->cutoffs.size()) + "), or none");
    s.grid = p.snapshot(Ref<GridDef>{job.grid});
    if (!s.grid) return missing("choose a grid definition");
    s.engine = std::shared_ptr<engines::IIndicatorKriger>(reg.create<engines::IIndicatorKriger>(job.service));
    if (!s.engine)
        return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                             "indicator kriging engine " + job.service + " is not available");
    // The weight set only matters when it feeds the global cdf (not given explicitly).
    const std::optional<std::string> ws = kp.global_cdf.empty() ? kp.weight_set : std::nullopt;
    s.dependencies = dataset_dependencies(p, job.dataset, {kp.variable}, ws);
    s.dependencies.push_back(Dependency{job.models, p.revision_of(job.models)});
    s.dependencies.push_back(Dependency{job.grid, p.revision_of(job.grid)});
    s.bindings["data"] = binding(p, "dataset", job.dataset);
    s.bindings["indicator_models"] = binding(p, "indicator_model_set", job.models);
    s.bindings["grid"] = binding(p, "grid", job.grid);
    s.parameters = ik_parameters_json(s.job);
    // Informative copies (not read back): what the model set held at the run.
    s.parameters["cutoffs"] = s.models->cutoffs;
    s.parameters["median_ik"] = s.models->median_ik;
    return s;
}

IkOutput compute_ik(const IkSnapshot& s, JobContext& ctx) {
    IkOutput out;
    if (!s.engine || !s.data || !s.models || !s.grid) {
        out.value = missing("the indicator kriging inputs were not resolved");
        return out;
    }
    engines::IndicatorKrigeInputs in;
    in.data = s.data.get();
    in.models = s.models.get();
    out.value = s.engine->run(in, s.job.params, *s.grid, ctx);
    out.service_notes = s.engine->run_notes();
    out.backend = s.engine->backend_run();
    return out;
}

Result<NativeResult> finish_ik(Project& p, const IkSnapshot& s, IkOutput out, const ReplaceSpec& replace) {
    if (!out.value) return out.value.error();
    const IndicatorKrigeJob& job = s.job;
    if (!p.contains(job.dataset) || !p.contains(job.grid) || !p.contains(job.models))
        return missing("an input was removed from the project while kriging");
    NativeResult r;
    r.parameters = s.parameters;
    r.bindings = s.bindings;
    r.notes = out.service_notes;
    r.backend = out.backend;
    Grid g = std::move(*out.value);
    std::size_t finite = 0;
    if (!g.bands.empty())
        for (double v : g.bands.front()) finite += std::isfinite(v) ? 1u : 0u;
    const std::string method = std::string(engines::indicator_krige_type_name(job.params.type)) +
                               (s.models->median_ik ? " median" : "") + " indicator kriging, " +
                               std::to_string(s.models->cutoffs.size()) + " cutoffs";
    for (const auto& b : g.band_names) {
        auto it = g.band_notes.find(b);
        const std::string base = it == g.band_notes.end() ? std::string() : it->second + ", ";
        g.band_notes[b] = base + method + ", " + job.service;
    }
    r.summary = job.service + ": " + std::to_string(finite) + " of " + std::to_string(s.grid->cell_count()) +
                " nodes estimated (" + method + ")";
    const std::string name =
        job.output_name.empty() ? job.params.variable + " IK probabilities (" + job.service + ")" : job.output_name;
    const auto old = replace.find(p, ObjectKind::Grid);
    const ObjectId id = old ? *old : ObjectId::generate();
    if (old)
        r.command = replace_object(p, *old, ObjectValue{std::move(g)}, s.dependencies);
    else
        r.command = add_object(p, id, ObjectValue{std::move(g)}, name, s.dependencies);
    r.outputs = {id};
    return r;
}

Result<NativeResult> prepare_ik(Project& p, const engines::ServiceRegistry& reg, const IndicatorKrigeJob& job,
                                JobContext& ctx, const ReplaceSpec& replace) {
    auto s = snapshot_ik(p, reg, job);
    if (!s) return s.error();
    return finish_ik(p, *s, compute_ik(*s, ctx), replace);
}

}  // namespace gw::app
