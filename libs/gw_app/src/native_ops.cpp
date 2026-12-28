#include "gw/app/native_ops.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace gw::app {

using nlohmann::json;

namespace {

class SequenceCommand final : public gs::core::ICommand {
public:
    SequenceCommand(std::string label, std::unique_ptr<gs::core::ICommand> first,
                    std::function<std::vector<std::unique_ptr<gs::core::ICommand>>()> then)
        : label_(std::move(label)), first_(std::move(first)), then_(std::move(then)) {}

    std::string label() const override { return label_; }

    Result<void> execute() override {
        if (auto r = first_->execute(); !r) return r;
        if (!built_) {
            rest_ = then_ ? then_() : std::vector<std::unique_ptr<gs::core::ICommand>>{};
            built_ = true;
        }
        for (std::size_t i = 0; i < rest_.size(); ++i) {
            if (!rest_[i]) continue;
            if (auto r = rest_[i]->execute(); !r) {
                for (std::size_t k = i; k-- > 0;)
                    if (rest_[k]) (void)rest_[k]->undo();
                (void)first_->undo();
                return r;
            }
        }
        return {};
    }

    Result<void> undo() override {
        for (std::size_t k = rest_.size(); k-- > 0;)
            if (rest_[k])
                if (auto r = rest_[k]->undo(); !r) return r;
        return first_->undo();
    }

private:
    std::string label_;
    std::unique_ptr<gs::core::ICommand> first_;
    std::function<std::vector<std::unique_ptr<gs::core::ICommand>>()> then_;
    std::vector<std::unique_ptr<gs::core::ICommand>> rest_;
    bool built_ = false;
};

json binding(const Project& p, const char* role, ObjectId id) {
    return json{{"role", role},
                {"source", id.to_string()},
                {"rev", p.revision_of(id)},
                {"overridden", false},
                {"notes", json::array()}};
}

Error missing(const std::string& what) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.app.missing_input", what);
}

const char* krige_type_name(engines::KrigeParams::Type t) {
    using T = engines::KrigeParams::Type;
    switch (t) {
        case T::Simple: return "simple";
        case T::Ordinary: return "ordinary";
        case T::NonStationarySimple: return "non-stationary simple";
        case T::ExternalDrift: return "external drift";
        case T::UniversalDrift: return "universal";
    }
    return "?";
}

// add_object, or replace_object of `old` (keeps its id and name) on a re-run.
std::unique_ptr<gs::core::ICommand> add_or_replace(Project& p, std::optional<ObjectId> old, ObjectId id,
                                                   ObjectValue value, std::string name, std::vector<Dependency> deps) {
    if (old) return replace_object(p, *old, std::move(value), std::move(deps));
    return add_object(p, id, std::move(value), std::move(name), std::move(deps));
}

}  // namespace

std::optional<ObjectId> ReplaceSpec::find(const Project& p, ObjectKind kind) const {
    for (ObjectId id : outputs)
        if (auto info = p.info(id); info && info->kind == kind) return id;
    return std::nullopt;
}

std::string unique_name(const std::vector<std::string>& taken, const std::string& want) {
    auto used = [&](const std::string& n) { return std::find(taken.begin(), taken.end(), n) != taken.end(); };
    if (!used(want)) return want;
    for (int k = 2;; ++k) {
        std::string n = want + " (" + std::to_string(k) + ")";
        if (!used(n)) return n;
    }
}

std::unique_ptr<gs::core::ICommand> make_sequence_command(
    std::string label, std::unique_ptr<gs::core::ICommand> first,
    std::function<std::vector<std::unique_ptr<gs::core::ICommand>>()> then) {
    return std::make_unique<SequenceCommand>(std::move(label), std::move(first), std::move(then));
}

