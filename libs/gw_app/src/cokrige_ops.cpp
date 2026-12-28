// gw/app/cokrige_ops.hpp — the cokriging request (leftovers round, item 3).
#include "gw/app/cokrige_ops.hpp"

#include <cmath>
#include <cstdio>

namespace gw::app {
namespace {

using nlohmann::json;
using engines::CokrigeParams;

json binding(const Project& p, const char* role, ObjectId id) {
    return json{{"role", role}, {"source", id.to_string()}, {"rev", p.revision_of(id)}, {"overridden", false},
                {"notes", json::array()}};
}
Error missing(const std::string& what) { return make_gw_error(ErrorCode::InvalidArgument, "gw.app.missing_input", what); }
Error bad(const std::string& what) { return make_gw_error(ErrorCode::InvalidArgument, "gw.app.bad_request", what); }

const char* mode_name(CokrigeParams::Mode m) { return m == CokrigeParams::Mode::Full ? "full" : "collocated"; }
const char* model_name(CokrigeParams::Model m) { return m == CokrigeParams::Model::Lmc ? "lmc" : "mm1"; }

}  // namespace

json cokrige_parameters_json(const CokrigeJob& job) {
    const CokrigeParams& p = job.params;
    json j{{"service", job.service},
           {"primary", p.primary},
           {"secondaries", p.secondaries},
           {"type", std::string(engines::cokrige_type_name(p.type))},
           {"mode", mode_name(p.mode)},
           {"model", model_name(p.model)},
           {"means", p.means},
           {"search", {{"radii", p.search.radii}, {"angles", p.search.angles}, {"min_data", p.search.min_data},
                       {"max_primary", p.search.max_data}, {"max_secondary", p.max_secondary}}},
           {"block_discretization", p.block_discretization},
           {"tmin", p.tmin},
           {"tmax", p.tmax},
           {"output_variance", p.output_variance},
           {"report_stddev", p.report_stddev}};
    if (p.model == CokrigeParams::Model::MarkovModel1) {
        j["correlation"] = p.correlation;
        j["secondary_variance"] = p.secondary_variance;
    }
    if (p.mode == CokrigeParams::Mode::Collocated) j["secondary_band"] = job.secondary_band;
    return j;
}

Result<CokrigeParams> cokrige_params_from_json(const json& j) {
    try {
        CokrigeParams p;
        p.primary = j.value("primary", std::string());
        p.secondaries = j.value("secondaries", std::vector<std::string>{});
        auto t = engines::cokrige_type_from_name(j.value("type", std::string("ordinary")));
        if (!t) return bad("unknown cokriging type '" + j.value("type", std::string()) + "'");
        p.type = *t;
        p.mode = j.value("mode", std::string("full")) == "collocated" ? CokrigeParams::Mode::Collocated
                                                                       : CokrigeParams::Mode::Full;
        p.model = j.value("model", std::string("lmc")) == "mm1" ? CokrigeParams::Model::MarkovModel1
                                                                 : CokrigeParams::Model::Lmc;
        p.means = j.value("means", std::vector<double>{});
        if (auto s = j.find("search"); s != j.end()) {
            p.search.radii = s->value("radii", p.search.radii);
            p.search.angles = s->value("angles", p.search.angles);
            p.search.min_data = s->value("min_data", p.search.min_data);
            p.search.max_data = s->value("max_primary", p.search.max_data);
            p.max_secondary = s->value("max_secondary", p.max_secondary);
        }
        p.block_discretization = j.value("block_discretization", p.block_discretization);
        p.tmin = j.value("tmin", p.tmin);
        p.tmax = j.value("tmax", p.tmax);
        p.output_variance = j.value("output_variance", true);
        p.report_stddev = j.value("report_stddev", false);
        p.correlation = j.value("correlation", 0.0);
        p.secondary_variance = j.value("secondary_variance", 0.0);
        return p;
    } catch (const std::exception& e) {
        return bad(std::string("cokriging parameters: ") + e.what());
    }
}

Result<CokrigeSnapshot> snapshot_cokrige(const Project& p, const engines::ServiceRegistry& reg, const CokrigeJob& job) {
    CokrigeSnapshot s;
    s.job = job;
    const CokrigeParams& kp = job.params;
    const bool coloc = kp.mode == CokrigeParams::Mode::Collocated;
    s.data = p.snapshot(Ref<Dataset>{job.dataset});
    if (!s.data) return missing("choose a dataset");
    if (!s.data->column(kp.primary)) return missing("the dataset has no column '" + kp.primary + "'");
    if (!coloc) {
        if (kp.secondaries.empty()) return missing("choose a secondary column");
        for (const auto& c : kp.secondaries)
            if (!s.data->column(c)) return missing("the dataset has no column '" + c + "'");
    }
    s.grid = p.snapshot(Ref<GridDef>{job.grid});
    if (!s.grid) return missing("choose a grid definition");
    s.engine = std::shared_ptr<engines::ICokriger>(reg.create<engines::ICokriger>(job.service));
    if (!s.engine)
        return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                             "cokriging engine " + job.service + " is not available");
    std::vector<std::string> cols{kp.primary};
    if (!coloc) cols.insert(cols.end(), kp.secondaries.begin(), kp.secondaries.end());
    s.dependencies = dataset_dependencies(p, job.dataset, cols);
    s.dependencies.push_back(Dependency{job.grid, p.revision_of(job.grid)});
    s.bindings["data"] = binding(p, "dataset", job.dataset);
    s.bindings["grid"] = binding(p, "grid", job.grid);
    if (kp.model == CokrigeParams::Model::Lmc) {
        if (!job.lmc) return missing("choose a coregionalization model");
        s.lmc = p.snapshot(Ref<CoregionalizationModel>{*job.lmc});
        if (!s.lmc) return missing("choose a coregionalization model");
        if (auto v = s.lmc->validate(); !v) return v.error();
        s.bindings["coregionalization"] = binding(p, "coregionalization_model", *job.lmc);
        s.dependencies.push_back(Dependency{*job.lmc, p.revision_of(*job.lmc)});
    } else {
        if (!job.primary_model) return missing("choose the primary variogram model (Markov model 1)");
        s.primary_model = p.snapshot(Ref<VariogramModel>{*job.primary_model});
        if (!s.primary_model) return missing("choose the primary variogram model (Markov model 1)");
        s.bindings["variogram"] = binding(p, "variogram_model", *job.primary_model);
        s.dependencies.push_back(Dependency{*job.primary_model, p.revision_of(*job.primary_model)});
    }
    std::string band = job.secondary_band;
    if (coloc) {
        if (!job.secondary_grid) return missing("choose the secondary grid (collocated cokriging)");
        auto g = p.snapshot(Ref<Grid>{*job.secondary_grid});
        if (!g) return missing("choose the secondary grid (collocated cokriging)");
        const std::vector<double>* b = band.empty() ? g->band("secondary") : g->band(band);
        if (!b && band.empty() && !g->bands.empty()) {
            b = &g->bands.front();
            band = g->band_names.empty() ? std::string() : g->band_names.front();
        } else if (band.empty()) {
            band = "secondary";
        }
        if (!b) return missing("the secondary grid has no band '" + band + "'");
        const GridDef& gd = g->def;
        if (gd.nx != s.grid->nx || gd.ny != s.grid->ny || gd.nz != s.grid->nz ||
            std::abs(gd.xmn - s.grid->xmn) > 1e-6 * s.grid->xsiz || std::abs(gd.ymn - s.grid->ymn) > 1e-6 * s.grid->ysiz ||
            std::abs(gd.xsiz - s.grid->xsiz) > 1e-6 * s.grid->xsiz || std::abs(gd.ysiz - s.grid->ysiz) > 1e-6 * s.grid->ysiz)
            return bad("the secondary grid is not on the chosen grid definition (collocated cokriging needs one value "
                       "per target node)");
        auto sg = std::make_shared<Grid>();
        sg->def = gd;
        sg->band_names = {"secondary"};
        sg->bands = {*b};
        s.secondary = sg;
        json bj = binding(p, "secondary_grid", *job.secondary_grid);
        bj["notes"].push_back("band '" + band + "'");
        s.bindings["secondary"] = std::move(bj);
        Dependency d{*job.secondary_grid, p.revision_of(*job.secondary_grid)};
        s.dependencies.push_back(d);
    }
    s.job.secondary_band = band;
    s.parameters = cokrige_parameters_json(s.job);
    return s;
}

