#include "gw/gslib/rerun.hpp"

#include <algorithm>
#include <cstdlib>

namespace gw::gslib {

namespace {

using nlohmann::json;

std::string bare(const std::string& v) {
    const auto slash = v.find_last_of("/\\");
    return slash == std::string::npos ? v : v.substr(slash + 1);
}

// "column 'NAME'" / "weight set 'NAME'" → NAME.
std::optional<std::string> quoted_after(const json& notes, std::string_view prefix) {
    if (!notes.is_array()) return std::nullopt;
    for (const auto& n : notes) {
        if (!n.is_string()) continue;
        const std::string s = n.get<std::string>();
        if (s.rfind(prefix, 0) != 0) continue;
        // The prefix ends with the opening quote; the name runs to the last quote.
        const auto a = prefix.size();
        const auto b = s.rfind('\'');
        if (b != std::string::npos && b >= a) return s.substr(a, b - a);
    }
    return std::nullopt;
}

const json* binding_of(const RunRecord& rec, const std::string& field) {
    if (field.empty() || !rec.bindings.is_object()) return nullptr;
    auto it = rec.bindings.find(field);
    return it == rec.bindings.end() ? nullptr : &*it;
}

}  // namespace

RerunBinding rerun_binding(const Project& p, const RunRecord& rec, const Operation& op) {
    RerunBinding out;
    BindingContext& c = out.context;
    std::set<ObjectId> seen_missing;
    if (rec.bindings.is_object()) {
        for (const auto& [field, b] : rec.bindings.items()) {
            if (!b.is_object()) continue;
            if (b.value("overridden", false)) out.pins.insert(field);
            const std::string src = b.value("source", std::string());
            if (src.empty()) continue;
            auto id = ObjectId::parse(src);
            if (!id) continue;
            auto info = p.info(*id);
            if (!info) {
                if (seen_missing.insert(*id).second) out.missing.push_back(*id);
                continue;
            }
            // M5: a grid input names its slot by its file field; band / realization /
            // column come from the notes (docs/schema-grammar.md §5.3).
            const std::string role = b.value("role", std::string());
            if (role == role_name(Role::GridInputColumn)) continue;
            if (role == role_name(Role::GridInputFile)) {
                for (const auto& gi : op.bindings.grid_inputs) {
                    if (gi.file != field) continue;
                    GridInputSource gs;
                    gs.object = *id;
                    const json notes = b.value("notes", json::array());
                    if (auto band = quoted_after(notes, "band '")) gs.band = *band;
                    else if (auto col = quoted_after(notes, "column '")) gs.band = *col;
                    for (const auto& n : notes)
                        if (n.is_string() && n.get<std::string>().rfind("realization ", 0) == 0)
                            gs.realization = std::max<std::int64_t>(0, std::atoll(n.get<std::string>().c_str() + 12) - 1);
                    c.grid_inputs[gi.slot] = std::move(gs);
                }
                continue;
            }
            switch (info->kind) {
                case ObjectKind::Dataset: c.data = Ref<Dataset>{*id}; break;
                case ObjectKind::VariogramModel: c.model = Ref<VariogramModel>{*id}; break;
                case ObjectKind::IndicatorModelSet: c.indicator_models = Ref<IndicatorModelSet>{*id}; break;
                case ObjectKind::CoregionalizationModel: c.coregionalization = Ref<CoregionalizationModel>{*id}; break;
                case ObjectKind::GridDef: c.grid = Ref<GridDef>{*id}; break;
                case ObjectKind::TransformTable: c.transform = Ref<TransformTable>{*id}; break;
                // GN-11: postsim/postsim2/gam re-runs re-export their realizations.
                case ObjectKind::GridStack: c.realizations_input = Ref<GridStack>{*id}; break;
                default: break;
            }
        }
    }
    if (const auto& db = op.bindings.data) {
        for (const auto& f : db->variables)
            if (const json* b = binding_of(rec, f))
                if (auto name = quoted_after(b->value("notes", json::array()), "column '")) c.variables.push_back(*name);
        if (const json* b = binding_of(rec, db->weight))
            c.weight_set = quoted_after(b->value("notes", json::array()), "weight set '");
        if (!db->secondary.empty() && c.data && rec.parameters.contains(db->secondary))
            if (const Dataset* ds = p.get(*c.data)) {
                const json& v = rec.parameters[db->secondary];
                if (v.is_number_integer()) {
                    const auto k = v.get<std::int64_t>();
                    if (k >= 1 && k <= static_cast<std::int64_t>(ds->columns.size()))
                        c.secondary = ds->columns[static_cast<std::size_t>(k - 1)].name;
                }
            }
    }
    if (!op.bindings.seed.empty() && !rec.seeds.empty()) c.seed = rec.seeds.front();
    for (const auto& n : rec.notes) {
        const auto at = n.find(kBindingOptionNote);
        if (at == std::string::npos) continue;
        const std::string opt = n.substr(at + kBindingOptionNote.size());
        if (opt.rfind("sill policy ", 0) == 0) {
            if (auto s = sill_policy_from_name(opt.substr(12))) c.sill_policy = *s;
        } else if (opt == "fold error nugget") {
            c.fold_error_nugget = true;
        }
    }

    out.values = rec.parameters.is_object() ? rec.parameters : json::object();
    // Input files were copied into the run directory under bare names; take the
    // original path from the parameter set when it still names that file.
    if (rec.parameter_set)
        if (const auto* ps = p.get(Ref<ParameterSet>{*rec.parameter_set}))
            for (auto& [k, v] : out.values.items()) {
                if (!v.is_string() || !ps->values.contains(k) || !ps->values[k].is_string()) continue;
                const std::string orig = ps->values[k].get<std::string>();
                if (orig != v.get<std::string>() && bare(orig) == v.get<std::string>()) v = orig;
            }
    return out;
}

Result<PreparedRun> prepare_rerun(Project& p, ObjectId run, const Operation& op, const RunOrchestrator& orch) {
    const RunRecord* rec = p.get(Ref<RunRecord>{run});
    if (!rec) return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.unknown_run", "no such run record");
    if (rec->backend != RunRecord::Backend::Gslib)
        return make_gw_error(ErrorCode::InvalidArgument, kNativeOperation, rec->operation + " is not a GSLIB run");
    RerunBinding rb = rerun_binding(p, *rec, op);
    if (!rb.missing.empty())
        return make_gw_error(ErrorCode::InvalidArgument, kRerunInputRemoved,
                             "an input of the run was removed from the project (" + rb.missing.front().to_string() + ")");
    std::vector<ObjectId> outputs;
    for (ObjectId id : rec->outputs)
        if (p.contains(id)) outputs.push_back(id);
    const std::optional<ObjectId> ps = rec->parameter_set;
    Binder binder;
    auto bound = binder.bind(op, rb.context, p, rb.values, rb.pins);
    if (!bound) return bound.error();
    auto prep = orch.prepare(p, op, *bound, ps);
    if (!prep) return prep.error();
    prep->replace_outputs = std::move(outputs);
    return prep;
}

}  // namespace gw::gslib