std::vector<Dependency> krige_dataset_dependencies(const Project& p, ObjectId dataset, const std::string& variable,
                                                   const engines::KrigeParams& kp) {
    std::vector<std::string> cols{variable};
    if (kp.external_drift_variable && !kp.external_drift_variable->empty()) cols.push_back(*kp.external_drift_variable);
    return dataset_dependencies(p, dataset, cols);
}

std::vector<Dependency> simulation_dataset_dependencies(const Project& p, ObjectId dataset, const std::string& variable,
                                                        const engines::SimParams& sp) {
    std::vector<std::string> cols{variable};
    if (sp.kriging.external_drift_variable && !sp.kriging.external_drift_variable->empty())
        cols.push_back(*sp.kriging.external_drift_variable);
    return dataset_dependencies(p, dataset, cols, sp.weight_set);
}

// ---- grid definition ------------------------------------------------------------------------
Result<NativeResult> prepare_grid_def(Project& p, const GridDef& g, std::string name, std::vector<Dependency> deps,
                                      const ReplaceSpec& replace) {
    if (auto v = g.validate(); !v) return v.error();
    NativeResult r;
    const auto old = replace.find(p, ObjectKind::GridDef);
    const ObjectId id = old ? *old : ObjectId::generate();
    r.parameters = {{"nx", g.nx},     {"ny", g.ny},     {"nz", g.nz},     {"xmn", g.xmn},
                    {"ymn", g.ymn},   {"zmn", g.zmn},   {"xsiz", g.xsiz}, {"ysiz", g.ysiz},
                    {"zsiz", g.zsiz}, {"name", name}};
    for (const auto& d : deps)
        if (p.get(Ref<Dataset>{d.id})) r.bindings["extent"] = binding(p, "dataset", d.id);
    char buf[160];
    std::snprintf(buf, sizeof buf, "grid definition %lld x %lld x %lld", static_cast<long long>(g.nx),
                  static_cast<long long>(g.ny), static_cast<long long>(g.nz));
    r.summary = buf;
    r.command = add_or_replace(p, old, id, ObjectValue{g}, std::move(name), std::move(deps));
    r.outputs = {id};
    return r;
}

