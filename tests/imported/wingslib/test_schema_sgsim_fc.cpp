#include <QtTest/QtTest>
#include <QSignalSpy>
#include <QProcess>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestSchemaSgsimFc : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaSgsimFc::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sgsim_fc.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("sgsim_fc"));
    QCOMPARE(schema->executable, QStringLiteral("sgsim_fc"));
    QCOMPARE(schema->title, QStringLiteral("SGSIM_FC"));
    // Two extra fields (colocorr, maxNsec) versus sgsim.json's 53.
    QCOMPARE(schema->fields.size(), 55);
    // Two extra Line entries versus sgsim.json's 31.
    QCOMPARE(schema->sequence.size(), 33);

    for (int i = 0; i < schema->sequence.size() - 1; ++i)
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);

    const SequenceEntry &structures = schema->sequence.last();
    QCOMPARE(structures.kind, SequenceKind::RepeatGroup);
    QCOMPARE(structures.repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(structures.countField, QStringLiteral("nst"));
    QCOMPARE(structures.itemFields.size(), 8);
    QCOMPARE(structures.itemLines.size(), 2);

    // The colocorr and maxNsec lines must appear as their own dedicated,
    // single-field Line entries right after ktype -- the genuine structural
    // difference from sgsim.f (which only reads colocorr conditionally, and
    // never reads maxNsec at all).
    int ktypeIndex = -1, colocorrIndex = -1, maxNsecIndex = -1, lvmflIndex = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind != SequenceKind::Line) continue;
        if (e.lineFields.size() == 1 && e.lineFields[0] == "ktype") ktypeIndex = i;
        if (e.lineFields.size() == 1 && e.lineFields[0] == "colocorr") colocorrIndex = i;
        if (e.lineFields.size() == 1 && e.lineFields[0] == "maxNsec") maxNsecIndex = i;
        if (e.lineFields.size() == 1 && e.lineFields[0] == "lvmfl") lvmflIndex = i;
    }
    QVERIFY(ktypeIndex >= 0);
    QVERIFY(colocorrIndex >= 0);
    QVERIFY(maxNsecIndex >= 0);
    QVERIFY(lvmflIndex >= 0);
    QCOMPARE(colocorrIndex, ktypeIndex + 1);
    QCOMPARE(maxNsecIndex, ktypeIndex + 2);
    QCOMPARE(lvmflIndex, ktypeIndex + 3);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("sgsim_fc.out"));

    const ParameterField *colocorr = findField("colocorr");
    const ParameterField *maxNsec = findField("maxNsec");
    QVERIFY(colocorr != nullptr);
    QVERIFY(maxNsec != nullptr);
    QCOMPARE(colocorr->type, FieldType::Float);
    QCOMPARE(colocorr->defaultValue.toDouble(), 0.7);
    QCOMPARE(maxNsec->type, FieldType::Int);
    QCOMPARE(maxNsec->defaultValue.toInt(), 9);

    // Defaults sourced from gslib2_opt/smoke_test/sgsim_fc.par (p5a2.par has
    // no SGSIM_FC block at all).
    QCOMPARE(findField("datafl")->defaultValue.toString(), QStringLiteral("data.dat"));
    QCOMPARE(findField("ktype")->defaultValue.toInt(), 0);
    QCOMPARE(findField("nst")->defaultValue.toInt(), 1);
    QCOMPARE(findField("c0")->defaultValue.toDouble(), 0.2);
}

