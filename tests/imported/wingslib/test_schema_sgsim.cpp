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

class TestSchemaSgsim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaSgsim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sgsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("sgsim"));
    QCOMPARE(schema->executable, QStringLiteral("sgsim"));
    QCOMPARE(schema->title, QStringLiteral("SGSIM"));
    QCOMPARE(schema->fields.size(), 53);
    QCOMPARE(schema->sequence.size(), 31);

    // Every entry but the last is a plain line; the last is the single
    // trailing repeat group (variogram structures, count = nst), matching
    // the structural hint (verified against sgsim.f's readparm) and the
    // pattern established for anneal/gam.
    for (int i = 0; i < schema->sequence.size() - 1; ++i)
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);

    const SequenceEntry &structures = schema->sequence.last();
    QCOMPARE(structures.kind, SequenceKind::RepeatGroup);
    QCOMPARE(structures.repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(structures.countField, QStringLiteral("nst"));
    QCOMPARE(structures.itemFields.size(), 8);
    QCOMPARE(structures.itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(structures.itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(structures.itemFields[2].name, QStringLiteral("ang1"));
    QCOMPARE(structures.itemFields[3].name, QStringLiteral("ang2"));
    QCOMPARE(structures.itemFields[4].name, QStringLiteral("ang3"));
    QCOMPARE(structures.itemFields[5].name, QStringLiteral("aa"));
    QCOMPARE(structures.itemFields[6].name, QStringLiteral("aa1"));
    QCOMPARE(structures.itemFields[7].name, QStringLiteral("aa2"));
    // Two physical lines per structure repetition:
    // "it cc ang1 ang2 ang3" then "aa aa1 aa2".
    QCOMPARE(structures.itemLines.size(), 2);
    QCOMPARE(structures.itemLines[0].size(), 5);
    QCOMPARE(structures.itemLines[1].size(), 3);

    // outfile is the plan-wide mandatory name for the primary output field.
    bool foundOutfile = false;
    for (const ParameterField &f : schema->fields)
        if (f.name == "outfile") { foundOutfile = true; QCOMPARE(f.type, FieldType::FilePath); }
    QVERIFY(foundOutfile);

    // Spot-check a handful of fields/defaults sourced from p5a2.par lines
    // 648-684 (the FIRST of the two duplicate SGSIM blocks in that file).
    QMap<QString, ParameterField> byName;
    for (const ParameterField &f : schema->fields)
        byName.insert(f.name, f);
    QCOMPARE(byName["datafl"].defaultValue.toString(), QStringLiteral("cluster.dat"));
    QCOMPARE(byName["ivrl"].defaultValue.toInt(), 3);
    QCOMPARE(byName["iwt"].defaultValue.toInt(), 0);
    QCOMPARE(byName["itrans"].defaultValue.toInt(), 1);
    QCOMPARE(byName["outfile"].defaultValue.toString(), QStringLiteral("sgsim.out"));
    QCOMPARE(byName["nx"].defaultValue.toInt(), 50);
    QCOMPARE(byName["seed"].defaultValue.toInt(), 69069);
    QCOMPARE(byName["nodmax"].defaultValue.toInt(), 12);
    QCOMPARE(byName["ktype"].defaultValue.toInt(), 0);
    QCOMPARE(byName["icollvm"].defaultValue.toInt(), 1);
    QCOMPARE(byName["nst"].defaultValue.toInt(), 1);
    QCOMPARE(byName["c0"].defaultValue.toDouble(), 0.1);
}

void TestSchemaSgsim::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sgsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "cluster.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0;
    values["ivrl"] = 3; values["iwt"] = 0; values["isecvr"] = 0;
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["itrans"] = 1;
    values["transfl"] = "sgsim.trn";
    values["ismooth"] = 0;
    values["smthfl"] = "histsmth.out";
    values["isvr"] = 1; values["iswt"] = 2;
    values["zmin"] = 0.0; values["zmax"] = 15.0;
    values["ltail"] = 1; values["ltpar"] = 0.0;
    values["utail"] = 1; values["utpar"] = 15.0;
    values["idbg"] = 0;
    values["dbgfl"] = "sgsim.dbg";
    values["outfile"] = "sgsim.out";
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
    values["radius"] = 10.0; values["radius1"] = 10.0; values["radius2"] = 10.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["ktype"] = 0;
    values["lvmfl"] = "ydata.dat";
    values["icollvm"] = 1;
    values["nst"] = 3;
    values["c0"] = 0.1;

    // nst=3, so the repeat group must carry exactly 3 structure entries.
    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 5.0}, {"aa1", 5.0}, {"aa2", 5.0}}
               << QVariantMap{{"it", 2}, {"cc", 0.3}, {"ang1", 45.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 10.0}, {"aa1", 8.0}, {"aa2", 3.0}}
               << QVariantMap{{"it", 3}, {"cc", 0.1}, {"ang1", 90.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 20.0}, {"aa1", 15.0}, {"aa2", 5.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("sgsim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["nst"].toInt(), 3);
    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 3);

    struct Expected { int it; double cc, ang1, ang2, ang3, aa, aa1, aa2; };
    const Expected expected[3] = {
        {1, 0.5, 0.0, 0.0, 0.0, 5.0, 5.0, 5.0},
        {2, 0.3, 45.0, 0.0, 0.0, 10.0, 8.0, 3.0},
        {3, 0.1, 90.0, 0.0, 0.0, 20.0, 15.0, 5.0},
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readStructures[i].toMap();
        QCOMPARE(item["it"].toInt(), expected[i].it);
        QCOMPARE(item["cc"].toDouble(), expected[i].cc);
        QCOMPARE(item["ang1"].toDouble(), expected[i].ang1);
        QCOMPARE(item["aa"].toDouble(), expected[i].aa);
        QCOMPARE(item["aa1"].toDouble(), expected[i].aa1);
        QCOMPARE(item["aa2"].toDouble(), expected[i].aa2);
    }

    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("sgsim.out"));
    QCOMPARE((*readBack)["nx"].toInt(), 50);
}

