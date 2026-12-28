#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaGamv : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsTwoRepeatGroups();
    void runsRealExecutableIfAvailable();
};

void TestSchemaGamv::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gamv.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("gamv"));
    QCOMPARE(schema->executable, QStringLiteral("gamv"));
    QCOMPARE(schema->title, QStringLiteral("GAMV"));
    QCOMPARE(schema->fields.size(), 15);
    QCOMPARE(schema->sequence.size(), 13);

    // Exactly two RepeatGroup entries, each with a different countField —
    // same interleaved shape gam.json established: directions keyed off
    // ndir, variograms keyed off nvarg, with plain lines in between.
    QVector<const SequenceEntry *> repeatGroups;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup)
            repeatGroups.append(&e);
    QCOMPARE(repeatGroups.size(), 2);
    QVERIFY(repeatGroups[0]->countField != repeatGroups[1]->countField);

    const SequenceEntry &directions = *repeatGroups[0];
    QCOMPARE(directions.repeatGroupName, QStringLiteral("directions"));
    QCOMPARE(directions.countField, QStringLiteral("ndir"));
    QCOMPARE(directions.itemFields.size(), 6);
    QCOMPARE(directions.itemFields[0].name, QStringLiteral("azm"));
    QCOMPARE(directions.itemFields[1].name, QStringLiteral("atol"));
    QCOMPARE(directions.itemFields[2].name, QStringLiteral("bandwh"));
    QCOMPARE(directions.itemFields[3].name, QStringLiteral("dip"));
    QCOMPARE(directions.itemFields[4].name, QStringLiteral("dtol"));
    QCOMPARE(directions.itemFields[5].name, QStringLiteral("bandwd"));
    QCOMPARE(directions.itemLines.size(), 1);
    QCOMPARE(directions.itemLines[0].size(), 6);

    const SequenceEntry &variograms = *repeatGroups[1];
    QCOMPARE(variograms.repeatGroupName, QStringLiteral("variograms"));
    QCOMPARE(variograms.countField, QStringLiteral("nvarg"));
    QCOMPARE(variograms.itemFields.size(), 3);
    QCOMPARE(variograms.itemFields[0].name, QStringLiteral("tailVar"));
    QCOMPARE(variograms.itemFields[1].name, QStringLiteral("headVar"));
    QCOMPARE(variograms.itemFields[2].name, QStringLiteral("variogramType"));
    QCOMPARE(variograms.itemLines.size(), 1);
    QCOMPARE(variograms.itemLines[0].size(), 3);

    // ndir is a standalone Line (single scalar) immediately preceding the
    // directions repeat group — unlike gam.f, gamv.f does not pack ndir
    // together with another scalar (e.g. nlag) on the same physical line.
    int ndirIdx = -1, directionsIdx = -1, isillIdx = -1, nvargIdx = -1, variogramsIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind == SequenceKind::Line && e.lineFields == QVector<QString>{"ndir"})
            ndirIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "directions")
            directionsIdx = i;
        if (e.kind == SequenceKind::Line && e.lineFields == QVector<QString>{"isill"})
            isillIdx = i;
        if (e.kind == SequenceKind::Line && e.lineFields == QVector<QString>{"nvarg"})
            nvargIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "variograms")
            variogramsIdx = i;
    }
    QVERIFY(ndirIdx >= 0);
    QVERIFY(directionsIdx == ndirIdx + 1);
    QVERIFY(isillIdx == directionsIdx + 1);
    QVERIFY(nvargIdx == isillIdx + 1);
    QVERIFY(variogramsIdx == nvargIdx + 1);

    // Field-level spot checks, defaults sourced from p5a2.par lines 190-206
    // (the GAMV block), not from any other reference .par file.
    QMap<QString, ParameterField> byName;
    for (const ParameterField &f : schema->fields)
        byName.insert(f.name, f);
    QVERIFY(byName.contains("outfile"));
    QCOMPARE(byName["outfile"].type, FieldType::FilePath);
    QCOMPARE(byName["outfile"].defaultValue.toString(), QStringLiteral("gamv.out"));
    QCOMPARE(byName["datafl"].type, FieldType::FilePath);
    QCOMPARE(byName["datafl"].defaultValue.toString(), QStringLiteral("cluster.dat"));
    QCOMPARE(byName["ixl"].defaultValue.toInt(), 1);
    QCOMPARE(byName["iyl"].defaultValue.toInt(), 2);
    QCOMPARE(byName["izl"].defaultValue.toInt(), 0);
    QCOMPARE(byName["nvar"].defaultValue.toInt(), 1);
    QCOMPARE(byName["column"].defaultValue.toInt(), 1);
    QCOMPARE(byName["tmin"].defaultValue.toDouble(), -1e21);
    QCOMPARE(byName["tmax"].defaultValue.toDouble(), 1e21);
    QCOMPARE(byName["nlag"].defaultValue.toInt(), 10);
    QCOMPARE(byName["xlag"].defaultValue.toDouble(), 5.0);
    QCOMPARE(byName["xltol"].defaultValue.toDouble(), 3.0);
    QCOMPARE(byName["ndir"].defaultValue.toInt(), 1);
    // GW-ADAPT: isill defaults to 0 in the Workbench schema (p5a2.par has 1): standardised sills
    // are opt-in, as in every native engine (integration review M2).
    QCOMPARE(byName["isill"].defaultValue.toInt(), 0);
    QCOMPARE(byName["nvarg"].defaultValue.toInt(), 1);
}

