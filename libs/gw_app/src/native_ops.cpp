#include "gw/app/native_ops.hpp"

#include "gw/engines/search.hpp"
#if defined(GW_APP_HAVE_GSLIB)
#include "gw/gslib/orchestrator.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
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

std::string fill_search_from_model(engines::SearchParams& s, const VariogramModel& vm, bool keep_angles) {
    return engines::fill_search_from_model(s, vm, keep_angles);
}

void apply_project_settings(const Project& p, engines::KrigeParams& kp) {
    const ModellingSettings& st = p.settings();
    kp.variance_includes_error_nugget = st.variance_includes_error_nugget;
    kp.fold_error_nugget = st.fold_error_nugget;
}

void apply_project_settings(const Project& p, engines::SimParams& sp) {
    apply_project_settings(p, sp.kriging);
    sp.sill_policy = p.settings().sill_policy;
}

bool is_gslib_service(std::string_view service) noexcept { return service.starts_with("gslib."); }

bool service_runnable(const engines::ServiceRegistry& reg, std::string_view service) {
    if (!reg.info(service)) return false;
    if (!is_gslib_service(service)) return true;
#if defined(GW_APP_HAVE_GSLIB)
    std::error_code ec;
    return std::filesystem::exists(gslib::GslibEnvironment{}.executable(service.substr(6)), ec);
#else
    return false;
#endif
}

std::string request_option_note(const engines::KrigeParams& kp, const VariogramModel& m, std::string_view service) {
    if (kp.fold_error_nugget && m.nugget_error > 0.0 && !is_gslib_service(service))
        return std::string(service) + ": 'fold error nugget' applies to GSLIB engines only; the error nugget is "
                                      "modelled exactly";
    return {};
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
    j["fold_error_nugget"] = p.fold_error_nugget;
    if (p.type == engines::KrigeParams::Type::UniversalDrift || p.type == engines::KrigeParams::Type::ExternalDrift) {
        json d = json::array();
        for (bool b : p.drift_terms) d.push_back(b);
        j["drift_terms"] = std::move(d);
    }
    if (needs_drift_input(p.type)) {
        // services M10: the drift / local mean source is binding "drift"; these keep the rest.
        j["drift_band"] = job.drift_band;
        j["external_drift_variable"] = p.external_drift_variable && !p.external_drift_variable->empty()
                                           ? json(*p.external_drift_variable)
                                           : json(nullptr);
    }
    return j;
}

bool needs_drift_input(engines::KrigeParams::Type t) noexcept {
    return t == engines::KrigeParams::Type::ExternalDrift || t == engines::KrigeParams::Type::NonStationarySimple;
}

const char* krige_type_cli_name(engines::KrigeParams::Type t) noexcept {
    using T = engines::KrigeParams::Type;
    switch (t) {
        case T::Simple: return "sk";
        case T::Ordinary: return "ok";
        case T::UniversalDrift: return "kt";
        case T::ExternalDrift: return "ked";
        case T::NonStationarySimple: return "lvm";
    }
    return "ok";
}

std::optional<engines::KrigeParams::Type> parse_krige_type(std::string_view s) {
    using T = engines::KrigeParams::Type;
    if (s == "ok" || s == "ordinary") return T::Ordinary;
    if (s == "sk" || s == "simple") return T::Simple;
    if (s == "kt" || s == "uk" || s == "universal" || s == "universal drift") return T::UniversalDrift;
    if (s == "ked" || s == "external drift") return T::ExternalDrift;
    if (s == "lvm" || s == "non-stationary simple") return T::NonStationarySimple;
    return std::nullopt;
}