// ---- declustering ----------------------------------------------------------------------------
Result<NativeResult> prepare_declustering(Project& p, const engines::ServiceRegistry& reg, std::string_view service,
                                          ObjectId dataset, const engines::DeclusParams& params, JobContext& ctx,
                                          const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{dataset});
    if (!ds) return missing("choose a dataset");
    if (!ds->column(params.variable)) return missing("the dataset has no column '" + params.variable + "'");
    auto svc = reg.create<engines::IDeclusterer>(service);
    if (!svc) return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                                   "declusterer " + std::string(service) + " is not available");
    auto out = svc->run(*ds, params, ctx);
    if (!out) return out.error();

    NativeResult r;
    r.parameters = {{"variable", params.variable},
                    {"method", params.method == engines::DeclusParams::Method::Cell ? "cell" : "polygon"},
                    {"weight_set", params.weight_set_name},
                    {"tmin", params.tmin},
                    {"tmax", params.tmax}};
    if (params.method == engines::DeclusParams::Method::Cell) {
        r.parameters["anis_y"] = params.anis_y;
        r.parameters["anis_z"] = params.anis_z;
        r.parameters["ncell"] = params.ncell;
        r.parameters["cmin"] = params.cmin;
        r.parameters["cmax"] = params.cmax;
        r.parameters["noff"] = params.noff;
        r.parameters["minimize_mean"] = params.minimize_mean;
        r.parameters["fixed_cell_size"] = params.fixed_cell_size;
    }
    r.bindings["data"] = binding(p, "dataset", dataset);

    Dataset updated = *ds;
    std::vector<std::string> wnames;
    for (const auto& w : updated.weights) wnames.push_back(w.name);
    WeightSet ws = std::move(out->weights);
    const auto old = replace.find(p, ObjectKind::DeclusterResult);
    WeightSet* overwrite = nullptr;   // re-run: the weight set the replaced summary names
    if (old)
        if (const auto* od = p.get(Ref<DeclusterResult>{*old}))
            for (auto& w : updated.weights)
                if (!od->weight_set.empty() && w.name == od->weight_set) overwrite = &w;
    ws.name = overwrite ? overwrite->name
                        : unique_name(wnames, params.weight_set_name.empty() ? std::string("declus") : params.weight_set_name);
    const ObjectId result_id = old ? *old : ObjectId::generate();
    ws.producer = result_id;
    DeclusterResult summary = std::move(out->summary);
    summary.weight_set = ws.name;
    if (summary.variable.empty()) summary.variable = params.variable;
    char buf[200];
    std::snprintf(buf, sizeof buf, "weight set '%s': naive mean %.6g, declustered mean %.6g", ws.name.c_str(),
                  summary.naive_mean, summary.declustered_mean);
    r.summary = buf;
    if (summary.chosen_cell_size > 0) {
        std::snprintf(buf, sizeof buf, "chosen cell size %.6g", summary.chosen_cell_size);
        r.notes.emplace_back(buf);
    }
    if (overwrite) *overwrite = std::move(ws);
    else updated.weights.push_back(std::move(ws));
    const std::string name = std::string(service) + ": " + params.variable;
    Project* pp = &p;
    r.command = make_sequence_command(
        (old ? "Re-run decluster " : "Decluster ") + params.variable,
        replace_object(p, dataset, ObjectValue{std::move(updated)}),
        [pp, dataset, result_id, old, name, variable = params.variable, summary = std::move(summary)]() mutable {
            std::vector<std::unique_ptr<gs::core::ICommand>> v;
            // Parts it read (review UI H1): coordinates and the variable, not the weight set it wrote.
            v.push_back(add_or_replace(*pp, old, result_id, ObjectValue{summary}, name,
                                       dataset_dependencies(*pp, dataset, {variable})));
            return v;
        });
    r.outputs = {dataset, result_id};
    return r;
}

