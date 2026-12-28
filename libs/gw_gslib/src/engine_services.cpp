// gw/gslib/services.hpp — gslib.kt3d (IEstimator), gslib.sgsim / gslib.sisim
// (ISimulator): GSLIB programs behind the native request types (fix round B,
// integration review services H3, UI H3, data D-02).
//
// Each call binds the program's schema against a private scratch Project that
// holds copies of the request's inputs, with the request's search ellipsoid as
// BindingContext::session_search, so the same Binder and RunOrchestrator as the
// Toolbox do the conversions, the export and the import. Every request field is
// either written to a program field, or refused (gw.not_implemented), or noted
// in run_notes() when the program cannot honour it.
#include "gw/gslib/services.hpp"
#include "gw/model/number_text.hpp"

#include "gw/gslib/binder.hpp"
#include "gw/gslib/exchange.hpp"
#include "gw/model/convention/convert.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>

namespace gw::gslib {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;
using engines::KrigeParams;
using engines::SimParams;

std::string num(double v) { return text::format_number(v, 6); }   // N-18

Error bad(const std::string& msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadParams, msg); }

// Removes a scratch project's temporary root (runs/ of an unsaved project).
struct ScratchCleanup {
    fs::path root;
    bool keep = false;
    ~ScratchCleanup() {
        std::error_code ec;
        if (!keep && !root.empty()) fs::remove_all(root, ec);
    }
};

// Inputs of one scratch run.
struct ScratchInputs {
    const Dataset* data = nullptr;
    std::string variable;
    std::optional<std::string> weight_set;
    const VariogramModel* model = nullptr;
    const IndicatorModelSet* indicators = nullptr;
    const TransformTable* transform = nullptr;
    const GridDef* grid = nullptr;
    std::optional<std::int64_t> seed, realizations;
    SessionSearch search;
    SillPolicy sill_policy = SillPolicy::Require;
    bool fold_error_nugget = false;
    // services M10: external drift / local mean at the nodes (grid_inputs slot "drift",
    // band "drift") and the data column with the values at the data (kt3d iextv).
    const Grid* drift = nullptr;
    std::optional<std::string> secondary;
};

struct ScratchOutput {
    std::optional<Grid> grid;
    std::optional<fs::path> stack_file;   // realizations file inside the scratch runs/
    engines::BackendRun backend;
    std::vector<std::string> notes;
};

template <class T>
std::optional<Ref<T>> put(Project& p, const T& value, const char* name) {
    const ObjectId id = ObjectId::generate();
    if (!p.execute(add_object(p, id, ObjectValue{value}, name, {}))) return std::nullopt;
    return Ref<T>{id};
}

std::string refusal_message(const Refusal& r) {
    std::string msg = r.error.message;
    const std::string hint = refusal_hint(detail_code(r.error), false);
    if (!hint.empty()) msg += " — " + hint;
    return msg;
}

class Runner {
public:
    Runner(const GslibEnvironment& env, const fs::path& schemas) : env_(env), schemas_(schemas) {}

