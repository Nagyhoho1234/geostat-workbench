#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaBootcorr : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaBootcorr::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bootcorr.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("bootcorr"));
    QCOMPARE(schema->executable, QStringLiteral("bootcorr"));
    QCOMPARE(schema->title, QStringLiteral("BOOTCORR"));
    QCOMPARE(schema->fields.size(), 8);
    QCOMPARE(schema->sequence.size(), 5);

    // No Fortran source for bootcorr exists anywhere under gslib2_opt (confirmed
    // by directory search -- unlike LOCMAP, this program has genuinely not been
    // ported), so p5a2.par lines 1016-1023 (identically duplicated at p5a8.par
    // lines 1016-1023) are the only ground truth. That block is 5 plain reads
    // in a row with no do-loop/count field, confirming the "flat" hint.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check specific fields, including the plan-wide convention that the
    // primary output field must be named "outfile".
    const ParameterField *outfile = nullptr;
    const ParameterField *datafile = nullptr;
    const ParameterField *icolvr1 = nullptr;
    const ParameterField *icolvr2 = nullptr;
    const ParameterField *icolwt = nullptr;
    const ParameterField *num = nullptr;
    const ParameterField *nset = nullptr;
    const ParameterField *seed = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafile") datafile = &f;
        if (f.name == "icolvr1") icolvr1 = &f;
        if (f.name == "icolvr2") icolvr2 = &f;
        if (f.name == "icolwt") icolwt = &f;
        if (f.name == "num") num = &f;
        if (f.name == "nset") nset = &f;
        if (f.name == "seed") seed = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("corr.dat"));

    QVERIFY(datafile != nullptr);
    QCOMPARE(datafile->type, FieldType::FilePath);
    QCOMPARE(datafile->defaultValue.toString(), QStringLiteral("2DWellData.dat"));

    QVERIFY(icolvr1 != nullptr);
    QCOMPARE(icolvr1->type, FieldType::Int);
    QCOMPARE(icolvr1->defaultValue.toInt(), 4);

    QVERIFY(icolvr2 != nullptr);
    QCOMPARE(icolvr2->type, FieldType::Int);
    QCOMPARE(icolvr2->defaultValue.toInt(), 6);

    QVERIFY(icolwt != nullptr);
    QCOMPARE(icolwt->type, FieldType::Int);
    QCOMPARE(icolwt->defaultValue.toInt(), 0);

    QVERIFY(num != nullptr);
    QCOMPARE(num->type, FieldType::Int);
    QCOMPARE(num->defaultValue.toInt(), 62);

    QVERIFY(nset != nullptr);
    QCOMPARE(nset->type, FieldType::Int);
    QCOMPARE(nset->defaultValue.toInt(), 1000);

    QVERIFY(seed != nullptr);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 69069);
}

void TestSchemaBootcorr::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bootcorr.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "porosity_permeability.dat";
    values["icolvr1"] = 7;
    values["icolvr2"] = 9;
    values["icolwt"] = 2;
    values["outfile"] = "porosity_permeability_corr.dat";
    values["num"] = 48;
    values["nset"] = 2500;
    values["seed"] = 130625;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("bootcorr.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafile"].toString(), QStringLiteral("porosity_permeability.dat"));
    QCOMPARE((*readBack)["icolvr1"].toInt(), 7);
    QCOMPARE((*readBack)["icolvr2"].toInt(), 9);
    QCOMPARE((*readBack)["icolwt"].toInt(), 2);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("porosity_permeability_corr.dat"));
    QCOMPARE((*readBack)["num"].toInt(), 48);
    QCOMPARE((*readBack)["nset"].toInt(), 2500);
    QCOMPARE((*readBack)["seed"].toInt(), 130625);
}

QTEST_MAIN(TestSchemaBootcorr)
#include "test_schema_bootcorr.moc"