// ---- normal score ------------------------------------------------------------------------------
Result<NativeResult> prepare_normal_score(Project& p, const engines::ServiceRegistry& reg, std::string_view service,
                                          ObjectId dataset, const engines::NscoreParams& params, JobContext& ctx,
                                          const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{dataset});
    if (!ds) return missing("choose a dataset");
    if (!ds->column(params.variable)) return missing("the dataset has no column '" + params.variable + "'");
    if (params.weight_set && !ds->weight_set(*params.weight_set))
        return missing("the dataset has no weight set '" + *params.weight_set + "'");
    auto svc = reg.create<engines::ITransform>(service);
    if (!svc) return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                                   "transform " + std::string(service) + " is not available");
    auto out = svc->forward(*ds, params, ctx);
    if (!out) return out.error();

    NativeResult r;
    r.parameters = {{"variable", params.variable},
                    {"weight_set", params.weight_set ? json(*params.weight_set) : json(nullptr)},
                    {"output_column", params.output_column},
                    {"tmin", params.tmin},
                    {"tmax", params.tmax},
                    {"ltail", params.lower.option},
                    {"ltpar", params.lower.param},
                    {"utail", params.upper.option},
                    {"utpar", params.upper.param},
                    {"zmin", params.zmin ? json(*params.zmin) : json(nullptr)},
                    {"zmax", params.zmax ? json(*params.zmax) : json(nullptr)}};
    r.bindings["data"] = binding(p, "dataset", dataset);

    Dataset updated = *ds;
    std::vector<std::string> names;
    for (const auto& c : updated.columns) names.push_back(c.name);
    Column scores = std::move(out->scores);
    if (scores.name.empty()) scores.name = params.output_column.empty() ? params.variable + "_ns" : params.output_column;
    const auto old = replace.find(p, ObjectKind::TransformTable);
    std::optional<std::size_t> overwrite;   // re-run: the score column of the earlier run
    if (!replace.column.empty() && replace.column != params.variable) overwrite = updated.column_index(replace.column);
    std::string col_name;
    if (overwrite) {
        col_name = updated.columns[*overwrite].name;
        scores.name = col_name;
        updated.columns[*overwrite] = std::move(scores);
    } else {
        scores.name = unique_name(names, scores.name);
        col_name = scores.name;
        updated.columns.push_back(std::move(scores));
        updated.roles[ColumnRole::Variable].push_back(updated.columns.size() - 1);
    }
    r.parameters["column"] = col_name;
    const ObjectId tid = old ? *old : ObjectId::generate();
    if (std::none_of(updated.transforms.begin(), updated.transforms.end(),
                     [&](const Ref<TransformTable>& t) { return t.id == tid; }))
        updated.transforms.push_back(Ref<TransformTable>{tid});
    TransformTable table = std::move(out->table);
    if (table.source_variable.empty()) table.source_variable = params.variable;
    if (!table.weight_set && params.weight_set) table.weight_set = params.weight_set;
    r.summary = "normal scores in column '" + col_name + "', transform table of " +
                std::to_string(table.table.size()) + " values";
    if (params.weight_set) r.notes.push_back("cdf weighted by weight set '" + *params.weight_set + "'");
    const std::string name = "nscore: " + params.variable;
    Project* pp = &p;
    r.command = make_sequence_command(
        (old ? "Re-run normal score " : "Normal score ") + params.variable,
        replace_object(p, dataset, ObjectValue{std::move(updated)}),
        [pp, dataset, tid, old, name, variable = params.variable, weights = params.weight_set,
         table = std::move(table)]() mutable {
            std::vector<std::unique_ptr<gs::core::ICommand>> v;
            // The variable and the cdf weights only (review UI H1), not the score column it wrote.
            v.push_back(add_or_replace(*pp, old, tid, ObjectValue{table}, name,
                                       dataset_dependencies(*pp, dataset, {variable}, weights, false)));
            return v;
        });
    r.outputs = {dataset, tid};
    return r;
}

// ---- back-transform -------------------------------------------------------------------------------
Result<NativeResult> prepare_back_transform(Project& p, const engines::ServiceRegistry& reg, std::string_view service,
                                            ObjectId table, ObjectId grid, const std::vector<std::string>& bands,
                                            JobContext& ctx, std::string output_name, const ReplaceSpec& replace) {
    auto t = p.snapshot(Ref<TransformTable>{table});
    if (!t) return missing("choose a transform table");
    auto g = p.snapshot(Ref<Grid>{grid});
    if (!g) return missing("choose a grid");
    if (g->bands.empty()) return missing("the grid has no bands");
    auto svc = reg.create<engines::ITransform>(service);
    if (!svc) return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                                   "transform " + std::string(service) + " is not available");
    std::vector<std::string> use = bands;
    if (use.empty()) use.push_back(g->band_names.empty() ? std::string("band 1") : g->band_names.front());
    Grid out;
    out.def = g->def;
    for (const auto& b : use) {
        const std::vector<double>* src = g->band(b);
        if (!src && g->band_names.empty() && b == "band 1") src = &g->bands.front();
        if (!src) return missing("the grid has no band '" + b + "'");
        // NaN = no data; the service sees only finite values.
        std::vector<double> y;
        std::vector<std::size_t> where;
        for (std::size_t i = 0; i < src->size(); ++i)
            if (std::isfinite((*src)[i])) {
                y.push_back((*src)[i]);
                where.push_back(i);
            }
        auto z = svc->back(*t, y, ctx);
        if (!z) return z.error();
        std::vector<double> band(src->size(), std::nan(""));
        for (std::size_t k = 0; k < where.size() && k < z->size(); ++k) band[where[k]] = (*z)[k];
        out.band_names.push_back(b);
        out.bands.push_back(std::move(band));
    }
    NativeResult r;
    r.parameters = {{"bands", use}, {"zmin", t->zmin}, {"zmax", t->zmax},
                    {"ltail", t->lower.option}, {"ltpar", t->lower.param},
                    {"utail", t->upper.option}, {"utpar", t->upper.param}};
    r.bindings["transform"] = binding(p, "transform_table", table);
    r.bindings["grid"] = binding(p, "grid", grid);
    for (const auto& b : use)
        if (b == "variance" || b == "stddev")
            r.notes.push_back("band '" + b + "' is not a normal score; back-transforming it is not meaningful");
    r.notes.push_back("back-transform with the table's tails (GSLIB backtr semantics)");
    if (output_name.empty()) output_name = p.name_of(grid) + " (back-transformed)";
    const auto old = replace.find(p, ObjectKind::Grid);
    const ObjectId id = old ? *old : ObjectId::generate();
    if (old) output_name = p.name_of(*old);
    r.summary = "back-transformed " + std::to_string(use.size()) + " band(s) into '" + output_name + "'";
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(out)}, std::move(output_name),
                               {Dependency{table, p.revision_of(table)}, Dependency{grid, p.revision_of(grid)}});
    r.outputs = {id};
    return r;
}