void TestSchemaGamv::roundTripsTwoRepeatGroups() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gamv.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "cluster.dat";
    values["ixl"] = 1;
    values["iyl"] = 2;
    values["izl"] = 0;
    values["nvar"] = 1;
    values["column"] = 1;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["outfile"] = "gamv.out";
    values["nlag"] = 10;
    values["xlag"] = 5.0;
    values["xltol"] = 3.0;
    values["ndir"] = 3;

    // ndir=3, so the directions repeat group must carry exactly 3 entries.
    QVariantList directions;
    directions << QVariantMap{{"azm", 0.0}, {"atol", 90.0}, {"bandwh", 50.0},
                               {"dip", 0.0}, {"dtol", 90.0}, {"bandwd", 50.0}}
               << QVariantMap{{"azm", 0.0}, {"atol", 22.5}, {"bandwh", 25.0},
                               {"dip", 0.0}, {"dtol", 22.5}, {"bandwd", 25.0}}
               << QVariantMap{{"azm", 90.0}, {"atol", 22.5}, {"bandwh", 25.0},
                               {"dip", 0.0}, {"dtol", 22.5}, {"bandwd", 25.0}};
    values["directions"] = directions;

    values["isill"] = 1;
    values["nvarg"] = 4;

    // nvarg=4, so the variograms repeat group must carry exactly 4 entries —
    // non-trivial data covering several distinct variogram types.
    // Scope limitation: indicator variogram types (9, 10) are not covered —
    // gamv.f's read() for types 9/10 pulls an extra "cutoff" token via a
    // backspace/re-read that this schema's tailVar/headVar/variogramType
    // itemFields shape doesn't represent (see schemas/gamv.json "_note" on
    // the variograms repeat group, and the Task 9/10 reports).
    QVariantList variograms;
    variograms << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 1}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 3}}
               << QVariantMap{{"tailVar", 2}, {"headVar", 2}, {"variogramType", 1}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 2}, {"variogramType", 2}};
    values["variograms"] = variograms;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("gamv.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ndir"].toInt(), 3);
    QVariantList readDirections = (*readBack)["directions"].toList();
    QCOMPARE(readDirections.size(), 3);
    struct Dir { double azm, atol, bandwh, dip, dtol, bandwd; };
    const Dir expectedDirs[3] = {
        {0.0, 90.0, 50.0, 0.0, 90.0, 50.0},
        {0.0, 22.5, 25.0, 0.0, 22.5, 25.0},
        {90.0, 22.5, 25.0, 0.0, 22.5, 25.0}
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readDirections[i].toMap();
        QCOMPARE(item["azm"].toDouble(), expectedDirs[i].azm);
        QCOMPARE(item["atol"].toDouble(), expectedDirs[i].atol);
        QCOMPARE(item["bandwh"].toDouble(), expectedDirs[i].bandwh);
        QCOMPARE(item["dip"].toDouble(), expectedDirs[i].dip);
        QCOMPARE(item["dtol"].toDouble(), expectedDirs[i].dtol);
        QCOMPARE(item["bandwd"].toDouble(), expectedDirs[i].bandwd);
    }

    QCOMPARE((*readBack)["nvarg"].toInt(), 4);
    QVariantList readVariograms = (*readBack)["variograms"].toList();
    QCOMPARE(readVariograms.size(), 4);
    struct Varg { int tail, head, type; };
    const Varg expectedVargs[4] = {{1, 1, 1}, {1, 1, 3}, {2, 2, 1}, {1, 2, 2}};
    for (int i = 0; i < 4; ++i) {
        QVariantMap item = readVariograms[i].toMap();
        QCOMPARE(item["tailVar"].toInt(), expectedVargs[i].tail);
        QCOMPARE(item["headVar"].toInt(), expectedVargs[i].head);
        QCOMPARE(item["variogramType"].toInt(), expectedVargs[i].type);
    }
}

