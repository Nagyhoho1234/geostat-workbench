// gw/gslib/roles.hpp — parsing and encoding of the "bindings" block, and the
// "when" condition evaluator (docs/schema-grammar.md §4–5).
#include "gw/gslib/roles.hpp"
#include "gw/model/number_text.hpp"

#include <cctype>
#include <charconv>
#include <cmath>
#include <set>
#include <string>
#include <utility>

namespace gw::gslib {
namespace {

using nlohmann::json;

constexpr std::string_view kBadBinding = "gw.gslib.bad_binding";
constexpr std::string_view kBadCondition = "gw.gslib.bad_condition";

Error bad(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadBinding, std::move(msg)); }

bool is_comment(const std::string& key) { return !key.empty() && key.front() == '_'; }

bool valid_field_name(const std::string& s) {
    if (s.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

// Rejects keys outside 'allowed' (comment keys "_…" are always accepted).
Result<void> check_keys(const json& obj, std::string_view where, std::initializer_list<std::string_view> allowed) {
    if (!obj.is_object()) return bad(std::string(where) + ": expected an object");
    for (const auto& [k, v] : obj.items()) {
        (void)v;
        if (is_comment(k)) continue;
        bool ok = false;
        for (auto a : allowed) ok = ok || k == a;
        if (!ok) return bad(std::string(where) + ": unknown key '" + k + "'");
    }
    return {};
}

Result<std::string> field(const json& obj, std::string_view where, const std::string& key) {
    const auto& v = obj.at(key);
    if (!v.is_string() || !valid_field_name(v.get<std::string>()))
        return bad(std::string(where) + "." + key + ": expected a field name");
    return v.get<std::string>();
}

template <std::size_t N>
Result<std::array<std::string, N>> fields_n(const json& obj, std::string_view where, const std::string& key) {
    const auto& v = obj.at(key);
    if (!v.is_array() || v.size() != N)
        return bad(std::string(where) + "." + key + ": expected " + std::to_string(N) + " field names");
    std::array<std::string, N> out;
    for (std::size_t i = 0; i < N; ++i) {
        if (!v[i].is_string() || !valid_field_name(v[i].get<std::string>()))
            return bad(std::string(where) + "." + key + ": expected field names");
        out[i] = v[i].get<std::string>();
    }
    return out;
}

// Assigns obj[key] (when present) to 'dst' as a field name.
Result<void> opt_field(const json& obj, std::string_view where, const std::string& key, std::string& dst) {
    if (!obj.contains(key)) return {};
    auto f = field(obj, where, key);
    if (!f) return f.error();
    dst = std::move(*f);
    return {};
}

Result<DataBinding> parse_data(const json& o) {
    if (auto r = check_keys(o, "data", {"file", "x", "y", "z", "variables", "weight", "secondary", "trim"}); !r)
        return r.error();
    DataBinding d;
    for (auto [key, dst] : {std::pair<const char*, std::string*>{"file", &d.file}, {"x", &d.x}, {"y", &d.y},
                            {"z", &d.z}, {"weight", &d.weight}, {"secondary", &d.secondary}})
        if (auto r = opt_field(o, "data", key, *dst); !r) return r.error();
    if (o.contains("variables")) {
        const auto& v = o.at("variables");
        if (!v.is_array() || v.empty()) return bad("data.variables: expected a non-empty array of field names");
        for (const auto& e : v) {
            if (!e.is_string() || !valid_field_name(e.get<std::string>()))
                return bad("data.variables: expected field names");
            d.variables.push_back(e.get<std::string>());
        }
    }
    if (o.contains("trim")) {
        auto t = fields_n<2>(o, "data", "trim");
        if (!t) return t.error();
        d.trim = *t;
    }
    return d;
}

Result<GridBinding> parse_grid(const json& o) {
    if (auto r = check_keys(o, "grid", {"x", "y", "z"}); !r) return r.error();
    GridBinding g;
    for (auto [key, dst] : {std::pair<const char*, std::optional<std::array<std::string, 3>>*>{"x", &g.x},
                            {"y", &g.y}, {"z", &g.z}}) {
        if (!o.contains(key)) continue;
        auto f = fields_n<3>(o, "grid", key);
        if (!f) return f.error();
        *dst = *f;
    }
    return g;
}

Result<VariogramBinding> parse_variogram(const json& o) {
    if (auto r = check_keys(o, "variogram",
                            {"shape", "nst", "nugget", "structures", "per_cutoff", "normalize_sill", "item_fields",
                             "secondary_structures", "secondary_nst", "secondary_nugget", "residual_structures",
                             "residual_nst", "residual_nugget"});
        !r)
        return r.error();
    VariogramBinding v;
    if (!o.contains("shape") || !o.at("shape").is_string()) return bad("variogram.shape is required");
    auto shape = shape_from_name(o.at("shape").get<std::string>());
    if (!shape) return bad("variogram.shape: unknown shape '" + o.at("shape").get<std::string>() + "'");
    v.shape = *shape;
    for (auto [key, dst] : {std::pair<const char*, std::string*>{"nst", &v.nst}, {"nugget", &v.nugget},
                            {"structures", &v.structures}, {"per_cutoff", &v.per_cutoff},
                            {"secondary_structures", &v.secondary_structures},
                            {"secondary_nst", &v.secondary_nst}, {"secondary_nugget", &v.secondary_nugget},
                            {"residual_structures", &v.residual_structures}, {"residual_nst", &v.residual_nst},
                            {"residual_nugget", &v.residual_nugget}})
        if (auto r = opt_field(o, "variogram", key, *dst); !r) return r.error();
    if (o.contains("normalize_sill")) {
        if (!o.at("normalize_sill").is_boolean()) return bad("variogram.normalize_sill: expected a boolean");
        v.normalize_sill = o.at("normalize_sill").get<bool>();
    }
    if (o.contains("item_fields")) {
        const auto& m = o.at("item_fields");
        if (!m.is_object()) return bad("variogram.item_fields: expected an object");
        static const std::set<std::string> canon = {"it", "cc", "ang1", "ang2", "ang3", "aa",
                                                    "aa1", "aa2", "ang", "a2"};
        for (const auto& [k, val] : m.items()) {
            if (!canon.contains(k)) return bad("variogram.item_fields: unknown item name '" + k + "'");
            if (!val.is_string() || !valid_field_name(val.get<std::string>()))
                return bad("variogram.item_fields." + k + ": expected a field name");
            v.item_fields[k] = val.get<std::string>();
        }
    }
    switch (v.shape) {
        case VariogramShape::Gslib3d2Line:
        case VariogramShape::Gslib2d1Line:
            if (v.nst.empty() || v.nugget.empty() || v.structures.empty())
                return bad("variogram: shape '" + std::string(shape_name(v.shape)) +
                           "' needs nst, nugget and structures");
            break;
        case VariogramShape::IndicatorNested:
            if (v.per_cutoff.empty() || v.nst.empty() || v.nugget.empty() || v.structures.empty())
                return bad("variogram: shape 'indicator-nested' needs per_cutoff, nst, nugget and structures");
            break;
        case VariogramShape::CoregFixed:
            if (v.secondary_structures.empty() || v.secondary_nst.empty() || v.secondary_nugget.empty() ||
                v.residual_structures.empty() || v.residual_nst.empty() || v.residual_nugget.empty())
                return bad("variogram: shape 'coreg-fixed' needs the secondary_* and residual_* keys");
            break;
    }
    return v;
}

Result<SearchBinding> parse_search(const json& o) {
    if (auto r = check_keys(o, "search", {"radii", "angles", "from"}); !r) return r.error();
    SearchBinding s;
    if (o.contains("radii")) {
        auto f = fields_n<3>(o, "search", "radii");
        if (!f) return f.error();
        s.radii = *f;
    }
    if (o.contains("angles")) {
        auto f = fields_n<3>(o, "search", "angles");
        if (!f) return f.error();
        s.angles = *f;
    }
    if (o.contains("from")) {
        const auto& f = o.at("from");
        auto src = f.is_string() ? search_source_from_name(f.get<std::string>()) : std::nullopt;
        if (!src) return bad("search.from: expected \"variogram-major-structure\" or \"session\"");
        s.from = *src;
    }
    return s;
}

Result<RealizationsBinding> parse_realizations(const json& o) {
    if (auto r = check_keys(o, "realizations", {"file", "n", "column", "cells", "explicit"}); !r) return r.error();
    RealizationsBinding rb;
    if (auto r = opt_field(o, "realizations", "file", rb.file); !r) return r.error();
    if (rb.file.empty()) return bad("realizations: 'file' is required");
    if (o.contains("n")) {
        auto f = fields_n<3>(o, "realizations", "n");
        if (!f) return f.error();
        rb.n = *f;
    }
    if (auto r = opt_field(o, "realizations", "column", rb.column); !r) return r.error();
    if (auto r = opt_field(o, "realizations", "cells", rb.cells); !r) return r.error();
    if (o.contains("explicit")) {
        if (!o.at("explicit").is_boolean()) return bad("realizations.explicit: expected a boolean");
        rb.explicit_only = o.at("explicit").get<bool>();
    }
    return rb;
}

// M5: one gridded input (docs/schema-grammar.md section 5.3).
Result<GridInputBinding> parse_grid_input(const json& o) {
    if (auto r = check_keys(o, "grid_inputs[]", {"slot", "file", "column", "when", "all_bands", "missing", "label", "surface"});
        !r)
        return r.error();
    GridInputBinding g;
    if (!o.contains("slot") || !o.at("slot").is_string()) return bad("grid_inputs[]: 'slot' is required");
    g.slot = o.at("slot").get<std::string>();
    bool slot_ok = !g.slot.empty() && std::islower(static_cast<unsigned char>(g.slot[0]));
    for (char c : g.slot)
        slot_ok = slot_ok && (std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '_');
    if (!slot_ok) return bad("grid_inputs[].slot: expected [a-z][a-z0-9_]*");
    if (auto r = opt_field(o, "grid_inputs[]", "file", g.file); !r) return r.error();
    if (g.file.empty()) return bad("grid_inputs[]: 'file' is required");
    if (auto r = opt_field(o, "grid_inputs[]", "column", g.column); !r) return r.error();
    if (o.contains("when")) {
        if (!o.at("when").is_string()) return bad("grid_inputs[].when: expected a string");
        g.when = o.at("when").get<std::string>();
        json probe = json::object();
        auto r = evaluate_condition(g.when, probe);
        if (!r && detail_code(r.error()) == kBadCondition) return r.error();
    }
    if (o.contains("all_bands")) {
        if (!o.at("all_bands").is_boolean()) return bad("grid_inputs[].all_bands: expected a boolean");
        g.all_bands = o.at("all_bands").get<bool>();
    }
    if (o.contains("missing")) {
        if (!o.at("missing").is_number()) return bad("grid_inputs[].missing: expected a number");
        g.missing = o.at("missing").get<double>();
    }
    if (o.contains("label")) {
        if (!o.at("label").is_string()) return bad("grid_inputs[].label: expected a string");
        g.label = o.at("label").get<std::string>();
    }
    if (o.contains("surface")) {
        if (!o.at("surface").is_string()) return bad("grid_inputs[].surface: expected a string");
        g.surface = o.at("surface").get<std::string>();
        json probe = json::object();
        auto r = evaluate_condition(g.surface, probe);
        if (!r && detail_code(r.error()) == kBadCondition) return r.error();
    }
    return g;
}

Result<TransformBinding> parse_transform(const json& o) {
    if (auto r = check_keys(o, "transform", {"flag", "table_file", "tails"}); !r) return r.error();
    TransformBinding t;
    if (auto r = opt_field(o, "transform", "flag", t.flag); !r) return r.error();
    if (auto r = opt_field(o, "transform", "table_file", t.table_file); !r) return r.error();
    if (o.contains("tails")) {
        auto f = fields_n<6>(o, "transform", "tails");
        if (!f) return f.error();
        t.tails = *f;
    }
    return t;
}

Result<CutoffBinding> parse_cutoffs(const json& o) {
    if (auto r = check_keys(o, "cutoffs", {"count", "thresholds", "cdf", "categorical"}); !r) return r.error();
    CutoffBinding c;
    if (!o.contains("thresholds")) return bad("cutoffs.thresholds is required");
    if (auto r = opt_field(o, "cutoffs", "thresholds", c.thresholds); !r) return r.error();
    if (auto r = opt_field(o, "cutoffs", "count", c.count); !r) return r.error();
    if (auto r = opt_field(o, "cutoffs", "cdf", c.cdf); !r) return r.error();
    if (auto r = opt_field(o, "cutoffs", "categorical", c.categorical); !r) return r.error();
    return c;
}

Result<OutputBinding> parse_output(const json& o) {
    if (auto r = check_keys(o, "outputs[]",
                            {"field", "kind", "grid", "count", "unest", "back_transformed", "when", "bands", "headerless",
                             "stratigraphic_z", "snapshots"});
        !r)
        return r.error();
    OutputBinding out;
    if (!o.contains("field") || !o.contains("kind")) return bad("outputs[]: 'field' and 'kind' are required");
    if (auto r = opt_field(o, "outputs[]", "field", out.field); !r) return r.error();
    const auto& k = o.at("kind");
    auto kind = k.is_string() ? output_kind_from_name(k.get<std::string>()) : std::nullopt;
    if (!kind) return bad("outputs[].kind: unknown output kind");
    out.kind = *kind;
    if (o.contains("grid")) {
        if (!o.at("grid").is_string() || o.at("grid").get<std::string>() != "grid")
            return bad("outputs[].grid: the only value is \"grid\"");
        out.grid = "grid";
    }
    if (auto r = opt_field(o, "outputs[]", "count", out.count); !r) return r.error();
    if (o.contains("unest")) {
        if (!o.at("unest").is_number()) return bad("outputs[].unest: expected a number");
        out.unest = o.at("unest").get<double>();
    }
    if (o.contains("back_transformed")) {
        if (!o.at("back_transformed").is_boolean()) return bad("outputs[].back_transformed: expected a boolean");
        out.back_transformed = o.at("back_transformed").get<bool>();
    }
    if (o.contains("bands")) {
        const auto& bj = o.at("bands");
        if (!bj.is_array()) return bad("outputs[].bands: expected an array of names");
        for (const auto& n : bj) {
            if (!n.is_string() || n.get<std::string>().empty()) return bad("outputs[].bands: expected non-empty names");
            out.bands.push_back(n.get<std::string>());
        }
        if (out.kind != OutputKind::Grid) return bad("outputs[].bands: only for kind 'grid'");
    }
    if (o.contains("when")) {
        if (!o.at("when").is_string()) return bad("outputs[].when: expected a string");
        out.when = o.at("when").get<std::string>();
        // Syntax check now, against an empty value set (unknown fields are a
        // separate, value-time error).
        json probe = json::object();
        auto r = evaluate_condition(out.when, probe);
        if (!r && detail_code(r.error()) == kBadCondition) return r.error();
    }
    if (out.kind == OutputKind::Realizations && (out.grid.empty() || out.count.empty()))
        return bad("outputs[]: kind 'realizations' needs 'grid' and 'count'");
    // E18: dual3d (headerless grid), fluvsim (stratigraphic Z), anneal (snapshots).
    if (o.contains("headerless")) {
        if (!o.at("headerless").is_boolean()) return bad("outputs[].headerless: expected a boolean");
        out.headerless = o.at("headerless").get<bool>();
        if (out.headerless && (out.kind != OutputKind::Grid || out.grid.empty()))
            return bad("outputs[].headerless: only for kind 'grid' with \"grid\": \"grid\"");
    }
    if (auto r = opt_field(o, "outputs[]", "stratigraphic_z", out.stratigraphic_z); !r) return r.error();
    if (!out.stratigraphic_z.empty() && out.kind != OutputKind::Realizations)
        return bad("outputs[].stratigraphic_z: only for kind 'realizations'");
    if (o.contains("snapshots")) {
        const auto& sj = o.at("snapshots");
        if (auto r = check_keys(sj, "outputs[].snapshots", {"interval", "iterations"}); !r) return r.error();
        if (!sj.contains("interval") || !sj.contains("iterations"))
            return bad("outputs[].snapshots: 'interval' and 'iterations' are required");
        OutputBinding::Snapshots s;
        if (auto r = opt_field(sj, "outputs[].snapshots", "interval", s.interval); !r) return r.error();
        if (auto r = opt_field(sj, "outputs[].snapshots", "iterations", s.iterations); !r) return r.error();
        if (out.kind != OutputKind::Realizations) return bad("outputs[].snapshots: only for kind 'realizations'");
        if (!out.stratigraphic_z.empty()) return bad("outputs[]: 'snapshots' and 'stratigraphic_z' do not combine");
        out.snapshots = std::move(s);
    }
    return out;
}

// ---- condition parser -------------------------------------------------------------------
struct CondParser {
    std::string_view s;
    std::size_t i = 0;
    void ws() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }
    bool eof() {
        ws();
        return i >= s.size();
    }
};

Error bad_cond(std::string_view when, std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, kBadCondition, "'" + std::string(when) + "': " + std::move(msg));
}

}  // namespace