// ---- kriging --------------------------------------------------------------------------------------
std::string stddev_convention_note(const engines::KrigeParams& kp, const VariogramModel& m) {
    char buf[320];
    if (kp.variance_includes_error_nugget)
        std::snprintf(buf, sizeof buf,
                      "std-dev convention: Surfer (default): reported %s includes the error nugget (%.6g) at points",
                      kp.report_stddev ? "standard deviation" : "variance", m.nugget_error);
    else
        std::snprintf(buf, sizeof buf,
                      "std-dev convention: noise-free surface (Gridding Studio / GSLIB): reported %s excludes the "
                      "error nugget (%.6g)",
                      kp.report_stddev ? "standard deviation" : "variance", m.nugget_error);
    return buf;
}

const char* block_rule_name(engines::KrigeParams::BlockRule r) {
    return r == engines::KrigeParams::BlockRule::Surfer ? "surfer" : "gauss-legendre";
}

std::optional<engines::KrigeParams::BlockRule> parse_block_rule(std::string_view s) {
    using R = engines::KrigeParams::BlockRule;
    if (s == "gauss-legendre" || s == "gs") return R::GaussLegendre;
    if (s == "surfer") return R::Surfer;
    return std::nullopt;
}

bool is_block_kriging(const engines::KrigeParams& kp) {
    return kp.block_discretization[0] > 1 || kp.block_discretization[1] > 1;
}

std::string block_rule_note(const engines::KrigeParams& kp, std::string_view service) {
    if (!is_block_kriging(kp)) return {};
    const bool surfer = kp.block_rule == engines::KrigeParams::BlockRule::Surfer;
    if (service != engines::ids::kGsKriging)
        return surfer ? "block rule: Surfer-compatible was chosen but " + std::string(service) +
                            " ignores it (kt3d block discretisation)"
                      : std::string{};
    return surfer ? "block rule: Surfer-compatible (3x3 nodes, corner weights 25/384; reproduces Surfer's block "
                    "grids, findings V-F8)"
                  : "block rule: Gauss-Legendre 3x3 (Gridding Studio, default)";
}

void fill_search_from_model(engines::SearchParams& s, const VariogramModel& vm) {
    std::array<double, 3> from_model{1e21, 1e21, 1e21};
    std::array<double, 3> angles{0, 0, 0};
    if (!vm.structures.empty()) {
        std::size_t longest = 0;
        for (std::size_t i = 1; i < vm.structures.size(); ++i)
            if (vm.practical_range(i) > vm.practical_range(longest)) longest = i;
        const double a = vm.practical_range(longest);
        const auto& an = vm.structures[longest].aniso;
        if (std::isfinite(a) && a > 0) from_model = {a, a * an.anis1, a * an.anis2};
        angles = {an.azimuth, an.dip, an.plunge};
    }
    bool any_given = false;
    for (std::size_t i = 0; i < 3; ++i) {
        if (s.radii[i] > 0 && s.radii[i] < 1e20) any_given = true;
        if (!(s.radii[i] > 0)) s.radii[i] = from_model[i];
    }
    if (!any_given) s.angles = angles;
}

