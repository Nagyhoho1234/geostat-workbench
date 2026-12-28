#include "ProgramSchema.h"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>  // GW-ADAPT: sequenceEntryActive

namespace {
FieldType parseFieldType(const QString &s) {
    if (s == "Int") return FieldType::Int;
    if (s == "Float") return FieldType::Float;
    if (s == "FilePath") return FieldType::FilePath;
    return FieldType::String;
}

InvocationMode parseInvocationMode(const QString &s) {
    if (s == "stdin") return InvocationMode::Stdin;
    return InvocationMode::Argv;
}

QVector<FieldOption> parseFieldOptions(const QJsonArray &arr) {
    QVector<FieldOption> options;
    for (const QJsonValue &v : arr) {
        QJsonObject o = v.toObject();
        FieldOption opt;
        opt.value = o.value("value").toInt();
        opt.label = o.value("label").toString();
        options.append(opt);
    }
    return options;
}

QVector<ParameterField> parseFields(const QJsonArray &arr) {
    QVector<ParameterField> fields;
    for (const QJsonValue &v : arr) {
        QJsonObject f = v.toObject();
        ParameterField field;
        field.name = f.value("name").toString();
        field.type = parseFieldType(f.value("type").toString());
        field.label = f.value("label").toString();
        field.defaultValue = f.value("default").toVariant();
        field.greedy = f.value("greedy").toBool(false);
        if (f.contains("options"))
            field.options = parseFieldOptions(f.value("options").toArray());
        field.help = f.value("help").toString();
        // GW-ADAPT (review N-41): optional numeric range.
        if (f.value("min").isDouble()) field.minimum = f.value("min").toDouble();
        if (f.value("max").isDouble()) field.maximum = f.value("max").toDouble();
        fields.append(field);
    }
    return fields;
}

// A repeatGroup's itemFields/itemLines, in the exact shape needed to splice
// into a SequenceEntry -- either written inline in the schema (the original,
// still-supported form) or loaded once from a shared fragment file and
// reused verbatim across schemas (the itemFieldsRef mechanism below).
struct ResolvedRepeatGroupBody {
    QVector<ParameterField> itemFields;
    QVector<QVector<QString>> itemLines;
};

ResolvedRepeatGroupBody parseRepeatGroupBodyInline(const QJsonObject &e) {
    ResolvedRepeatGroupBody body;
    body.itemFields = parseFields(e.value("itemFields").toArray());
    for (const QJsonValue &lineVal : e.value("itemLines").toArray()) {
        QVector<QString> line;
        for (const QJsonValue &nameVal : lineVal.toArray())
            line.append(nameVal.toString());
        body.itemLines.append(line);
    }
    return body;
}

// Resolves a "itemFieldsRef": "<name>" entry against
// <fragmentsDir>/<name>.json, a small standalone JSON file holding just
// "itemFields" and "itemLines" (the same shapes/keys used inline). A
// present-but-unresolvable ref -- fragment file missing, or present but
// unparseable JSON -- is a HARD load failure: returns false and writes a
// message identifying the ref name and fragment path to *errorOut. Unlike
// every other missing/malformed-field case in this parser (which stay
// permissive), a schema author who writes "itemFieldsRef" is explicitly
// opting into the fragment mechanism, so a dangling/broken ref must not
// silently resolve to an empty itemFields/itemLines body -- that would
// make the owning repeatGroup write/read zero lines per repetition while
// its countField is still written/read normally, i.e. a silently
// corrupt .par file with no load-time error at all.
bool loadRepeatGroupFragment(const QString &fragmentsDir, const QString &refName,
                              ResolvedRepeatGroupBody &body, QString *errorOut) {
    body = ResolvedRepeatGroupBody();
    QString fragmentPath = QDir(fragmentsDir).filePath(refName + ".json");
    QFile file(fragmentPath);
    if (refName.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = "itemFieldsRef \"" + refName + "\" could not be resolved: "
                        "fragment file not found at " + fragmentPath;
        return false;
    }
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (doc.isNull()) {
        if (errorOut)
            *errorOut = "itemFieldsRef \"" + refName + "\" could not be resolved: "
                        "invalid JSON in " + fragmentPath + ": " + parseError.errorString();
        return false;
    }
    QJsonObject obj = doc.object();
    body.itemFields = parseFields(obj.value("itemFields").toArray());
    for (const QJsonValue &lineVal : obj.value("itemLines").toArray()) {
        QVector<QString> line;
        for (const QJsonValue &nameVal : lineVal.toArray())
            line.append(nameVal.toString());
        body.itemLines.append(line);
    }
    return true;
}

bool parseSequence(const QJsonArray &arr, const QString &fragmentsDir,
                    QVector<SequenceEntry> &out, QString *errorOut);

bool parseSequenceEntry(const QJsonObject &e, const QString &fragmentsDir,
                         SequenceEntry &out, QString *errorOut) {
    QString kindStr = e.value("kind").toString();
    SequenceEntry entry;
    if (kindStr == "line") {
        entry.kind = SequenceKind::Line;
        for (const QJsonValue &nameVal : e.value("fields").toArray())
            entry.lineFields.append(nameVal.toString());
    } else if (kindStr == "countedList") {
        entry.kind = SequenceKind::CountedList;
        entry.countedListName = e.value("name").toString();
        entry.countField = e.value("countField").toString();
        entry.itemType = parseFieldType(e.value("itemType").toString());
        entry.itemLabel = e.value("itemLabel").toString();
    } else if (kindStr == "repeatGroup") {
        entry.kind = SequenceKind::RepeatGroup;
        entry.repeatGroupName = e.value("name").toString();
        entry.countField = e.value("countField").toString();
        // "itemFieldsRef" (a name resolved against <schemas>/_fragments/)
        // and inline "itemFields"/"itemLines" are mutually exclusive ways
        // to populate the SAME SequenceEntry fields -- whichever supplies
        // the body, the resulting in-memory shape is identical either way.
        // A repeatGroup specifying BOTH is a schema-authoring mistake (e.g.
        // a copy-pasted inline block that had itemFieldsRef added to
        // convert it to a shared fragment, with the now-dead inline fields
        // left behind by accident): the itemFieldsRef would silently win
        // and the inline itemFields/itemLines would be parsed and then
        // thrown away with no warning, so this combination is a HARD load
        // failure rather than a silent "ref wins" fallback.
        if (e.contains("itemFieldsRef") && (e.contains("itemFields") || e.contains("itemLines"))) {
            if (errorOut)
                *errorOut = "repeatGroup \"" + entry.repeatGroupName + "\" specifies both "
                            "\"itemFieldsRef\" and inline \"itemFields\"/\"itemLines\" -- "
                            "these are mutually exclusive; remove one";
            return false;
        }
        if (e.contains("itemFieldsRef")) {
            ResolvedRepeatGroupBody body;
            if (!loadRepeatGroupFragment(fragmentsDir, e.value("itemFieldsRef").toString(), body, errorOut))
                return false;
            entry.itemFields = body.itemFields;
            entry.itemLines = body.itemLines;
        } else {
            ResolvedRepeatGroupBody body = parseRepeatGroupBodyInline(e);
            entry.itemFields = body.itemFields;
            entry.itemLines = body.itemLines;
        }
        if (e.contains("itemSequence")) {
            QVector<SequenceEntry> itemSeq;
            if (!parseSequence(e.value("itemSequence").toArray(), fragmentsDir, itemSeq, errorOut))
                return false;
            entry.itemSequence = itemSeq;
        }
    }
    // GW-ADAPT: optional condition (see SequenceEntry::when).
    entry.when = e.value("when").toString();
    out = entry;
    return true;
}

bool parseSequence(const QJsonArray &arr, const QString &fragmentsDir,
                    QVector<SequenceEntry> &out, QString *errorOut) {
    QVector<SequenceEntry> seq;
    for (const QJsonValue &v : arr) {
        SequenceEntry entry;
        if (!parseSequenceEntry(v.toObject(), fragmentsDir, entry, errorOut))
            return false;
        seq.append(entry);
    }
    out = seq;
    return true;
}
}

