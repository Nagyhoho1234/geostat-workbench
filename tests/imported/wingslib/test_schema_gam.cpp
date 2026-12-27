#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaGam : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsTwoRepeatGroups();
    void runsRealExecutableIfAvailable();
};

void TestSchemaGam::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gam.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->executable, QStringLiteral("gam"));
    QCOMPARE(schema->fields.size(), 20);
    QCOMPARE(schema->sequence.size(), 13);

    // Exactly two RepeatGroup entries, each with a different countField —
    // the pattern this task establishes: repeat groups combined with plain
    // lines, interleaved, rather than a single trailing repeat group.
    QVector<const SequenceEntry *> repeatGroups;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup)
            repeatGroups.append(&e);
    QCOMPARE(repeatGroups.size(), 2);
    QVERIFY(repeatGroups[0]->countField != repeatGroups[1]->countField);

    const SequenceEntry &directions = *repeatGroups[0];
    QCOMPARE(directions.repeatGroupName, QStringLiteral("directions"));
    QCOMPARE(directions.countField, QStringLiteral("ndir"));
    QCOMPARE(directions.itemFields.size(), 3);
    QCOMPARE(directions.itemFields[0].name, QStringLiteral("ixd"));
    QCOMPARE(directions.itemFields[1].name, QStringLiteral("iyd"));
    QCOMPARE(directions.itemFields[2].name, QStringLiteral("izd"));
    QCOMPARE(directions.itemLines.size(), 1);
    QCOMPARE(directions.itemLines[0].size(), 3);

    const SequenceEntry &variograms = *repeatGroups[1];
    QCOMPARE(variograms.repeatGroupName, QStringLiteral("variograms"));
    QCOMPARE(variograms.countField, QStringLiteral("nvarg"));
    QCOMPARE(variograms.itemFields.size(), 3);
    QCOMPARE(variograms.itemFields[0].name, QStringLiteral("tailVar"));
    QCOMPARE(variograms.itemFields[1].name, QStringLiteral("headVar"));
    QCOMPARE(variograms.itemFields[2].name, QStringLiteral("variogramType"));
    QCOMPARE(variograms.itemLines.size(), 1);
    QCOMPARE(variograms.itemLines[0].size(), 3);

    // ndir+nlag are plain scalars sharing one line (not a count-field pair):
    // confirm that line entry is a Line, not treated as any counted
    // construct, and precedes the directions repeat group.
    int ndirNlagIdx = -1, directionsIdx = -1, isillIdx = -1, nvargIdx = -1, variogramsIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind == SequenceKind::Line && e.lineFields.contains("ndir") && e.lineFields.contains("nlag"))
            ndirNlagIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "directions")
            directionsIdx = i;
        if (e.kind == SequenceKind::Line && e.lineFields == QVector<QString>{"isill"})
            isillIdx = i;
        if (e.kind == SequenceKind::Line && e.lineFields == QVector<QString>{"nvarg"})
            nvargIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "variograms")
            variogramsIdx = i;
    }
    QVERIFY(ndirNlagIdx >= 0);
    QVERIFY(directionsIdx == ndirNlagIdx + 1);
    QVERIFY(isillIdx == directionsIdx + 1);
    QVERIFY(nvargIdx == isillIdx + 1);
    QVERIFY(variogramsIdx == nvargIdx + 1);
}

