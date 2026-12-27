#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaBootavg : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaBootavg::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bootavg.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("bootavg"));
    QCOMPARE(schema->executable, QStringLiteral("bootavg"));
    QCOMPARE(schema->title, QStringLiteral("BOOTAVG"));
    QCOMPARE(schema->fields.size(), 8);
    QCOMPARE(schema->sequence.size(), 5);

    // Structural hint confirmed: no Fortran source is bundled anywhere under
    // gslib2_opt for this program (unlike LOCMAP, which turned out to have a
    // real backend despite the plan's premise) — p5a2.par lines 1008-1015 is
    // the only ground truth. Its 5-line START-OF-PARAMETERS block is a
    // straight sequence of plain reads with no do-loop over a count field,
    // confirming the "flat" hint.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide convention
    // that the primary output field must be named "outfile".
    const ParameterField *datafl = nullptr;
    const ParameterField *icolvr = nullptr;
    const ParameterField *icolwt = nullptr;
    const ParameterField *outfile = nullptr;
    const ParameterField *ndraw = nullptr;
    const ParameterField *nset = nullptr;
    const ParameterField *cutoff = nullptr;
    const ParameterField *seed = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "datafl") datafl = &f;
        if (f.name == "icolvr") icolvr = &f;
        if (f.name == "icolwt") icolwt = &f;
        if (f.name == "outfile") outfile = &f;
        if (f.name == "ndraw") ndraw = &f;
        if (f.name == "nset") nset = &f;
        if (f.name == "cutoff") cutoff = &f;
        if (f.name == "seed") seed = &f;
    }

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("2DWellData.dat"));

    QVERIFY(icolvr != nullptr);
    QCOMPARE(icolvr->type, FieldType::Int);
    QCOMPARE(icolvr->defaultValue.toInt(), 4);

    QVERIFY(icolwt != nullptr);
    QCOMPARE(icolwt->type, FieldType::Int);
    QCOMPARE(icolwt->defaultValue.toInt(), 0);

    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("avg.dat"));

    QVERIFY(ndraw != nullptr);
    QCOMPARE(ndraw->type, FieldType::Int);
    QCOMPARE(ndraw->defaultValue.toInt(), 62);

    QVERIFY(nset != nullptr);
    QCOMPARE(nset->type, FieldType::Int);
    QCOMPARE(nset->defaultValue.toInt(), 1000);

    QVERIFY(cutoff != nullptr);
    QCOMPARE(cutoff->type, FieldType::Float);
    QCOMPARE(cutoff->defaultValue.toDouble(), 0.0);

    QVERIFY(seed != nullptr);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 69069);
}

void TestSchemaBootavg::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bootavg.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "WellPorosity.dat";
    values["icolvr"] = 5;
    values["icolwt"] = 6;
    values["outfile"] = "porosity_boot.avg";
    values["ndraw"] = 75;
    values["nset"] = 2500;
    values["cutoff"] = 0.15;
    values["seed"] = 132241;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("bootavg.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("WellPorosity.dat"));
    QCOMPARE((*readBack)["icolvr"].toInt(), 5);
    QCOMPARE((*readBack)["icolwt"].toInt(), 6);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("porosity_boot.avg"));
    QCOMPARE((*readBack)["ndraw"].toInt(), 75);
    QCOMPARE((*readBack)["nset"].toInt(), 2500);
    QCOMPARE((*readBack)["cutoff"].toDouble(), 0.15);
    QCOMPARE((*readBack)["seed"].toInt(), 132241);
}

QTEST_MAIN(TestSchemaBootavg)
#include "test_schema_bootavg.moc"