// GW-ADAPT: see ProgramSchema.h.
bool sequenceEntryActive(const SequenceEntry &entry, const QVariantMap &scope) {
    if (entry.when.trimmed().isEmpty())
        return true;
    static const QRegularExpression cmp(
        QStringLiteral("^\\s*([A-Za-z_][A-Za-z0-9_]*)\\s*(==|!=|<=|>=|<|>)\\s*([-+0-9.eE]+)\\s*$"));
    for (const QString &part : entry.when.split(QStringLiteral("&&"))) {
        const QRegularExpressionMatch m = cmp.match(part);
        if (!m.hasMatch() || !scope.contains(m.captured(1)))
            continue;
        bool okA = false, okB = false;
        const double a = scope.value(m.captured(1)).toDouble(&okA);
        const double b = m.captured(3).toDouble(&okB);
        if (!okA || !okB)
            continue;
        const QString op = m.captured(2);
        const bool holds = op == "==" ? a == b : op == "!=" ? a != b : op == "<" ? a < b
                         : op == "<=" ? a <= b : op == ">" ? a > b : a >= b;
        if (!holds)
            return false;
    }
    return true;
}

QVector<SequenceEntry> effectiveItemSequence(const SequenceEntry &entry) {
    if (!entry.itemSequence.isEmpty())
        return entry.itemSequence;
    QVector<SequenceEntry> seq;
    for (const QVector<QString> &line : entry.itemLines) {
        SequenceEntry lineEntry;
        lineEntry.kind = SequenceKind::Line;
        lineEntry.lineFields = line;
        seq.append(lineEntry);
    }
    return seq;
}

