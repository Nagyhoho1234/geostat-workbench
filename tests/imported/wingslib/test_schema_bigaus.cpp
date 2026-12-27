#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaBigaus : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsCountedListAndRepeatGroups();
    void runsRealExecutableIfAvailable();
};

void TestSchemaBigaus::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bigaus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("bigaus"));
    QCOMPARE(schema->executable, QStringLiteral("bigaus"));
    QCOMPARE(schema->title, QStringLiteral("BIGAUS"));
    QCOMPARE(schema->fields.size(), 6);
    QCOMPARE(schema->sequence.size(), 7);

    // Field name/type/default spot checks.
    QMap<QString, const ParameterField *> byName;
    for (const ParameterField &f : schema->fields)
        byName.insert(f.name, &f);
    QVERIFY(byName.contains("outfile"));
    QCOMPARE(byName["outfile"]->type, FieldType::FilePath);
    QCOMPARE(byName["outfile"]->defaultValue.toString(), QStringLiteral("bigaus.out"));
    QVERIFY(byName.contains("ncut"));
    QCOMPARE(byName["ncut"]->type, FieldType::Int);
    QCOMPARE(byName["ncut"]->defaultValue.toInt(), 3);
    QVERIFY(byName.contains("ndir"));
    QCOMPARE(byName["ndir"]->defaultValue.toInt(), 1);
    QVERIFY(byName.contains("nlag"));
    QCOMPARE(byName["nlag"]->defaultValue.toInt(), 20);
    QVERIFY(byName.contains("nst"));
    QCOMPARE(byName["nst"]->defaultValue.toInt(), 1);
    QVERIFY(byName.contains("c0"));
    QCOMPARE(byName["c0"]->type, FieldType::Float);
    QCOMPARE(byName["c0"]->defaultValue.toDouble(), 0.1);

    // Sequence kinds, in the order bigaus.f's readparm section reads them:
    // outfl, ncut, (cutoffs), ndir+nlag, (directions)*ndir, nst+c0, (structures)*nst.
    QCOMPARE(schema->sequence[0].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[0].lineFields, QVector<QString>{"outfile"});
    QCOMPARE(schema->sequence[1].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[1].lineFields, QVector<QString>{"ncut"});
    QCOMPARE(schema->sequence[2].kind, SequenceKind::CountedList);
    QCOMPARE(schema->sequence[2].countedListName, QStringLiteral("cutoffs"));
    QCOMPARE(schema->sequence[2].countField, QStringLiteral("ncut"));
    QCOMPARE(schema->sequence[2].itemType, FieldType::Float);
    QCOMPARE(schema->sequence[3].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[3].lineFields, (QVector<QString>{"ndir", "nlag"}));

    const SequenceEntry &directions = schema->sequence[4];
    QCOMPARE(directions.kind, SequenceKind::RepeatGroup);
    QCOMPARE(directions.repeatGroupName, QStringLiteral("directions"));
    QCOMPARE(directions.countField, QStringLiteral("ndir"));
    QCOMPARE(directions.itemFields.size(), 3);
    QCOMPARE(directions.itemFields[0].name, QStringLiteral("azm"));
    QCOMPARE(directions.itemFields[1].name, QStringLiteral("dip"));
    QCOMPARE(directions.itemFields[2].name, QStringLiteral("lag"));
    QCOMPARE(directions.itemLines.size(), 1);
    QCOMPARE(directions.itemLines[0].size(), 3);

    QCOMPARE(schema->sequence[5].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[5].lineFields, (QVector<QString>{"nst", "c0"}));

    const SequenceEntry &structures = schema->sequence[6];
    QCOMPARE(structures.kind, SequenceKind::RepeatGroup);
    QCOMPARE(structures.repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(structures.countField, QStringLiteral("nst"));
    QCOMPARE(structures.itemFields.size(), 8);
    QCOMPARE(structures.itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(structures.itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(structures.itemFields[2].name, QStringLiteral("ang1"));
    QCOMPARE(structures.itemFields[3].name, QStringLiteral("ang2"));
    QCOMPARE(structures.itemFields[4].name, QStringLiteral("ang3"));
    QCOMPARE(structures.itemFields[5].name, QStringLiteral("ahmax"));
    QCOMPARE(structures.itemFields[6].name, QStringLiteral("ahmin"));
    QCOMPARE(structures.itemFields[7].name, QStringLiteral("avert"));
    // Structures use a TWO-line item (unlike GAM/KB2D's single-line item):
    // line 1 is it/cc/ang1/ang2/ang3, line 2 is ahmax/ahmin/avert.
    QCOMPARE(structures.itemLines.size(), 2);
    QCOMPARE(structures.itemLines[0], (QVector<QString>{"it", "cc", "ang1", "ang2", "ang3"}));
    QCOMPARE(structures.itemLines[1], (QVector<QString>{"ahmax", "ahmin", "avert"}));
}

void TestSchemaBigaus::roundTripsCountedListAndRepeatGroups() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bigaus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["outfile"] = "bigaus.out";
    values["ncut"] = 4;
    values["cutoffs"] = QVariantList{0.1, 0.25, 0.5, 0.9};
    values["ndir"] = 2;
    values["nlag"] = 15;

    QVariantList directions;
    directions << QVariantMap{{"azm", 0.0}, {"dip", 0.0}, {"lag", 1.0}}
               << QVariantMap{{"azm", 90.0}, {"dip", 0.0}, {"lag", 2.0}};
    values["directions"] = directions;

    values["nst"] = 2;
    values["c0"] = 0.15;

    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.4}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"ahmax", 10.0}, {"ahmin", 5.0}, {"avert", 10.0}}
               << QVariantMap{{"it", 2}, {"cc", 0.45}, {"ang1", 45.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"ahmax", 20.0}, {"ahmin", 8.0}, {"avert", 15.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("bigaus.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncut"].toInt(), 4);
    QVariantList readCutoffs = (*readBack)["cutoffs"].toList();
    QCOMPARE(readCutoffs.size(), 4);
    QCOMPARE(readCutoffs[0].toDouble(), 0.1);
    QCOMPARE(readCutoffs[3].toDouble(), 0.9);

    QCOMPARE((*readBack)["ndir"].toInt(), 2);
    QVariantList readDirections = (*readBack)["directions"].toList();
    QCOMPARE(readDirections.size(), 2);
    QCOMPARE(readDirections[1].toMap()["azm"].toDouble(), 90.0);
    QCOMPARE(readDirections[1].toMap()["lag"].toDouble(), 2.0);

    QCOMPARE((*readBack)["nst"].toInt(), 2);
    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 2);
    QVariantMap s0 = readStructures[0].toMap();
    QCOMPARE(s0["it"].toInt(), 1);
    QCOMPARE(s0["cc"].toDouble(), 0.4);
    QCOMPARE(s0["ahmax"].toDouble(), 10.0);
    QCOMPARE(s0["ahmin"].toDouble(), 5.0);
    QCOMPARE(s0["avert"].toDouble(), 10.0);
    QVariantMap s1 = readStructures[1].toMap();
    QCOMPARE(s1["it"].toInt(), 2);
    QCOMPARE(s1["ang1"].toDouble(), 45.0);
    QCOMPARE(s1["ahmax"].toDouble(), 20.0);
}

