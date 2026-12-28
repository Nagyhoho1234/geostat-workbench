// gw/gslib/par_import.hpp — reading a GSLIB .par file into form values.
#include "gw/gslib/par_import.hpp"

#include "core/ParFile.h"

#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <system_error>

namespace gw::gslib {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

std::string str(const QString& s) { return s.toStdString(); }

Error bad_par(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadParFile, std::move(msg)); }

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Program names of the schemas next to op's schema file.
std::set<std::string> known_programs(const Operation& op) {
    std::set<std::string> out;
    std::error_code ec;
    const fs::path dir = op.path.parent_path();
    if (dir.empty() || !fs::is_directory(dir, ec)) return out;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file(ec) && e.path().extension() == ".json") out.insert(lower(e.path().stem().string()));
    return out;
}

// "Parameters for SGSIM" given to another program (family names accepted).
Result<void> check_title(const Operation& op, const std::string& title, const std::string& shown) {
    static const QRegularExpression re(QStringLiteral("parameters\\s+for\\s+([A-Za-z0-9_]+)"),
                                       QRegularExpression::CaseInsensitiveOption);
    const auto m = re.match(QString::fromStdString(title));
    if (!m.hasMatch()) return {};
    const std::string named = lower(str(m.captured(1)));
    const std::string program = lower(op.program());
    if (named == program || program.find(named) != std::string::npos || named.find(program) != std::string::npos)
        return {};
    if (!known_programs(op).contains(named)) return {};   // a free title, not a program name
    return bad_par(shown + " is a parameter file for " + str(m.captured(1)) + ", not for " + op.program());
}

QStringList tokens_of(const QString& line) {
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    return line.split(ws, Qt::SkipEmptyParts);
}

// Checks one token; an Int written as an integral decimal ("10.0", as in
// sasim.par) is accepted and its value returned in *fixed (readParFile reads 0).
Result<void> check_token(const QString& tok, FieldType type, const std::string& what, int line_no,
                         std::optional<std::int64_t>* fixed = nullptr) {
    static const QRegularExpression integer(QStringLiteral("^[+-]?\\d+$"));
    static const QRegularExpression integral(QStringLiteral("^[+-]?\\d+\\.0*$"));
    if (type == FieldType::Int && !integer.match(tok).hasMatch()) {
        if (!integral.match(tok).hasMatch())
            return bad_par("line " + std::to_string(line_no) + ": '" + str(tok) + "' is not an integer (" + what + ")");
        if (fixed) *fixed = static_cast<std::int64_t>(tok.toDouble());
    }
    if (type == FieldType::Float) {
        bool ok = false;
        (void)tok.toDouble(&ok);
        if (!ok) {
            const bool fortran_d = tok.contains(QRegularExpression(QStringLiteral("^[+-]?[0-9.]+[dD][+-]?\\d+$")));
            return bad_par("line " + std::to_string(line_no) + ": '" + str(tok) + "' is not a number (" + what + ")" +
                           (fortran_d ? "; write the exponent with 'e'" : ""));
        }
    }
    return {};
}

struct Walker {
    const Operation& op;
    const QStringList& lines;
    int idx = 0;
    int last = -1;   // last non-blank line

    bool at_end() const { return idx >= lines.size() || idx > last; }

    Result<void> ended(const std::string& next) const {
        return bad_par("the file ends at line " + std::to_string(last + 1) + " but " + op.program() +
                       " expects more parameter lines (next: " + next + ")");
    }

