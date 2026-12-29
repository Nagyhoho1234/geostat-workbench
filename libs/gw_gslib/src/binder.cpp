// gw/gslib/binder.hpp — role binding (docs/plan.md §2.4).
#include "gw/gslib/binder.hpp"
#include "gw/model/number_text.hpp"

#include "gw/engines/search.hpp"
#include "gw/gslib/exchange.hpp"

#include "gw/model/convention/par_variogram.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <cmath>
#include <numeric>
#include <utility>

namespace gw::gslib {
namespace {

using nlohmann::json;
namespace conv = gw::convention;
namespace par = gw::convention::par;

constexpr double kBig = exchange::kTrimLimit;   // bound tmin = -1e21, tmax = 1e21 (D-01)

Error missing(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kMissingSource, std::move(msg)); }

std::string note_text(const conv::ConversionNote& n) {
    switch (n.kind) {
        case conv::ConversionNote::Kind::Approximation: return "approximation: " + n.text;
        case conv::ConversionNote::Kind::Warning: return "warning: " + n.text;
        case conv::ConversionNote::Kind::Info: break;
    }
    return n.text;
}

std::optional<std::size_t> role_column(const Dataset& ds, ColumnRole r) {
    auto it = ds.roles.find(r);
    if (it == ds.roles.end() || it->second.empty()) return std::nullopt;
    return it->second.front();
}

// Weighted quantile / cdf helpers (declustered distribution).
struct WeightedSample {
    std::vector<std::pair<double, double>> zw;   // sorted by z
    double total = 0.0;
};
WeightedSample sample_of(const Dataset& ds, std::size_t col, const WeightSet* w) {
    WeightedSample s;
    const auto& v = ds.columns[col].values;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (!std::isfinite(v[i])) continue;
        const double wi = w && i < w->w.size() ? w->w[i] : 1.0;
        if (!(wi > 0.0)) continue;
        s.zw.emplace_back(v[i], wi);
        s.total += wi;
    }
    std::sort(s.zw.begin(), s.zw.end());
    return s;
}
// GSLIB-style plotting position: cdf_i = (cumulative weight - w_i / 2) / total.
double quantile(const WeightedSample& s, double p) {
    if (s.zw.empty()) return 0.0;
    double cum = 0.0;
    double prev_p = 0.0, prev_z = s.zw.front().first;
    for (const auto& [z, w] : s.zw) {
        const double pi = (cum + 0.5 * w) / s.total;
        if (p <= pi) {
            if (pi <= prev_p) return z;
            return prev_z + (z - prev_z) * (p - prev_p) / (pi - prev_p);
        }
        cum += w;
        prev_p = pi;
        prev_z = z;
    }
    return s.zw.back().first;
}
double cdf_at(const WeightedSample& s, double c) {
    if (s.total <= 0.0) return 0.0;
    double cum = 0.0;
    for (const auto& [z, w] : s.zw)
        if (z <= c) cum += w;
    return cum / s.total;
}
// Categorical codes: equal within a relative tolerance (codes are written as %.9g).
bool same_code(double a, double b) { return std::abs(a - b) <= 1e-6 * std::max(1.0, std::abs(b)); }
// Weighted proportion of the data equal to category code c (GSLIB ivtype 0 wants a pdf).
double pdf_at(const WeightedSample& s, double c) {
    if (s.total <= 0.0) return 0.0;
    double cum = 0.0;
    for (const auto& [z, w] : s.zw)
        if (same_code(z, c)) cum += w;
    return cum / s.total;
}
// Distinct category codes of a sorted sample.
std::vector<double> codes_of(const WeightedSample& s) {
    std::vector<double> out;
    for (const auto& zw : s.zw)
        if (out.empty() || !same_code(zw.first, out.back())) out.push_back(zw.first);
    return out;
}

std::string bare_name(const std::string& v) {
    std::string s = v;
    const auto slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    // GSLIB reads up to the first blank.
    const auto blank = s.find_first_of(" \t");
    if (blank != std::string::npos) s = s.substr(0, blank);
    return s;
}

class BindRun {
public:
    BindRun(const Operation& op, const BindingContext& ctx, const Project& p, const std::set<std::string>& pins)
        : op_(op), ctx_(ctx), p_(p), pins_(pins) {}

    Result<BoundParameters> run(const json& user_values) {
        json start = user_values.is_object() ? user_values : json::object();
        auto v = complete_values(op_, std::move(start));
        if (!v) return v.error();
        values_ = std::move(*v);
        const auto& b = op_.bindings;

        // M5: a bound GridStack written as the data file (trans) replaces the dataset there.
        const bool stack_is_data = b.data && b.realizations && b.data->file == b.realizations->file &&
                                   stack_input() && !pinned(b.realizations->file);
        if (stack_is_data)
            out_.warnings.push_back("the GridStack is written as " + b.data->file + "; the active dataset is not used");
        else if (b.data)
            bind_data(*b.data, b.grid && b.grid->z);
        if (b.grid) {
            // A program that reads a bound GridStack on a grid (gam) takes the stack's geometry.
            if (b.realizations && !pinned(b.realizations->file) && stack_input() && p_.get(*ctx_.realizations_input))
                bind_grid_def(*b.grid, p_.get(*ctx_.realizations_input)->def(), ctx_.realizations_input->id);
            else
                bind_grid(*b.grid);
        }
        if (b.cutoffs) bind_cutoffs(*b.cutoffs);
        if (b.variogram) {
            bind_variogram(*b.variogram);
            note_options(*b.variogram);
        }
        if (b.search) bind_search(*b.search);
        if (b.transform) bind_transform(*b.transform);
        if (!b.seed.empty()) bind_seed(b.seed);
        if (b.realizations) bind_realizations(*b.realizations, b.count);
        if (!b.count.empty() && ctx_.realizations && !stack_count_)
            set(b.count, json(*ctx_.realizations), Role::Count, {}, 0, {});
        bind_outputs();

        auto done = complete_values(op_, std::move(values_));
        if (!done) return done.error();
        out_.values_json = std::move(*done);
        if (b.grid) effective_grid(*b.grid);
        for (const auto& gi : b.grid_inputs) bind_grid_input(gi, b.grid.has_value());   // M5: after the final grid
        for (const auto& u : b.unimported) note_unimported(u);
        out_.values = to_variant_map(out_.values_json);
        return std::move(out_);
    }

private:
    bool pinned(const std::string& f) const { return pins_.contains(f); }

    // Sets a field unless it is pinned; records the binding either way.
    void set(const std::string& field, json value, Role role, ObjectId src, Revision rev,
             std::vector<std::string> notes) {
        if (field.empty()) return;
        FieldBinding fb{field, role, src, rev, pinned(field), std::move(notes)};
        if (!fb.overridden) values_[field] = std::move(value);
        out_.bindings.push_back(std::move(fb));
    }
    void refuse(RoleGroup g, std::vector<std::string> fields, Error e) {
        out_.refusals.push_back(Refusal{g, std::move(fields), std::move(e)});
    }