void TestSchemaGam::roundTripsTwoRepeatGroups() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gam.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "true.dat";
    values["nvar"] = 1;
    values["column"] = 1;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["outfile"] = "gam.out";
    values["isim"] = 1;
    values["nx"] = 50;
    values["xmn"] = 0.5;
    values["xsiz"] = 1.0;
    values["ny"] = 50;
    values["ymn"] = 0.5;
    values["ysiz"] = 1.0;
    values["nz"] = 1;
    values["zmn"] = 0.5;
    values["zsiz"] = 1.0;
    values["ndir"] = 3;
    values["nlag"] = 12;

    // ndir=3, so the directions repeat group must carry exactly 3 entries.
    QVariantList directions;
    directions << QVariantMap{{"ixd", 1}, {"iyd", 0}, {"izd", 0}}
               << QVariantMap{{"ixd", 0}, {"iyd", 1}, {"izd", 0}}
               << QVariantMap{{"ixd", 1}, {"iyd", 1}, {"izd", 0}};
    values["directions"] = directions;

    values["isill"] = 1;
    values["nvarg"] = 4;

    // nvarg=4, so the variograms repeat group must carry exactly 4 entries —
    // non-trivial data covering several distinct variogram types.
    // Scope limitation: indicator variogram types (9, 10) are not covered —
    // gam.f's read() for types 9/10 pulls an extra "cutoff" token via a
    // backspace/re-read that this schema's tailVar/headVar/variogramType
    // itemFields shape doesn't represent (see schemas/gam.json "_note" on
    // the variograms repeat group, and the Task 9 report).
    QVariantList variograms;
    variograms << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 1}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 3}}
               << QVariantMap{{"tailVar", 2}, {"headVar", 2}, {"variogramType", 1}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 2}, {"variogramType", 2}};
    values["variograms"] = variograms;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("gam.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ndir"].toInt(), 3);
    QVariantList readDirections = (*readBack)["directions"].toList();
    QCOMPARE(readDirections.size(), 3);
    struct Dir { int ixd, iyd, izd; };
    const Dir expectedDirs[3] = {{1, 0, 0}, {0, 1, 0}, {1, 1, 0}};
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readDirections[i].toMap();
        QCOMPARE(item["ixd"].toInt(), expectedDirs[i].ixd);
        QCOMPARE(item["iyd"].toInt(), expectedDirs[i].iyd);
        QCOMPARE(item["izd"].toInt(), expectedDirs[i].izd);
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

void TestSchemaGam::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/gam.exe";
    if (!QFile::exists(exePath))
        QSKIP("gam.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gam.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/gam.par is a genuinely working reference (its
    // companion gam.out already exists alongside it from a prior successful
    // run). It uses nvar=1, column=1 — matching the single-column scope of
    // this schema's "nvar"/"column" fields (see report for why the
    // nvar+column-list line is modeled as two fixed Int fields rather than
    // a countedList: gam.f reads them off the SAME physical line via a
    // Fortran backspace/re-read, which the countedList construct — whose
    // count field and list values must be on two separate physical lines —
    // cannot represent faithfully).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/gam.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference gam.par found in gslib2_opt/smoke_test — skipping integration test");

    // Per Task 6/7/8's strategy: read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file. This exercises both repeat groups
    // (directions keyed off ndir, variograms keyed off nvarg) against a
    // real, known-good .par rather than merely copying it verbatim.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ndir"].toInt(), 2);
    QVariantList directions = (*values)["directions"].toList();
    QCOMPARE(directions.size(), 2);
    QCOMPARE((*values)["nvarg"].toInt(), 1);
    QVariantList variograms = (*values)["variograms"].toList();
    QCOMPARE(variograms.size(), 1);

    // Gotcha #1: gam.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Copy the referenced input file into the isolated work dir
    // under a short local name and point the regenerated .par at that name
    // instead, keeping every path well under 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("grid.dat")));
    (*values)["datafl"] = "grid.dat";
    (*values)["outfile"] = "gam.out";

    QString parPath = workDir.filePath("gam.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: gam.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f and bicalib.f. Passing "gam.par" as a process argument does
    // nothing; the process blocks on stdin, and an anonymous pipe doesn't
    // reliably satisfy this Fortran runtime's unit-5 read either — it must
    // be a real file handle. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7/8.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("gam.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "gam.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including both repeat groups (directions and variograms).
    QVERIFY2(stdoutText.contains("ndir,nlag ="), qPrintable("Missing ndir,nlag echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("direction ="), qPrintable("Missing direction echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of variograms ="),
             qPrintable("Missing nvarg echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("tail,head,type ="),
             qPrintable("Missing tail,head,type echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("gam.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("gam.out")),
             qPrintable("gam.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("gam.out"));
    QVERIFY2(outInfo.size() > 0, "gam.out was created but is empty");
}

QTEST_MAIN(TestSchemaGam)
#include "test_schema_gam.moc"