void TestSchemaBigaus::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/bigaus.exe";
    if (!QFile::exists(exePath))
        QSKIP("bigaus.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bigaus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/bigaus.par is a genuinely working reference (its
    // companion bigaus.out already exists alongside it from a prior
    // successful run). Per Task 6/7/8's strategy: read its real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file — exercising the counted list
    // (cutoffs) and both repeat groups (directions, structures) against a
    // real, known-good .par rather than merely copying it verbatim.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/bigaus.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference bigaus.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ncut"].toInt(), 3);
    QVariantList cutoffs = (*values)["cutoffs"].toList();
    QCOMPARE(cutoffs.size(), 3);
    QCOMPARE((*values)["ndir"].toInt(), 1);
    QVariantList directions = (*values)["directions"].toList();
    QCOMPARE(directions.size(), 1);
    QCOMPARE((*values)["nst"].toInt(), 1);
    QVariantList structures = (*values)["structures"].toList();
    QCOMPARE(structures.size(), 1);

    // bigaus has no input data file (it only reads the .par and writes
    // outfile), so there is no companion FilePath to copy — just retarget
    // outfile at a short local name in the isolated work dir.
    (*values)["outfile"] = "bigaus.out";

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QString parPath = workDir.filePath("bigaus.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: bigaus.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a20)') str(1:20)` to get the .par filename, exactly like
    // gam.f/bicalib.f/anneal.f. Passing "bigaus.par" as a process argument
    // does nothing; the process blocks on stdin, and an anonymous pipe
    // doesn't reliably satisfy this Fortran runtime's unit-5 read either —
    // it must be a real file handle. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in
    // Task 7/8/9.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("bigaus.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "bigaus.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the counted list and both repeat groups.
    QVERIFY2(stdoutText.contains("number of cutoffs ="),
             qPrintable("Missing ncut echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("cutoffs ="),
             qPrintable("Missing cutoffs echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("ndir,nlag ="),
             qPrintable("Missing ndir,nlag echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("azm, dip, lag ="),
             qPrintable("Missing direction echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nst, c0 ="),
             qPrintable("Missing nst,c0 echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("it,cc,ang"),
             qPrintable("Missing structure echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("a1 a2 a3 ="),
             qPrintable("Missing structure range echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("bigaus.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("bigaus.out")),
             qPrintable("bigaus.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("bigaus.out"));
    QVERIFY2(outInfo.size() > 0, "bigaus.out was created but is empty");
}

QTEST_MAIN(TestSchemaBigaus)
#include "test_schema_bigaus.moc"