    // ---- data ------------------------------------------------------------------------
    void bind_data(const DataBinding& db, bool grid_has_z) {
        if (!ctx_.data) {
            out_.warnings.push_back("no active dataset: data fields keep their form values");
            return;
        }
        const Dataset* ds = p_.get(*ctx_.data);
        if (!ds) {
            refuse(RoleGroup::Data, {db.file}, missing("the active dataset " + ctx_.data->id.to_string() + " is not in the project"));
            return;
        }
        ds_ = ds;
        const ObjectId id = ctx_.data->id;
        const Revision rev = p_.revision_of(id);
        shift_ = ctx_.origin_shift ? *ctx_.origin_shift : ds->origin_shift ? *ds->origin_shift : exchange::auto_shift(*ds);
        out_.origin_shift = shift_;

        DataExport ex;
        ex.dataset = id;
        ex.field = db.file;
        ex.file_name = "data.dat";
        for (std::size_t c = 0; c < ds->columns.size(); ++c) ex.columns.push_back(c);
        if (ctx_.weight_set) {
            if (!ds->weight_set(*ctx_.weight_set)) {
                refuse(RoleGroup::Data, {db.weight},
                       missing("dataset '" + ds->name + "' has no weight set '" + *ctx_.weight_set + "'"));
            } else {
                ex.weight_sets.push_back(*ctx_.weight_set);
                weights_ = ds->weight_set(*ctx_.weight_set);
            }
        }
        ex.origin_shift = shift_;
        std::vector<std::string> shift_notes;
        if (shift_ != std::array<double, 3>{0.0, 0.0, 0.0}) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "coordinates exported relative to origin shift (%.10g, %.10g, %.10g)",
                          shift_[0], shift_[1], shift_[2]);
            shift_notes.emplace_back(buf);
        }
        if (!db.file.empty()) {
            set(db.file, json(ex.file_name), Role::DataFile, id, rev, shift_notes);
            if (!pinned(db.file)) out_.data_export = ex;
        }

        auto col1 = [&](std::optional<std::size_t> c) { return json(c ? static_cast<std::int64_t>(*c + 1) : 0); };
        set(db.x, col1(role_column(*ds, ColumnRole::X)), Role::DataX, id, rev, {});
        set(db.y, col1(role_column(*ds, ColumnRole::Y)), Role::DataY, id, rev, {});
        // 2D data on a grid with zmn != 0 (conventions.md §4, I3): GSLIB reads an
        // absent Z as 0, so the data are exported with z = the grid's zmn.
        std::optional<double> zconst;
        if (!role_column(*ds, ColumnRole::Z) && grid_has_z && !db.z.empty() && ctx_.grid)
            if (const GridDef* g = p_.get(*ctx_.grid); g && g->zmn - shift_[2] != 0.0) zconst = g->zmn - shift_[2];
        if (zconst) {
            const auto zcol = static_cast<std::int64_t>(ds->columns.size() + ex.weight_sets.size() + 1);
            char buf[160];
            std::snprintf(buf, sizeof buf, "data have no Z: exported with z = %.10g (the grid's first layer, zmn)",
                          *zconst);
            set(db.z, json(zcol), Role::DataZ, id, rev, {buf});
            if (out_.data_export && !pinned(db.z)) out_.data_export->constant_z = zconst;
        } else {
            set(db.z, col1(role_column(*ds, ColumnRole::Z)), Role::DataZ, id, rev, {});
        }

        // variables
        std::vector<std::size_t> vars;
        if (!ctx_.variables.empty()) {
            for (const auto& name : ctx_.variables) {
                auto c = ds->column_index(name);
                if (!c) {
                    refuse(RoleGroup::Data, db.variables,
                           missing("dataset '" + ds->name + "' has no column '" + name + "'"));
                    return;
                }
                vars.push_back(*c);
            }
        } else if (auto it = ds->roles.find(ColumnRole::Variable); it != ds->roles.end()) {
            vars = it->second;
        }
        if (vars.empty() && !db.variables.empty())
            out_.warnings.push_back("no variable selected: variable columns keep their form values");
        for (std::size_t i = 0; i < db.variables.size() && i < vars.size(); ++i)
            set(db.variables[i], json(static_cast<std::int64_t>(vars[i] + 1)), Role::DataVariable, id, rev,
                {"column '" + ds->columns[vars[i]].name + "'"});
        if (!vars.empty()) primary_ = vars.front();

        if (!db.weight.empty()) {
            const std::int64_t wcol = weights_ ? static_cast<std::int64_t>(ds->columns.size() + 1) : 0;
            set(db.weight, json(wcol), Role::DataWeight, id, rev,
                weights_ ? std::vector<std::string>{"weight set '" + weights_->name + "'"} : std::vector<std::string>{});
        }
        if (!db.secondary.empty()) {
            std::optional<std::size_t> sec;
            if (ctx_.secondary) {
                sec = ds->column_index(*ctx_.secondary);
                if (!sec) refuse(RoleGroup::Data, {db.secondary}, missing("dataset has no column '" + *ctx_.secondary + "'"));
            } else {
                sec = role_column(*ds, ColumnRole::Secondary);
            }
            set(db.secondary, col1(sec), Role::DataSecondary, id, rev, {});
        }
        if (db.trim) {
            set((*db.trim)[0], json(-kBig), Role::DataTrim, id, rev, {});
            set((*db.trim)[1], json(kBig), Role::DataTrim, id, rev,
                {"missing values are written as 1e30, above tmax, so every GSLIB comparison trims them"});
        }
    }

    // ---- grid ------------------------------------------------------------------------
    void bind_grid(const GridBinding& gb) {
        if (!ctx_.grid) {
            out_.warnings.push_back("no active grid: grid fields keep their form values");
            return;
        }
        const GridDef* g = p_.get(*ctx_.grid);
        if (!g) {
            refuse(RoleGroup::Grid, {}, missing("the active grid definition is not in the project"));
            return;
        }
        if (!gb.z && g->nz > 1) {
            refuse(RoleGroup::Grid, gb.x ? std::vector<std::string>((*gb.x).begin(), (*gb.x).end())
                                         : std::vector<std::string>{},
                   make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.grid_not_2d",
                                 op_.program() + " takes a 2D grid; the active grid has nz = " + std::to_string(g->nz)));
            return;
        }
        bind_grid_def(gb, *g, ctx_.grid->id);
    }

    void bind_grid_def(const GridBinding& gb, const GridDef& gd, ObjectId id) {
        const GridDef* g = &gd;
        out_.grid = *g;
        const Revision rev = p_.revision_of(id);
        auto axis = [&](const std::optional<std::array<std::string, 3>>& f, std::int64_t n, double mn, double siz,
                        double shift, Role role) {
            if (!f) return;
            set((*f)[0], json(n), role, id, rev, {});
            set((*f)[1], json(mn - shift), role, id, rev,
                shift != 0.0 ? std::vector<std::string>{"origin shifted"} : std::vector<std::string>{});
            set((*f)[2], json(siz), role, id, rev, {});
        };
        axis(gb.x, g->nx, g->xmn, g->xsiz, shift_[0], Role::GridX);
        axis(gb.y, g->ny, g->ymn, g->ysiz, shift_[1], Role::GridY);
        axis(gb.z, g->nz, g->zmn, g->zsiz, shift_[2], Role::GridZ);
    }

    // E-D-4 (wave 4): the grid the program actually writes is the one in the final
    // form values (a pinned/overridden nx, xmn, ... wins over the bound GridDef), so
    // the importers must read outputs with that grid. Components equal to the bound
    // GridDef (within rounding of the origin shift) keep the bound value exactly.
    // Without an active GridDef the typed grid fields define the output grid.
    void effective_grid(const GridBinding& gb) {
        const json& v = out_.values_json;
        GridDef g = out_.grid.value_or(GridDef{});
        const std::optional<GridDef> bound = out_.grid;
        bool ok = true;
        auto same = [](double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); };
        auto axis = [&](const std::optional<std::array<std::string, 3>>& f, std::int64_t& n, double& mn,
                        double& siz, double shift) {
            if (!f) return;
            const auto a = number_value(v, (*f)[0]), m = number_value(v, (*f)[1]), z = number_value(v, (*f)[2]);
            if (!a || !m || !z) {
                ok = false;
                return;
            }
            const auto nn = static_cast<std::int64_t>(std::llround(*a));
            if (nn != n) n = nn;
            if (!bound || !same(*m + shift, mn)) mn = *m + shift;
            if (!bound || !same(*z, siz)) siz = *z;
        };
        axis(gb.x, g.nx, g.xmn, g.xsiz, shift_[0]);
        axis(gb.y, g.ny, g.ymn, g.ysiz, shift_[1]);
        axis(gb.z, g.nz, g.zmn, g.zsiz, shift_[2]);
        if (!ok || !g.validate()) return;
        if (bound && !(g == *bound)) {
            char buf[200];
            std::snprintf(buf, sizeof buf,
                          "grid fields overridden: outputs are read on the effective grid %lld x %lld x %lld "
                          "(the bound grid definition is %lld x %lld x %lld)",
                          static_cast<long long>(g.nx), static_cast<long long>(g.ny), static_cast<long long>(g.nz),
                          static_cast<long long>(bound->nx), static_cast<long long>(bound->ny),
                          static_cast<long long>(bound->nz));
            out_.warnings.emplace_back(buf);
        }
        out_.grid = g;
    }

    // ---- cutoffs -----------------------------------------------------------------------
    void bind_cutoffs(const CutoffBinding& cb) {
        std::vector<double> thr, cdf;
        ObjectId src;
        Revision rev = 0;
        std::string note;
        // GN-10: categorical (ivtype 0) programs want class proportions, not a cdf.
        bool categorical = false;
        if (!cb.categorical.empty())
            if (auto t = number_value(values_, cb.categorical); t && *t == 0.0) categorical = true;
        if (ctx_.indicator_models) {
            const IndicatorModelSet* set_ = p_.get(*ctx_.indicator_models);
            if (!set_) {
                refuse(RoleGroup::Cutoffs, {cb.thresholds}, missing("the active indicator model set is not in the project"));
                return;
            }
            thr = set_->cutoffs;
            src = ctx_.indicator_models->id;
            rev = p_.revision_of(src);
            note = "cutoffs of the indicator model set";
            if (ds_ && primary_) {
                const auto s = sample_of(*ds_, *primary_, weights_);
                for (double c : thr) cdf.push_back(categorical ? pdf_at(s, c) : cdf_at(s, c));
            }
        } else if (ds_ && primary_ && categorical) {
            const auto s = sample_of(*ds_, *primary_, weights_);
            if (s.zw.empty()) return;
            thr = codes_of(s);
            if (thr.size() > 100) {
                out_.warnings.push_back("categorical cutoffs: the primary variable has " + std::to_string(thr.size()) +
                                        " distinct values; cutoffs keep their form values");
                return;
            }
            for (double c : thr) cdf.push_back(pdf_at(s, c));
            src = ctx_.data->id;
            rev = p_.revision_of(src);
            note = "category codes of the data";
        } else if (ds_ && primary_) {
            int ncut = 5;
            if (!cb.count.empty())
                if (auto n = number_value(values_, cb.count); n && *n >= 1) ncut = static_cast<int>(*n);
            const auto s = sample_of(*ds_, *primary_, weights_);
            if (s.zw.empty()) return;
            for (int k = 1; k <= ncut; ++k) {
                const double pk = static_cast<double>(k) / (ncut + 1);
                thr.push_back(quantile(s, pk));
                cdf.push_back(pk);
            }
            src = ctx_.data->id;
            rev = p_.revision_of(src);
            note = weights_ ? "quantiles of the declustered distribution" : "quantiles of the data distribution";
        } else {
            return;
        }
        if (thr.empty()) return;
        // Counted lists follow the count field; a pinned count keeps the user's lists.
        if (!cb.count.empty()) {
            if (pinned(cb.count)) {
                out_.bindings.push_back(FieldBinding{cb.count, Role::CutoffThresholds, src, rev, true, {}});
                return;
            }
            values_[cb.count] = static_cast<std::int64_t>(thr.size());
        }
        set(cb.thresholds, json(thr), Role::CutoffThresholds, src, rev, {note});
        if (!cb.cdf.empty() && cdf.size() == thr.size())
            set(cb.cdf, json(cdf), Role::CutoffCdf, src, rev,
                {categorical ? (weights_ ? "declustered class proportions (pdf)" : "data class proportions (pdf)")
                             : (weights_ ? "declustered cdf" : "data cdf")});
        ncut_ = thr.size();
    }

    // ---- variogram ------------------------------------------------------------------------
    // Non-default binding options, recorded so a re-run repeats them (E41).
    void note_options(const VariogramBinding& vb) {
        if (vb.normalize_sill && ctx_.sill_policy != SillPolicy::Require)
            out_.warnings.push_back(std::string(kBindingOptionNote) + "sill policy " +
                                    std::string(sill_policy_name(ctx_.sill_policy)));
        if (ctx_.fold_error_nugget) out_.warnings.push_back(std::string(kBindingOptionNote) + "fold error nugget");
    }

    conv::ToGslibOptions to_gslib_options(const VariogramBinding& vb, bool two_d) const {
        conv::ToGslibOptions o;
        o.fold_error_nugget_into_c0 = ctx_.fold_error_nugget;
        o.target_2d = two_d;
        if (vb.normalize_sill) {
            if (ctx_.sill_policy == SillPolicy::Require) o.require_unit_sill = true;
            else if (ctx_.sill_policy == SillPolicy::Rescale) o.rescale_to_unit_sill = true;
        }
        return o;
    }

    par::FieldNames names_for(const VariogramBinding& vb, const std::string& nst, const std::string& c0,
                              const std::string& structures, bool two_d) const {
        par::FieldNames f = two_d ? par::FieldNames::gslib2d() : par::FieldNames::gslib3d();
        f.nst = nst;
        f.c0 = c0;
        f.structures = structures;
        for (const auto& [k, v] : vb.item_fields) {
            if (k == "it") f.it = v;
            else if (k == "cc") f.cc = v;
            else if (k == "ang1" || k == "ang") f.ang1 = v;
            else if (k == "ang2") f.ang2 = v;
            else if (k == "ang3") f.ang3 = v;
            else if (k == "aa") f.aa = v;
            else if (k == "aa1" || k == "a2") f.aa1 = v;
            else if (k == "aa2") f.aa2 = v;
        }
        return f;
    }

    // Writes one converted block; pins on any of its fields keep the whole block.
    void put_block(const json& block, const par::FieldNames& f, Role, ObjectId src, Revision rev,
                   const std::vector<std::string>& notes) {
        const bool any_pin = pinned(f.nst) || pinned(f.c0) || pinned(f.structures);
        for (const auto& [field, role] : {std::pair{f.nst, Role::VariogramNst}, std::pair{f.c0, Role::VariogramNugget},
                                          std::pair{f.structures, Role::VariogramStructures}}) {
            FieldBinding fb{field, role, src, rev, any_pin, notes};
            if (!any_pin && block.contains(field)) values_[field] = block.at(field);
            out_.bindings.push_back(std::move(fb));
        }
    }

    // Unified models whose structures give the default search (gw/engines/search.hpp).
    void remember_model(const VariogramModel& m) { search_models_.push_back(m); }

    void bind_variogram(const VariogramBinding& vb) {
        switch (vb.shape) {
            case VariogramShape::Gslib3d2Line:
            case VariogramShape::Gslib2d1Line: bind_single(vb); break;
            case VariogramShape::IndicatorNested: bind_indicator(vb); break;
            case VariogramShape::CoregFixed: bind_coreg(vb); break;
        }
    }

    void bind_single(const VariogramBinding& vb) {
        const bool two_d = vb.shape == VariogramShape::Gslib2d1Line;
        const std::vector<std::string> fields{vb.nst, vb.nugget, vb.structures};
        if (!ctx_.model) {
            out_.warnings.push_back("no active variogram model: variogram fields keep their form values");
            return;
        }
        const VariogramModel* m = p_.get(*ctx_.model);
        if (!m) {
            refuse(RoleGroup::Variogram, fields, missing("the active variogram model is not in the project"));
            return;
        }
        auto g = conv::to_gslib(*m, to_gslib_options(vb, two_d));
        if (!g) {
            refuse(RoleGroup::Variogram, fields, g.error());
            return;
        }
        std::vector<std::string> notes;
        for (const auto& n : g->notes) notes.push_back(note_text(n));
        if (vb.normalize_sill && ctx_.sill_policy == SillPolicy::AsIs && std::abs(m->total_sill() - 1.0) > 1e-6)
            notes.push_back("warning: total sill " + std::to_string(m->total_sill()) +
                            " written unchanged for a normal-score program");
        const auto f = names_for(vb, vb.nst, vb.nugget, vb.structures, two_d);
        auto block = par::to_values(g->value, two_d ? par::Shape::Gslib2d1Line : par::Shape::Gslib3d2Line, f);
        if (!block) {
            refuse(RoleGroup::Variogram, fields, block.error());
            return;
        }
        remember_model(*m);
        put_block(*block, f, Role::VariogramStructures, ctx_.model->id, p_.revision_of(ctx_.model->id), notes);
    }

    void bind_indicator(const VariogramBinding& vb) {
        const std::vector<std::string> fields{vb.per_cutoff};
        std::vector<conv::GslibModel> models;
        std::vector<std::string> notes;
        std::vector<VariogramModel> unified;
        ObjectId src;
        const auto opts = to_gslib_options(vb, false);
        if (ctx_.indicator_models) {
            const IndicatorModelSet* s = p_.get(*ctx_.indicator_models);
            if (!s) {
                refuse(RoleGroup::Variogram, fields, missing("the active indicator model set is not in the project"));
                return;
            }
            auto g = conv::to_gslib(*s, opts);
            if (!g) {
                refuse(RoleGroup::Variogram, fields, g.error());
                return;
            }
            for (const auto& n : g->notes) notes.push_back(note_text(n));
            models = std::move(g->value);
            unified = s->models;
            src = ctx_.indicator_models->id;
            const std::size_t want = ncut_ ? ncut_ : s->cutoffs.size();
            if (models.size() == 1 && want > 1) {   // median IK: one model for every cutoff
                models.resize(want, models.front());
                notes.emplace_back("median IK model used for every cutoff");
            }
        } else if (ctx_.model) {
            const VariogramModel* m = p_.get(*ctx_.model);
            if (!m) {
                refuse(RoleGroup::Variogram, fields, missing("the active variogram model is not in the project"));
                return;
            }
            auto g = conv::to_gslib(*m, opts);
            if (!g) {
                refuse(RoleGroup::Variogram, fields, g.error());
                return;
            }
            for (const auto& n : g->notes) notes.push_back(note_text(n));
            std::size_t ncut = ncut_;
            if (!ncut && op_.bindings.cutoffs && !op_.bindings.cutoffs->count.empty())
                if (auto n = number_value(values_, op_.bindings.cutoffs->count); n && *n >= 1)
                    ncut = static_cast<std::size_t>(*n);
            if (!ncut) ncut = 1;
            models.assign(ncut, g->value);
            unified = {*m};
            notes.emplace_back("warning: no indicator model set; the active model is used for every cutoff");
            src = ctx_.model->id;
        } else {
            out_.warnings.push_back("no active indicator models: variogram fields keep their form values");
            return;
        }
        if (pinned(vb.per_cutoff)) {
            out_.bindings.push_back(FieldBinding{vb.per_cutoff, Role::VariogramStructures, src, p_.revision_of(src), true, notes});
            return;
        }
        // The outer group follows the cutoff count.
        if (op_.bindings.cutoffs && !op_.bindings.cutoffs->count.empty() && !pinned(op_.bindings.cutoffs->count))
            values_[op_.bindings.cutoffs->count] = static_cast<std::int64_t>(models.size());
        const auto f = names_for(vb, vb.nst, vb.nugget, vb.structures, false);
        json block = par::to_values(models, f, vb.per_cutoff);
        for (const auto& m : unified) remember_model(m);
        const Revision rev = p_.revision_of(src);
        values_[vb.per_cutoff] = block.at(vb.per_cutoff);
        out_.bindings.push_back(FieldBinding{vb.per_cutoff, Role::VariogramStructures, src, rev, false, notes});
        out_.bindings.push_back(FieldBinding{vb.nst, Role::VariogramNst, src, rev, false, {"item field of " + vb.per_cutoff}});
        out_.bindings.push_back(FieldBinding{vb.nugget, Role::VariogramNugget, src, rev, false, {"item field of " + vb.per_cutoff}});
    }

    // Direct model of variable k in an LMC (full or packed layout).
    static const VariogramModel* direct_member(const CoregionalizationModel& c, std::size_t k) {
        if (k >= c.models.size() || c.models[k].empty()) return nullptr;
        const std::size_t n = c.variables.size();
        if (c.models[k].size() == n && n > 1 && c.models[0].size() == n) return &c.models[k][k];  // full
        return &c.models[k][0];                                                                     // packed
    }

    void bind_coreg(const VariogramBinding& vb) {
        const std::vector<std::string> fields{vb.secondary_structures, vb.residual_structures};
        const VariogramModel* sec = nullptr;
        const VariogramModel* res = nullptr;
        std::vector<std::string> notes;
        ObjectId src;
        if (ctx_.coregionalization) {
            const CoregionalizationModel* c = p_.get(*ctx_.coregionalization);
            if (!c) {
                refuse(RoleGroup::Variogram, fields, missing("the active coregionalization model is not in the project"));
                return;
            }
            if (auto psd = c->check_positive_semidefinite(); !psd) {
                refuse(RoleGroup::Variogram, fields, psd.error());
                return;
            }
            res = direct_member(*c, 0);
            sec = direct_member(*c, 1);
            if (!res || !sec) {
                refuse(RoleGroup::Variogram, fields, missing("the coregionalization model needs two variables"));
                return;
            }
            src = ctx_.coregionalization->id;
            notes.emplace_back("approximation: MM2 secondary block = direct model of '" + c->variables[1] +
                               "', residual block = direct model of '" + c->variables[0] + "'");
        } else if (ctx_.model) {
            res = sec = p_.get(*ctx_.model);
            if (!res) {
                refuse(RoleGroup::Variogram, fields, missing("the active variogram model is not in the project"));
                return;
            }
            src = ctx_.model->id;
            notes.emplace_back("warning: no coregionalization model; the active model is used for both blocks");
        } else {
            out_.warnings.push_back("no active coregionalization model: variogram fields keep their form values");
            return;
        }
        const auto opts = to_gslib_options(vb, false);
        auto gs = conv::to_gslib(*sec, opts);
        if (!gs) {
            refuse(RoleGroup::Variogram, fields, gs.error());
            return;
        }
        auto gr = conv::to_gslib(*res, opts);
        if (!gr) {
            refuse(RoleGroup::Variogram, fields, gr.error());
            return;
        }
        for (const auto& n : gs->notes) notes.push_back("secondary: " + note_text(n));
        for (const auto& n : gr->notes) notes.push_back("residual: " + note_text(n));
        const auto fs = names_for(vb, vb.secondary_nst, vb.secondary_nugget, vb.secondary_structures, false);
        const auto fr = names_for(vb, vb.residual_nst, vb.residual_nugget, vb.residual_structures, false);
        auto bs = par::to_values(gs->value, par::Shape::Gslib3d2Line, fs);
        auto br = par::to_values(gr->value, par::Shape::Gslib3d2Line, fr);
        if (!bs || !br) {
            refuse(RoleGroup::Variogram, fields, bs ? br.error() : bs.error());
            return;
        }
        remember_model(*sec);
        remember_model(*res);
        const Revision rev = p_.revision_of(src);
        put_block(*bs, fs, Role::VariogramStructures, src, rev, notes);
        put_block(*br, fr, Role::VariogramStructures, src, rev, notes);
    }

    // ---- search ----------------------------------------------------------------------------
    // Diagonal of the bounding box of the bound data and grid (0 when neither is known).
    double extent_diagonal() const {
        std::array<double, 3> lo{}, hi{};
        bool any = false;
        auto take = [&](std::size_t a, double v) {
            if (!std::isfinite(v)) return;
            if (!any) {
                lo.fill(std::numeric_limits<double>::infinity());
                hi.fill(-std::numeric_limits<double>::infinity());
                any = true;
            }
            lo[a] = std::min(lo[a], v);
            hi[a] = std::max(hi[a], v);
        };
        const Dataset* ds = ds_ ? ds_ : (ctx_.data ? p_.get(*ctx_.data) : nullptr);
        if (ds) {
            const ColumnRole roles[3] = {ColumnRole::X, ColumnRole::Y, ColumnRole::Z};
            for (std::size_t a = 0; a < 3; ++a)
                if (auto c = role_column(*ds, roles[a]))
                    for (double v : ds->columns[*c].values) take(a, v);
        }
        std::optional<GridDef> g = out_.grid;
        if (!g && ctx_.grid)
            if (const GridDef* gd = p_.get(*ctx_.grid)) g = *gd;
        if (g) {
            take(0, g->xmn - 0.5 * g->xsiz);
            take(0, g->xmn + (static_cast<double>(g->nx) - 0.5) * g->xsiz);
            take(1, g->ymn - 0.5 * g->ysiz);
            take(1, g->ymn + (static_cast<double>(g->ny) - 0.5) * g->ysiz);
            take(2, g->zmn - 0.5 * g->zsiz);
            take(2, g->zmn + (static_cast<double>(g->nz) - 0.5) * g->zsiz);
        }
        if (!any) return 0.0;
        double d2 = 0.0;
        for (std::size_t a = 0; a < 3; ++a)
            if (hi[a] >= lo[a]) d2 += (hi[a] - lo[a]) * (hi[a] - lo[a]);
        return std::sqrt(d2);
    }

    // GSLIB-safe search ellipsoid.
    //  N-12: GSLIB squares the radii in single precision (radsqd), so an
    //  "unlimited" 1e21 radius overflows to Inf (kt3d's drift scaling then
    //  zeroes the drift columns). Such radii become ten times the data+grid
    //  diagonal, which still covers every datum.
    //  N-43: GSLIB expects radius (major) >= radius1 (minor). When the
    //  ellipsoid is horizontal (no dip, no plunge) and the minor radius is the
    //  longer one, the two axes are swapped and the azimuth turned by 90
    //  degrees: the same ellipsoid.
    void normalize_search(const SearchBinding& sb, std::array<double, 3>& radii, std::array<double, 3>& angles,
                          std::vector<std::string>& notes) const {
        constexpr double kUnlimited = 1e20;
        bool unlimited = false;
        for (double r : radii) unlimited = unlimited || !std::isfinite(r) || r >= kUnlimited;
        if (unlimited) {
            const double diag = extent_diagonal();
            const double big = diag > 0.0 ? std::max(10.0 * diag, 1.0) : 1e9;
            for (double& r : radii)
                if (!std::isfinite(r) || r >= kUnlimited) r = big;
            // "approximation:" makes it a run note too (BoundParameters::all_notes).
            notes.emplace_back("approximation: unlimited search radius written as " + text::format_number(big, 6) +
                               " (10 x the data/grid extent; GSLIB squares radii in single precision)");
        }
        // Swap only when all six fields are bound and none is pinned.
        bool free = sb.radii.has_value() && sb.angles.has_value();
        if (free)
            for (std::size_t i = 0; i < 3; ++i) free = free && !pinned((*sb.radii)[i]) && !pinned((*sb.angles)[i]);
        if (free && radii[1] > radii[0] && angles[1] == 0.0 && angles[2] == 0.0) {
            std::swap(radii[0], radii[1]);
            angles[0] = std::fmod(angles[0] + 90.0, 360.0);
            notes.emplace_back("search radii reordered so the major radius is the longest (azimuth turned by 90)");
        }
    }

    void bind_search(const SearchBinding& sb) {
        std::array<double, 3> radii{}, angles{};
        ObjectId src;
        Revision rev = 0;
        std::string note;
        if (ctx_.session_search) {
            // Fix round B: an explicit request ellipsoid wins over the schema's rule.
            radii = ctx_.session_search->radii;
            angles = ctx_.session_search->angles;
            note = "search ellipsoid of the request";
        } else if (sb.from == SearchSource::SessionEllipsoid) {
            out_.warnings.push_back("no session search ellipsoid: search fields keep their form values");
            return;
        } else {
            // One rule for every caller (gw/engines/search.hpp): the longest
            // bounded structure of the bound model(s).
            if (search_models_.empty()) return;
            std::vector<const VariogramModel*> ptrs;
            for (const auto& m : search_models_) ptrs.push_back(&m);
            const engines::ModelSearch ms = engines::search_from_models(ptrs);
            if (!ms.bounded) {
                out_.warnings.push_back("variogram has no bounded structure: search fields keep their form values");
                return;
            }
            radii = ms.radii;
            angles = ms.angles;
            note = "ranges and angles of the longest structure";
            if (ctx_.indicator_models) src = ctx_.indicator_models->id;
            else if (ctx_.coregionalization && op_.bindings.variogram &&
                     op_.bindings.variogram->shape == VariogramShape::CoregFixed)
                src = ctx_.coregionalization->id;
            else if (ctx_.model) src = ctx_.model->id;
            rev = p_.revision_of(src);
        }
        std::vector<std::string> notes{note};
        normalize_search(sb, radii, angles, notes);
        if (sb.radii)
            for (std::size_t i = 0; i < 3; ++i) set((*sb.radii)[i], json(radii[i]), Role::SearchRadii, src, rev, notes);
        if (sb.angles)
            for (std::size_t i = 0; i < 3; ++i) set((*sb.angles)[i], json(angles[i]), Role::SearchAngles, src, rev, notes);
    }

    // ---- transform ---------------------------------------------------------------------------
    bool is_output_field(const std::string& f) const {
        for (const auto& o : op_.bindings.outputs)
            if (o.field == f) return true;
        return false;
    }

    void bind_transform(const TransformBinding& tb) {
        if (!ctx_.transform) return;
        const TransformTable* t = p_.get(*ctx_.transform);
        if (!t) {
            refuse(RoleGroup::Transform, {tb.table_file}, missing("the active transform table is not in the project"));
            return;
        }
        const ObjectId id = ctx_.transform->id;
        const Revision rev = p_.revision_of(id);
        if (!tb.flag.empty()) set(tb.flag, json(1), Role::TransformFlag, id, rev, {});
        if (!tb.table_file.empty()) {
            if (is_output_field(tb.table_file)) {
                out_.bindings.push_back(FieldBinding{tb.table_file, Role::TransformTableFile, id, rev,
                                                     pinned(tb.table_file),
                                                     {"written by the program; tails taken from the table"}});
            } else {
                set(tb.table_file, json("table.trn"), Role::TransformTableFile, id, rev, {"exported as .trn"});
                if (!pinned(tb.table_file)) out_.transform_export = TransformExport{id, tb.table_file, "table.trn"};
            }
        }
        if (tb.tails) {
            const auto& f = *tb.tails;
            set(f[0], json(t->zmin), Role::TransformTails, id, rev, {});
            set(f[1], json(t->zmax), Role::TransformTails, id, rev, {});
            set(f[2], json(static_cast<std::int64_t>(t->lower.option)), Role::TransformTails, id, rev, {});
            set(f[3], json(t->lower.param), Role::TransformTails, id, rev, {});
            set(f[4], json(static_cast<std::int64_t>(t->upper.option)), Role::TransformTails, id, rev, {});
            set(f[5], json(t->upper.param), Role::TransformTails, id, rev, {});
        }
    }

    // ---- seed --------------------------------------------------------------------------------
    void bind_seed(const std::string& field) {
        if (ctx_.seed) {
            set(field, json(*ctx_.seed), Role::Seed, {}, 0, {});
            return;
        }
        FieldBinding fb{field, Role::Seed, {}, 0, pinned(field), {"drawn from the project seed sequence at run time"}};
        out_.seed_deferred = !fb.overridden;
        out_.bindings.push_back(std::move(fb));
    }

    // ---- realizations input (m7, postsim) -------------------------------------------------------
    // The GridStack of the realizations binding: an "explicit" binding (trans) ignores
    // from_active's newest-stack default.
    bool stack_input() const {
        return ctx_.realizations_input && op_.bindings.realizations &&
               !(op_.bindings.realizations->explicit_only && ctx_.realizations_input_is_default);
    }

    void bind_realizations(const RealizationsBinding& rb, const std::string& count_field) {
        if (!stack_input()) {
            out_.warnings.push_back("no GridStack: the realizations file keeps its form value");
            return;
        }
        const ObjectId id = ctx_.realizations_input->id;
        const GridStack* st = p_.get(*ctx_.realizations_input);
        if (!st) {
            refuse(RoleGroup::Realizations, {rb.file},
                   missing("the realizations GridStack " + id.to_string() + " is not in the project"));
            return;
        }
        const Revision rev = p_.revision_of(id);
        const std::string file_name = "realiz.dat";
        const GridDef& g = st->def();
        char buf[200];
        std::snprintf(buf, sizeof buf, "GridStack '%s': %lld realization(s) of %lld x %lld x %lld (missing = -1e30, below tmin)",
                      p_.name_of(id).c_str(), static_cast<long long>(st->realizations()), static_cast<long long>(g.nx),
                      static_cast<long long>(g.ny), static_cast<long long>(g.nz));
        set(rb.file, json(file_name), Role::RealizationsFile, id, rev, {buf});
        if (pinned(rb.file)) return;   // a file of the user's: nothing else is taken from the stack
        out_.realizations_export = RealizationsExport{id, rb.file, file_name};
        if (rb.n) {
            const std::int64_t n[3] = {g.nx, g.ny, g.nz};
            for (int a = 0; a < 3; ++a)
                set((*rb.n)[static_cast<std::size_t>(a)], json(n[a]), Role::RealizationsDims, id, rev, {});
        }
        if (!rb.column.empty()) set(rb.column, json(std::int64_t{1}), Role::RealizationsColumn, id, rev, {});
        if (!rb.cells.empty()) set(rb.cells, json(g.cell_count()), Role::RealizationsCells, id, rev, {});
        if (!count_field.empty()) {
            set(count_field, json(st->realizations()), Role::Count, id, rev, {});
            stack_count_ = true;
        }
        if (!out_.grid) out_.grid = g;   // geometry of grid outputs without a grid binding
    }

    // ---- grid inputs (M5, docs/schema-grammar.md §5.3) ---------------------------------------
    // Runs on the completed values (out_.values_json) and the effective grid.
    void set_final(const std::string& field, json value, Role role, ObjectId src, Revision rev,
                   std::vector<std::string> notes) {
        if (field.empty()) return;
        FieldBinding fb{field, role, src, rev, pinned(field), std::move(notes)};
        if (!fb.overridden) out_.values_json[field] = std::move(value);
        out_.bindings.push_back(std::move(fb));
    }

    static bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }

    static std::string grid_text(const GridDef& g) {
        char buf[240];
        std::snprintf(buf, sizeof buf, "%lld x %lld x %lld, first node (%.10g, %.10g, %.10g), cell (%.10g, %.10g, %.10g)",
                      static_cast<long long>(g.nx), static_cast<long long>(g.ny), static_cast<long long>(g.nz), g.xmn,
                      g.ymn, g.zmn, g.xsiz, g.ysiz, g.zsiz);
        return buf;
    }

    static bool same_geometry(const GridDef& a, const GridDef& b) {
        if (a.nx != b.nx || a.ny != b.ny || a.nz != b.nz) return false;
        const double tx = 1e-6 * std::max(std::abs(b.xsiz), 1e-12), ty = 1e-6 * std::max(std::abs(b.ysiz), 1e-12),
                     tz = 1e-6 * std::max(std::abs(b.zsiz), 1e-12);
        if (!near(a.xmn, b.xmn, tx) || !near(a.xsiz, b.xsiz, tx)) return false;
        if (!near(a.ymn, b.ymn, ty) || !near(a.ysiz, b.ysiz, ty)) return false;
        if (b.nz > 1 && (!near(a.zmn, b.zmn, tz) || !near(a.zsiz, b.zsiz, tz))) return false;
        return true;
    }

    void bind_grid_input(const GridInputBinding& gi, bool has_grid_binding) {
        if (!gi.when.empty()) {
            auto c = evaluate_condition(gi.when, out_.values_json);
            if (!c || !*c) return;   // not read by the program with these values
        }
        auto it = ctx_.grid_inputs.find(gi.slot);
        const std::string what = gi.label.empty() ? "grid input '" + gi.slot + "'" : gi.label;
        if (it == ctx_.grid_inputs.end() || it->second.object.is_null()) {
            out_.warnings.push_back("no object for " + what + ": " + gi.file + " keeps its form value");
            return;
        }
        if (pinned(gi.file)) {   // a file of the user's: nothing is staged or checked
            out_.bindings.push_back(FieldBinding{gi.file, Role::GridInputFile, it->second.object,
                                                 p_.revision_of(it->second.object), true, {"slot '" + gi.slot + "'"}});
            return;
        }
        const GridInputSource& src = it->second;
        const ObjectId id = src.object;
        auto info = p_.info(id);
        auto fail = [&](std::string_view code, std::string msg) {
            std::vector<std::string> fields{gi.file};
            if (!gi.column.empty()) fields.push_back(gi.column);
            refuse(RoleGroup::GridInput, std::move(fields),
                   make_gw_error(ErrorCode::InvalidArgument, code, op_.program() + " " + what + ": " + msg));
        };
        if (!info) {
            fail(kMissingSource, "object " + id.to_string() + " is not in the project");
            return;
        }
        const std::string name = p_.name_of(id);
        GridInputExport ex;
        ex.slot = gi.slot;
        ex.field = gi.file;
        ex.file_name = gi.slot.substr(0, 30) + ".dat";
        ex.source = src;
        ex.kind = info->kind;
        ex.all_bands = gi.all_bands;
        ex.missing = gi.missing;
        std::vector<std::string> notes{"slot '" + gi.slot + "'"};
        // The geometry the file must have: the program's grid, or one layer of it (surface).
        std::optional<GridDef> target = out_.grid;
        bool surface = false;
        if (!gi.surface.empty()) {
            auto c = evaluate_condition(gi.surface, out_.values_json);
            surface = c && *c;
        }
        if (surface && target) {
            target->nz = 1;
            notes.push_back("one layer (" + std::to_string(target->nx) + " x " + std::to_string(target->ny) + ")");
        }
        std::optional<GridDef> geom;
        const std::vector<double>* values = nullptr;   // the selected values (NaN check), when in memory
        switch (info->kind) {
            case ObjectKind::Grid: {
                const Grid* g = p_.get(Ref<Grid>{id});
                if (!g || g->bands.empty()) {
                    fail(kMissingSource, "grid '" + name + "' has no band");
                    return;
                }
                geom = g->def;
                std::size_t k = 0;
                if (!src.band.empty()) {
                    auto bi = std::find(g->band_names.begin(), g->band_names.end(), src.band);
                    if (bi == g->band_names.end()) {
                        fail(kMissingSource, "grid '" + name + "' has no band '" + src.band + "'");
                        return;
                    }
                    k = static_cast<std::size_t>(bi - g->band_names.begin());
                }
                const std::string bname = k < g->band_names.size() ? g->band_names[k] : "band " + std::to_string(k + 1);
                if (gi.all_bands) {
                    notes.push_back("all " + std::to_string(g->bands.size()) + " band(s) of grid '" + name + "'");
                    for (const auto& b : g->bands)
                        if (!gi.missing && std::any_of(b.begin(), b.end(), [](double v) { return std::isnan(v); })) {
                            fail(kGridInputMissing, "grid '" + name + "' has nodes without a value; " + op_.program() +
                                                        " reads a value at every node");
                            return;
                        }
                } else {
                    ex.source.band = bname;
                    notes.push_back("band '" + bname + "'");
                    values = &g->bands[k];
                }
                break;
            }
            case ObjectKind::GridStack: {
                const GridStack* st = p_.get(Ref<GridStack>{id});
                if (!st) {
                    fail(kMissingSource, "GridStack '" + name + "' cannot be read");
                    return;
                }
                if (src.realization < 0 || src.realization >= st->realizations()) {
                    fail(kMissingSource, "GridStack '" + name + "' has " + std::to_string(st->realizations()) +
                                             " realization(s); realization " + std::to_string(src.realization + 1) +
                                             " was selected");
                    return;
                }
                geom = st->def();
                notes.push_back("realization " + std::to_string(src.realization + 1));
                break;
            }
            case ObjectKind::Dataset: {
                const Dataset* ds = p_.get(Ref<Dataset>{id});
                auto c = ds ? ds->column_index(src.band) : std::nullopt;
                if (!c) {
                    fail(kMissingSource, "dataset '" + name + "' has no column '" + src.band + "'");
                    return;
                }
                notes.push_back("column '" + src.band + "'");
                values = &ds->columns[*c].values;
                if (target) {   // rows are the nodes of the program's grid, in GSLIB order
                    const GridDef& g = *target;
                    if (static_cast<std::int64_t>(ds->row_count()) != g.cell_count()) {
                        fail(kGridInputGeometry, "dataset '" + name + "' has " + std::to_string(ds->row_count()) +
                                                     " rows; the grid (" + grid_text(g) + ") has " +
                                                     std::to_string(g.cell_count()) + " nodes");
                        return;
                    }
                    const auto cx = role_column(*ds, ColumnRole::X), cy = role_column(*ds, ColumnRole::Y),
                               cz = role_column(*ds, ColumnRole::Z);
                    for (std::int64_t n = 0; n < g.cell_count() && (cx || cy || cz); ++n) {
                        const std::int64_t ix = n % g.nx, iy = (n / g.nx) % g.ny, iz = n / (g.nx * g.ny);
                        const auto r = static_cast<std::size_t>(n);
                        const bool ok = (!cx || near(ds->columns[*cx].values[r], g.xmn + static_cast<double>(ix) * g.xsiz, 1e-6 * std::abs(g.xsiz))) &&
                                        (!cy || near(ds->columns[*cy].values[r], g.ymn + static_cast<double>(iy) * g.ysiz, 1e-6 * std::abs(g.ysiz))) &&
                                        (!cz || g.nz == 1 || near(ds->columns[*cz].values[r], g.zmn + static_cast<double>(iz) * g.zsiz, 1e-6 * std::abs(g.zsiz)));
                        if (!ok) {
                            fail(kGridInputGeometry, "row " + std::to_string(n + 1) + " of dataset '" + name +
                                                         "' is not at node " + std::to_string(n + 1) + " of the grid (" +
                                                         grid_text(g) + "); GSLIB reads the rows in grid order (x fastest)");
                            return;
                        }
                    }
                } else if (!has_grid_binding) {
                    fail(kGridInputGeometry, "a dataset gives no grid geometry; choose a Grid or GridStack");
                    return;
                }
                break;
            }
            default:
                fail(kMissingSource, "'" + name + "' is not a Grid, GridStack or Dataset");
                return;
        }
        if (geom) {
            if (has_grid_binding && !target) {
                fail(kGridInputGeometry, "the program's grid is not known; bind a grid definition");
                return;
            }
            if (target) {   // the grid binding, a bound GridStack (anneal, pfsim) or an earlier grid input
                if (!same_geometry(*geom, *target)) {
                    fail(kGridInputGeometry, "'" + name + "' is " + grid_text(*geom) + " but the program " +
                                                 (surface ? "reads one layer of " + grid_text(*target)
                                                          : "grid is " + grid_text(*target)) +
                                                 "; GSLIB reads the file node by node, so the geometries must match");
                    return;
                }
            } else {
                // Without a grid binding the object gives the geometry (postik, anneal, pfsim);
                // the program's own nx/ny/nz fields must agree with it.
                if (const auto& rb = op_.bindings.realizations; rb && rb->n) {
                    const std::int64_t n[3] = {geom->nx, geom->ny, geom->nz};
                    for (int a = 0; a < 3; ++a) {
                        const std::string& f = (*rb->n)[static_cast<std::size_t>(a)];
                        const json* v = out_.values_json.contains(f) ? &out_.values_json[f] : nullptr;
                        if (!v || !v->is_number() || v->get<double>() != static_cast<double>(n[a])) {
                            fail(kGridInputGeometry, "'" + name + "' is " + grid_text(*geom) + " but " + f + " = " +
                                                         (v ? v->dump() : std::string("?")) +
                                                         "; set nx, ny, nz to the object's size");
                            return;
                        }
                    }
                }
                out_.grid = *geom;
            }
        }
        if (values && !gi.missing && std::any_of(values->begin(), values->end(), [](double v) { return std::isnan(v); })) {
            const auto n = std::count_if(values->begin(), values->end(), [](double v) { return std::isnan(v); });
            fail(kGridInputMissing, std::to_string(n) + " of " + std::to_string(values->size()) + " node(s) of '" + name +
                                        "' have no value; " + op_.program() + " reads a value at every node");
            return;
        }
        const Revision rev = p_.revision_of(id);
        set_final(gi.file, json(ex.file_name), Role::GridInputFile, id, rev, notes);
        if (!gi.column.empty() && !gi.all_bands)
            set_final(gi.column, json(std::int64_t{1}), Role::GridInputColumn, id, rev, {});   // one column staged
        out_.grid_input_exports.push_back(std::move(ex));
    }

    // E18: an output the importers cannot read honestly is named in the warnings
    // (shown by the toolbox, recorded in RunRecord::notes) while its condition holds.
    void note_unimported(const UnimportedOutput& u) {
        if (!u.when.empty()) {
            auto c = evaluate_condition(u.when, out_.values_json);
            if (!c || !*c) return;
        }
        const json& v = out_.values_json;
        const std::string file = v.contains(u.field) && v[u.field].is_string() ? v[u.field].get<std::string>() : std::string();
        out_.warnings.push_back((file.empty() ? u.field : file + " (" + u.field + ")") +
                                " is not imported, it stays in the run directory: " + u.note);
    }

    // ---- outputs -------------------------------------------------------------------------------
    void bind_outputs() {
        std::set<std::string> done;
        int k = 0;
        for (const auto& o : op_.bindings.outputs) {
            ++k;
            if (!done.insert(o.field).second) continue;
            std::string cur = values_.contains(o.field) && values_[o.field].is_string()
                                  ? values_[o.field].get<std::string>()
                                  : std::string();
            std::string name = bare_name(cur);
            if (name.empty() || name.size() > kMaxParPath) name = op_.program() + "_" + std::to_string(k) + ".out";
            if (name.size() > kMaxParPath) name = name.substr(name.size() - kMaxParPath);
            set(o.field, json(name), Role::OutputFile, {}, 0, {"run directory"});
            const json& final_v = values_[o.field];
            out_.output_files.push_back(final_v.is_string() ? final_v.get<std::string>() : name);
        }
    }

    const Operation& op_;
    const BindingContext& ctx_;
    const Project& p_;
    const std::set<std::string>& pins_;
    json values_;
    BoundParameters out_;
    const Dataset* ds_ = nullptr;
    const WeightSet* weights_ = nullptr;
    std::optional<std::size_t> primary_;
    std::array<double, 3> shift_{0.0, 0.0, 0.0};
    std::size_t ncut_ = 0;
    std::vector<VariogramModel> search_models_;
    bool stack_count_ = false;
};

}  // namespace