void TestSchemaSgsim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/sgsim.exe";
    if (!QFile::exists(exePath))
        QSKIP("sgsim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sgsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/sgsim/sgsim.par (the folder named after the program) is a
    // documentation template shipped alongside the source, not a verified
    // run — its companion output files aren't present. Instead use
    // gslib2_opt/smoke_test/sgsim.par: a genuinely working reference (its
    // companion sgsim_run.out/.dbg/.trn already exist alongside it from a
    // prior successful run, sgsim_run.out is 35KB — non-trivial) that reads
    // a single small self-contained data file, data.dat.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/sgsim.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference sgsim.par found in gslib2_opt/smoke_test — skipping integration test");

    // Per Task 6-9's strategy: read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file. This exercises the trailing repeat
    // group (variogram structures, keyed off nst) against a real, known-good
    // .par rather than merely copying it verbatim.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nst"].toInt(), 1);
    QVariantList structures = (*values)["structures"].toList();
    QCOMPARE(structures.size(), 1);
    QCOMPARE((*values)["ktype"].toInt(), 0);

    // Gotcha #1: sgsim.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Copy the referenced input data file into the isolated work
    // dir under a short local name and point the regenerated .par at that
    // name instead, keeping every path well under 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["transfl"] = "sgsim.trn";
    (*values)["dbgfl"] = "sgsim.dbg";
    (*values)["outfile"] = "sgsim.out";
    // ismooth=0 and ktype=0 for this reference, so smthfl/lvmfl are never
    // opened by the program — leave them as the (nonexistent, in this work
    // dir) reference names; sgsim.f only inquires their existence when
    // ismooth==1 / ktype>=2.

    QString parPath = workDir.filePath("sgsim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // sgsim.f has `call getarg(1,str)` (confirmed by reading the source),
    // so the .par filename can be passed as a normal CLI argument via
    // ProcessRunner — no stdin-redirection workaround needed (unlike
    // anneal.f/gam.f/bicalib.f, which lack getarg).
    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    runner.run(exePath, {"sgsim.par"}, workDir.path());
    QVERIFY(finishedSpy.wait(30000));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert
    // exit code AND the output file's existence/non-trivial size.
    QCOMPARE(finishedSpy.first().first().toInt(), 0);
    QString outPath = workDir.filePath("sgsim.out");
    QVERIFY2(QFile::exists(outPath), "sgsim.out was not created");
    QFileInfo outInfo(outPath);
    QVERIFY2(outInfo.size() > 0, "sgsim.out was created but is empty");
    // 50x50x1 = 2500 simulated nodes plus a 3-line GEO-EAS header, each
    // value line at least a few bytes -- expect well over a few KB.
    QVERIFY2(outInfo.size() > 1000, qPrintable(QString("sgsim.out suspiciously small: %1 bytes").arg(outInfo.size())));
}

QTEST_MAIN(TestSchemaSgsim)
#include "test_schema_sgsim.moc"
