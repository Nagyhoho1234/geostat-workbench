// gw/gslib/operation.hpp — schema loading, value completion, .par text.
#include "gw/gslib/operation.hpp"
#include "gw/model/number_text.hpp"

#include "core/ConfigManager.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QString>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <map>
#include <set>

#ifndef GW_SOURCE_SCHEMAS_DIR
#define GW_SOURCE_SCHEMAS_DIR ""
#endif

namespace gw::gslib {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

std::string str(const QString& s) { return s.toStdString(); }
QString qstr(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

Error bad_values(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadValues, std::move(msg)); }

json default_of(const ParameterField& f) {
    const QVariant& v = f.defaultValue;
    switch (f.type) {
        case FieldType::Int:
            return v.isValid() ? json(static_cast<std::int64_t>(v.toLongLong())) : json(0);
        case FieldType::Float:
            return v.isValid() ? json(v.toDouble()) : json(0.0);
        case FieldType::String:
        case FieldType::FilePath:
            return v.isValid() ? json(str(v.toString())) : json("");
    }
    return json();
}

std::map<std::string, const ParameterField*> index_fields(const QVector<ParameterField>& fields) {
    std::map<std::string, const ParameterField*> m;
    for (const auto& f : fields) m[str(f.name)] = &f;
    return m;
}

std::optional<double> numeric(const json& v) {
    if (v.is_number()) return v.get<double>();
    if (v.is_string()) {
        const auto s = v.get<std::string>();
        double d = 0;
        const auto r = gw::text::from_chars(s.data(), s.data() + s.size(), d);
        if (r.ec == std::errc{} && r.ptr == s.data() + s.size()) return d;
    }
    return std::nullopt;
}

json coerce(const ParameterField& f, const json& v) {
    switch (f.type) {
        case FieldType::Int: {
            auto d = numeric(v);
            return d ? json(static_cast<std::int64_t>(std::llround(*d))) : default_of(f);
        }
        case FieldType::Float: {
            auto d = numeric(v);
            return d ? json(*d) : default_of(f);
        }
        case FieldType::String:
        case FieldType::FilePath:
            if (v.is_string()) return v;
            if (v.is_number_integer()) return json(std::to_string(v.get<std::int64_t>()));
            if (v.is_number()) return json(std::to_string(v.get<double>()));
            return default_of(f);
    }
    return v;
}

json default_item(const QVector<ParameterField>& fields, const QVector<SequenceEntry>& seq);

// Completes 'scope' in place against a sequence whose fields are 'fields'.
Result<void> complete_scope(const QVector<SequenceEntry>& seq, const QVector<ParameterField>& fields, json& scope,
                            bool fill_from_defaults_only) {
    const auto idx = index_fields(fields);
    for (const auto& e : seq) {
        switch (e.kind) {
            case SequenceKind::Line:
                for (const auto& qn : e.lineFields) {
                    const std::string n = str(qn);
                    auto it = idx.find(n);
                    if (it == idx.end()) return bad_values("sequence names unknown field '" + n + "'");
                    if (!scope.contains(n) || fill_from_defaults_only) scope[n] = default_of(*it->second);
                    else scope[n] = coerce(*it->second, scope[n]);
                }
                break;
            case SequenceKind::CountedList: {
                const std::string name = str(e.countedListName), cf = str(e.countField);
                auto cnt = scope.contains(cf) ? numeric(scope[cf]) : std::nullopt;
                const auto n = cnt && *cnt > 0 ? static_cast<std::size_t>(std::llround(*cnt)) : std::size_t{0};
                json arr = scope.contains(name) && scope[name].is_array() ? scope[name] : json::array();
                const bool is_int = e.itemType == FieldType::Int;
                json pad = arr.empty() ? (is_int ? json(0) : json(0.0)) : arr.back();
                while (arr.size() < n) arr.push_back(pad);
                while (arr.size() > n) arr.erase(arr.size() - 1);
                for (auto& v : arr) {
                    auto d = numeric(v);
                    if (e.itemType == FieldType::Int) v = d ? json(static_cast<std::int64_t>(std::llround(*d))) : json(0);
                    else if (e.itemType == FieldType::Float) v = d ? json(*d) : json(0.0);
                }
                scope[name] = std::move(arr);
                break;
            }
            case SequenceKind::RepeatGroup: {
                const std::string name = str(e.repeatGroupName), cf = str(e.countField);
                auto cnt = scope.contains(cf) ? numeric(scope[cf]) : std::nullopt;
                const auto n = cnt && *cnt > 0 ? static_cast<std::size_t>(std::llround(*cnt)) : std::size_t{0};
                const auto child_seq = effectiveItemSequence(e);
                json arr = scope.contains(name) && scope[name].is_array() && !fill_from_defaults_only
                               ? scope[name]
                               : json::array();
                while (arr.size() < n)
                    arr.push_back(arr.empty() ? default_item(e.itemFields, child_seq) : arr.back());
                while (arr.size() > n) arr.erase(arr.size() - 1);
                for (auto& item : arr) {
                    if (!item.is_object()) item = default_item(e.itemFields, child_seq);
                    if (auto r = complete_scope(child_seq, e.itemFields, item, false); !r) return r;
                }
                scope[name] = std::move(arr);
                break;
            }
        }
    }
    return {};
}

json default_item(const QVector<ParameterField>& fields, const QVector<SequenceEntry>& seq) {
    json item = json::object();
    (void)complete_scope(seq, fields, item, true);
    return item;
}

// ---- .par text -----------------------------------------------------------------------------
// N-18: locale-independent (gw/model/number_text.hpp); GSLIB cannot read "0,5".
std::string fmt_float(double v) { return text::format_number(v, 9); }

std::string format_value(FieldType t, const json& v) {
    switch (t) {
        case FieldType::Int: {
            auto d = numeric(v);
            return std::to_string(d ? std::llround(*d) : 0LL);
        }
        case FieldType::Float: {
            auto d = numeric(v);
            return fmt_float(d ? *d : 0.0);
        }
        case FieldType::String:
        case FieldType::FilePath:
            if (v.is_string()) return v.get<std::string>();
            return v.is_null() ? std::string() : v.dump();
    }
    return {};
}

// A sequence entry's "when" (docs/schema-grammar.md §3): false only when it
// evaluates to false; an unknown field or a malformed condition keeps the entry.
bool entry_active(const SequenceEntry& e, const json& scope) {
    if (e.when.trimmed().isEmpty()) return true;
    auto r = evaluate_condition(e.when.toStdString(), scope);
    return !r || *r;
}

Result<void> write_seq(const QVector<SequenceEntry>& seq, const QVector<ParameterField>& fields, const json& scope,
                       bool comments, std::string& out) {
    const auto idx = index_fields(fields);
    for (const auto& e : seq) {
        if (!entry_active(e, scope)) continue;   // "when" (docs/schema-grammar.md §3; cokb3d MM1)
        switch (e.kind) {
            case SequenceKind::Line: {
                std::string line, labels;
                for (const auto& qn : e.lineFields) {
                    const std::string n = str(qn);
                    auto it = idx.find(n);
                    if (it == idx.end()) return bad_values("sequence names unknown field '" + n + "'");
                    const json v = scope.contains(n) ? scope.at(n) : default_of(*it->second);
                    if (!line.empty()) line += ' ';
                    line += format_value(it->second->type, v);
                    if (!labels.empty()) labels += ',';
                    labels += str(it->second->label);
                }
                out += line;
                if (comments) out += "    -" + labels;
                out += '\n';
                break;
            }
            case SequenceKind::CountedList: {
                const std::string name = str(e.countedListName);
                std::string line;
                if (scope.contains(name) && scope.at(name).is_array())
                    for (const auto& v : scope.at(name)) {
                        if (!line.empty()) line += ' ';
                        line += format_value(e.itemType, v);
                    }
                out += line;
                if (comments) out += "    -" + str(e.itemLabel);
                out += '\n';
                break;
            }
            case SequenceKind::RepeatGroup: {
                const std::string name = str(e.repeatGroupName);
                if (!scope.contains(name) || !scope.at(name).is_array()) break;
                const auto child = effectiveItemSequence(e);
                for (const auto& item : scope.at(name))
                    if (auto r = write_seq(child, e.itemFields, item, comments, out); !r) return r;
                break;
            }
        }
    }
    return {};
}

// Every name a bindings block refers to, with the kind of schema entity it must be.
enum class NameKind { Scalar, List, Group, Any };
void collect_names(const OperationBindings& b, std::vector<std::pair<std::string, NameKind>>& out) {
    auto add = [&](const std::string& n, NameKind k) {
        if (!n.empty()) out.emplace_back(n, k);
    };
    if (b.data) {
        add(b.data->file, NameKind::Scalar);
        add(b.data->x, NameKind::Scalar);
        add(b.data->y, NameKind::Scalar);
        add(b.data->z, NameKind::Scalar);
        for (const auto& v : b.data->variables) add(v, NameKind::Scalar);
        add(b.data->weight, NameKind::Scalar);
        add(b.data->secondary, NameKind::Scalar);
        if (b.data->trim)
            for (const auto& t : *b.data->trim) add(t, NameKind::Scalar);
    }
    if (b.grid)
        for (const auto* axis : {&b.grid->x, &b.grid->y, &b.grid->z})
            if (*axis)
                for (const auto& f : **axis) add(f, NameKind::Scalar);
    if (b.variogram) {
        const auto& v = *b.variogram;
        if (v.shape == VariogramShape::IndicatorNested) {
            add(v.per_cutoff, NameKind::Group);
        } else if (v.shape == VariogramShape::CoregFixed) {
            add(v.secondary_nst, NameKind::Scalar);
            add(v.secondary_nugget, NameKind::Scalar);
            add(v.secondary_structures, NameKind::Group);
            add(v.residual_nst, NameKind::Scalar);
            add(v.residual_nugget, NameKind::Scalar);
            add(v.residual_structures, NameKind::Group);
        } else {
            add(v.nst, NameKind::Scalar);
            add(v.nugget, NameKind::Scalar);
            add(v.structures, NameKind::Group);
        }
    }
    if (b.search) {
        if (b.search->radii)
            for (const auto& f : *b.search->radii) add(f, NameKind::Scalar);
        if (b.search->angles)
            for (const auto& f : *b.search->angles) add(f, NameKind::Scalar);
    }
    if (b.transform) {
        add(b.transform->flag, NameKind::Scalar);
        add(b.transform->table_file, NameKind::Scalar);
        if (b.transform->tails)
            for (const auto& f : *b.transform->tails) add(f, NameKind::Scalar);
    }
    add(b.seed, NameKind::Scalar);
    add(b.count, NameKind::Scalar);
    if (b.cutoffs) {
        add(b.cutoffs->count, NameKind::Scalar);
        add(b.cutoffs->thresholds, NameKind::List);
        add(b.cutoffs->cdf, NameKind::List);
        add(b.cutoffs->categorical, NameKind::Scalar);
    }
    if (b.realizations) {   // M5
        add(b.realizations->column, NameKind::Scalar);
        add(b.realizations->cells, NameKind::Scalar);
    }
    for (const auto& g : b.grid_inputs) {   // M5
        add(g.file, NameKind::Scalar);
        add(g.column, NameKind::Scalar);
    }
    for (const auto& o : b.outputs) {
        add(o.field, NameKind::Scalar);
        add(o.count, NameKind::Scalar);
        add(o.stratigraphic_z, NameKind::Scalar);   // E18
        if (o.snapshots) {
            add(o.snapshots->interval, NameKind::Scalar);
            add(o.snapshots->iterations, NameKind::Scalar);
        }
    }
    for (const auto& u : b.unimported) add(u.field, NameKind::Scalar);   // E18
}

}  // namespace