namespace {
// services M10: the drift / local mean at the target nodes as a one-band Grid ("drift").
// Grid source: the chosen band ("" = "drift", else the first) on the source's own
// geometry (native.krige3d samples the containing cell). Dataset source: a column whose
// rows are the nodes of `grid` in GSLIB order (row count and, when the dataset has
// X/Y(/Z) roles, the node coordinates are checked).
struct DriftSnapshot {
    std::shared_ptr<const Grid> grid;
    std::string band;   // resolved band / column name
    bool from_dataset = false;
    std::vector<Dependency> dependencies;
    std::vector<std::string> notes;
};

Result<DriftSnapshot> snapshot_drift(const Project& p, const KrigeJob& job, const GridDef* target) {
    DriftSnapshot out;
    const ObjectId id = *job.drift;
    if (auto g = p.snapshot(Ref<Grid>{id})) {
        const std::vector<double>* band = nullptr;
        if (job.drift_band.empty()) {
            band = g->band("drift");
            out.band = band ? std::string("drift") : std::string{};
            if (!band && !g->bands.empty()) {
                band = &g->bands.front();
                out.band = g->band_names.empty() ? std::string{} : g->band_names.front();
            }
        } else {
            band = g->band(job.drift_band);
            out.band = job.drift_band;
        }
        if (!band) return missing("the drift grid '" + p.name_of(id) + "' has no band '" + job.drift_band + "'");
        Grid d;
        d.def = g->def;
        d.band_names = {"drift"};
        d.bands = {*band};
        if (target && !(d.def.nx == target->nx && d.def.ny == target->ny && d.def.nz == target->nz &&
                         std::abs(d.def.xmn - target->xmn) <= 1e-6 * std::abs(target->xsiz) &&
                         std::abs(d.def.ymn - target->ymn) <= 1e-6 * std::abs(target->ysiz) &&
                         std::abs(d.def.xsiz - target->xsiz) <= 1e-6 * std::abs(target->xsiz) &&
                         std::abs(d.def.ysiz - target->ysiz) <= 1e-6 * std::abs(target->ysiz)))
            out.notes.push_back("the drift grid's geometry differs from the kriging grid: the value of the drift "
                                "cell containing each node is used (GSLIB engines need the same geometry)");
        out.grid = std::make_shared<const Grid>(std::move(d));
        out.dependencies.push_back(Dependency{id, p.revision_of(id)});
        return out;
    }
    auto ds = p.snapshot(Ref<Dataset>{id});
    if (!ds) return missing("the drift source is neither a grid nor a dataset of the project");
    if (job.drift_band.empty()) return missing("choose the column of '" + p.name_of(id) + "' that holds the drift");
    const Column* c = ds->column(job.drift_band);
    if (!c) return missing("the dataset '" + p.name_of(id) + "' has no column '" + job.drift_band + "'");
    if (!target) return missing("a drift column of a node dataset needs the grid definition");
    const auto n = static_cast<std::size_t>(target->cell_count());
    if (c->values.size() != n)
        return missing("the drift dataset '" + p.name_of(id) + "' has " + std::to_string(c->values.size()) +
                       " rows; the grid has " + std::to_string(n) + " nodes (one row per node, GSLIB order)");
    const auto role = [&](ColumnRole r) -> const Column* {
        const auto it = ds->roles.find(r);
        return it == ds->roles.end() || it->second.empty() || it->second.front() >= ds->columns.size()
                   ? nullptr
                   : &ds->columns[it->second.front()];
    };
    const Column* cx = role(ColumnRole::X);
    const Column* cy = role(ColumnRole::Y);
    const Column* cz = role(ColumnRole::Z);
    if (cx && cy) {
        const GridDef& t = *target;
        for (std::int64_t iz = 0, k = 0; iz < t.nz; ++iz)
            for (std::int64_t iy = 0; iy < t.ny; ++iy)
                for (std::int64_t ix = 0; ix < t.nx; ++ix, ++k) {
                    const auto r = static_cast<std::size_t>(k);
                    const bool ok =
                        std::abs(cx->values[r] - (t.xmn + static_cast<double>(ix) * t.xsiz)) <= 1e-6 * std::abs(t.xsiz) &&
                        std::abs(cy->values[r] - (t.ymn + static_cast<double>(iy) * t.ysiz)) <= 1e-6 * std::abs(t.ysiz) &&
                        (!cz || t.nz == 1 ||
                         std::abs(cz->values[r] - (t.zmn + static_cast<double>(iz) * t.zsiz)) <= 1e-6 * std::abs(t.zsiz));
                    if (!ok)
                        return missing("row " + std::to_string(r + 1) + " of the drift dataset '" + p.name_of(id) +
                                       "' is not at grid node " + std::to_string(r + 1) +
                                       " (rows must be the grid nodes, x fastest)");
                }
    }
    Grid d;
    d.def = *target;
    d.band_names = {"drift"};
    d.bands = {c->values};
    out.grid = std::make_shared<const Grid>(std::move(d));
    out.band = job.drift_band;
    out.from_dataset = true;
    out.dependencies = dataset_dependencies(p, id, {job.drift_band}, std::nullopt, cx && cy);
    return out;
}
}  // namespace