    Result<void> walk(const QVector<SequenceEntry>& seq, const QVector<ParameterField>& fields, json& scope) {
        auto field_of = [&](const QString& name) -> const ParameterField* {
            for (const auto& f : fields)
                if (f.name == name) return &f;
            return nullptr;
        };
        for (const SequenceEntry& e : seq) {
            if (!e.when.trimmed().isEmpty())   // "when" (docs/schema-grammar.md §3; cokb3d MM1)
                if (auto c = evaluate_condition(e.when.toStdString(), scope); c && !*c) continue;
            switch (e.kind) {
                case SequenceKind::Line: {
                    QStringList names;
                    for (const auto& n : e.lineFields) names << n;
                    const std::string what = str(names.join(QStringLiteral(", ")));
                    if (at_end()) return ended(what);
                    const QStringList tok = tokens_of(lines[idx]);
                    if (tok.size() < e.lineFields.size())
                        return bad_par("line " + std::to_string(idx + 1) + ": " + op.program() + " expects " +
                                       std::to_string(e.lineFields.size()) + " value(s) (" + what + "), found " +
                                       std::to_string(tok.size()) + ": '" + str(lines[idx].trimmed()) + "'");
                    for (qsizetype i = 0; i < e.lineFields.size(); ++i) {
                        const ParameterField* f = field_of(e.lineFields[i]);
                        if (!f) continue;   // readParFile has already refused the schema
                        std::optional<std::int64_t> fixed;
                        if (auto r = check_token(tok[i], f->type, str(f->name) + ": " + str(f->label), idx + 1, &fixed);
                            !r)
                            return r;
                        // Counts come from the walk itself (also when readParFile failed).
                        if (f->type == FieldType::Int && scope.is_object())
                            scope[str(f->name)] = fixed ? *fixed : static_cast<std::int64_t>(tok[i].toLongLong());
                    }
                    ++idx;
                    break;
                }
                case SequenceKind::CountedList: {
                    const std::string what = str(e.countedListName);
                    if (at_end()) return ended(what);
                    const auto n = number_value(scope, str(e.countField));
                    const qsizetype count = n && *n > 0 ? static_cast<qsizetype>(*n) : 0;
                    const QStringList tok = tokens_of(lines[idx]);
                    if (tok.size() < count)
                        return bad_par("line " + std::to_string(idx + 1) + ": " + op.program() + " expects " +
                                       std::to_string(count) + " value(s) of " + what + " (" + str(e.countField) +
                                       " = " + std::to_string(count) + "), found " + std::to_string(tok.size()));
                    json* list = scope.contains(what) && scope[what].is_array() ? &scope[what] : nullptr;
                    for (qsizetype i = 0; i < count; ++i) {
                        std::optional<std::int64_t> fixed;
                        if (auto r = check_token(tok[i], e.itemType, what, idx + 1, &fixed); !r) return r;
                        if (fixed && list && static_cast<std::size_t>(i) < list->size())
                            (*list)[static_cast<std::size_t>(i)] = *fixed;
                    }
                    ++idx;
                    break;
                }
                case SequenceKind::RepeatGroup: {
                    const auto n = number_value(scope, str(e.countField));
                    const int count = n && *n > 0 ? static_cast<int>(*n) : 0;
                    const std::string group = str(e.repeatGroupName);
                    if (!scope.contains(group) || !scope[group].is_array()) scope[group] = json::array();
                    json& items = scope[group];
                    while (items.size() < static_cast<std::size_t>(count)) items.push_back(json::object());
                    const QVector<SequenceEntry> child = effectiveItemSequence(e);
                    for (int r = 0; r < count; ++r)
                        if (auto w = walk(child, e.itemFields, items[static_cast<std::size_t>(r)]); !w) return w;
                    break;
                }
            }
        }
        return {};
    }
};

}  // namespace

