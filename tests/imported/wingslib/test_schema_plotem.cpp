#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// PLOTEM is a low-confidence, best-effort schema: plotem is not present in
// gslib2_opt and no .f source exists to disambiguate the two literal
// "----EMPTY----" placeholder lines seen in Statios/WinGslib/p5a2.par
// (lines 956-962). No real executable exists, so no integration test is
// possible or expected -- schema-load assertions and a round-trip test only.
class TestSchemaPlotem : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaPlotem::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/plotem.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("plotem"));
    QCOMPARE(schema->executable, QStringLiteral("plotem"));
    QCOMPARE(schema->title, QStringLiteral("PLOTEM"));
    QCOMPARE(schema->fields.size(), 5);
    QCOMPARE(schema->sequence.size(), 4);

    // Flat schema, no countedList/repeatGroup entries.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Plan-wide convention: primary output field must be named "outfile".
    const ParameterField *outfile = nullptr;
    const ParameterField *nplotx = nullptr;
    const ParameterField *nploty = nullptr;
    const ParameterField *empty1 = nullptr;
    const ParameterField *empty2 = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "nplotx") nplotx = &f;
        if (f.name == "nploty") nploty = &f;
        if (f.name == "empty1") empty1 = &f;
        if (f.name == "empty2") empty2 = &f;
    }

    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("plotem.ps"));

    QVERIFY(nplotx != nullptr);
    QCOMPARE(nplotx->type, FieldType::Int);
    QCOMPARE(nplotx->defaultValue.toInt(), 1);

    QVERIFY(nploty != nullptr);
    QCOMPARE(nploty->type, FieldType::Int);
    QCOMPARE(nploty->defaultValue.toInt(), 2);

    // The two literal "----EMPTY----" placeholder lines, modeled as
    // optional String fields per the task brief (low-confidence, no
    // Fortran source available to disambiguate their true meaning).
    QVERIFY(empty1 != nullptr);
    QCOMPARE(empty1->type, FieldType::String);
    QCOMPARE(empty1->defaultValue.toString(), QStringLiteral("----EMPTY----"));

    QVERIFY(empty2 != nullptr);
    QCOMPARE(empty2->type, FieldType::String);
    QCOMPARE(empty2->defaultValue.toString(), QStringLiteral("----EMPTY----"));

    // Sequence shape: outfile line, nplotx/nploty line, then two single-field
    // placeholder lines, matching the exact 4-line block transcribed from
    // p5a2.par lines 956-962.
    QCOMPARE(schema->sequence[0].lineFields, QVector<QString>({"outfile"}));
    QCOMPARE(schema->sequence[1].lineFields, QVector<QString>({"nplotx", "nploty"}));
    QCOMPARE(schema->sequence[2].lineFields, QVector<QString>({"empty1"}));
    QCOMPARE(schema->sequence[3].lineFields, QVector<QString>({"empty2"}));
}

void TestSchemaPlotem::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/plotem.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["outfile"] = "plotem.ps";
    values["nplotx"] = 1;
    values["nploty"] = 2;
    values["empty1"] = "----EMPTY----";
    values["empty2"] = "----EMPTY----";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("plotem.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("plotem.ps"));
    QCOMPARE((*readBack)["nplotx"].toInt(), 1);
    QCOMPARE((*readBack)["nploty"].toInt(), 2);
    QCOMPARE((*readBack)["empty1"].toString(), QStringLiteral("----EMPTY----"));
    QCOMPARE((*readBack)["empty2"].toString(), QStringLiteral("----EMPTY----"));
}

QTEST_MAIN(TestSchemaPlotem)
#include "test_schema_plotem.moc"