// ---- kriging in three steps (review M7) ------------------------------------------------------------
Result<KrigeSnapshot> snapshot_krige(const Project& p, const engines::ServiceRegistry& reg, const KrigeJob& job,
                                     bool cross_validation) {
    KrigeSnapshot s;
    s.job = job;
    s.job.params.variable = job.variable;
    s.cross_validation = cross_validation;
    s.data = p.snapshot(Ref<Dataset>{job.dataset});
    s.model = p.snapshot(Ref<VariogramModel>{job.model});
    if (!job.grid.is_null()) s.grid = p.snapshot(Ref<GridDef>{job.grid});
    if (!s.data) return missing("choose a dataset");
    if (!s.data->column(job.variable)) return missing("the dataset has no column '" + job.variable + "'");
    if (!s.model) return missing("choose a variogram model");
    if (!s.grid && !cross_validation) return missing("choose a grid definition");
    s.estimator = std::shared_ptr<engines::IEstimator>(reg.create<engines::IEstimator>(job.service));
    if (!s.estimator)
        return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                             "estimator " + job.service + " is not available");
    const engines::KrigeParams& kp = s.job.params;
    s.parameters = krige_parameters_json(s.job);
    if (cross_validation) s.parameters["mode"] = "cross-validation";
    s.bindings["data"] = binding(p, "dataset", job.dataset);
    s.bindings["variogram"] = binding(p, "variogram_model", job.model);
    s.dependencies = krige_dataset_dependencies(p, job.dataset, kp.variable, kp);
    s.dependencies.push_back(Dependency{job.model, p.revision_of(job.model)});
    if (s.grid) {
        s.bindings["grid"] = binding(p, "grid", job.grid);
        s.dependencies.push_back(Dependency{job.grid, p.revision_of(job.grid)});
    }
    if (needs_drift_input(kp.type)) {
        // services M10: external drift / local mean. A grid estimate needs the values at
        // the nodes; a cross-validation needs them only at the data (column or grid).
        const bool has_column = kp.external_drift_variable && !kp.external_drift_variable->empty();
        if (has_column && !s.data->column(*kp.external_drift_variable))
            return missing("the dataset has no column '" + *kp.external_drift_variable + "' (drift at the data)");
        if (!job.drift && !(cross_validation && has_column))
            return missing(std::string(kp.type == engines::KrigeParams::Type::ExternalDrift ? "external drift"
                                                                                           : "locally varying mean") +
                           " kriging needs a drift grid (or a node dataset column) for the grid nodes");
        if (job.drift) {
            auto d = snapshot_drift(p, job, s.grid.get());
            if (!d) return d.error();
            s.drift = d->grid;
            s.job.params.drift_grid = d->grid;
            s.job.drift_band = d->band;
            s.parameters["drift_band"] = d->band;
            json b = binding(p, d->from_dataset ? "drift_column" : "drift_grid", *job.drift);
            b["notes"].push_back((d->from_dataset ? "column '" : "band '") + d->band + "'");
            for (const auto& n : d->notes) b["notes"].push_back(n);
            s.bindings["drift"] = std::move(b);
            for (auto& dep : d->dependencies) s.dependencies.push_back(std::move(dep));
        }
    }
    return s;
}