Result<ParImport> read_par_file(const Operation& op, const fs::path& file) {
    if (op.backend != Backend::Gslib) return bad_par(op.id() + " is a native operation (no .par file)");
    const std::string shown = file.filename().string();
    QFile f(QString::fromStdWString(file.wstring()));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return bad_par("cannot open " + file.string());
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    f.close();

    // Title (everything before START) and the program check come first: a
    // file of another program fails here with the clearest message.
    int start = 0;
    QStringList title_lines;
    while (start < lines.size() && lines[start].left(4) != QStringLiteral("STAR")) title_lines << lines[start++];
    if (start >= lines.size()) return bad_par(shown + " has no line starting with 'START' (not a GSLIB parameter file)");
    ParImport out;
    out.title = str(title_lines.join(QLatin1Char('\n')).trimmed());
    if (auto t = check_title(op, out.title, shown); !t) return t.error();

    QString err;
    auto read = readParFile(op.schema, QString::fromStdWString(file.wstring()), &err);
    auto values = read ? from_variant_map(*read) : json::object();

    // Structural / numeric checks (also explain what readParFile refused).
    Walker w{op, lines, start + 1};
    for (int i = static_cast<int>(lines.size()) - 1; i >= 0; --i)
        if (!lines[i].trimmed().isEmpty()) {
            w.last = i;
            break;
        }
    if (auto r = w.walk(op.schema.sequence, op.schema.fields, values); !r) return r.error();
    if (!read) return bad_par(shown + ": " + str(err));

    values.erase("_title");
    int trailing = 0;
    QString first;
    for (int i = w.idx; i < lines.size(); ++i)
        if (!lines[i].trimmed().isEmpty()) {
            if (!trailing) first = lines[i].trimmed();
            ++trailing;
        }
    if (trailing)
        out.notes.push_back(std::to_string(trailing) + " line(s) after the last " + op.program() +
                            " parameter ignored (GSLIB ignores them too), from '" + str(first) + "'");

    // Names read, in sequence order.
    for (const SequenceEntry& e : op.schema.sequence) {
        switch (e.kind) {
            case SequenceKind::Line:
                for (const auto& n : e.lineFields) out.fields.push_back(str(n));
                break;
            case SequenceKind::CountedList: out.fields.push_back(str(e.countedListName)); break;
            case SequenceKind::RepeatGroup: out.fields.push_back(str(e.repeatGroupName)); break;
        }
    }

    // Input files next to the .par file.
    const auto outputs = par_output_fields(op);
    std::error_code ec;
    for (const auto& ff : op.file_fields()) {
        if (outputs.contains(ff) || !values.contains(ff) || !values[ff].is_string()) continue;
        const std::string v = values[ff].get<std::string>();
        if (v.empty()) continue;
        const fs::path p = fs::path(QString::fromStdString(v).toStdWString());
        if (!p.is_relative()) continue;
        const fs::path cand = file.parent_path() / p;
        if (!fs::is_regular_file(cand, ec)) continue;
        const fs::path abs = fs::absolute(cand, ec).lexically_normal();
        const std::string a = QString::fromStdWString(abs.generic_wstring()).toStdString();
        values[ff] = a;
        out.notes.push_back(ff + ": '" + v + "' found next to the parameter file (" + a + ")");
    }
    out.values = std::move(values);
    return out;
}

std::set<std::string> par_output_fields(const Operation& op) {
    std::set<std::string> out;
    for (const auto& o : op.bindings.outputs) out.insert(o.field);
    return out;
}

std::set<std::string> par_project_inputs(const Operation& op) {
    std::set<std::string> out;
    const auto& b = op.bindings;
    auto add = [&](const std::string& f) {
        if (!f.empty()) out.insert(f);
    };
    if (b.data) {
        add(b.data->file);
        add(b.data->x);
        add(b.data->y);
        add(b.data->z);
        for (const auto& v : b.data->variables) add(v);
        add(b.data->weight);
        add(b.data->secondary);
    }
    if (b.realizations) {
        add(b.realizations->file);
        if (b.realizations->n)
            for (const auto& f : *b.realizations->n) add(f);
        add(b.realizations->column);
        add(b.realizations->cells);
    }
    for (const auto& g : b.grid_inputs) {   // M5: staged from the slot's object when one is chosen
        add(g.file);
        add(g.column);
    }
    if (b.transform && !b.transform->table_file.empty() && !par_output_fields(op).contains(b.transform->table_file))
        add(b.transform->table_file);
    return out;
}

}  // namespace gw::gslib