CokrigeOutput compute_cokrige(const CokrigeSnapshot& s, JobContext& ctx) {
    CokrigeOutput out;
    if (!s.engine || !s.data || !s.grid) {
        out.value = missing("the cokriging inputs were not resolved");
        return out;
    }
    engines::CokrigeInputs in;
    in.data = s.data.get();
    in.lmc = s.lmc.get();
    in.primary_model = s.primary_model.get();
    in.secondary_grid = s.secondary;
    out.value = s.engine->run(in, s.job.params, *s.grid, ctx);
    out.service_notes = s.engine->run_notes();
    out.backend = s.engine->backend_run();
    return out;
}

Result<NativeResult> finish_cokrige(Project& p, const CokrigeSnapshot& s, CokrigeOutput out, const ReplaceSpec& replace) {
    if (!out.value) return out.value.error();
    const CokrigeJob& job = s.job;
    if (!p.contains(job.dataset) || !p.contains(job.grid) || (job.lmc && s.lmc && !p.contains(*job.lmc)) ||
        (job.primary_model && s.primary_model && !p.contains(*job.primary_model)) ||
        (job.secondary_grid && s.secondary && !p.contains(*job.secondary_grid)))
        return missing("an input was removed from the project while cokriging");
    NativeResult r;
    r.parameters = s.parameters;
    r.bindings = s.bindings;
    r.notes = out.service_notes;
    r.backend = out.backend;
    Grid g = std::move(*out.value);
    std::size_t finite = 0;
    if (!g.bands.empty())
        for (double v : g.bands.front()) finite += std::isfinite(v) ? 1u : 0u;
    const std::string method = std::string(engines::cokrige_type_name(job.params.type)) + " " +
                               mode_name(job.params.mode) + " cokriging (" + model_name(job.params.model) + ")";
    for (std::size_t i = 1; i < g.band_names.size(); ++i) g.band_notes[g.band_names[i]] = method + ", " + job.service;
    r.summary = job.service + ": " + std::to_string(finite) + " of " + std::to_string(s.grid->cell_count()) +
                " nodes estimated (" + method + ")";
    const std::string name =
        job.output_name.empty() ? job.params.primary + " cokriged (" + job.service + ")" : job.output_name;
    const auto old = replace.find(p, ObjectKind::Grid);
    const ObjectId id = old ? *old : ObjectId::generate();
    if (old)
        r.command = replace_object(p, *old, ObjectValue{std::move(g)}, s.dependencies);
    else
        r.command = add_object(p, id, ObjectValue{std::move(g)}, name, s.dependencies);
    r.outputs = {id};
    return r;
}

