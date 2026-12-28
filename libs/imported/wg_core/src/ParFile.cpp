#include "ParFile.h"
#include <QFile>
#include <QTextStream>
#include <QMap>
#include <QRegularExpression>

namespace {
QString formatValue(const ParameterField &field, const QVariant &value) {
    switch (field.type) {
        case FieldType::Int:
            return QString::number(value.toInt());
        case FieldType::Float:
            return QString::number(value.toDouble(), 'g', 6);
        case FieldType::String:
        case FieldType::FilePath:
            return value.toString();
    }
    return value.toString();
}

QMap<QString, ParameterField> indexFields(const QVector<ParameterField> &fields) {
    QMap<QString, ParameterField> byName;
    for (const ParameterField &f : fields)
        byName.insert(f.name, f);
    return byName;
}

bool writeSequence(const QVector<SequenceEntry> &sequence,
                    const QMap<QString, ParameterField> &fieldIndex,
                    const QVariantMap &scope, QTextStream &out, QString *errorOut,
                    bool writeComments) {
    for (const SequenceEntry &entry : sequence) {
        if (!sequenceEntryActive(entry, scope)) continue;  // GW-ADAPT: "when" (cokb3d MM1)
        switch (entry.kind) {
            case SequenceKind::Line: {
                QStringList tokens, labels;
                for (const QString &fieldName : entry.lineFields) {
                    if (!fieldIndex.contains(fieldName)) {
                        if (errorOut) *errorOut = "Schema line references unknown field: " + fieldName;
                        return false;
                    }
                    const ParameterField &field = fieldIndex[fieldName];
                    QVariant value = scope.contains(fieldName) ? scope[fieldName] : field.defaultValue;
                    tokens << formatValue(field, value);
                    labels << field.label;
                }
                out << tokens.join(' ');
                if (writeComments) out << "    -" << labels.join(',');
                out << "\n";
                break;
            }
            case SequenceKind::CountedList: {
                QVariantList list = scope.value(entry.countedListName).toList();
                QStringList tokens;
                ParameterField itemField{entry.countedListName, entry.itemType, entry.itemLabel, QVariant()};
                for (const QVariant &v : list)
                    tokens << formatValue(itemField, v);
                out << tokens.join(' ');
                if (writeComments) out << "    -" << entry.itemLabel;
                out << "\n";
                break;
            }
            case SequenceKind::RepeatGroup: {
                QVariantList items = scope.value(entry.repeatGroupName).toList();
                QMap<QString, ParameterField> childIndex = indexFields(entry.itemFields);
                QVector<SequenceEntry> childSeq = effectiveItemSequence(entry);
                for (const QVariant &itemVal : items) {
                    if (!writeSequence(childSeq, childIndex, itemVal.toMap(), out, errorOut, writeComments))
                        return false;
                }
                break;
            }
        }
    }
    return true;
}

bool readSequence(const QVector<SequenceEntry> &sequence,
                   const QMap<QString, ParameterField> &fieldIndex,
                   const QStringList &lines, int &idx,
                   QVariantMap &scope, QString *errorOut) {
    for (const SequenceEntry &entry : sequence) {
        if (!sequenceEntryActive(entry, scope)) continue;  // GW-ADAPT: "when" (cokb3d MM1)
        switch (entry.kind) {
            case SequenceKind::Line: {
                if (idx >= lines.size()) {
                    if (errorOut) *errorOut = "File ended before all parameter lines were read";
                    return false;
                }
                QStringList tokens = lines[idx].split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
                if (tokens.size() < entry.lineFields.size()) {
                    if (errorOut) *errorOut = QString("Line %1 has fewer tokens than expected: %2").arg(idx).arg(lines[idx]);
                    return false;
                }
                // A trailing field marked "greedy" (opt-in, see
                // ParameterField::greedy) consumes every remaining token on
                // the line instead of just its one positional token,
                // rejoined with single spaces -- lets a trailing String/
                // FilePath field (e.g. a title) hold a multi-word value
                // without losing everything after the first space. A greedy
                // flag on a NON-last field is a schema-authoring error and
                // is silently ignored here (safest no-op): only the actual
                // last field's flag is consulted.
                //
                // writeSequence always appends a "-label1,label2,..." trailing
                // comment token to every Line it writes; that comment token is
                // not part of any field's value, so if the last raw token on
                // the line looks like that comment (starts with '-'), the
                // greedy join excludes it too -- otherwise a round-tripped
                // greedy value would pick up its own trailing comment.
                //
                // Caveat: this is a heuristic, not a real delimiter. A greedy
                // value whose own last word happens to start with '-' (e.g. a
                // title ending in a negative number) would be silently
                // truncated by one word. No shipped schema hits this today;
                // worth keeping in mind before marking a field greedy whose
                // legitimate values could end that way.
                int lastIdx = entry.lineFields.size() - 1;
                bool lastIsGreedy = lastIdx >= 0
                    && fieldIndex.contains(entry.lineFields[lastIdx])
                    && fieldIndex[entry.lineFields[lastIdx]].greedy;
                for (int i = 0; i < entry.lineFields.size(); ++i) {
                    if (!fieldIndex.contains(entry.lineFields[i])) {
                        if (errorOut) *errorOut = "Schema line references unknown field: " + entry.lineFields[i];
                        return false;
                    }
                    const ParameterField &field = fieldIndex[entry.lineFields[i]];
                    QString rawValue = tokens[i];
                    if (i == lastIdx && lastIsGreedy) {
                        QStringList greedyTokens = tokens.mid(i);
                        if (!greedyTokens.isEmpty() && greedyTokens.last().startsWith('-'))
                            greedyTokens.removeLast();
                        rawValue = greedyTokens.join(' ').trimmed();
                    }
                    switch (field.type) {
                        case FieldType::Int: scope[entry.lineFields[i]] = rawValue.toInt(); break;
                        case FieldType::Float: scope[entry.lineFields[i]] = rawValue.toDouble(); break;
                        default: scope[entry.lineFields[i]] = rawValue; break;
                    }
                }
                ++idx;
                break;
            }
            case SequenceKind::CountedList: {
                int count = scope.value(entry.countField).toInt();
                if (idx >= lines.size()) {
                    if (errorOut) *errorOut = "File ended before counted list: " + entry.countedListName;
                    return false;
                }
                QStringList tokens = lines[idx].split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
                if (tokens.size() < count) {
                    if (errorOut) *errorOut = QString("Counted list '%1' expected %2 values, line has fewer: %3")
                        .arg(entry.countedListName).arg(count).arg(lines[idx]);
                    return false;
                }
                QVariantList list;
                for (int i = 0; i < count; ++i) {
                    switch (entry.itemType) {
                        case FieldType::Int: list << QVariant(tokens[i].toInt()); break;
                        case FieldType::Float: list << QVariant(tokens[i].toDouble()); break;
                        case FieldType::String:
                        case FieldType::FilePath:
                            list << QVariant(tokens[i]);
                            break;
                    }
                }
                scope[entry.countedListName] = list;
                ++idx;
                break;
            }
            case SequenceKind::RepeatGroup: {
                int count = scope.value(entry.countField).toInt();
                QMap<QString, ParameterField> childIndex = indexFields(entry.itemFields);
                QVector<SequenceEntry> childSeq = effectiveItemSequence(entry);
                QVariantList items;
                for (int r = 0; r < count; ++r) {
                    QVariantMap item;
                    if (!readSequence(childSeq, childIndex, lines, idx, item, errorOut))
                        return false;
                    items << item;
                }
                scope[entry.repeatGroupName] = items;
                break;
            }
        }
    }
    return true;
}
}

