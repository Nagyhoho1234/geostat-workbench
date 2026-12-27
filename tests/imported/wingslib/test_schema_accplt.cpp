#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// ACCPLT has no local .f source and no .exe in gslib2_opt, so this is a
// leaf schema test: schema-load assertions plus a round-trip test only.
// No real-executable integration test exists for this program.
class TestSchemaAccplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaAccplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/accplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("accplt"));
    QCOMPARE(schema->executable, QStringLiteral("accplt"));
    QCOMPARE(schema->title, QStringLiteral("ACCPLT"));
    QCOMPARE(schema->fields.size(), 21);
    QCOMPARE(schema->sequence.size(), 11);

    // Structural hint: modeled flat (only the ccdf type=2 branch shown in
    // the p5a2.par demo), no countedList/repeatGroup entries.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check specific fields, including the plan-wide convention that
    // the primary output field must be named "outfile" (not "outfl" or
    // "tempfile").
    const ParameterField *outfile = nullptr;
    const ParameterField *truefile = nullptr;
    const ParameterField *ccdftype = nullptr;
    const ParameterField *icolmean = nullptr;
    const ParameterField *icolvar = nullptr;
    const ParameterField *sumfile = nullptr;
    const ParameterField *probinc = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "truefile") truefile = &f;
        if (f.name == "ccdftype") ccdftype = &f;
        if (f.name == "icolmean") icolmean = &f;
        if (f.name == "icolvar") icolvar = &f;
        if (f.name == "sumfile") sumfile = &f;
        if (f.name == "probinc") probinc = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("temp"));

    QVERIFY(truefile != nullptr);
    QCOMPARE(truefile->type, FieldType::FilePath);
    QCOMPARE(truefile->defaultValue.toString(), QStringLiteral("kriging.out"));

    QVERIFY(ccdftype != nullptr);
    QCOMPARE(ccdftype->type, FieldType::Int);
    QCOMPARE(ccdftype->defaultValue.toInt(), 2);

    QVERIFY(icolmean != nullptr);
    QCOMPARE(icolmean->type, FieldType::Int);
    QCOMPARE(icolmean->defaultValue.toInt(), 5);

    QVERIFY(icolvar != nullptr);
    QCOMPARE(icolvar->type, FieldType::Int);
    QCOMPARE(icolvar->defaultValue.toInt(), 6);

    QVERIFY(sumfile != nullptr);
    QCOMPARE(sumfile->type, FieldType::FilePath);
    QCOMPARE(sumfile->defaultValue.toString(), QStringLiteral("accplt.dat"));

    QVERIFY(probinc != nullptr);
    QCOMPARE(probinc->type, FieldType::Float);
    QCOMPARE(probinc->defaultValue.toDouble(), 0.05);
}

void TestSchemaAccplt::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/accplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // Values transcribed from p5a2.par lines 994-1007 (the ccdf type=2
    // Gaussian demo branch).
    QVariantMap values;
    values["truefile"] = "kriging.out";
    values["icoltrue"] = 4;
    values["ccdftype"] = 2;
    values["nsim"] = 10;
    values["thresh1"] = 0.1;
    values["thresh2"] = 0.2;
    values["thresh3"] = 0.3;
    values["thresh4"] = 0.4;
    values["thresh5"] = 0.5;
    values["thresh6"] = 0.6;
    values["thresh7"] = 0.7;
    values["thresh8"] = 0.8;
    values["thresh9"] = 0.9;
    values["zmin"] = 0.0;
    values["zmax"] = 20000.0;
    values["icolmean"] = 5;
    values["icolvar"] = 6;
    values["realfile"] = "kriging.out";
    values["sumfile"] = "accplt.dat";
    values["outfile"] = "temp";
    values["probinc"] = 0.05;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("accplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["truefile"].toString(), QStringLiteral("kriging.out"));
    QCOMPARE((*readBack)["icoltrue"].toInt(), 4);
    QCOMPARE((*readBack)["ccdftype"].toInt(), 2);
    QCOMPARE((*readBack)["nsim"].toInt(), 10);
    QCOMPARE((*readBack)["thresh1"].toDouble(), 0.1);
    QCOMPARE((*readBack)["thresh2"].toDouble(), 0.2);
    QCOMPARE((*readBack)["thresh3"].toDouble(), 0.3);
    QCOMPARE((*readBack)["thresh4"].toDouble(), 0.4);
    QCOMPARE((*readBack)["thresh5"].toDouble(), 0.5);
    QCOMPARE((*readBack)["thresh6"].toDouble(), 0.6);
    QCOMPARE((*readBack)["thresh7"].toDouble(), 0.7);
    QCOMPARE((*readBack)["thresh8"].toDouble(), 0.8);
    QCOMPARE((*readBack)["thresh9"].toDouble(), 0.9);
    QCOMPARE((*readBack)["zmin"].toDouble(), 0.0);
    QCOMPARE((*readBack)["zmax"].toDouble(), 20000.0);
    QCOMPARE((*readBack)["icolmean"].toInt(), 5);
    QCOMPARE((*readBack)["icolvar"].toInt(), 6);
    QCOMPARE((*readBack)["realfile"].toString(), QStringLiteral("kriging.out"));
    QCOMPARE((*readBack)["sumfile"].toString(), QStringLiteral("accplt.dat"));
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("temp"));
    QCOMPARE((*readBack)["probinc"].toDouble(), 0.05);
}

QTEST_MAIN(TestSchemaAccplt)
#include "test_schema_accplt.moc"