std::string refusal_hint(std::string_view code, bool command_line) {
    if (code == conv::kSillNotNormalized)
        return command_line ? "use --sill-policy rescale (or as-is) to run with this model"
                            : "set Sill policy to Rescale (or As is) under Binding options to run with this model";
    if (code == conv::kErrorNugget)
        return command_line ? "use --fold-error-nugget to fold the error nugget into c0"
                            : "tick Fold error nugget under Binding options to fold it into c0";
    return {};
}

BindingContext BindingContext::from_active(const Project& p) {
    const ActiveSelection& a = p.active();
    BindingContext c;
    c.data = a.dataset;
    c.variables = a.variables;
    c.weight_set = a.weight_set;
    c.model = a.model;
    c.indicator_models = a.indicator_models;
    c.coregionalization = a.coregionalization;
    c.grid = a.grid;
    c.transform = a.transform;
    const ModellingSettings& st = p.settings();
    c.sill_policy = st.sill_policy;
    c.fold_error_nugget = st.fold_error_nugget;
    if (st.fixed_seed) c.seed = *st.fixed_seed;
    if (const auto stacks = p.list(ObjectKind::GridStack); !stacks.empty())
        c.realizations_input = Ref<GridStack>{stacks.back()};
    c.realizations_input_is_default = c.realizations_input.has_value();
    return c;
}