Result<OperationBindings> parse_bindings(const nlohmann::json& j) {
    if (auto r = check_keys(j, "bindings",
                            {"data", "grid", "variogram", "search", "transform", "seed", "count", "cutoffs", "realizations",
                             "grid_inputs", "outputs", "unimported"});
        !r)
        return r.error();
    OperationBindings b;
    if (j.contains("data")) {
        auto d = parse_data(j.at("data"));
        if (!d) return d.error();
        b.data = std::move(*d);
    }
    if (j.contains("grid")) {
        auto g = parse_grid(j.at("grid"));
        if (!g) return g.error();
        b.grid = std::move(*g);
    }
    if (j.contains("variogram")) {
        auto v = parse_variogram(j.at("variogram"));
        if (!v) return v.error();
        b.variogram = std::move(*v);
    }
    if (j.contains("search")) {
        auto s = parse_search(j.at("search"));
        if (!s) return s.error();
        b.search = std::move(*s);
    }
    if (j.contains("transform")) {
        auto t = parse_transform(j.at("transform"));
        if (!t) return t.error();
        b.transform = std::move(*t);
    }
    if (auto r = opt_field(j, "bindings", "seed", b.seed); !r) return r.error();
    if (auto r = opt_field(j, "bindings", "count", b.count); !r) return r.error();
    if (j.contains("cutoffs")) {
        auto c = parse_cutoffs(j.at("cutoffs"));
        if (!c) return c.error();
        b.cutoffs = std::move(*c);
    }
    if (j.contains("realizations")) {
        auto r = parse_realizations(j.at("realizations"));
        if (!r) return r.error();
        b.realizations = std::move(*r);
    }
    if (j.contains("grid_inputs")) {
        const auto& arr = j.at("grid_inputs");
        if (!arr.is_array()) return bad("grid_inputs: expected an array");
        std::set<std::string> slots;
        for (const auto& o : arr) {
            auto gi = parse_grid_input(o);
            if (!gi) return gi.error();
            if (!slots.insert(gi->slot).second) return bad("grid_inputs: duplicate slot '" + gi->slot + "'");
            b.grid_inputs.push_back(std::move(*gi));
        }
    }
    if (j.contains("outputs")) {
        const auto& arr = j.at("outputs");
        if (!arr.is_array()) return bad("outputs: expected an array");
        for (const auto& o : arr) {
            auto ob = parse_output(o);
            if (!ob) return ob.error();
            b.outputs.push_back(std::move(*ob));
        }
    }
    if (j.contains("unimported")) {   // E18: output files left in the run directory, with the reason
        const auto& arr = j.at("unimported");
        if (!arr.is_array()) return bad("unimported: expected an array");
        for (const auto& o : arr) {
            if (auto r = check_keys(o, "unimported[]", {"field", "when", "note"}); !r) return r.error();
            UnimportedOutput u;
            if (!o.contains("field") || !o.contains("note")) return bad("unimported[]: 'field' and 'note' are required");
            if (auto r = opt_field(o, "unimported[]", "field", u.field); !r) return r.error();
            if (!o.at("note").is_string() || o.at("note").get<std::string>().empty())
                return bad("unimported[].note: expected a non-empty string");
            u.note = o.at("note").get<std::string>();
            if (o.contains("when")) {
                if (!o.at("when").is_string()) return bad("unimported[].when: expected a string");
                u.when = o.at("when").get<std::string>();
                json probe = json::object();
                auto c = evaluate_condition(u.when, probe);
                if (!c && detail_code(c.error()) == kBadCondition) return c.error();
            }
            b.unimported.push_back(std::move(u));
        }
    }
    return b;
}