Result<NativeResult> prepare_cokrige(Project& p, const engines::ServiceRegistry& reg, const CokrigeJob& job,
                                     JobContext& ctx, const ReplaceSpec& replace) {
    auto s = snapshot_cokrige(p, reg, job);
    if (!s) return s.error();
    return finish_cokrige(p, *s, compute_cokrige(*s, ctx), replace);
}

// ---- LMC fit ---------------------------------------------------------------------------------
json lmc_fit_parameters_json(const LmcFitJob& job) {
    json st = json::array();
    for (const auto& b : job.basic)
        st.push_back({{"type", std::string(structure_type_name(b.type))}, {"length", b.length}, {"power", b.power},
                      {"azimuth", b.aniso.azimuth}, {"dip", b.aniso.dip}, {"plunge", b.aniso.plunge},
                      {"anis1", b.aniso.anis1}, {"anis2", b.aniso.anis2}});
    const char* w = job.weight == LmcFitInput::Weight::Pairs ? "pairs"
                    : job.weight == LmcFitInput::Weight::PairsOverDistanceSquared ? "pairs_over_h2" : "equal";
    return json{{"method", "goulard-voltz"}, {"variables", job.variables}, {"structures", st},
                {"fit_nugget", job.fit_nugget}, {"weight", w}};
}