bool writeParFile(const ProgramSchema &schema, const QVariantMap &values,
                   const QString &outPath, QString *errorOut, bool writeComments) {
    QFile file(outPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (errorOut) *errorOut = "Cannot open for write: " + outPath;
        return false;
    }
    QMap<QString, ParameterField> byName = indexFields(schema.fields);
    QTextStream out(&file);

    // Preserve an original file's title line (captured under the reserved
    // "_title" key by readParFile) across a read/edit/write round-trip
    // instead of always reverting to the schema's generic title. values
    // maps never read from a real file (e.g. built fresh from a form's
    // defaults) have no "_title" key and fall back to the schema's title,
    // matching today's behavior exactly.
    QString titleLine = values.value("_title", "Parameters for " + schema.title).toString();
    out << titleLine << "\n";
    out << "START OF PARAMETERS:\n";

    return writeSequence(schema.sequence, byName, values, out, errorOut, writeComments);
}

std::optional<QVariantMap> readParFile(const ProgramSchema &schema, const QString &path,
                                        QString *errorOut) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errorOut) *errorOut = "Cannot open for read: " + path;
        return std::nullopt;
    }
    QStringList lines = QString::fromUtf8(file.readAll()).split('\n');

    // Capture everything before the "START" line as the file's original
    // title text (usually just the classic "Parameters for <program>" line,
    // but GSLIB users sometimes replace it with a real descriptive title).
    // Stored under the reserved "_title" key so writeParFile can round-trip
    // it unchanged instead of reverting to schema.title. No shipped schema
    // uses "_title" as a real field name, so this can't collide.
    int idx = 0;
    QStringList titleLines;
    while (idx < lines.size() && lines[idx].left(4) != "STAR") {
        titleLines << lines[idx];
        ++idx;
    }
    if (idx >= lines.size()) {
        if (errorOut) *errorOut = "No line starting with 'START' found in " + path;
        return std::nullopt;
    }
    ++idx; // move past the START line

    QMap<QString, ParameterField> byName = indexFields(schema.fields);
    QVariantMap values;
    values["_title"] = titleLines.join('\n').trimmed();

    if (!readSequence(schema.sequence, byName, lines, idx, values, errorOut))
        return std::nullopt;
    return values;
}
