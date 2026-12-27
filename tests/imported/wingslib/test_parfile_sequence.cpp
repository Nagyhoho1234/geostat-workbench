#include <QtTest/QtTest>
#include <QFile>
#include <QTextStream>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestParFileSequence : public QObject {
    Q_OBJECT
private slots:
    void writesAndReadsCountedListAndRepeatGroup();
    void writesAndReadsNestedRepeatGroup();
    void countedListWithStringItemTypeRoundTrips();
    void lineReferencingUnknownFieldFailsWithDescriptiveError();
    void greedyTrailingStringFieldRoundTripsMultiWordValue();
    void nonGreedyStringFieldOnLineStillTruncatesAtFirstSpace();
    void writeParFilePreservesOriginalTitleReadViaReadParFile();
    void writeParFileFallsBackToSchemaTitleWhenNoTitleKeyPresent();
};

void TestParFileSequence::writesAndReadsCountedListAndRepeatGroup() {
    ProgramSchema schema;
    schema.program = "synthetic";
    schema.executable = "synthetic";
    schema.title = "SYNTHETIC";
    schema.fields = {
        {"n", FieldType::Int, "count", 2}
    };
    SequenceEntry nLine;
    nLine.kind = SequenceKind::Line;
    nLine.lineFields = {"n"};

    SequenceEntry countedList;
    countedList.kind = SequenceKind::CountedList;
    countedList.countedListName = "values";
    countedList.countField = "n";
    countedList.itemType = FieldType::Float;
    countedList.itemLabel = "values";

    SequenceEntry repeatGroup;
    repeatGroup.kind = SequenceKind::RepeatGroup;
    repeatGroup.repeatGroupName = "items";
    repeatGroup.countField = "n";
    repeatGroup.itemFields = {
        {"a", FieldType::Int, "a", 0},
        {"b", FieldType::Float, "b", 0.0}
    };
    repeatGroup.itemLines = {{"a", "b"}};

    schema.sequence = {nLine, countedList, repeatGroup};

    QVariantMap values;
    values["n"] = 3;
    values["values"] = QVariantList{1.5, 2.5, 3.5};
    QVariantList items;
    items << QVariantMap{{"a", 10}, {"b", 1.1}}
          << QVariantMap{{"a", 20}, {"b", 2.2}}
          << QVariantMap{{"a", 30}, {"b", 3.3}};
    values["items"] = items;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic.par");
    QString error;
    QVERIFY2(writeParFile(schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["n"].toInt(), 3);
    QVariantList readValues = (*readBack)["values"].toList();
    QCOMPARE(readValues.size(), 3);
    QCOMPARE(readValues[0].toDouble(), 1.5);
    QCOMPARE(readValues[2].toDouble(), 3.5);

    QVariantList readItems = (*readBack)["items"].toList();
    QCOMPARE(readItems.size(), 3);
    QCOMPARE(readItems[0].toMap()["a"].toInt(), 10);
    QCOMPARE(readItems[1].toMap()["b"].toDouble(), 2.2);
    QCOMPARE(readItems[2].toMap()["a"].toInt(), 30);
}

void TestParFileSequence::writesAndReadsNestedRepeatGroup() {
    // Models IK3D's per-threshold variogram block, where each threshold
    // (outer repeatGroup item) reads its OWN structure count (nst) and then
    // loops that many times over a 2-line structure body. Uses DIFFERING
    // nst per item (2 then 1) -- p5a2.par's demo data masks this shape
    // because it happens to use nst=1 everywhere, but general .par files
    // vary nst per threshold, which is exactly what this test proves works.
    ProgramSchema schema;
    schema.program = "nested";
    schema.executable = "nested";
    schema.title = "NESTED";
    schema.fields = {
        {"ncut", FieldType::Int, "number of thresholds", 1}
    };

    SequenceEntry ncutLine;
    ncutLine.kind = SequenceKind::Line;
    ncutLine.lineFields = {"ncut"};

    SequenceEntry nstLine;
    nstLine.kind = SequenceKind::Line;
    nstLine.lineFields = {"nst", "c0"};

    SequenceEntry innerGroup;
    innerGroup.kind = SequenceKind::RepeatGroup;
    innerGroup.repeatGroupName = "structures";
    innerGroup.countField = "nst";
    innerGroup.itemFields = {
        {"it", FieldType::Int, "type", 1},
        {"cc", FieldType::Float, "contribution", 1.0},
        {"aa", FieldType::Float, "range", 10.0}
    };
    innerGroup.itemLines = {{"it", "cc"}, {"aa"}};

    SequenceEntry outerGroup;
    outerGroup.kind = SequenceKind::RepeatGroup;
    outerGroup.repeatGroupName = "thresholds";
    outerGroup.countField = "ncut";
    outerGroup.itemFields = {
        {"nst", FieldType::Int, "number of structures", 1},
        {"c0", FieldType::Float, "nugget", 0.0}
    };
    outerGroup.itemSequence = {nstLine, innerGroup};

    schema.sequence = {ncutLine, outerGroup};

    QVariantMap values;
    values["ncut"] = 2;
    QVariantList structures1;
    structures1 << QVariantMap{{"it", 1}, {"cc", 0.5}, {"aa", 10.0}}
                << QVariantMap{{"it", 2}, {"cc", 0.5}, {"aa", 20.0}};
    QVariantList structures2;
    structures2 << QVariantMap{{"it", 1}, {"cc", 1.0}, {"aa", 15.0}};
    QVariantList thresholds;
    thresholds << QVariantMap{{"nst", 2}, {"c0", 0.1}, {"structures", structures1}}
               << QVariantMap{{"nst", 1}, {"c0", 0.2}, {"structures", structures2}};
    values["thresholds"] = thresholds;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("nested.par");
    QString error;
    QVERIFY2(writeParFile(schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncut"].toInt(), 2);
    QVariantList readThresholds = (*readBack)["thresholds"].toList();
    QCOMPARE(readThresholds.size(), 2);

    QVariantMap t0 = readThresholds[0].toMap();
    QCOMPARE(t0["nst"].toInt(), 2);
    QCOMPARE(t0["c0"].toDouble(), 0.1);
    QVariantList s0 = t0["structures"].toList();
    QCOMPARE(s0.size(), 2);
    QCOMPARE(s0[0].toMap()["it"].toInt(), 1);
    QCOMPARE(s0[0].toMap()["aa"].toDouble(), 10.0);
    QCOMPARE(s0[1].toMap()["it"].toInt(), 2);
    QCOMPARE(s0[1].toMap()["aa"].toDouble(), 20.0);

    QVariantMap t1 = readThresholds[1].toMap();
    QCOMPARE(t1["nst"].toInt(), 1);
    QCOMPARE(t1["c0"].toDouble(), 0.2);
    QVariantList s1 = t1["structures"].toList();
    QCOMPARE(s1.size(), 1);
    QCOMPARE(s1[0].toMap()["it"].toInt(), 1);
    QCOMPARE(s1[0].toMap()["aa"].toDouble(), 15.0);
}

void TestParFileSequence::countedListWithStringItemTypeRoundTrips() {
    // Bug 1 regression: a CountedList with itemType String/FilePath must
    // round-trip the raw string tokens, not get coerced to doubles on read.
    ProgramSchema schema;
    schema.program = "synthetic-strings";
    schema.executable = "synthetic-strings";
    schema.title = "SYNTHETIC STRINGS";
    schema.fields = {
        {"n", FieldType::Int, "count", 3}
    };
    SequenceEntry nLine;
    nLine.kind = SequenceKind::Line;
    nLine.lineFields = {"n"};

    SequenceEntry countedList;
    countedList.kind = SequenceKind::CountedList;
    countedList.countedListName = "names";
    countedList.countField = "n";
    countedList.itemType = FieldType::String;
    countedList.itemLabel = "names";

    schema.sequence = {nLine, countedList};

    QVariantMap values;
    values["n"] = 3;
    values["names"] = QVariantList{"alpha", "beta", "gamma"};

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic-strings.par");
    QString error;
    QVERIFY2(writeParFile(schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QVariantList readNames = (*readBack)["names"].toList();
    QCOMPARE(readNames.size(), 3);
    QCOMPARE(readNames[0].toString(), QString("alpha"));
    QCOMPARE(readNames[1].toString(), QString("beta"));
    QCOMPARE(readNames[2].toString(), QString("gamma"));
}

void TestParFileSequence::lineReferencingUnknownFieldFailsWithDescriptiveError() {
    // Bug 2 regression: readSequence's Line case must reject a lineFields
    // entry absent from fieldIndex with a descriptive error, matching
    // writeSequence's parallel check, instead of silently value-constructing
    // a default (Int-typed) ParameterField and parsing garbage.
    ProgramSchema schema;
    schema.program = "synthetic-badfield";
    schema.executable = "synthetic-badfield";
    schema.title = "SYNTHETIC BADFIELD";
    schema.fields = {
        {"n", FieldType::Int, "count", 1}
    };

    SequenceEntry badLine;
    badLine.kind = SequenceKind::Line;
    badLine.lineFields = {"n", "missingField"};

    schema.sequence = {badLine};

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic-badfield.par");

    // Write the .par file directly (bypassing writeParFile, which would
    // itself reject this schema) so readParFile has a matching line to read.
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&file);
        out << "Parameters for SYNTHETIC BADFIELD\n";
        out << "START OF PARAMETERS:\n";
        out << "1 2\n";
    }

    QString error;
    auto readBack = readParFile(schema, path, &error);
    QVERIFY(!readBack.has_value());
    QVERIFY(!error.isEmpty());
    QVERIFY2(error.contains("missingField"), qPrintable(error));
}

void TestParFileSequence::greedyTrailingStringFieldRoundTripsMultiWordValue() {
    // Item 3: a trailing String field marked "greedy" must consume the rest
    // of the physical line (rejoined with single spaces) instead of just
    // the next single token, so a multi-word value like "Location map"
    // survives a write/read round-trip intact.
    ProgramSchema schema;
    schema.program = "synthetic-greedy";
    schema.executable = "synthetic-greedy";
    schema.title = "SYNTHETIC GREEDY";
    ParameterField idField{"id", FieldType::Int, "id", 0};
    ParameterField titleField{"title", FieldType::String, "title", QString()};
    titleField.greedy = true;
    schema.fields = {idField, titleField};

    SequenceEntry line;
    line.kind = SequenceKind::Line;
    line.lineFields = {"id", "title"};
    schema.sequence = {line};

    QVariantMap values;
    values["id"] = 7;
    values["title"] = QString("Location map");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic-greedy.par");
    QString error;
    QVERIFY2(writeParFile(schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));
    QCOMPARE((*readBack)["id"].toInt(), 7);
    QCOMPARE((*readBack)["title"].toString(), QString("Location map"));
}

void TestParFileSequence::nonGreedyStringFieldOnLineStillTruncatesAtFirstSpace() {
    // Confirms the pre-existing, disclosed limitation is completely
    // unchanged for fields that do NOT opt in to greedy: a multi-word value
    // written to a non-greedy trailing String field still comes back
    // truncated to its first whitespace-separated token on read.
    ProgramSchema schema;
    schema.program = "synthetic-nongreedy";
    schema.executable = "synthetic-nongreedy";
    schema.title = "SYNTHETIC NONGREEDY";
    schema.fields = {
        {"id", FieldType::Int, "id", 0},
        {"title", FieldType::String, "title", QString()}
        // greedy defaults to false here -- the field under test.
    };

    SequenceEntry line;
    line.kind = SequenceKind::Line;
    line.lineFields = {"id", "title"};
    schema.sequence = {line};

    QVariantMap values;
    values["id"] = 7;
    values["title"] = QString("Location map");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("synthetic-nongreedy.par");
    QString error;
    QVERIFY2(writeParFile(schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));
    QCOMPARE((*readBack)["id"].toInt(), 7);
    // Truncated to the first token -- "map" is silently dropped, matching
    // today's disclosed behavior for non-greedy multi-word String fields.
    QCOMPARE((*readBack)["title"].toString(), QString("Location"));
}

void TestParFileSequence::writeParFilePreservesOriginalTitleReadViaReadParFile() {
    // Item 4: reading a .par file with a custom, non-schema-matching title
    // line and writing it back out (unmodified values map) must preserve
    // the ORIGINAL title text, not revert to "Parameters for " + schema.title.
    ProgramSchema schema;
    schema.program = "synthetic-title";
    schema.executable = "synthetic-title";
    schema.title = "SYNTHETIC TITLE";
    schema.fields = {
        {"n", FieldType::Int, "count", 1}
    };
    SequenceEntry nLine;
    nLine.kind = SequenceKind::Line;
    nLine.lineFields = {"n"};
    schema.sequence = {nLine};

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString originalPath = dir.filePath("original.par");
    const QString customTitle = "My custom descriptive title, not the schema's";
    {
        QFile file(originalPath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&file);
        out << customTitle << "\n";
        out << "START OF PARAMETERS:\n";
        out << "5    -count\n";
    }

    QString error;
    auto readBack = readParFile(schema, originalPath, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));
    QCOMPARE((*readBack).value("_title").toString(), customTitle);

    QString rewrittenPath = dir.filePath("rewritten.par");
    QVERIFY2(writeParFile(schema, *readBack, rewrittenPath, &error), qPrintable(error));

    QFile rewritten(rewrittenPath);
    QVERIFY(rewritten.open(QIODevice::ReadOnly | QIODevice::Text));
    QString firstLine = QString::fromUtf8(rewritten.readLine()).trimmed();
    QCOMPARE(firstLine, customTitle);
    QVERIFY(!firstLine.contains(schema.title));
}

void TestParFileSequence::writeParFileFallsBackToSchemaTitleWhenNoTitleKeyPresent() {
    // A values map NOT built via readParFile (e.g. built directly, as in
    // every other test in this file) has no "_title" key and must still
    // produce the schema's generic title line, unchanged from today.
    ProgramSchema schema;
    schema.program = "synthetic-notitle";
    schema.executable = "synthetic-notitle";
    schema.title = "SYNTHETIC NOTITLE";
    schema.fields = {
        {"n", FieldType::Int, "count", 1}
    };
    SequenceEntry nLine;
    nLine.kind = SequenceKind::Line;
    nLine.lineFields = {"n"};
    schema.sequence = {nLine};

    QVariantMap values;
    values["n"] = 5;
    QVERIFY(!values.contains("_title"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("notitle.par");
    QString error;
    QVERIFY2(writeParFile(schema, values, path, &error), qPrintable(error));

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    QString firstLine = QString::fromUtf8(file.readLine()).trimmed();
    QCOMPARE(firstLine, QString("Parameters for SYNTHETIC NOTITLE"));
}

QTEST_MAIN(TestParFileSequence)
#include "test_parfile_sequence.moc"