nlohmann::json encode_bindings(const OperationBindings& b) {
    json j = json::object();
    if (b.data) {
        json d = json::object();
        const auto& s = *b.data;
        if (!s.file.empty()) d["file"] = s.file;
        if (!s.x.empty()) d["x"] = s.x;
        if (!s.y.empty()) d["y"] = s.y;
        if (!s.z.empty()) d["z"] = s.z;
        if (!s.variables.empty()) d["variables"] = s.variables;
        if (!s.weight.empty()) d["weight"] = s.weight;
        if (!s.secondary.empty()) d["secondary"] = s.secondary;
        if (s.trim) d["trim"] = *s.trim;
        j["data"] = std::move(d);
    }
    if (b.grid) {
        json g = json::object();
        if (b.grid->x) g["x"] = *b.grid->x;
        if (b.grid->y) g["y"] = *b.grid->y;
        if (b.grid->z) g["z"] = *b.grid->z;
        j["grid"] = std::move(g);
    }
    if (b.variogram) {
        const auto& v = *b.variogram;
        json o = json::object();
        o["shape"] = std::string(shape_name(v.shape));
        auto put = [&](const char* k, const std::string& val) {
            if (!val.empty()) o[k] = val;
        };
        put("nst", v.nst);
        put("nugget", v.nugget);
        put("structures", v.structures);
        put("per_cutoff", v.per_cutoff);
        if (v.normalize_sill) o["normalize_sill"] = true;
        if (!v.item_fields.empty()) o["item_fields"] = v.item_fields;
        put("secondary_structures", v.secondary_structures);
        put("secondary_nst", v.secondary_nst);
        put("secondary_nugget", v.secondary_nugget);
        put("residual_structures", v.residual_structures);
        put("residual_nst", v.residual_nst);
        put("residual_nugget", v.residual_nugget);
        j["variogram"] = std::move(o);
    }
    if (b.search) {
        json s = json::object();
        if (b.search->radii) s["radii"] = *b.search->radii;
        if (b.search->angles) s["angles"] = *b.search->angles;
        s["from"] = std::string(search_source_name(b.search->from));
        j["search"] = std::move(s);
    }
    if (b.transform) {
        json t = json::object();
        if (!b.transform->flag.empty()) t["flag"] = b.transform->flag;
        if (!b.transform->table_file.empty()) t["table_file"] = b.transform->table_file;
        if (b.transform->tails) t["tails"] = *b.transform->tails;
        j["transform"] = std::move(t);
    }
    if (!b.seed.empty()) j["seed"] = b.seed;
    if (!b.count.empty()) j["count"] = b.count;
    if (b.cutoffs) {
        json c = json::object();
        if (!b.cutoffs->count.empty()) c["count"] = b.cutoffs->count;
        c["thresholds"] = b.cutoffs->thresholds;
        if (!b.cutoffs->cdf.empty()) c["cdf"] = b.cutoffs->cdf;
        if (!b.cutoffs->categorical.empty()) c["categorical"] = b.cutoffs->categorical;
        j["cutoffs"] = std::move(c);
    }
    if (b.realizations) {
        json r = json::object();
        r["file"] = b.realizations->file;
        if (b.realizations->n) r["n"] = *b.realizations->n;
        if (!b.realizations->column.empty()) r["column"] = b.realizations->column;
        if (!b.realizations->cells.empty()) r["cells"] = b.realizations->cells;
        if (b.realizations->explicit_only) r["explicit"] = true;
        j["realizations"] = std::move(r);
    }
    if (!b.grid_inputs.empty()) {
        json arr = json::array();
        for (const auto& g : b.grid_inputs) {
            json e = json::object();
            e["slot"] = g.slot;
            e["file"] = g.file;
            if (!g.column.empty()) e["column"] = g.column;
            if (!g.when.empty()) e["when"] = g.when;
            if (g.all_bands) e["all_bands"] = true;
            if (g.missing) e["missing"] = *g.missing;
            if (!g.label.empty()) e["label"] = g.label;
            if (!g.surface.empty()) e["surface"] = g.surface;
            arr.push_back(std::move(e));
        }
        j["grid_inputs"] = std::move(arr);
    }
    if (!b.outputs.empty()) {
        json arr = json::array();
        for (const auto& o : b.outputs) {
            json e = json::object();
            e["field"] = o.field;
            e["kind"] = std::string(output_kind_name(o.kind));
            if (!o.grid.empty()) e["grid"] = o.grid;
            if (!o.count.empty()) e["count"] = o.count;
            if (o.unest) e["unest"] = *o.unest;
            if (o.back_transformed) e["back_transformed"] = true;
            if (!o.when.empty()) e["when"] = o.when;
            if (!o.bands.empty()) e["bands"] = o.bands;
            if (o.headerless) e["headerless"] = true;
            if (!o.stratigraphic_z.empty()) e["stratigraphic_z"] = o.stratigraphic_z;
            if (o.snapshots)
                e["snapshots"] = json{{"interval", o.snapshots->interval}, {"iterations", o.snapshots->iterations}};
            arr.push_back(std::move(e));
        }
        j["outputs"] = std::move(arr);
    }
    if (!b.unimported.empty()) {
        json arr = json::array();
        for (const auto& u : b.unimported) {
            json e = json{{"field", u.field}, {"note", u.note}};
            if (!u.when.empty()) e["when"] = u.when;
            arr.push_back(std::move(e));
        }
        j["unimported"] = std::move(arr);
    }
    return j;
}