    Result<ScratchOutput> run(const std::string& program, const ScratchInputs& in, json user_values,
                              const std::set<std::string>& pins, JobContext& ctx) {
        ensure_qt_application();
        auto op = find_operation(schemas_.empty() ? default_schemas_dir() : schemas_, program);
        if (!op) return op.error();
        Project scratch;
        ScratchCleanup cleanup{scratch.runs_root().parent_path(), env_.keep_stage};
        BindingContext bc;
        auto ds = put(scratch, *in.data, "data");
        auto g = put(scratch, *in.grid, "grid");
        if (!ds || !g) return bad("could not stage the inputs");
        bc.data = *ds;
        bc.grid = *g;
        bc.variables = {in.variable};
        bc.weight_set = in.weight_set;
        if (in.model) bc.model = put(scratch, *in.model, "model");
        if (in.indicators) bc.indicator_models = put(scratch, *in.indicators, "indicator models");
        if (in.transform) bc.transform = put(scratch, *in.transform, "transform");
        bc.seed = in.seed;
        bc.realizations = in.realizations;
        bc.session_search = in.search;
        bc.sill_policy = in.sill_policy;
        bc.fold_error_nugget = in.fold_error_nugget;
        bc.secondary = in.secondary;
        if (in.drift) {
            auto d = put(scratch, *in.drift, "drift");
            if (!d) return bad("could not stage the drift grid");
            bc.grid_inputs["drift"] = GridInputSource{d->id, "drift", 0};
        }

        Binder binder;
        auto bound = binder.bind(*op, bc, scratch, user_values, pins);
        if (!bound) return bound.error();
        if (!bound->runnable()) {
            const Refusal& r = bound->refusals.front();
            Error e = r.error;
            e.message = program + ": " + refusal_message(r);
            return e;
        }
        if (ctx.is_cancelled()) return cancelled_error(program);   // review L2: not started
        RunOrchestrator orch(env_);
        auto res = orch.run(scratch, *op, *bound, ctx);
        if (!res) return res.error();
        ScratchOutput out;
        const RunRecord* rec = scratch.get(Ref<RunRecord>{res->run});
        out.backend.program = program;
        if (rec) {
            out.backend.backend_version = rec->backend_version;
            out.backend.par_text = rec->par_text;
            out.backend.values = rec->parameters;
            out.backend.exit_code = rec->exit_code;
            for (const auto& n : rec->notes) out.notes.push_back(program + ": " + n);
        }
        const std::size_t tail = std::min<std::size_t>(res->console.size(), 20);
        out.backend.console_tail.assign(res->console.end() - static_cast<std::ptrdiff_t>(tail), res->console.end());
        if (res->state == RunRecord::State::Cancelled)
            return cancelled_error(program);
        if (res->state != RunRecord::State::Succeeded) {
            std::string msg = program + " failed: " + res->message;
            if (!res->console.empty()) msg += " (console: " + res->console.back() + ")";
            return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.run_failed", msg);
        }
        for (ObjectId id : res->outputs) {
            if (const Grid* gr = scratch.get(Ref<Grid>{id}); gr && !out.grid) out.grid = *gr;
            if (const GridStack* st = scratch.get(Ref<GridStack>{id}); st && !out.stack_file) {
                out.stack_file = st->storage();
            }
        }
        last_cleanup_root_ = cleanup.root;
        // The realizations file lives under the scratch root: the caller copies it
        // before this object goes away, so the cleanup is deferred to finish().
        cleanup.keep = true;
        return out;
    }

    // Removes the scratch root of the last successful run (after the caller copied what it needs).
    void finish() {
        std::error_code ec;
        if (!env_.keep_stage && !last_cleanup_root_.empty()) fs::remove_all(last_cleanup_root_, ec);
        last_cleanup_root_.clear();
    }
    ~Runner() { finish(); }

private:
    GslibEnvironment env_;
    fs::path schemas_;
    fs::path last_cleanup_root_;
};

// N-12: an unlimited (1e21) radius is passed through unchanged; the binder's
// normalize_search (binder.cpp) writes it as 10x the data+grid diagonal for
// every GSLIB program, session ellipsoid or not.
SessionSearch session_of(const engines::SearchParams& s) {
    SessionSearch out;
    out.radii = s.radii;
    out.angles = s.angles;
    return out;
}

std::pair<double, double> data_range(const Dataset& ds, const std::string& var, double tmin, double tmax) {
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    if (const Column* c = ds.column(var))
        for (double v : c->values)
            if (std::isfinite(v) && v >= tmin && v < tmax) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
    if (!std::isfinite(lo)) lo = hi = 0.0;
    return {lo, hi};
}

// Search counts and options shared by the three programs.
// Trimming limits (gw/gslib/exchange.hpp, D-01): the binder binds tmin/tmax to
// -/+kTrimLimit so the missing-value sentinel (1e30) is trimmed by every GSLIB
// comparison. Limits the request narrows are pinned (the binder would replace
// them); limits wider than kTrimLimit are clamped, with a note.
void trim_values(json& v, std::set<std::string>& pins, const KrigeParams& kp, std::vector<std::string>& notes,
                 const std::string& id) {
    constexpr double lim = exchange::kTrimLimit;
    if (kp.tmin <= -lim && kp.tmax >= lim) {
        if (kp.tmin < -lim || kp.tmax > lim)
            notes.push_back(id + ": trimming limits wider than +/-1e21 are not used: missing values are written as "
                                 "1e30 and must stay outside them");
        return;   // the binder's limits
    }
    v["tmin"] = std::max(kp.tmin, -lim);
    v["tmax"] = std::min(kp.tmax, lim);
    pins.insert("tmin");
    pins.insert("tmax");
    if (kp.tmin < -lim || kp.tmax > lim)
        notes.push_back(id + ": trimming limits clamped to +/-1e21 so missing values (1e30) stay trimmed");
}

