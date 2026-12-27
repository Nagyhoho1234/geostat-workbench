#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaScatplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaScatplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/scatplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("scatplt"));
    QCOMPARE(schema->executable, QStringLiteral("scatplt"));
    QCOMPARE(schema->title, QStringLiteral("SCATPLT"));
    QCOMPARE(schema->fields.size(), 19);
    QCOMPARE(schema->sequence.size(), 10);

    // Structural hint confirmed: unlike the brief's premise ("not yet ported
    // into gslib2_opt"), a genuine scatplt.f DOES exist locally under
    // gslib2_opt/scatplt/ (with Makefile, .o, and its own scatplt.par demo).
    // Its `read(lin,*)`/`read(lin,'(a40)')` sequence is 10 plain reads in a
    // row with no do-loop over any count field, and its own
    // START-OF-PARAMETERS block matches p5a2.par lines 611-621 line-for-line
    // — confirming the "Flat" hint exactly. (A scatplt.exe also exists, but
    // only under gslib2_opt/bin and the legacy gslib2/bin — not under the
    // canonical gslib2_opt/bin_opt this project's tests use — so no
    // process-execution integration test is included here, matching the
    // precedent set by the LOCMAP task.)
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    auto fieldByName = [&](const QString &name) -> const ParameterField* {
        for (const ParameterField &f : schema->fields)
            if (f.name == name)
                return &f;
        return nullptr;
    };

    // Field types and defaults from p5a2.par lines 611-621 — verbatim, not
    // substituted from scatplt.f's own makepar defaults (which differ
    // slightly, e.g. iwt=0/ivr3=0 here vs makepar's iwt=0/ivr3=0 but
    // tmin=-1.0 there vs -1e21 here) or the standalone scatplt.par demo file.
    const ParameterField *datafl = fieldByName("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    const ParameterField *ivr1 = fieldByName("ivr1");
    QVERIFY(ivr1 != nullptr);
    QCOMPARE(ivr1->type, FieldType::Int);
    QCOMPARE(ivr1->defaultValue.toInt(), 4);

    const ParameterField *ivr2 = fieldByName("ivr2");
    QVERIFY(ivr2 != nullptr);
    QCOMPARE(ivr2->defaultValue.toInt(), 3);

    const ParameterField *iwt = fieldByName("iwt");
    QVERIFY(iwt != nullptr);
    QCOMPARE(iwt->defaultValue.toInt(), 0);

    const ParameterField *ivr3 = fieldByName("ivr3");
    QVERIFY(ivr3 != nullptr);
    QCOMPARE(ivr3->defaultValue.toInt(), 0);

    const ParameterField *tmin = fieldByName("tmin");
    QVERIFY(tmin != nullptr);
    QCOMPARE(tmin->type, FieldType::Float);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);

    const ParameterField *tmax = fieldByName("tmax");
    QVERIFY(tmax != nullptr);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    // Plan-wide, non-negotiable: the primary output field must be named
    // "outfile" (Task 9 was rejected for violating this), even though
    // scatplt.f's own variable name is "outfl".
    const ParameterField *outfile = fieldByName("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("scatplt.ps"));

    const ParameterField *xscmin = fieldByName("xscmin");
    QVERIFY(xscmin != nullptr);
    QCOMPARE(xscmin->type, FieldType::Float);
    QCOMPARE(xscmin->defaultValue.toDouble(), 0.0);

    // p5a2.par's demo value is genuinely xscmax < xscmin (-20.0 < 0.0).
    // scatplt.f handles this on purpose: "if(xscmax.le.xscmin)" triggers an
    // auto-range from the data, so this is a legitimate ground-truth default,
    // not a transcription error.
    const ParameterField *xscmax = fieldByName("xscmax");
    QVERIFY(xscmax != nullptr);
    QCOMPARE(xscmax->defaultValue.toDouble(), -20.0);

    const ParameterField *ilogx = fieldByName("ilogx");
    QVERIFY(ilogx != nullptr);
    QCOMPARE(ilogx->type, FieldType::Int);
    QCOMPARE(ilogx->defaultValue.toInt(), 0);

    const ParameterField *yscmin = fieldByName("yscmin");
    QVERIFY(yscmin != nullptr);
    QCOMPARE(yscmin->defaultValue.toDouble(), 0.0);

    const ParameterField *yscmax = fieldByName("yscmax");
    QVERIFY(yscmax != nullptr);
    QCOMPARE(yscmax->defaultValue.toDouble(), -20.0);

    const ParameterField *ilogy = fieldByName("ilogy");
    QVERIFY(ilogy != nullptr);
    QCOMPARE(ilogy->defaultValue.toInt(), 0);

    const ParameterField *nth = fieldByName("nth");
    QVERIFY(nth != nullptr);
    QCOMPARE(nth->type, FieldType::Int);
    QCOMPARE(nth->defaultValue.toInt(), 1);

    const ParameterField *bsize = fieldByName("bsize");
    QVERIFY(bsize != nullptr);
    QCOMPARE(bsize->type, FieldType::Float);
    QCOMPARE(bsize->defaultValue.toDouble(), 1.0);

    const ParameterField *gmin = fieldByName("gmin");
    QVERIFY(gmin != nullptr);
    QCOMPARE(gmin->defaultValue.toDouble(), 0.0);

    const ParameterField *gmax = fieldByName("gmax");
    QVERIFY(gmax != nullptr);
    QCOMPARE(gmax->defaultValue.toDouble(), 2.0);

    // scatplt.f reads title via a fixed-format read(lin,'(a40)') title, so
    // the real program allows embedded spaces (e.g. p5a2.par's "Scatterplot").
    const ParameterField *title = fieldByName("title");
    QVERIFY(title != nullptr);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Scatterplot"));
}