Result<NativeResult> prepare_lmc_fit(Project& p, const LmcFitJob& job, const ReplaceSpec& replace) {
    if (job.variables.size() < 2) return bad("an LMC needs at least two variables");
    if (job.experimentals.empty()) return missing("choose the experimental variograms (direct and cross)");
    LmcFitInput in;
    in.variables = job.variables;
    in.basic = job.basic;
    in.fit_nugget = job.fit_nugget;
    in.weight = job.weight;
    NativeResult r;
    std::vector<Dependency> deps;
    auto index = [&](const std::string& v) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < job.variables.size(); ++i)
            if (job.variables[i] == v) return i;
        return std::nullopt;
    };
    std::size_t used = 0, skipped = 0;
    for (std::size_t e = 0; e < job.experimentals.size(); ++e) {
        const ObjectId id = job.experimentals[e];
        const auto* ev = p.get(Ref<ExperimentalVariogram>{id});
        if (!ev) return missing("experimental variogram " + id.to_string() + " is not in the project");
        if (ev->standardized) return bad("'" + p.name_of(id) + "' is standardized; the LMC needs unstandardized curves");
        for (const auto& c : ev->curves) {
            const bool direct = c.head == c.tail && c.est == Estimator::Semivariogram;
            const bool cross = c.head != c.tail && c.est == Estimator::CrossSemivariogram;
            const auto i = index(c.head), j = index(c.tail);
            if (!(direct || cross) || !i || !j) {
                ++skipped;
                continue;
            }
            in.curves.push_back(LmcFitCurve{*i, *j, c});
            ++used;
        }
        deps.push_back(Dependency{id, p.revision_of(id)});
        const std::string key = e == 0 ? std::string("experimental") : "experimental_" + std::to_string(e + 1);
        r.bindings[key] = binding(p, "experimental_variogram", id);
    }
    auto fit = fit_lmc_goulard_voltz(in);
    if (!fit) return fit.error();
    r.parameters = lmc_fit_parameters_json(job);
    r.notes = fit->notes;
    if (skipped > 0)
        r.notes.push_back(std::to_string(skipped) + " curve(s) skipped (not a semivariogram or cross semivariogram of "
                          "the chosen variables)");
    char buf[200];
    std::snprintf(buf, sizeof buf, "LMC fit (Goulard-Voltz): %zu curves, %d iterations%s, weighted SS %.6g", used,
                  fit->iterations, fit->converged ? "" : " (not converged)", fit->weighted_ss);
    r.summary = buf;
    std::string name = job.output_name;
    if (name.empty()) {
        name = "LMC ";
        for (std::size_t i = 0; i < job.variables.size(); ++i) name += (i ? "/" : "") + job.variables[i];
    }
    const auto old = replace.find(p, ObjectKind::CoregionalizationModel);
    const ObjectId id = old ? *old : ObjectId::generate();
    if (old)
        r.command = replace_object(p, *old, ObjectValue{std::move(fit->model)}, std::move(deps));
    else
        r.command = add_object(p, id, ObjectValue{std::move(fit->model)}, name, std::move(deps));
    r.outputs = {id};
    return r;
}

}  // namespace gw::app
