#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaBivplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaBivplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bivplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("bivplt"));
    QCOMPARE(schema->executable, QStringLiteral("bivplt"));
    QCOMPARE(schema->title, QStringLiteral("BIVPLT"));
    QCOMPARE(schema->fields.size(), 26);
    QCOMPARE(schema->sequence.size(), 15);

    // Structural hint confirmed against p5a2.par lines 67-85: fully flat,
    // no countedList/repeatGroup entries.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide convention
    // that the primary output field must be named "outfile" (not "psfl").
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *nclass = nullptr;
    const ParameterField *title = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "nclass") nclass = &f;
        if (f.name == "title") title = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("bivplt.ps"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("data.dat"));

    QVERIFY(nclass != nullptr);
    QCOMPARE(nclass->type, FieldType::Int);
    QCOMPARE(nclass->defaultValue.toInt(), 30);

    QVERIFY(title != nullptr);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Bivariate probability"));
}

void TestSchemaBivplt::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bivplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["icolx"] = 1;
    values["icoly"] = 2;
    values["icolwt"] = 3;
    values["ilogx"] = 0;
    values["ilogy"] = 0;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["xsmthfl"] = "histsmth.sx";
    values["ixvr"] = 1;
    values["ixwt"] = 2;
    values["ysmthfl"] = "histsmth.sy";
    values["iyvr"] = 1;
    values["iywt"] = 2;
    values["bivfl"] = "scatsmth.out";
    values["ibvx"] = 1;
    values["ibvy"] = 2;
    values["ibvwt"] = 3;
    values["outfile"] = "bivplt.ps";
    values["ipixel"] = 1;
    values["icolor"] = 1;
    values["pmin"] = 0.0;
    values["pmax"] = 0.001;
    values["pinc"] = 0.0001;
    values["nclass"] = 30;
    // Note: the schema's own default ("Bivariate probability", matching
    // p5a2.par verbatim) contains a space. The current whitespace-tokenizing
    // parser in ParFile.cpp only reads a single token per String field, so
    // round-tripping a multi-word value is not (yet) supported project-wide
    // -- see test_schema_histplt.cpp / locmap / probplt / scatplt / qpplt,
    // which all use single-token title values here for the same reason.
    values["title"] = "BivariateProbabilityPlot";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("bivplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("data.dat"));
    QCOMPARE((*readBack)["icolx"].toInt(), 1);
    QCOMPARE((*readBack)["icoly"].toInt(), 2);
    QCOMPARE((*readBack)["icolwt"].toInt(), 3);
    QCOMPARE((*readBack)["ilogx"].toInt(), 0);
    QCOMPARE((*readBack)["ilogy"].toInt(), 0);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1e21);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1e21);
    QCOMPARE((*readBack)["xsmthfl"].toString(), QStringLiteral("histsmth.sx"));
    QCOMPARE((*readBack)["ixvr"].toInt(), 1);
    QCOMPARE((*readBack)["ixwt"].toInt(), 2);
    QCOMPARE((*readBack)["ysmthfl"].toString(), QStringLiteral("histsmth.sy"));
    QCOMPARE((*readBack)["iyvr"].toInt(), 1);
    QCOMPARE((*readBack)["iywt"].toInt(), 2);
    QCOMPARE((*readBack)["bivfl"].toString(), QStringLiteral("scatsmth.out"));
    QCOMPARE((*readBack)["ibvx"].toInt(), 1);
    QCOMPARE((*readBack)["ibvy"].toInt(), 2);
    QCOMPARE((*readBack)["ibvwt"].toInt(), 3);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("bivplt.ps"));
    QCOMPARE((*readBack)["ipixel"].toInt(), 1);
    QCOMPARE((*readBack)["icolor"].toInt(), 1);
    QCOMPARE((*readBack)["pmin"].toDouble(), 0.0);
    QCOMPARE((*readBack)["pmax"].toDouble(), 0.001);
    QCOMPARE((*readBack)["pinc"].toDouble(), 0.0001);
    QCOMPARE((*readBack)["nclass"].toInt(), 30);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("BivariateProbabilityPlot"));
}

QTEST_MAIN(TestSchemaBivplt)
#include "test_schema_bivplt.moc"