void TestSchemaSgsimFc::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sgsim_fc.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0;
    values["ivrl"] = 3; values["iwt"] = 4; values["isecvr"] = 0;
    values["tmin"] = -1.0; values["tmax"] = 1e21;
    values["itrans"] = 1;
    values["transfl"] = "sgsim_fc.trn";
    values["ismooth"] = 0;
    values["smthfl"] = "histsmth.out";
    values["isvr"] = 1; values["iswt"] = 2;
    values["zmin"] = 0.0; values["zmax"] = 20.0;
    values["ltail"] = 1; values["ltpar"] = 0.0;
    values["utail"] = 1; values["utpar"] = 20.0;
    values["idbg"] = 0;
    values["dbgfl"] = "sgsim_fc.dbg";
    values["outfile"] = "sgsim_fc.out";
    values["nsim"] = 1;
    values["nx"] = 50; values["xmn"] = 0.5; values["xsiz"] = 1.0;
    values["ny"] = 50; values["ymn"] = 0.5; values["ysiz"] = 1.0;
    values["nz"] = 1; values["zmn"] = 0.5; values["zsiz"] = 1.0;
    values["seed"] = 69069;
    values["ndmin"] = 0; values["ndmax"] = 8;
    values["nodmax"] = 12;
    values["sstrat"] = 1;
    values["mults"] = 1; values["nmult"] = 3;
    values["noct"] = 0;
    values["radius"] = 20.0; values["radius1"] = 20.0; values["radius2"] = 20.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["ktype"] = 0;
    // Even at ktype=0, sgsim_fc.f reads colocorr/maxNsec unconditionally --
    // this is the crux of the round-trip test.
    values["colocorr"] = 0.7;
    values["maxNsec"] = 9;
    values["lvmfl"] = "ydata.dat";
    values["icollvm"] = 4;
    values["nst"] = 2;
    values["c0"] = 0.2;

    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 8.0}, {"aa1", 8.0}, {"aa2", 8.0}}
               << QVariantMap{{"it", 2}, {"cc", 0.3}, {"ang1", 45.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 15.0}, {"aa1", 10.0}, {"aa2", 5.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("sgsim_fc.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ktype"].toInt(), 0);
    QCOMPARE((*readBack)["colocorr"].toDouble(), 0.7);
    QCOMPARE((*readBack)["maxNsec"].toInt(), 9);
    QCOMPARE((*readBack)["nst"].toInt(), 2);

    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 2);
    QCOMPARE(readStructures[0].toMap()["it"].toInt(), 1);
    QCOMPARE(readStructures[0].toMap()["aa"].toDouble(), 8.0);
    QCOMPARE(readStructures[1].toMap()["it"].toInt(), 2);
    QCOMPARE(readStructures[1].toMap()["ang1"].toDouble(), 45.0);

    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("sgsim_fc.out"));
}

void TestSchemaSgsimFc::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/sgsim_fc.exe";
    if (!QFile::exists(exePath))
        QSKIP("sgsim_fc.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sgsim_fc.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/sgsim_fc.par is a genuinely working reference
    // (its companion sgsim_fc.out already exists alongside it from a prior
    // successful run, non-trivial at 35030 bytes; its datafl "data.dat" is
    // in the same directory). It uses ktype=0 (simple kriging), so this
    // test exercises only the always-read colocorr/maxNsec lines and the
    // single (primary) structures repeat group -- the ktype>=5/6 LMC/MMII
    // extra structure blocks are out of scope per this schema's _note.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/sgsim_fc.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference sgsim_fc.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ktype"].toInt(), 0);
    QCOMPARE((*values)["colocorr"].toDouble(), 0.7);
    QCOMPARE((*values)["maxNsec"].toInt(), 9);
    QCOMPARE((*values)["nst"].toInt(), 1);
    QVariantList structures = (*values)["structures"].toList();
    QCOMPARE(structures.size(), 1);

    // Gotcha #1: sgsim_fc.f reads file names with a fixed read(lin,'(a40)')
    // format -- a hard 40-character limit -- so long absolute paths silently
    // truncate. Copy the referenced input data file into the isolated work
    // dir under a short local name.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["transfl"] = "sgsim_fc.trn";
    (*values)["dbgfl"] = "sgsim_fc.dbg";
    (*values)["outfile"] = "sgsim_fc.out";
    // ismooth=0 and ktype=0 for this reference, so smthfl/lvmfl are never
    // opened by the program -- leave them as the (nonexistent, in this work
    // dir) reference names, same reasoning as schemas/sgsim.json's own test.

    QString parPath = workDir.filePath("sgsim_fc.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // sgsim_fc.f has getarg (confirmed by grep, same as sgsim.f), so the
    // .par filename can be passed as a normal CLI argument via
    // ProcessRunner.
    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    runner.run(exePath, {"sgsim_fc.par"}, workDir.path());
    QVERIFY(finishedSpy.wait(30000));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 -- exit code 0 alone never proves success. Assert
    // exit code AND the output file's existence/non-trivial size.
    QCOMPARE(finishedSpy.first().first().toInt(), 0);
    QString outPath = workDir.filePath("sgsim_fc.out");
    QVERIFY2(QFile::exists(outPath), "sgsim_fc.out was not created");
    QFileInfo outInfo(outPath);
    QVERIFY2(outInfo.size() > 0, "sgsim_fc.out was created but is empty");
    QVERIFY2(outInfo.size() > 1000, qPrintable(QString("sgsim_fc.out suspiciously small: %1 bytes").arg(outInfo.size())));
}

QTEST_MAIN(TestSchemaSgsimFc)
#include "test_schema_sgsim_fc.moc"