void search_values(json& v, std::set<std::string>& pins, const KrigeParams& kp, std::vector<std::string>& notes,
                   const std::string& id) {
    v["ndmax"] = kp.search.max_data;
    v["noct"] = std::max(kp.search.max_per_octant, 0);
    trim_values(v, pins, kp, notes, id);
    v["idbg"] = 0;
    if (kp.search.max_per_octant > 0)
        notes.push_back(id + ": max per octant " + std::to_string(kp.search.max_per_octant) +
                        " uses GSLIB octants (4 on a plane; docs/conventions.md §4)");
}

}  // namespace

// ---- gslib.kt3d -----------------------------------------------------------------------------
namespace {
constexpr std::string_view kSampledDrift = "gw_drift_at_data";

// services M10: a copy of the data with the drift grid's value of the cell containing
// each datum (native.krige3d's rule; a one-layer grid ignores z) as column
// kSampledDrift. Data outside the grid or on a NaN cell get a NaN variable, so kt3d
// trims them, as native.krige3d skips them.
Result<Dataset> with_sampled_drift(const Dataset& ds, const KrigeParams& kp) {
    const Grid& g = *kp.drift_grid;
    const std::vector<double>* band = g.band("drift");
    if (!band && !g.bands.empty()) band = &g.bands.front();
    if (!band) return bad("the drift grid has no band");
    const auto role = [&](ColumnRole r) -> const Column* {
        const auto it = ds.roles.find(r);
        return it == ds.roles.end() || it->second.empty() || it->second.front() >= ds.columns.size()
                   ? nullptr
                   : &ds.columns[it->second.front()];
    };
    const Column* cx = role(ColumnRole::X);
    const Column* cy = role(ColumnRole::Y);
    const Column* cz = role(ColumnRole::Z);
    if (!cx || !cy) return bad("the dataset has no X/Y columns");
    const GridDef& d = g.def;
    const auto idx = [](double c, double mn, double siz, std::int64_t n) -> std::int64_t {
        const double f = std::floor((c - (mn - 0.5 * siz)) / siz);
        if (f == static_cast<double>(n) &&
            std::abs(c - (mn + (static_cast<double>(n) - 0.5) * siz)) <= 1e-9 * std::max(1.0, std::abs(siz)))
            return n - 1;
        return (f >= 0.0 && f < static_cast<double>(n)) ? static_cast<std::int64_t>(f) : -1;
    };
    Dataset out = ds;
    std::size_t vi = out.columns.size();
    for (std::size_t i = 0; i < out.columns.size(); ++i)
        if (out.columns[i].name == kp.variable) vi = i;
    if (vi == out.columns.size()) return bad("no column '" + kp.variable + "'");
    Column c;
    c.name = std::string(kSampledDrift);
    c.values.resize(cx->values.size(), std::numeric_limits<double>::quiet_NaN());
    for (std::size_t r = 0; r < c.values.size(); ++r) {
        const std::int64_t ix = idx(cx->values[r], d.xmn, d.xsiz, d.nx);
        const std::int64_t iy = r < cy->values.size() ? idx(cy->values[r], d.ymn, d.ysiz, d.ny) : -1;
        const std::int64_t iz = d.nz == 1 ? 0 : (cz && r < cz->values.size() ? idx(cz->values[r], d.zmn, d.zsiz, d.nz)
                                                                              : 0);
        if (ix >= 0 && iy >= 0 && iz >= 0) c.values[r] = (*band)[static_cast<std::size_t>(d.index(ix, iy, iz))];
        if (!std::isfinite(c.values[r]) && r < out.columns[vi].values.size())
            out.columns[vi].values[r] = std::numeric_limits<double>::quiet_NaN();
    }
    out.columns.push_back(std::move(c));
    return out;
}
}  // namespace