// ---- Operation -------------------------------------------------------------------------------
std::string Operation::program() const { return str(schema.program); }
std::string Operation::id() const {
    return std::string(backend_name(backend)) + "." + program();
}
const ParameterField* Operation::field(std::string_view name) const {
    for (const auto& f : schema.fields)
        if (str(f.name) == name) return &f;
    return nullptr;
}
const SequenceEntry* Operation::repeat_group(std::string_view name) const {
    for (const auto& e : schema.sequence)
        if (e.kind == SequenceKind::RepeatGroup && str(e.repeatGroupName) == name) return &e;
    return nullptr;
}
const SequenceEntry* Operation::counted_list(std::string_view name) const {
    for (const auto& e : schema.sequence)
        if (e.kind == SequenceKind::CountedList && str(e.countedListName) == name) return &e;
    return nullptr;
}
bool Operation::has_name(std::string_view name) const {
    return field(name) || repeat_group(name) || counted_list(name);
}
std::vector<std::string> Operation::file_fields() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& e : schema.sequence) {
        if (e.kind != SequenceKind::Line) continue;
        for (const auto& qn : e.lineFields) {
            const auto* f = field(str(qn));
            if (f && f->type == FieldType::FilePath && seen.insert(str(qn)).second) out.push_back(str(qn));
        }
    }
    return out;
}