const FieldBinding* BoundParameters::binding(std::string_view field) const noexcept {
    for (const auto& b : bindings)
        if (b.field == field) return &b;
    return nullptr;
}

nlohmann::json BoundParameters::bindings_json() const {
    json j = json::object();
    for (const auto& b : bindings) {
        json e = json::object();
        e["role"] = std::string(role_name(b.role));
        e["source"] = b.source.is_null() ? std::string() : b.source.to_string();
        e["rev"] = b.rev;
        e["overridden"] = b.overridden;
        e["notes"] = b.notes;
        j[b.field] = std::move(e);
    }
    return j;
}

std::vector<std::string> BoundParameters::all_notes() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& b : bindings)
        for (const auto& n : b.notes)
            if ((n.rfind("approximation:", 0) == 0 || n.rfind("warning:", 0) == 0 || n.find("origin shift") != std::string::npos) &&
                seen.insert(n).second)
                out.push_back(b.field + ": " + n);
    for (const auto& w : warnings)
        if (seen.insert(w).second) out.push_back(w);
    return out;
}

Result<BoundParameters> Binder::bind(const Operation& op, const BindingContext& ctx, const Project& p,
                                     const nlohmann::json& user_values, const std::set<std::string>& overrides) const {
    BindRun run(op, ctx, p, overrides);
    return run.run(user_values);
}

Result<BoundParameters> Binder::bind(const Operation& op, const BindingContext& ctx, const Project& p,
                                     const QVariantMap& user_values, const std::set<std::string>& overrides) const {
    return bind(op, ctx, p, from_variant_map(user_values), overrides);
}

}  // namespace gw::gslib