GslibKt3dEstimator::GslibKt3dEstimator(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<Grid> GslibKt3dEstimator::run(const Dataset& ds, const VariogramModel& vm, const KrigeParams& kp,
                                     const GridDef& def, JobContext& ctx) {
    notes_.clear();
    backend_.reset();
    const std::string id(engines::ids::kGslibKt3d);
    if (!ds.column(kp.variable)) return bad("no column '" + kp.variable + "'");
    json v = json::object();
    v["koption"] = 0;
    v["itrend"] = 0;
    v["iextv"] = 0;
    using T = KrigeParams::Type;
    for (int i = 0; i < 9; ++i) v["idrif" + std::to_string(i + 1)] = 0;
    switch (kp.type) {
        case T::Simple: v["ktype"] = 0; v["skmean"] = kp.simple_mean; break;
        case T::Ordinary: v["ktype"] = 1; break;
        case T::UniversalDrift:
            v["ktype"] = 1;
            for (int i = 0; i < 9; ++i) v["idrif" + std::to_string(i + 1)] = kp.drift_terms[static_cast<std::size_t>(i)] ? 1 : 0;
            break;
        // services M10: the drift / local mean grid is staged as extfl (grid_inputs slot
        // "drift"); the values at the data are column iextv.
        case T::NonStationarySimple: v["ktype"] = 2; break;
        case T::ExternalDrift:
            v["ktype"] = 3;
            for (int i = 0; i < 9; ++i) v["idrif" + std::to_string(i + 1)] = kp.drift_terms[static_cast<std::size_t>(i)] ? 1 : 0;
            break;
    }
    const bool drift = kp.type == T::NonStationarySimple || kp.type == T::ExternalDrift;
    std::optional<Dataset> with_drift;   // the data plus the drift sampled from the grid
    std::optional<std::string> secondary;
    if (drift) {
        if (!kp.drift_grid)
            return bad(id + ": external drift / local mean kriging needs a drift grid for the grid nodes");
        if (kp.external_drift_variable && !kp.external_drift_variable->empty()) {
            const Column* dc = ds.column(*kp.external_drift_variable);
            if (!dc) return bad("no column '" + *kp.external_drift_variable + "'");
            secondary = *kp.external_drift_variable;
            // kt3d stops at a datum without a drift value; native.krige3d skips it: trim it here.
            const Column* vc = ds.column(kp.variable);
            std::size_t gaps = 0;
            for (std::size_t r = 0; r < vc->values.size(); ++r)
                gaps += std::isfinite(vc->values[r]) && !(r < dc->values.size() && std::isfinite(dc->values[r]));
            if (gaps) {
                Dataset copy = ds;
                for (auto& c : copy.columns)
                    if (c.name == kp.variable)
                        for (std::size_t r = 0; r < c.values.size(); ++r)
                            if (!(r < dc->values.size() && std::isfinite(dc->values[r])))
                                c.values[r] = std::numeric_limits<double>::quiet_NaN();
                with_drift = std::move(copy);
                notes_.push_back(id + ": " + std::to_string(gaps) + " data without a drift value are not used");
            }
        } else {
            auto copy = with_sampled_drift(ds, kp);
            if (!copy) return copy.error();
            with_drift = std::move(*copy);
            secondary = std::string(kSampledDrift);
            notes_.push_back(id + ": drift at the data sampled from the drift grid (containing cell)");
        }
    }
    v["ndmin"] = std::max(kp.search.min_data, 0);
    std::set<std::string> pins;
    search_values(v, pins, kp, notes_, id);
    v["nxdis"] = std::max(kp.block_discretization[0], 1);
    v["nydis"] = std::max(kp.block_discretization[1], 1);
    v["nzdis"] = std::max(kp.block_discretization[2], 1);
    const bool blocks = kp.block_discretization != std::array<int, 3>{1, 1, 1};
    if (vm.nugget_error > 0.0 && kp.fold_error_nugget) {
        if (!kp.variance_includes_error_nugget)
            notes_.push_back(id + ": the noise-free convention cannot be honoured: the error nugget is folded into "
                                  "c0, so estimates smooth the data and the variance includes it");
        else if (!blocks)
            notes_.push_back(id + ": variance includes the folded error nugget (Surfer convention, approximately)");
    }
    ScratchInputs in;
    in.data = with_drift ? &*with_drift : &ds;
    in.variable = kp.variable;
    in.model = &vm;
    in.grid = &def;
    if (drift) {
        in.drift = kp.drift_grid.get();
        in.secondary = secondary;
    }
    in.search = session_of(kp.search);
    in.fold_error_nugget = kp.fold_error_nugget;
    Runner runner(env_, schemas_dir_);
    auto out = runner.run("kt3d", in, std::move(v), pins, ctx);
    if (!out) return out.error();
    for (auto& n : out->notes) notes_.push_back(std::move(n));
    backend_ = std::move(out->backend);
    if (!out->grid) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_output", "kt3d wrote no grid");
    Grid g = std::move(*out->grid);
    if (g.bands.size() < 2) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_output", "kt3d grid has no variance");
    // Native band names (services.hpp: "estimate" and "variance" / "stddev").
    g.bands.resize(2);
    g.band_names = {"estimate", "variance"};
    if (kp.report_stddev) {
        std::size_t negative = 0;
        for (double& x : g.bands[1])
            if (std::isfinite(x)) {
                if (x < 0.0) {
                    ++negative;
                    x = 0.0;
                }
                x = std::sqrt(x);
            }
        g.band_names[1] = "stddev";
        if (negative) notes_.push_back(id + ": " + std::to_string(negative) + " negative variances clamped to 0");
    }
    if (!kp.output_variance) {
        g.bands.resize(1);
        g.band_names.resize(1);
    }
    notes_.push_back(id + ": " + (blocks ? "block" : "point") +
                     " kriging variance from kt3d (noise-free; GSLIB has no error nugget)");
    return g;
}

// ---- simulators ----------------------------------------------------------------------------
namespace {

// Fields common to sgsim and sisim.
void sim_values(json& v, std::set<std::string>& pins, const SimParams& p, std::vector<std::string>& notes,
                const std::string& id) {
    const KrigeParams& kp = p.kriging;
    search_values(v, pins, kp, notes, id);
    v["nodmax"] = p.max_previous_nodes < 0 ? kp.search.max_data : p.max_previous_nodes;
    v["sstrat"] = p.assign_data_to_nodes ? 1 : 0;
    v["mults"] = p.multiple_grid_levels > 0 ? 1 : 0;
    if (p.multiple_grid_levels > 0) v["nmult"] = p.multiple_grid_levels;
    if (kp.block_discretization != std::array<int, 3>{1, 1, 1})
        notes.push_back(id + ": block discretisation ignored (point simulation)");
}

Result<GridStack> adopt_stack(const std::optional<fs::path>& file, const fs::path& storage) {
    if (!file) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.bad_output", "no realizations were imported");
    std::error_code ec;
    if (!storage.parent_path().empty()) fs::create_directories(storage.parent_path(), ec);
    fs::copy_file(*file, storage, fs::copy_options::overwrite_existing, ec);
    if (ec) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.stage", "cannot copy the realizations: " + ec.message());
    return GridStack::open(storage);
}

}  // namespace

GslibSgsimSimulator::GslibSgsimSimulator(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<GridStack> GslibSgsimSimulator::run(const engines::SimInputs& in, const SimParams& p, const GridDef& def,
                                           const fs::path& storage, JobContext& ctx) {
    notes_.clear();
    backend_.reset();
    const std::string id(engines::ids::kGslibSgsim);
    if (p.method != SimParams::Method::SequentialGaussian)
        return bad(id + ": sequential Gaussian simulation only (use gslib.sisim)");
    if (!in.data) return bad(id + ": no conditioning dataset");
    if (!in.model) return bad(id + ": no variogram model");
    const KrigeParams& kp = p.kriging;
    if (!in.data->column(kp.variable)) return bad("no column '" + kp.variable + "'");
    if (p.realizations < 1) return bad(id + ": realizations must be >= 1");
    json v = json::object();
    using T = KrigeParams::Type;
    if (kp.type == T::Simple) v["ktype"] = 0;
    else if (kp.type == T::Ordinary) v["ktype"] = 1;
    else return not_implemented(id + ": kriging types other than simple and ordinary");
    if (in.transform && !p.back_transform)
        return not_implemented(id + ": a normal-score table without back-transform (sgsim builds its own table "
                                    "and back-transforms whenever it transforms)");
    v["itrans"] = p.back_transform ? 1 : 0;
    v["ismooth"] = 0;
    v["isecvr"] = 0;
    v["ndmin"] = std::max(kp.search.min_data, 0);
    std::set<std::string> pins;
    sim_values(v, pins, p, notes_, id);
    if (!in.transform) {
        const auto [lo, hi] = data_range(*in.data, kp.variable, kp.tmin, kp.tmax);
        v["zmin"] = p.zmin ? std::min(*p.zmin, lo) : lo;
        v["zmax"] = p.zmax ? std::max(*p.zmax, hi) : hi;
        v["ltail"] = p.lower_tail.option;
        v["ltpar"] = p.lower_tail.param;
        v["utail"] = p.upper_tail.option;
        v["utpar"] = p.upper_tail.param;
    } else {
        notes_.push_back(id + ": sgsim builds its normal-score table from the data; the table's tails and limits are used");
    }
    if (!p.back_transform && kp.type == T::Simple && kp.simple_mean != 0.0)
        notes_.push_back(id + ": simple kriging mean " + num(kp.simple_mean) + " ignored (sgsim uses 0)");
    ScratchInputs si;
    si.data = in.data;
    si.variable = kp.variable;
    si.weight_set = p.weight_set;
    si.model = in.model;
    si.transform = in.transform;
    si.grid = &def;
    si.seed = p.seed;
    si.realizations = p.realizations;
    si.search = session_of(kp.search);
    si.sill_policy = p.sill_policy;
    si.fold_error_nugget = kp.fold_error_nugget;
    Runner runner(env_, schemas_dir_);
    auto out = runner.run("sgsim", si, std::move(v), pins, ctx);
    if (!out) return out.error();
    for (auto& n : out->notes) notes_.push_back(std::move(n));
    backend_ = std::move(out->backend);
    return adopt_stack(out->stack_file, storage);
}

GslibSisimSimulator::GslibSisimSimulator(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<GridStack> GslibSisimSimulator::run(const engines::SimInputs& in, const SimParams& p, const GridDef& def,
                                           const fs::path& storage, JobContext& ctx) {
    notes_.clear();
    backend_.reset();
    const std::string id(engines::ids::kGslibSisim);
    if (p.method != SimParams::Method::SequentialIndicator)
        return bad(id + ": sequential indicator simulation only (use gslib.sgsim)");
    if (!in.data) return bad(id + ": no conditioning dataset");
    if (!in.indicator_models) return bad(id + ": no indicator model set");
    const KrigeParams& kp = p.kriging;
    if (!in.data->column(kp.variable)) return bad("no column '" + kp.variable + "'");
    if (p.realizations < 1) return bad(id + ": realizations must be >= 1");
    for (const auto* t : {&p.lower_tail, &p.middle_tail, &p.upper_tail})
        if (t->option == 3) return not_implemented(id + ": tabulated tails (sisim needs a tabulation file)");
    json v = json::object();
    using T = KrigeParams::Type;
    if (kp.type == T::Simple) v["ktype"] = 0;
    else if (kp.type == T::Ordinary) v["ktype"] = 1;
    else return not_implemented(id + ": kriging types other than simple and ordinary");
    v["ivtype"] = p.categorical ? 0 : 1;
    v["imbsim"] = 0;
    v["mik"] = in.indicator_models->median_ik ? 1 : 0;
    std::set<std::string> pins;
    sim_values(v, pins, p, notes_, id);
    if (kp.search.min_data > 1)
        notes_.push_back(id + ": min data " + std::to_string(kp.search.min_data) + " ignored (sisim has no minimum)");
    const auto [lo, hi] = data_range(*in.data, kp.variable, kp.tmin, kp.tmax);
    v["zmin"] = p.zmin ? *p.zmin : lo;
    v["zmax"] = p.zmax ? *p.zmax : hi;
    v["ltail"] = p.lower_tail.option;
    v["ltpar"] = p.lower_tail.param;
    v["middle"] = p.middle_tail.option;
    v["mpar"] = p.middle_tail.param;
    v["utail"] = p.upper_tail.option;
    v["utpar"] = p.upper_tail.param;
    if (!p.global_distribution.empty()) {
        v["cdf"] = p.global_distribution;
        pins.insert("cdf");
    }
    if (in.transform) notes_.push_back(id + ": the normal-score table is not used by sisim");
    ScratchInputs si;
    si.data = in.data;
    si.variable = kp.variable;
    si.weight_set = p.weight_set;
    si.indicators = in.indicator_models;
    si.grid = &def;
    si.seed = p.seed;
    si.realizations = p.realizations;
    si.search = session_of(kp.search);
    si.fold_error_nugget = kp.fold_error_nugget;
    Runner runner(env_, schemas_dir_);
    auto out = runner.run("sisim", si, std::move(v), pins, ctx);
    if (!out) return out.error();
    for (auto& n : out->notes) notes_.push_back(std::move(n));
    backend_ = std::move(out->backend);
    return adopt_stack(out->stack_file, storage);
}

}  // namespace gw::gslib