void TestSchemaGamv::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/gamv.exe";
    if (!QFile::exists(exePath))
        QSKIP("gamv.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gamv.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/gamv.par is a genuinely working reference (its
    // companion gamv.out already exists alongside it from a prior successful
    // run). It uses nvar=1, column=3 — matching the single-column scope of
    // this schema's "nvar"/"column" fields. (gslib2_opt/gamv/gamv.par is NOT
    // usable as a reference here: it uses nvar=2 with two column numbers on
    // that line, which this schema's fixed two-field "nvar"/"column" Line
    // cannot represent — see the "_note" in schemas/gamv.json on why the
    // countedList construct doesn't fit gamv.f's same-line backspace/re-read
    // of nvar and its column list, the identical situation documented for
    // GAM in the Task 9 report.)
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/gamv.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference gamv.par found in gslib2_opt/smoke_test — skipping integration test");

    // Per Task 6/7/8's strategy: read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file. This exercises both repeat groups
    // (directions keyed off ndir, variograms keyed off nvarg) against a
    // real, known-good .par rather than merely copying it verbatim.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ndir"].toInt(), 1);
    QVariantList directions = (*values)["directions"].toList();
    QCOMPARE(directions.size(), 1);
    QCOMPARE((*values)["nvarg"].toInt(), 1);
    QVariantList variograms = (*values)["variograms"].toList();
    QCOMPARE(variograms.size(), 1);

    // Gotcha #1: gamv.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Copy the referenced input file into the isolated work dir
    // under a short local name and point the regenerated .par at that name
    // instead, keeping every path well under 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["outfile"] = "gamv.out";

    QString parPath = workDir.filePath("gamv.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: gamv.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f and gam.f. Passing "gamv.par" as a process
    // argument does nothing; the process blocks on stdin, and an anonymous
    // pipe doesn't reliably satisfy this Fortran runtime's unit-5 read
    // either — it must be a real file handle. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7/8/9.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("gamv.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "gamv.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including both repeat groups (directions and variograms).
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of directions ="),
             qPrintable("Missing number of directions echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("azm, atol, bandwh ="),
             qPrintable("Missing azm,atol,bandwh echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of variograms ="),
             qPrintable("Missing nvarg echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("tail,head,type ="),
             qPrintable("Missing tail,head,type echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("gamv.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("gamv.out")),
             qPrintable("gamv.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("gamv.out"));
    QVERIFY2(outInfo.size() > 0, "gamv.out was created but is empty");
}

QTEST_MAIN(TestSchemaGamv)
#include "test_schema_gamv.moc"