Result<Operation> load_operation(const fs::path& schema_json) {
    QString err;
    auto schema = loadProgramSchema(QString::fromStdWString(schema_json.wstring()), &err);
    if (!schema)
        return make_gw_error(ErrorCode::ParseError, kBadSchema, schema_json.generic_string() + ": " + str(err));
    Operation op;
    op.schema = std::move(*schema);
    op.path = schema_json;
    auto be = backend_from_name(str(op.schema.backend));
    if (!be)
        return make_gw_error(ErrorCode::ParseError, kBadSchema,
                             schema_json.generic_string() + ": unknown backend '" + str(op.schema.backend) + "'");
    op.backend = *be;
    if (!op.schema.bindings.isEmpty()) {
        const QByteArray raw = QJsonDocument(op.schema.bindings).toJson(QJsonDocument::Compact);
        json j = json::parse(raw.constData(), raw.constData() + raw.size(), nullptr, false);
        if (j.is_discarded())
            return make_gw_error(ErrorCode::ParseError, kBadSchema, schema_json.generic_string() + ": bindings");
        auto b = parse_bindings(j);
        if (!b) {
            Error e = b.error();
            e.message = schema_json.filename().generic_string() + ": " + e.message;
            return e;
        }
        op.bindings = std::move(*b);
    }
    std::vector<std::pair<std::string, NameKind>> names;
    collect_names(op.bindings, names);
    for (const auto& [n, k] : names) {
        const bool ok = k == NameKind::Scalar  ? op.field(n) != nullptr
                        : k == NameKind::List  ? op.counted_list(n) != nullptr
                        : k == NameKind::Group ? op.repeat_group(n) != nullptr
                                               : op.has_name(n);
        if (!ok)
            return make_gw_error(ErrorCode::InvalidArgument, kUnknownField,
                                 op.program() + ": binding names '" + n + "', which is not in the schema");
    }
    return op;
}