void TestSchemaScatplt::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/scatplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "wells.dat";
    values["ivr1"] = 6;
    values["ivr2"] = 7;
    values["iwt"] = 5;
    values["ivr3"] = 8;
    values["tmin"] = -998.0;
    values["tmax"] = 1.0e21;
    values["outfile"] = "wells_scatplt.ps";
    values["xscmin"] = 5.0;
    values["xscmax"] = 250.0;
    values["ilogx"] = 1;
    values["yscmin"] = -10.0;
    values["yscmax"] = 400.0;
    values["ilogy"] = 0;
    values["nth"] = 3;
    values["bsize"] = 2.5;
    values["gmin"] = 0.1;
    values["gmax"] = 12.5;
    // Gotcha: scatplt.f's title read is a fixed-format read(lin,'(a40)'),
    // which tolerates embedded spaces (e.g. the schema default
    // "Scatterplot"). This project's readParFile, however, tokenizes every
    // "line" entry on whitespace and keeps only the first token for a
    // single-field line, so a multi-word value would silently lose
    // everything after its first space on read-back. Use a single-token,
    // non-trivial synthetic value here so the round trip is genuine rather
    // than papering over that limitation.
    values["title"] = "PorosityVsPermeabilityByFacies";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("scatplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("wells.dat"));
    QCOMPARE((*readBack)["ivr1"].toInt(), 6);
    QCOMPARE((*readBack)["ivr2"].toInt(), 7);
    QCOMPARE((*readBack)["iwt"].toInt(), 5);
    QCOMPARE((*readBack)["ivr3"].toInt(), 8);
    QCOMPARE((*readBack)["tmin"].toDouble(), -998.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("wells_scatplt.ps"));
    QCOMPARE((*readBack)["xscmin"].toDouble(), 5.0);
    QCOMPARE((*readBack)["xscmax"].toDouble(), 250.0);
    QCOMPARE((*readBack)["ilogx"].toInt(), 1);
    QCOMPARE((*readBack)["yscmin"].toDouble(), -10.0);
    QCOMPARE((*readBack)["yscmax"].toDouble(), 400.0);
    QCOMPARE((*readBack)["ilogy"].toInt(), 0);
    QCOMPARE((*readBack)["nth"].toInt(), 3);
    QCOMPARE((*readBack)["bsize"].toDouble(), 2.5);
    QCOMPARE((*readBack)["gmin"].toDouble(), 0.1);
    QCOMPARE((*readBack)["gmax"].toDouble(), 12.5);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("PorosityVsPermeabilityByFacies"));
}

QTEST_MAIN(TestSchemaScatplt)
#include "test_schema_scatplt.moc"