std::optional<ProgramSchema> loadProgramSchema(const QString &jsonPath, QString *errorOut) {
    QFile file(jsonPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = "Cannot open schema file: " + jsonPath;
        return std::nullopt;
    }
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (doc.isNull()) {
        if (errorOut) *errorOut = "Invalid JSON in " + jsonPath + ": " + parseError.errorString();
        return std::nullopt;
    }
    QJsonObject obj = doc.object();

    ProgramSchema schema;
    schema.program = obj.value("program").toString();
    schema.executable = obj.value("executable").toString();
    schema.title = obj.value("title").toString();
    // GW-ADAPT: keep the Workbench "backend" and "bindings" keys; a native
    // schema ("backend": "native") needs no executable.
    schema.backend = obj.value("backend").toString(QStringLiteral("gslib"));
    if (schema.backend != QLatin1String("gslib") && schema.backend != QLatin1String("native")) {
        if (errorOut) *errorOut = "Schema has unknown 'backend' \"" + schema.backend + "\" in " + jsonPath;
        return std::nullopt;
    }
    if (obj.contains("bindings")) {
        if (!obj.value("bindings").isObject()) {
            if (errorOut) *errorOut = "Schema 'bindings' is not an object in " + jsonPath;
            return std::nullopt;
        }
        schema.bindings = obj.value("bindings").toObject();
    }
    const bool needsExecutable = schema.backend == QLatin1String("gslib");  // GW-ADAPT
    if (schema.program.isEmpty() || (needsExecutable && schema.executable.isEmpty())) {
        if (errorOut) *errorOut = "Schema missing required 'program' or 'executable' in " + jsonPath;
        return std::nullopt;
    }

    schema.fields = parseFields(obj.value("fields").toArray());

    // Fragments referenced via "itemFieldsRef" resolve against a
    // "_fragments" directory that sits alongside the schema file itself
    // (e.g. schemas/ik3d.json -> schemas/_fragments/<ref>.json), so the
    // mechanism works regardless of where the schemas/ directory as a
    // whole is deployed.
    QString fragmentsDir = QFileInfo(jsonPath).dir().filePath("_fragments");
    QVector<SequenceEntry> sequence;
    QString sequenceError;
    if (!parseSequence(obj.value("sequence").toArray(), fragmentsDir, sequence, &sequenceError)) {
        if (errorOut) *errorOut = "Schema " + jsonPath + ": " + sequenceError;
        return std::nullopt;
    }
    schema.sequence = sequence;

    schema.invocation = parseInvocationMode(obj.value("invocation").toString());

    return schema;
}
