#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaLocmap : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaLocmap::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/locmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("locmap"));
    QCOMPARE(schema->executable, QStringLiteral("locmap"));
    QCOMPARE(schema->title, QStringLiteral("LOCMAP"));
    QCOMPARE(schema->fields.size(), 20);
    QCOMPARE(schema->sequence.size(), 13);

    // Structural hint confirmed: no Fortran source is bundled with this repo
    // (unlike most Plan B siblings), so p5a2.par lines 381-397 are the
    // primary ground truth. But a genuine locmap.f/locmap.par pair does
    // exist under gslib2_opt (the brief's "not yet ported" note is stale) —
    // its `read(lin,*)`/`read(lin,'(a40)')` sequence and its own
    // START-OF-PARAMETERS block both match p5a2.par's 13-line layout
    // exactly, confirming the "flat, no repeats" hint: 13 plain reads in a
    // row with no do-loop over a count field.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide convention
    // that the primary output field must be named "outfile" (not "outfl",
    // which is the actual Fortran variable name in locmap.f).
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *icolvr = nullptr;
    const ParameterField *icolor = nullptr;
    const ParameterField *title = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "icolvr") icolvr = &f;
        if (f.name == "icolor") icolor = &f;
        if (f.name == "title") title = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("locmap.ps"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    QVERIFY(icolvr != nullptr);
    QCOMPARE(icolvr->type, FieldType::Int);
    QCOMPARE(icolvr->defaultValue.toInt(), 3);

    // locmap.f's icolor variable (0=gray scale, 1=color scale) is a plain
    // scalar Int read on its own line, distinct from icros/ilog/ilabel.
    QVERIFY(icolor != nullptr);
    QCOMPARE(icolor->type, FieldType::Int);
    QCOMPARE(icolor->defaultValue.toInt(), 1);

    // locmap.f reads title via a fixed-format read(lin,'(a40)') title, so
    // the real program allows embedded spaces (e.g. "Location map").
    QVERIFY(title != nullptr);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Location map"));
}

void TestSchemaLocmap::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/locmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "wells.dat";
    values["icolx"] = 2;
    values["icoly"] = 3;
    values["icolvr"] = 5;
    values["tmin"] = -990.0;
    values["tmax"] = 1.0e21;
    values["outfile"] = "wells_locmap.ps";
    values["xmn"] = -100.0;
    values["xmx"] = 900.0;
    values["ymn"] = 200.0;
    values["ymx"] = 1400.0;
    values["icros"] = 1;
    values["ilog"] = 1;
    values["icolor"] = 0;
    values["ilabel"] = 1;
    values["gmin"] = 0.5;
    values["gmax"] = 25.0;
    values["ginc"] = 2.5;
    values["sizfac"] = 0.75;
    // Gotcha: locmap.f's title read is a fixed-format read(lin,'(a40)'),
    // which tolerates embedded spaces (e.g. the schema default "Location
    // map"). This project's readParFile, however, tokenizes every "line"
    // entry on whitespace and keeps only the first token for a
    // single-field line, so a multi-word value would silently lose
    // everything after its first space on read-back. Use a single-token,
    // non-trivial synthetic value here so the round trip is genuine rather
    // than papering over that limitation.
    values["title"] = "WellLocationsCrossValidation";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("locmap.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("wells.dat"));
    QCOMPARE((*readBack)["icolx"].toInt(), 2);
    QCOMPARE((*readBack)["icoly"].toInt(), 3);
    QCOMPARE((*readBack)["icolvr"].toInt(), 5);
    QCOMPARE((*readBack)["tmin"].toDouble(), -990.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("wells_locmap.ps"));
    QCOMPARE((*readBack)["xmn"].toDouble(), -100.0);
    QCOMPARE((*readBack)["xmx"].toDouble(), 900.0);
    QCOMPARE((*readBack)["ymn"].toDouble(), 200.0);
    QCOMPARE((*readBack)["ymx"].toDouble(), 1400.0);
    QCOMPARE((*readBack)["icros"].toInt(), 1);
    QCOMPARE((*readBack)["ilog"].toInt(), 1);
    QCOMPARE((*readBack)["icolor"].toInt(), 0);
    QCOMPARE((*readBack)["ilabel"].toInt(), 1);
    QCOMPARE((*readBack)["gmin"].toDouble(), 0.5);
    QCOMPARE((*readBack)["gmax"].toDouble(), 25.0);
    QCOMPARE((*readBack)["ginc"].toDouble(), 2.5);
    QCOMPARE((*readBack)["sizfac"].toDouble(), 0.75);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("WellLocationsCrossValidation"));
}

QTEST_MAIN(TestSchemaLocmap)
#include "test_schema_locmap.moc"