Result<Operation> find_operation(const fs::path& dir, std::string_view name) {
    std::string n(name);
    std::string sub = "gslib";
    if (n.rfind("gslib.", 0) == 0) n = n.substr(6);
    else if (n.rfind("native.", 0) == 0) {
        n = n.substr(7);
        sub = "native";
    }
    fs::path p = dir / sub / (n + ".json");
    std::error_code ec;
    if (!fs::exists(p, ec))
        return make_gw_error(ErrorCode::FileNotFound, kUnknownProgram,
                             "no schema for '" + std::string(name) + "' in " + dir.generic_string());
    return load_operation(p);
}

std::vector<fs::path> list_operation_files(const fs::path& dir) {
    std::vector<fs::path> out;
    for (const char* sub : {"gslib", "native"}) {
        std::error_code ec;
        if (!fs::is_directory(dir / sub, ec)) continue;
        for (const auto& e : fs::directory_iterator(dir / sub, ec))
            if (e.is_regular_file() && e.path().extension() == ".json") out.push_back(e.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

fs::path default_schemas_dir() {
    if (const char* env = std::getenv("GW_SCHEMAS_DIR"); env && *env) return fs::path(env);
    if (QCoreApplication::instance()) {
        fs::path app = QCoreApplication::applicationDirPath().toStdWString();
        std::error_code ec;
        if (fs::is_directory(app / "schemas" / "gslib", ec)) return app / "schemas";
    }
    return fs::path(GW_SOURCE_SCHEMAS_DIR);
}

fs::path default_gslib_bin_dir() {
    if (const char* env = std::getenv("GW_GSLIB_BIN_DIR"); env && *env) return fs::path(env);
    ConfigManager cfg;
    return fs::path(ConfigManager::resolvedGslibPath(cfg.load()).toStdWString());
}

std::size_t count_gslib_programs(const fs::path& dir) {
    std::error_code ec;
    std::size_t n = 0;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
#ifdef _WIN32
        auto ext = e.path().extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        if (ext == L".exe") ++n;
#else
        constexpr auto exec = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
        if ((e.status(ec).permissions() & exec) != fs::perms::none) ++n;
#endif
    }
    return n;
}

json default_values(const Operation& op) {
    json v = json::object();
    (void)complete_scope(op.schema.sequence, op.schema.fields, v, true);
    // Fields that are in no sequence line (native schemas) still get their defaults.
    for (const auto& f : op.schema.fields)
        if (!v.contains(str(f.name))) v[str(f.name)] = default_of(f);
    return v;
}

Result<json> complete_values(const Operation& op, json values) {
    if (!values.is_object()) return bad_values("values must be an object");
    if (auto r = complete_scope(op.schema.sequence, op.schema.fields, values, false); !r) return r.error();
    for (const auto& f : op.schema.fields) {
        const auto n = str(f.name);
        if (!values.contains(n)) values[n] = default_of(f);
    }
    return values;
}

QVariant to_variant(const json& v) {
    if (v.is_boolean()) return QVariant(v.get<bool>());
    if (v.is_number_integer()) return QVariant(static_cast<qlonglong>(v.get<std::int64_t>()));
    if (v.is_number()) return QVariant(v.get<double>());
    if (v.is_string()) return QVariant(qstr(v.get<std::string>()));
    if (v.is_array()) {
        QVariantList l;
        for (const auto& e : v) l << to_variant(e);
        return l;
    }
    if (v.is_object()) return to_variant_map(v);
    return QVariant();
}

QVariantMap to_variant_map(const json& values) {
    QVariantMap m;
    if (!values.is_object()) return m;
    for (const auto& [k, v] : values.items()) m.insert(qstr(k), to_variant(v));
    return m;
}

json from_variant(const QVariant& v) {
    switch (v.typeId()) {
        case QMetaType::Bool: return v.toBool();
        case QMetaType::Int:
        case QMetaType::LongLong:
        case QMetaType::UInt:
        case QMetaType::ULongLong: return static_cast<std::int64_t>(v.toLongLong());
        case QMetaType::Double:
        case QMetaType::Float: return v.toDouble();
        case QMetaType::QVariantList: {
            json a = json::array();
            for (const auto& e : v.toList()) a.push_back(from_variant(e));
            return a;
        }
        case QMetaType::QVariantMap: return from_variant_map(v.toMap());
        default: break;
    }
    if (!v.isValid()) return nullptr;
    return str(v.toString());
}

json from_variant_map(const QVariantMap& values) {
    json o = json::object();
    for (auto it = values.begin(); it != values.end(); ++it) o[str(it.key())] = from_variant(it.value());
    return o;
}

Result<std::string> write_par_text(const Operation& op, const json& values, bool comments) {
    if (op.backend != Backend::Gslib) return bad_values(op.id() + " is a native operation (no .par file)");
    std::string out;
    std::string title = "Parameters for " + str(op.schema.title);
    if (values.contains("_title") && values.at("_title").is_string()) title = values.at("_title").get<std::string>();
    out += title + "\n";
    out += "START OF PARAMETERS:\n";
    if (auto r = write_seq(op.schema.sequence, op.schema.fields, values, comments, out); !r) return r.error();
    return out;
}

std::optional<double> number_value(const json& values, std::string_view f) {
    const std::string k(f);
    if (!values.is_object() || !values.contains(k)) return std::nullopt;
    return numeric(values.at(k));
}

}  // namespace gw::gslib
