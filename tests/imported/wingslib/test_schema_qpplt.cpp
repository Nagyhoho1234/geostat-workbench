#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaQpplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaQpplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/qpplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("qpplt"));
    QCOMPARE(schema->executable, QStringLiteral("qpplt"));
    QCOMPARE(schema->title, QStringLiteral("QPPLT"));
    QCOMPARE(schema->fields.size(), 17);
    QCOMPARE(schema->sequence.size(), 12);

    // Structural hint confirmed, and this time going further than the brief
    // expected: the plan's "no backend exists / not yet ported" premise for
    // QPPLT is stale, just like the LOCMAP sibling task discovered. A real
    // qpplt.f/qpplt.par/qpplt.exe trio exists under
    // C:\Codename_EpicFury\gslib2_opt\qpplt\. qpplt.f's parameter-file read
    // block (12 plain `read(lin,...)` statements, no do-loop over a count
    // field) matches p5a2.par lines 535-550 exactly in field count and
    // grouping, confirming the "flat, two files compared, no repeats" hint.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check specific fields, including the plan-wide convention that
    // the primary output field must be named "outfile" (not "outfl", which
    // is the actual Fortran variable name in qpplt.f).
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl1 = nullptr;
    const ParameterField *datafl2 = nullptr;
    const ParameterField *ivr1 = nullptr;
    const ParameterField *qqorpp = nullptr;
    const ParameterField *title = nullptr;
    const ParameterField *xscmin = nullptr;
    const ParameterField *xscmax = nullptr;
    const ParameterField *yscmin = nullptr;
    const ParameterField *yscmax = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl1") datafl1 = &f;
        if (f.name == "datafl2") datafl2 = &f;
        if (f.name == "ivr1") ivr1 = &f;
        if (f.name == "qqorpp") qqorpp = &f;
        if (f.name == "title") title = &f;
        if (f.name == "xscmin") xscmin = &f;
        if (f.name == "xscmax") xscmax = &f;
        if (f.name == "yscmin") yscmin = &f;
        if (f.name == "yscmax") yscmax = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("qpplt.ps"));

    QVERIFY(datafl1 != nullptr);
    QCOMPARE(datafl1->type, FieldType::FilePath);
    QCOMPARE(datafl1->defaultValue.toString(), QStringLiteral("cluster.dat"));

    QVERIFY(datafl2 != nullptr);
    QCOMPARE(datafl2->type, FieldType::FilePath);
    QCOMPARE(datafl2->defaultValue.toString(), QStringLiteral("data.dat"));

    QVERIFY(ivr1 != nullptr);
    QCOMPARE(ivr1->type, FieldType::Int);
    QCOMPARE(ivr1->defaultValue.toInt(), 3);

    QVERIFY(qqorpp != nullptr);
    QCOMPARE(qqorpp->type, FieldType::Int);
    QCOMPARE(qqorpp->defaultValue.toInt(), 0);

    QVERIFY(title != nullptr);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("QQ plot"));

    // p5a2.par lines 547-548: "0.0 -20.0 -X minimum and maximum" / same for Y.
    // qpplt.f uses xscmax<=xscmin (and yscmax<=yscmin) as an auto-scale
    // trigger, so xscmax/yscmax must default negative (below xscmin/yscmin)
    // to enable auto-scaling; a positive default silently disables it.
    QVERIFY(xscmin != nullptr);
    QCOMPARE(xscmin->type, FieldType::Float);
    QCOMPARE(xscmin->defaultValue.toDouble(), 0.0);

    QVERIFY(xscmax != nullptr);
    QCOMPARE(xscmax->type, FieldType::Float);
    QCOMPARE(xscmax->defaultValue.toDouble(), -20.0);

    QVERIFY(yscmin != nullptr);
    QCOMPARE(yscmin->type, FieldType::Float);
    QCOMPARE(yscmin->defaultValue.toDouble(), 0.0);

    QVERIFY(yscmax != nullptr);
    QCOMPARE(yscmax->type, FieldType::Float);
    QCOMPARE(yscmax->defaultValue.toDouble(), -20.0);
}

void TestSchemaQpplt::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/qpplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl1"] = "wells_a.dat";
    values["ivr1"] = 4;
    values["iwt1"] = 5;
    values["datafl2"] = "wells_b.dat";
    values["ivr2"] = 2;
    values["iwt2"] = 0;
    values["tmin"] = -850.0;
    values["tmax"] = 1.0e21;
    values["outfile"] = "wells_qpplt.ps";
    values["qqorpp"] = 1;
    values["npoints"] = 1500;
    values["xscmin"] = -5.0;
    values["xscmax"] = 45.0;
    values["yscmin"] = 0.0;
    values["yscmax"] = 60.0;
    values["ilog"] = 1;
    // qpplt.f reads title via a fixed-format read(lin,'(a40)') title, so the
    // real program tolerates embedded spaces (e.g. the schema default "QQ
    // plot"). This project's readParFile, however, tokenizes every "line"
    // entry on whitespace and keeps only the first token for a
    // single-field line, so a multi-word value would silently lose
    // everything after its first space on read-back. Use a single-token,
    // non-trivial synthetic value here so the round trip is genuine rather
    // than papering over that limitation.
    values["title"] = "WellsA_Versus_WellsB_PPplot";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("qpplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl1"].toString(), QStringLiteral("wells_a.dat"));
    QCOMPARE((*readBack)["ivr1"].toInt(), 4);
    QCOMPARE((*readBack)["iwt1"].toInt(), 5);
    QCOMPARE((*readBack)["datafl2"].toString(), QStringLiteral("wells_b.dat"));
    QCOMPARE((*readBack)["ivr2"].toInt(), 2);
    QCOMPARE((*readBack)["iwt2"].toInt(), 0);
    QCOMPARE((*readBack)["tmin"].toDouble(), -850.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("wells_qpplt.ps"));
    QCOMPARE((*readBack)["qqorpp"].toInt(), 1);
    QCOMPARE((*readBack)["npoints"].toInt(), 1500);
    QCOMPARE((*readBack)["xscmin"].toDouble(), -5.0);
    QCOMPARE((*readBack)["xscmax"].toDouble(), 45.0);
    QCOMPARE((*readBack)["yscmin"].toDouble(), 0.0);
    QCOMPARE((*readBack)["yscmax"].toDouble(), 60.0);
    QCOMPARE((*readBack)["ilog"].toInt(), 1);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("WellsA_Versus_WellsB_PPplot"));
}

QTEST_MAIN(TestSchemaQpplt)
#include "test_schema_qpplt.moc"
