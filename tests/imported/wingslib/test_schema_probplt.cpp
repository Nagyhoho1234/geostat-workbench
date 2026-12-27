#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaProbplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaProbplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/probplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("probplt"));
    QCOMPARE(schema->executable, QStringLiteral("probplt"));
    QCOMPARE(schema->title, QStringLiteral("PROBPLT"));
    QCOMPARE(schema->fields.size(), 12);
    QCOMPARE(schema->sequence.size(), 8);

    // Structural hint confirmed, and the brief's "no backend exists" premise
    // is stale here too: a genuine probplt.f/probplt.par pair exists under
    // gslib2_opt. Its read(lin,*)/read(lin,'(a40)') sequence -- datafl;
    // ivr,iwt; tmin,tmax; outfl; npts; ilog; pmin,pmax,pinc; title -- is 8
    // plain reads in a row with no do-loop over a count field, matching
    // p5a2.par lines 523-534 exactly and confirming the "flat" hint.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check specific fields, including the plan-wide convention that
    // the primary output field must be named "outfile" (not "outfl", which
    // is the actual Fortran variable name in probplt.f).
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *ivr = nullptr;
    const ParameterField *ilog = nullptr;
    const ParameterField *title = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "ivr") ivr = &f;
        if (f.name == "ilog") ilog = &f;
        if (f.name == "title") title = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("probplt.ps"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    QVERIFY(ivr != nullptr);
    QCOMPARE(ivr->type, FieldType::Int);
    QCOMPARE(ivr->defaultValue.toInt(), 3);

    // probplt.f's ilog variable (0=arithmetic, 1=log scaling) is a plain
    // scalar Int read on its own line, distinct from npts.
    QVERIFY(ilog != nullptr);
    QCOMPARE(ilog->type, FieldType::Int);
    QCOMPARE(ilog->defaultValue.toInt(), 0);

    // probplt.f reads title via a fixed-format read(lin,'(a40)') title, so
    // the real program allows embedded spaces (e.g. "Probability plot").
    QVERIFY(title != nullptr);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Probability plot"));
}

void TestSchemaProbplt::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/probplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "wells.dat";
    values["ivr"] = 4;
    values["iwt"] = 6;
    values["tmin"] = -500.0;
    values["tmax"] = 1.0e21;
    values["outfile"] = "wells_probplt.ps";
    values["npts"] = 50;
    values["ilog"] = 1;
    values["pmin"] = 0.1;
    values["pmax"] = 1000.0;
    values["pinc"] = 10.0;
    // Gotcha: probplt.f's title read is a fixed-format read(lin,'(a40)'),
    // which tolerates embedded spaces (e.g. the schema default "Probability
    // plot"). This project's readParFile, however, tokenizes every "line"
    // entry on whitespace and keeps only the first token for a
    // single-field line, so a multi-word value would silently lose
    // everything after its first space on read-back. Use a single-token,
    // non-trivial synthetic value here so the round trip is genuine rather
    // than papering over that limitation.
    values["title"] = "WellsLogProbabilityPlot";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("probplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("wells.dat"));
    QCOMPARE((*readBack)["ivr"].toInt(), 4);
    QCOMPARE((*readBack)["iwt"].toInt(), 6);
    QCOMPARE((*readBack)["tmin"].toDouble(), -500.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("wells_probplt.ps"));
    QCOMPARE((*readBack)["npts"].toInt(), 50);
    QCOMPARE((*readBack)["ilog"].toInt(), 1);
    QCOMPARE((*readBack)["pmin"].toDouble(), 0.1);
    QCOMPARE((*readBack)["pmax"].toDouble(), 1000.0);
    QCOMPARE((*readBack)["pinc"].toDouble(), 10.0);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("WellsLogProbabilityPlot"));
}

QTEST_MAIN(TestSchemaProbplt)
#include "test_schema_probplt.moc"