KrigeOutput compute_krige(const KrigeSnapshot& s, JobContext& ctx) {
    KrigeOutput out;
    const auto t0 = std::chrono::steady_clock::now();
    if (!s.estimator || !s.data || !s.model || (!s.grid && !s.cross_validation)) {
        out.value = missing("the kriging inputs were not resolved");
        return out;
    }
    if (s.cross_validation) {
        auto cv = s.estimator->cross_validate(*s.data, *s.model, s.job.params, ctx, s.grid.get());
        if (cv) out.value = ObjectValue{std::move(*cv)};
        else out.value = with_cancel_code(cv.error());
    } else {
        auto grid = s.estimator->run(*s.data, *s.model, s.job.params, *s.grid, ctx);
        if (grid) out.value = ObjectValue{std::move(*grid)};
        else out.value = with_cancel_code(grid.error());
    }
    out.service_notes = s.estimator->run_notes();
    out.backend = s.estimator->backend_run();
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

Result<NativeResult> finish_krige(Project& p, const KrigeSnapshot& s, KrigeOutput out, const ReplaceSpec& replace) {
    if (!out.value) return out.value.error();
    const KrigeJob& job = s.job;
    const engines::KrigeParams& kp = job.params;
    // Inputs removed while computing: nothing is added (the run is recorded as failed).
    if (!p.contains(job.dataset) || !p.contains(job.model) || (s.grid && !p.contains(job.grid)))
        return missing("an input was removed from the project while kriging");
    if (job.drift && !p.contains(*job.drift)) return missing("the drift source was removed from the project while kriging");
    NativeResult r;
    r.parameters = s.parameters;
    r.bindings = s.bindings;
    r.notes.push_back(stddev_convention_note(kp, *s.model));
    if (s.bindings.contains("drift")) {   // services M10: which values were used as drift / local mean
        const json& b = s.bindings["drift"];
        std::string n = std::string(kp.type == engines::KrigeParams::Type::ExternalDrift ? "external drift"
                                                                                         : "locally varying mean") +
                        " at the nodes: " + p.name_of(*job.drift);
        if (b.contains("notes") && !b["notes"].empty()) n += " (" + b["notes"][0].get<std::string>() + ")";
        n += kp.external_drift_variable && !kp.external_drift_variable->empty()
                 ? "; at the data: column '" + *kp.external_drift_variable + "'"
                 : "; at the data: sampled from the drift grid (containing cell)";
        r.notes.push_back(std::move(n));
        if (b.contains("notes"))
            for (std::size_t i = 1; i < b["notes"].size(); ++i) r.notes.push_back(b["notes"][i].get<std::string>());
    }
    if (auto n = block_rule_note(kp, job.service); !n.empty()) r.notes.push_back(std::move(n));
    if (s.cross_validation) {
        for (auto& n : out.service_notes) r.notes.push_back(std::move(n));
        auto* cv = std::get_if<CrossValidation>(&*out.value);
        if (!cv) return missing("the estimator returned no cross-validation");
        char buf[240];
        std::snprintf(buf, sizeof buf, "cross-validation of %zu points: ME %.6g, MSE %.6g, MSSE %.6g, r %.4f",
                      cv->rows.size(), cv->mean_error, cv->mean_squared_error, cv->mean_standardized_squared_error,
                      cv->correlation);
        r.summary = buf;
        const std::string name = job.output_name.empty() ? job.variable + " cross-validation (" + job.service + ")"
                                                         : job.output_name;
        const auto old = replace.find(p, ObjectKind::CrossValidation);
        const ObjectId id = old ? *old : ObjectId::generate();
        r.command = add_or_replace(p, old, id, std::move(*out.value), name, s.dependencies);
        r.outputs = {id};
        return r;
    }
    if (auto n = request_option_note(kp, *s.model, job.service); !n.empty()) r.notes.push_back(std::move(n));
    auto* grid = std::get_if<Grid>(&*out.value);
    if (!grid) return missing("the estimator returned no grid");
    const auto& engine_notes = out.service_notes;
    // M3: the convention is also recorded on the result, on every band after the
    // estimate (variance / standard deviation), so it is visible without the run.
    std::string band_note = stddev_convention_note(kp, *s.model);
    for (const auto& n : engine_notes)
        if (n.find("error nugget") != std::string::npos) band_note += "; " + n;
    for (std::size_t i = 1; i < grid->band_names.size(); ++i) grid->band_notes[grid->band_names[i]] = band_note;
    for (const auto& n : engine_notes) r.notes.push_back(n);
    r.backend = out.backend;
    std::size_t finite = 0;
    if (!grid->bands.empty())
        for (double v : grid->bands.front()) finite += std::isfinite(v) ? 1u : 0u;
    r.summary = job.service + ": " + std::to_string(finite) + " of " + std::to_string(s.grid->cell_count()) +
                " nodes estimated";
    const std::string name = job.output_name.empty() ? job.variable + " kriged (" + job.service + ")" : job.output_name;
    const auto old = replace.find(p, ObjectKind::Grid);
    const ObjectId id = old ? *old : ObjectId::generate();
    r.command = add_or_replace(p, old, id, std::move(*out.value), name, s.dependencies);
    r.outputs = {id};
    return r;
}

Result<NativeResult> prepare_krige(Project& p, const engines::ServiceRegistry& reg, const KrigeJob& job,
                                   JobContext& ctx, const ReplaceSpec& replace) {
    auto s = snapshot_krige(p, reg, job, false);
    if (!s) return s.error();
    return finish_krige(p, *s, compute_krige(*s, ctx), replace);
}

Result<NativeResult> prepare_cross_validation(Project& p, const engines::ServiceRegistry& reg, const KrigeJob& job,
                                              JobContext& ctx, const ReplaceSpec& replace) {
    auto s = snapshot_krige(p, reg, job, true);
    if (!s) return s.error();
    return finish_krige(p, *s, compute_krige(*s, ctx), replace);
}

// ---- deterministic gridding -----------------------------------------------------------------
bool is_interpolation_service(std::string_view s) noexcept {
    using namespace engines::ids;
    for (std::string_view id : {kGsIdw, kGsShepard, kGsMinCurvature, kGsRbf, kGsNaturalNeighbour, kGsNearestNeighbour,
                                kGsMovingAverage, kGsPolynomial, kGsLocalPolynomial, kGsTriangulation})
        if (s == id) return true;
    return false;
}

json interpolation_parameters_json(const InterpolateJob& job) {
    json j;
    j["service"] = job.service;
    j["variable"] = job.variable;
    j["mode"] = "interpolation";
    j["tmin"] = job.params.tmin;
    j["tmax"] = job.params.tmax;
    j["options"] = job.params.options.is_object() ? job.params.options : json::object();
    return j;
}

Result<NativeResult> prepare_interpolation(Project& p, const engines::ServiceRegistry& reg, const InterpolateJob& job,
                                           JobContext& ctx, const ReplaceSpec& replace) {
    auto ds = p.snapshot(Ref<Dataset>{job.dataset});
    auto g = p.snapshot(Ref<GridDef>{job.grid});
    if (!ds) return missing("choose a dataset");
    if (!ds->column(job.variable)) return missing("the dataset has no column '" + job.variable + "'");
    if (!g) return missing("choose a grid definition");
    auto svc = reg.create<engines::IInterpolator>(job.service);
    if (!svc) return make_gw_error(ErrorCode::InvalidArgument, engines::kUnknownService,
                                   "gridding method " + job.service + " is not available");
    engines::InterpParams ip = job.params;
    ip.variable = job.variable;
    // Record the resolved options (every key, defaults filled in) so a re-run repeats the run.
    auto resolved = engines::resolve_interpolation_options(svc->parameters(), ip.options);
    if (!resolved) return resolved.error();
    ip.options = *resolved;
    auto grid = svc->run(*ds, ip, *g, ctx);
    if (!grid) return grid.error();
    NativeResult r;
    InterpolateJob shown = job;
    shown.params = ip;
    r.parameters = interpolation_parameters_json(shown);
    r.bindings["data"] = binding(p, "dataset", job.dataset);
    r.bindings["grid"] = binding(p, "grid", job.grid);
    r.notes = svc->run_notes();
    std::size_t finite = 0;
    if (!grid->bands.empty())
        for (double v : grid->bands.front()) finite += std::isfinite(v) ? 1u : 0u;
    r.summary = job.service + ": " + std::to_string(finite) + " of " + std::to_string(g->cell_count()) +
                " nodes estimated";
    const std::string name = job.output_name.empty() ? job.variable + " gridded (" + job.service + ")" : job.output_name;
    const auto old = replace.find(p, ObjectKind::Grid);
    const ObjectId id = old ? *old : ObjectId::generate();
    std::vector<Dependency> deps = dataset_dependencies(p, job.dataset, {job.variable});
    deps.push_back(Dependency{job.grid, p.revision_of(job.grid)});
    r.command = add_or_replace(p, old, id, ObjectValue{std::move(*grid)}, name, std::move(deps));
    r.outputs = {id};
    return r;
}

// ---- run record -------------------------------------------------------------------------------------
NativeRun commit_native(Project& p, std::string operation, Result<NativeResult> prepared, const Executor& exec,
                        json fallback_parameters) {
    NativeRun out;
    RunRecord rec;
    rec.operation = std::move(operation);
    const bool gslib = is_gslib_service(rec.operation);
    rec.backend = gslib ? RunRecord::Backend::Gslib : RunRecord::Backend::Native;
    rec.backend_version = gslib ? "GSLIB (service)" : "geostat-workbench native";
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
        if (prepared->backend) {
            done.par_text = prepared->backend->par_text;
            done.backend_values = prepared->backend->values;
            if (!prepared->backend->backend_version.empty()) done.backend_version = prepared->backend->backend_version;
            done.exit_code = prepared->backend->exit_code;
        }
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

NativeRun commit_krige(Project& p, const KrigeSnapshot& s, KrigeOutput out, const Executor& exec,
                       const ReplaceSpec& replace) {
    if (out.value) return commit_native(p, s.job.service, finish_krige(p, s, std::move(out), replace), exec, s.parameters);
    // Failed or cancelled compute: one finished record (begun only now) that keeps
    // the service's notes and backend run (GSLIB .par text) for the diagnosis.
    RunRecord rec;
    rec.operation = s.job.service;
    const bool gslib = is_gslib_service(rec.operation);
    rec.backend = gslib ? RunRecord::Backend::Gslib : RunRecord::Backend::Native;
    rec.backend_version = gslib ? "GSLIB (service)" : "geostat-workbench native";
    rec.parameters = s.parameters;
    rec.bindings = s.bindings;
    NativeRun r;
    r.run = p.begin_run(std::move(rec));
    const Error& e = out.value.error();
    Project::RunCompletion done;
    done.state = e.code == ErrorCode::Cancelled ? RunRecord::State::Cancelled : RunRecord::State::Failed;
    done.log_tail = e.message + (e.detail.empty() ? std::string{} : " (" + e.detail + ")");
    done.notes = std::move(out.service_notes);
    if (out.backend) {
        done.par_text = out.backend->par_text;
        done.backend_values = out.backend->values;
        if (!out.backend->backend_version.empty()) done.backend_version = out.backend->backend_version;
        done.exit_code = out.backend->exit_code;
    }
    r.message = done.log_tail;
    (void)p.finish_run(*r.run, std::move(done));
    return r;
}

// ---- simulation -----------------------------------------------------------------------------------
namespace {
json tail_json(const TransformTable::Tail& t) { return {{"option", t.option}, {"param", t.param}}; }
}  // namespace

json sim_parameters_json(const SimJob& job) {
    const auto& p = job.params;
    json j;
    j["service"] = job.service;
    j["variable"] = job.variable;
    j["method"] = p.method == engines::SimParams::Method::SequentialGaussian ? "sequential gaussian"
                                                                             : "sequential indicator";
    j["kriging_type"] = p.kriging.type == engines::KrigeParams::Type::Simple ? "simple" : "ordinary";
    j["simple_mean"] = p.kriging.simple_mean;
    const auto& s = p.kriging.search;
    j["search"] = {{"radii", s.radii},
                   {"angles", s.angles},
                   {"min_data", s.min_data},
                   {"max_data", s.max_data},
                   {"max_per_octant", s.max_per_octant}};
    j["realizations"] = p.realizations;
    j["seed"] = p.seed;
    j["assign_data_to_nodes"] = p.assign_data_to_nodes;
    j["multiple_grid_levels"] = p.multiple_grid_levels;
    j["back_transform"] = p.back_transform;
    j["max_previous_nodes"] = p.max_previous_nodes;
    j["categorical"] = p.categorical;
    j["global_distribution"] = p.global_distribution;
    j["zmin"] = p.zmin ? json(*p.zmin) : json(nullptr);
    j["zmax"] = p.zmax ? json(*p.zmax) : json(nullptr);
    j["lower_tail"] = tail_json(p.lower_tail);
    j["middle_tail"] = tail_json(p.middle_tail);
    j["upper_tail"] = tail_json(p.upper_tail);
    j["weight_set"] = p.weight_set ? json(*p.weight_set) : json(nullptr);
    j["sill_policy"] = std::string(sill_policy_name(p.sill_policy));
    j["fold_error_nugget"] = p.kriging.fold_error_nugget;
    return j;
}

json sim_bindings_json(const Project& p, const SimJob& job) {
    const bool sgs = job.params.method == engines::SimParams::Method::SequentialGaussian;
    json b = json::object();
    b["data"] = binding(p, "dataset", job.dataset);
    b["grid"] = binding(p, "grid", job.grid);
    if (sgs && job.model) b["variogram"] = binding(p, "variogram_model", *job.model);
    if (!sgs && job.indicator_models) b["indicator_models"] = binding(p, "indicator_model_set", *job.indicator_models);
    if (sgs && job.transform) b["transform"] = binding(p, "transform_table", *job.transform);
    return b;
}

std::vector<Dependency> sim_dependencies(const Project& p, const SimJob& job) {
    const bool sgs = job.params.method == engines::SimParams::Method::SequentialGaussian;
    // Review UI H1: per-part dataset dependencies (coordinates, variable, weight set).
    std::vector<Dependency> deps = simulation_dataset_dependencies(p, job.dataset, job.variable, job.params);
    deps.push_back({job.grid, p.revision_of(job.grid)});
    if (sgs && job.model) deps.push_back({*job.model, p.revision_of(*job.model)});
    if (!sgs && job.indicator_models) deps.push_back({*job.indicator_models, p.revision_of(*job.indicator_models)});
    if (sgs && job.transform) deps.push_back({*job.transform, p.revision_of(*job.transform)});
    return deps;
}

Result<SimSnapshot> snapshot_simulation(Project& p, const engines::ServiceRegistry& reg, const SimJob& in,
                                        std::optional<ObjectId> replace) {
    SimSnapshot s;
    s.job = in;
    SimJob& job = s.job;
    job.params.kriging.variable = job.variable;
    s.replace = replace;
    const bool sgs = job.params.method == engines::SimParams::Method::SequentialGaussian;
    s.data = p.snapshot(Ref<Dataset>{job.dataset});
    s.grid = p.snapshot(Ref<GridDef>{job.grid});
    if (job.model) s.model = p.snapshot(Ref<VariogramModel>{*job.model});
    if (job.indicator_models) s.indicator_models = p.snapshot(Ref<IndicatorModelSet>{*job.indicator_models});
    if (job.transform) s.transform = p.snapshot(Ref<TransformTable>{*job.transform});
    if (!s.data) return missing("choose a dataset");
    if (!s.data->column(job.variable)) return missing("the dataset has no column '" + job.variable + "'");
    if (!s.grid) return missing("choose a grid definition");
    if (sgs && !s.model) return missing("choose a variogram model");
    if (!sgs && !s.indicator_models) return missing("choose an indicator model set");
    if (job.transform && !s.transform) return missing("the transform table is not in the project");
    s.simulator = std::shared_ptr<engines::ISimulator>(reg.create<engines::ISimulator>(job.service));
    if (!s.simulator) return missing("simulator " + job.service + " is not available");
    s.parameters = sim_parameters_json(job);
    s.bindings = sim_bindings_json(p, job);
    s.dependencies = sim_dependencies(p, job);
    s.output_name = job.output_name.empty()
                        ? job.variable + " " + job.service + " x" + std::to_string(job.params.realizations)
                        : job.output_name;
    auto staging = p.create_staging_dir();
    if (!staging) return staging.error();
    s.staging = std::move(*staging);
    return s;
}

SimOutput compute_simulation(const SimSnapshot& s, JobContext& ctx) {
    SimOutput out;
    const auto t0 = std::chrono::steady_clock::now();
    if (!s.simulator || !s.data || !s.grid || s.staging.empty()) {
        out.value = missing("the simulation inputs were not resolved");
        return out;
    }
    engines::SimInputs si;
    si.data = s.data.get();
    si.model = s.model.get();
    si.indicator_models = s.indicator_models.get();
    si.transform = s.transform.get();
    auto st = s.simulator->run(si, s.job.params, *s.grid, s.storage(), ctx);
    if (st) out.value = std::move(*st);
    else out.value = with_cancel_code(st.error());
    out.service_notes = s.simulator->run_notes();
    out.backend = s.simulator->backend_run();
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

void discard_simulation(Project& p, const SimSnapshot& s) {
    if (!s.staging.empty()) p.release_staging_dir(s.staging);
}

NativeRun commit_simulation(Project& p, const SimSnapshot& s, SimOutput out, const Executor& exec) {
    NativeRun r;
    auto fail = [&](std::string message) {
        discard_simulation(p, s);
        r.message = std::move(message);
        return r;
    };
    if (!out.value) {
        const Error& e = out.value.error();
        return fail(e.message + (e.detail.empty() ? std::string{} : " (" + e.detail + ")"));
    }
    // The stack's file, relative to the staging directory (moved with it).
    const std::filesystem::path rel = out.value->storage().lexically_relative(s.staging);
    if (rel.empty() || *rel.begin() == "..") return fail("the simulator wrote its realizations outside the staging directory");
    RunRecord rec;
    rec.operation = s.job.service;
    const bool gslib = is_gslib_service(rec.operation);
    rec.backend = gslib ? RunRecord::Backend::Gslib : RunRecord::Backend::Native;
    rec.backend_version = gslib ? "GSLIB (service)" : "geostat-workbench native";
    rec.parameters = s.parameters;
    rec.bindings = s.bindings;
    rec.seeds = {s.job.params.seed};
    auto run = p.begin_staged_run(std::move(rec), s.staging);
    if (!run) return fail("could not store the realizations: " + run.error().message);
    r.run = *run;
    Project::RunCompletion done;
    done.notes = std::move(out.service_notes);
    if (out.backend) {
        done.par_text = out.backend->par_text;
        done.backend_values = out.backend->values;
        if (!out.backend->backend_version.empty()) done.backend_version = out.backend->backend_version;
        done.exit_code = out.backend->exit_code;
    }
    auto stack = GridStack::open(p.runs_root() / run->to_string() / rel);
    std::optional<ObjectId> id;
    if (stack) {
        const bool old = s.replace && p.get(Ref<GridStack>{*s.replace});
        id = old ? *s.replace : ObjectId::generate();
        auto cmd = old ? replace_object(p, *id, ObjectValue{std::move(*stack)}, s.dependencies)
                       : add_object(p, *id, ObjectValue{std::move(*stack)}, s.output_name, s.dependencies);
        if (auto x = exec(std::move(cmd)); !x) {
            id.reset();
            r.message = "could not store the result: " + x.error().message;
        }
    } else {
        r.message = "could not open the realizations: " + stack.error().message;
    }
    if (!id) {
        // Rare (the moved file cannot be opened, the command failed): the run directory
        // exists already, so the record is kept as Failed to account for it.
        done.state = RunRecord::State::Failed;
        done.log_tail = r.message;
    } else {
        done.state = RunRecord::State::Succeeded;
        done.outputs = {*id};
        char secs[32];
        std::snprintf(secs, sizeof secs, "%.2f", out.seconds);
        done.log_tail = s.job.service + ": " + std::to_string(s.job.params.realizations) + " realization(s) in " +
                        secs + " s";
        r.ok = true;
        r.outputs = {*id};
        r.message = done.log_tail;
    }
    if (auto f = p.finish_run(*run, std::move(done)); !f && r.message.empty()) r.message = f.error().message;
    return r;
}

NativeRun run_simulation(Project& p, const engines::ServiceRegistry& reg, const SimJob& in, const Executor& exec,
                         JobContext& ctx, std::optional<ObjectId> replace) {
    auto snap = snapshot_simulation(p, reg, in, replace);
    if (!snap) {
        NativeRun out;
        out.message = snap.error().message;
        return out;
    }
    return commit_simulation(p, *snap, compute_simulation(*snap, ctx), exec);
}

}  // namespace gw::app