json krige_parameters_json(const KrigeJob& job) {
    const auto& p = job.params;
    json j;
    j["service"] = job.service;
    j["variable"] = job.variable;
    j["type"] = krige_type_name(p.type);
    j["simple_mean"] = p.simple_mean;
    j["search"] = {{"radii", p.search.radii},
                   {"angles", p.search.angles},
                   {"min_data", p.search.min_data},
                   {"max_data", p.search.max_data},
                   {"max_per_octant", p.search.max_per_octant}};
    j["block_discretization"] = p.block_discretization;
    j["block_rule"] = block_rule_name(p.block_rule);
    j["tmin"] = p.tmin;
    j["tmax"] = p.tmax;
    j["variance_includes_error_nugget"] = p.variance_includes_error_nugget;
    j["report_stddev"] = p.report_stddev;
    j["output_variance"] = p.output_variance;
    return j;
}

Result<NativeResult> prepare_krige(Project& p, const engines::ServiceRegistry& reg, const KrigeJob& job,
                                   JobContext& ctx, const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{job.dataset});
    auto m = p.snapshot(Ref<VariogramModel>{job.model});
    auto g = p.snapshot(Ref<GridDef>{job.grid});
    if (!ds) return missing("choose a dataset");
    if (!ds->column(job.variable)) return missing("the dataset has no column '" + job.variable + "'");
    if (!m) return missing("choose a variogram model");
    if (!g) return missing("choose a grid definition");
    auto est = reg.create<engines::IEstimator>(job.service);
    if (!est) return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                                   "estimator " + job.service + " is not available");
    engines::KrigeParams kp = job.params;
    kp.variable = job.variable;
    auto grid = est->run(*ds, *m, kp, *g, ctx);
    if (!grid) return grid.error();
    NativeResult r;
    KrigeJob shown = job;
    shown.params = kp;
    r.parameters = krige_parameters_json(shown);
    r.bindings["data"] = binding(p, "dataset", job.dataset);
    r.bindings["variogram"] = binding(p, "variogram_model", job.model);
    r.bindings["grid"] = binding(p, "grid", job.grid);
    r.notes.push_back(stddev_convention_note(kp, *m));
    if (auto n = block_rule_note(kp, job.service); !n.empty()) r.notes.push_back(std::move(n));
    for (auto& n : est->run_notes()) r.notes.push_back(std::move(n));
    std::size_t finite = 0;
    if (!grid->bands.empty())
        for (double v : grid->bands.front()) finite += std::isfinite(v) ? 1 : 0;
    r.summary = job.service + ": " + std::to_string(finite) + " of " + std::to_string(g->cell_count()) +
                " nodes estimated";
    const std::string name = job.output_name.empty() ? job.variable + " kriged (" + job.service + ")" : job.output_name;
    const auto old = replace.find(p, ObjectKind::Grid);
    const ObjectId id = old ? *old : ObjectId::generate();
    std::vector<Dependency> deps = krige_dataset_dependencies(p, job.dataset, kp.variable, kp);
    deps.push_back(Dependency{job.model, p.revision_of(job.model)});
    deps.push_back(Dependency{job.grid, p.revision_of(job.grid)});
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(*grid)}, name, std::move(deps));
    r.outputs = {id};
    return r;
}

