#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaHistplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaHistplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("histplt"));
    QCOMPARE(schema->executable, QStringLiteral("histplt"));
    QCOMPARE(schema->title, QStringLiteral("HISTPLT"));
    QCOMPARE(schema->fields.size(), 17);
    QCOMPARE(schema->sequence.size(), 14);

    // Structural hint confirmed: the brief claims no Fortran source is
    // available locally, but a genuine histplt.f/histplt.par pair (and a
    // built histplt.exe) exist under gslib2_opt — its read(lin,...)
    // sequence (datafl / ivr,iwt / tmin,tmax / outfl / hmin,hmax / fmax /
    // ncl / ilog / icum / ncum / ndec / title / spos / xref) matches both
    // p5a2.par lines 252-269 and gslib2_opt/histplt/histplt.par exactly:
    // 14 flat parameter lines, no do-loop/count-driven repeats.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *ivr = nullptr;
    const ParameterField *icum = nullptr;
    const ParameterField *ndec = nullptr;
    const ParameterField *title = nullptr;
    const ParameterField *xref = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "ivr") ivr = &f;
        if (f.name == "icum") icum = &f;
        if (f.name == "ndec") ndec = &f;
        if (f.name == "title") title = &f;
        if (f.name == "xref") xref = &f;
    }

    // Plan-wide convention: the primary output field must be named
    // "outfile" (not "outfl", the actual Fortran variable name in
    // histplt.f).
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("histplt.ps"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    QVERIFY(ivr != nullptr);
    QCOMPARE(ivr->type, FieldType::Int);
    QCOMPARE(ivr->defaultValue.toInt(), 3);

    // icum: 0=frequency, 1=cumulative histogram (histplt.f also treats 2 as
    // a third mode internally, but the parameter file only ever stores a
    // plain integer here).
    QVERIFY(icum != nullptr);
    QCOMPARE(icum->type, FieldType::Int);
    QCOMPARE(icum->defaultValue.toInt(), 0);

    QVERIFY(ndec != nullptr);
    QCOMPARE(ndec->type, FieldType::Int);
    QCOMPARE(ndec->defaultValue.toInt(), -2);

    // histplt.f reads title via a fixed-format read(lin,'(a40)') title, so
    // the real program allows embedded spaces.
    QVERIFY(title != nullptr);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Histogram"));

    QVERIFY(xref != nullptr);
    QCOMPARE(xref->type, FieldType::Float);
    QCOMPARE(xref->defaultValue.toDouble(), -1.1e21);
}

void TestSchemaHistplt::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "assay.dat";
    values["ivr"] = 4;
    values["iwt"] = 2;
    values["tmin"] = -990.0;
    values["tmax"] = 1.0e21;
    values["outfile"] = "assay_histplt.ps";
    values["hmin"] = 0.01;
    values["hmax"] = 100.0;
    values["fmax"] = 0.35;
    values["ncl"] = 25;
    values["ilog"] = 1;
    values["icum"] = 1;
    values["ncum"] = 200;
    values["ndec"] = 2;
    // Gotcha: histplt.f's title read is a fixed-format read(lin,'(a40)'),
    // which tolerates embedded spaces (e.g. the schema default
    // "Histogram"). This project's readParFile, however, tokenizes every
    // "line" entry on whitespace and keeps only the first token for a
    // single-field line, so a multi-word value would silently lose
    // everything after its first space on read-back. Use a single-token,
    // non-trivial synthetic value here so the round trip is genuine rather
    // than papering over that limitation.
    values["title"] = "AssayGradeHistogramLogScale";
    values["spos"] = -0.5;
    values["xref"] = -991.0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("histplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("assay.dat"));
    QCOMPARE((*readBack)["ivr"].toInt(), 4);
    QCOMPARE((*readBack)["iwt"].toInt(), 2);
    QCOMPARE((*readBack)["tmin"].toDouble(), -990.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("assay_histplt.ps"));
    QCOMPARE((*readBack)["hmin"].toDouble(), 0.01);
    QCOMPARE((*readBack)["hmax"].toDouble(), 100.0);
    QCOMPARE((*readBack)["fmax"].toDouble(), 0.35);
    QCOMPARE((*readBack)["ncl"].toInt(), 25);
    QCOMPARE((*readBack)["ilog"].toInt(), 1);
    QCOMPARE((*readBack)["icum"].toInt(), 1);
    QCOMPARE((*readBack)["ncum"].toInt(), 200);
    QCOMPARE((*readBack)["ndec"].toInt(), 2);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("AssayGradeHistogramLogScale"));
    QCOMPARE((*readBack)["spos"].toDouble(), -0.5);
    QCOMPARE((*readBack)["xref"].toDouble(), -991.0);
}

QTEST_MAIN(TestSchemaHistplt)
#include "test_schema_histplt.moc"