Result<bool> evaluate_condition(std::string_view when, const nlohmann::json& values) {
    CondParser p{when};
    if (p.eof()) return true;
    bool result = true;
    bool unknown_field = false;
    std::string unknown_name;
    for (;;) {
        // field
        p.ws();
        const std::size_t f0 = p.i;
        if (p.i < p.s.size() && (std::isalpha(static_cast<unsigned char>(p.s[p.i])) || p.s[p.i] == '_')) {
            while (p.i < p.s.size() && (std::isalnum(static_cast<unsigned char>(p.s[p.i])) || p.s[p.i] == '_'))
                ++p.i;
        }
        if (p.i == f0) return bad_cond(when, "expected a field name at position " + std::to_string(f0));
        const std::string name(p.s.substr(f0, p.i - f0));
        // operator
        p.ws();
        std::string op;
        if (p.i + 1 < p.s.size()) {
            const std::string two(p.s.substr(p.i, 2));
            if (two == "==" || two == "!=" || two == "<=" || two == ">=") op = two;
        }
        if (op.empty() && p.i < p.s.size() && (p.s[p.i] == '<' || p.s[p.i] == '>')) op = std::string(1, p.s[p.i]);
        if (op.empty()) return bad_cond(when, "expected a comparison operator after '" + name + "'");
        p.i += op.size();
        // number
        p.ws();
        const std::size_t n0 = p.i;
        while (p.i < p.s.size() && (std::isdigit(static_cast<unsigned char>(p.s[p.i])) || p.s[p.i] == '.' ||
                                    p.s[p.i] == '-' || p.s[p.i] == '+' || p.s[p.i] == 'e' || p.s[p.i] == 'E'))
            ++p.i;
        double rhs = 0.0;
        const auto token = p.s.substr(n0, p.i - n0);
        const auto conv = gw::text::from_chars(token.data(), token.data() + token.size(), rhs);
        if (token.empty() || conv.ec != std::errc{} || conv.ptr != token.data() + token.size())
            return bad_cond(when, "expected a number after '" + name + " " + op + "'");
        // value lookup
        double lhs = 0.0;
        if (!values.is_object() || !values.contains(name) || !values.at(name).is_number()) {
            if (!unknown_field) {
                unknown_field = true;
                unknown_name = name;
            }
        } else {
            lhs = values.at(name).get<double>();
            bool c = false;
            if (op == "==") c = lhs == rhs;
            else if (op == "!=") c = lhs != rhs;
            else if (op == "<") c = lhs < rhs;
            else if (op == "<=") c = lhs <= rhs;
            else if (op == ">") c = lhs > rhs;
            else c = lhs >= rhs;
            result = result && c;
        }
        // && or end
        if (p.eof()) break;
        if (p.s.substr(p.i, 2) != "&&") return bad_cond(when, "expected '&&' at position " + std::to_string(p.i));
        p.i += 2;
    }
    if (unknown_field)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.unknown_field",
                             "condition '" + std::string(when) + "' names '" + unknown_name +
                                 "', which has no numeric value");
    return result;
}

}  // namespace gw::gslib