Result<NativeResult> prepare_cross_validation(Project& p, const engines::ServiceRegistry& reg, const KrigeJob& job,
                                              JobContext& ctx, const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{job.dataset});
    auto m = p.snapshot(Ref<VariogramModel>{job.model});
    if (!ds) return missing("choose a dataset");
    if (!ds->column(job.variable)) return missing("the dataset has no column '" + job.variable + "'");
    if (!m) return missing("choose a variogram model");
    std::shared_ptr<const GridDef> g;
    if (!job.grid.is_null()) g = p.snapshot(Ref<GridDef>{job.grid});
    auto est = reg.create<engines::IEstimator>(job.service);
    if (!est) return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                                   "estimator " + job.service + " is not available");
    engines::KrigeParams kp = job.params;
    kp.variable = job.variable;
    auto cv = est->cross_validate(*ds, *m, kp, ctx, g.get());
    if (!cv) return cv.error();
    NativeResult r;
    KrigeJob shown = job;
    shown.params = kp;
    r.parameters = krige_parameters_json(shown);
    r.parameters["mode"] = "cross-validation";
    r.bindings["data"] = binding(p, "dataset", job.dataset);
    r.bindings["variogram"] = binding(p, "variogram_model", job.model);
    std::vector<Dependency> deps = krige_dataset_dependencies(p, job.dataset, kp.variable, kp);
    deps.push_back(Dependency{job.model, p.revision_of(job.model)});
    if (g) {
        r.bindings["grid"] = binding(p, "grid", job.grid);
        deps.push_back(Dependency{job.grid, p.revision_of(job.grid)});
    }
    r.notes.push_back(stddev_convention_note(kp, *m));
    if (auto n = block_rule_note(kp, job.service); !n.empty()) r.notes.push_back(std::move(n));
    for (auto& n : est->run_notes()) r.notes.push_back(std::move(n));
    char buf[240];
    std::snprintf(buf, sizeof buf, "cross-validation of %zu points: ME %.6g, MSE %.6g, MSSE %.6g, r %.4f",
                  cv->rows.size(), cv->mean_error, cv->mean_squared_error, cv->mean_standardized_squared_error,
                  cv->correlation);
    r.summary = buf;
    const std::string name = job.output_name.empty() ? job.variable + " cross-validation (" + job.service + ")"
                                                     : job.output_name;
    const auto old = replace.find(p, ObjectKind::CrossValidation);
    const ObjectId id = old ? *old : ObjectId::generate();
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(*cv)}, name, std::move(deps));
    r.outputs = {id};
    return r;
}

// ---- run record -------------------------------------------------------------------------------------
NativeRun commit_native(Project& p, std::string operation, Result<NativeResult> prepared, const Executor& exec,
                        json fallback_parameters) {
    NativeRun out;
    RunRecord rec;
    rec.operation = std::move(operation);
    rec.backend = RunRecord::Backend::Native;
    rec.backend_version = "geostat-workbench native";
    if (prepared) {
        rec.parameters = prepared->parameters;
        rec.bindings = prepared->bindings;
    } else {
        rec.parameters = std::move(fallback_parameters);
    }
    const ObjectId run = p.begin_run(std::move(rec));
    out.run = run;
    Project::RunCompletion done;
    if (!prepared) {
        const Error& e = prepared.error();
        done.state = e.code == ErrorCode::Cancelled ? RunRecord::State::Cancelled : RunRecord::State::Failed;
        done.log_tail = e.message + (e.detail.empty() ? std::string{} : " (" + e.detail + ")");
        out.message = done.log_tail;
    } else {
        done.notes = prepared->notes;
        auto r = exec(std::move(prepared->command));
        if (!r) {
            done.state = RunRecord::State::Failed;
            done.log_tail = "could not add the results: " + r.error().message;
            out.message = done.log_tail;
        } else {
            done.state = RunRecord::State::Succeeded;
            done.outputs = prepared->outputs;
            done.log_tail = prepared->summary;
            out.ok = true;
            out.outputs = prepared->outputs;
            out.message = prepared->summary;
        }
    }
    if (auto f = p.finish_run(run, std::move(done)); !f && out.message.empty()) out.message = f.error().message;
    return out;
}

}  // namespace gw::app
