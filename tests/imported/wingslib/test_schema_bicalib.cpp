#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaBicalib : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsCountedLists();
    void runsRealExecutableIfAvailable();
};

void TestSchemaBicalib::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bicalib.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->executable, QStringLiteral("bicalib"));
    QCOMPARE(schema->fields.size(), 13);
    QCOMPARE(schema->sequence.size(), 12);

    // Every entry except the two counted lists is a plain line.
    for (int i = 0; i < schema->sequence.size(); ++i) {
        if (i == 9 || i == 11)
            continue;
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);
    }

    // The two counted-list entries that establish this schema pattern:
    // primary thresholds keyed off nThreshPri, secondary thresholds keyed
    // off nThreshSec — N same-typed values on ONE line, N read from an
    // earlier scalar field (as opposed to repeatGroup's N repetitions of a
    // multi-line template).
    const SequenceEntry &threshPri = schema->sequence[9];
    QCOMPARE(threshPri.kind, SequenceKind::CountedList);
    QCOMPARE(threshPri.countedListName, QStringLiteral("threshPri"));
    QCOMPARE(threshPri.countField, QStringLiteral("nThreshPri"));
    QCOMPARE(threshPri.itemType, FieldType::Float);

    const SequenceEntry &threshSec = schema->sequence[11];
    QCOMPARE(threshSec.kind, SequenceKind::CountedList);
    QCOMPARE(threshSec.countedListName, QStringLiteral("threshSec"));
    QCOMPARE(threshSec.countField, QStringLiteral("nThreshSec"));
    QCOMPARE(threshSec.itemType, FieldType::Float);
}

void TestSchemaBicalib::roundTripsCountedLists() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bicalib.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["secondaryFile"] = "ydata.dat";
    values["secondaryColumn"] = 1;
    values["primaryFile"] = "cluster.dat";
    values["priCol"] = 1;
    values["secCol"] = 2;
    values["wtCol"] = 0;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["outfile"] = "bicalib.out";
    values["calFile"] = "bicalib.cal";
    values["repFile"] = "bicalib.rep";
    values["nThreshPri"] = 2;
    values["threshPri"] = QVariantList{0.5, 1.0};
    values["nThreshSec"] = 2;
    values["threshSec"] = QVariantList{0.5, 1.0};

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("bicalib.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["nThreshPri"].toInt(), 2);
    QVariantList readThreshPri = (*readBack)["threshPri"].toList();
    QCOMPARE(readThreshPri.size(), 2);
    QCOMPARE(readThreshPri[0].toDouble(), 0.5);
    QCOMPARE(readThreshPri[1].toDouble(), 1.0);

    QCOMPARE((*readBack)["nThreshSec"].toInt(), 2);
    QVariantList readThreshSec = (*readBack)["threshSec"].toList();
    QCOMPARE(readThreshSec.size(), 2);
    QCOMPARE(readThreshSec[0].toDouble(), 0.5);
    QCOMPARE(readThreshSec[1].toDouble(), 1.0);
}

void TestSchemaBicalib::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/bicalib.exe";
    if (!QFile::exists(exePath))
        QSKIP("bicalib.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bicalib.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/bicalib/bicalib.par is a genuinely working reference (its
    // companion bicalib.out/bicalib.cal/bicalib.rep outputs already exist
    // alongside it from a prior successful run). It references its data
    // files as "../data/ydata.dat" and "../data/cluster.dat" — read the
    // real values via readParFile against our schema (stronger proof than
    // just copying the reference .par verbatim, per Task 6/7's strategy),
    // then re-write them via writeParFile pointed at short local copies of
    // the data files, and run that regenerated file.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/bicalib.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference bicalib.par found in gslib2_opt — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nThreshPri"].toInt(), 5);
    QCOMPARE((*values)["nThreshSec"].toInt(), 5);
    QVariantList threshPri = (*values)["threshPri"].toList();
    QVariantList threshSec = (*values)["threshSec"].toList();
    QCOMPARE(threshPri.size(), 5);
    QCOMPARE(threshSec.size(), 5);
    QCOMPARE(threshPri[0].toDouble(), 1.0);  // GW-ADAPT: smoke_test reference value
    QCOMPARE(threshPri[4].toDouble(), 10.0);
    QCOMPARE(threshSec[0].toDouble(), 1.0);  // GW-ADAPT: smoke_test reference value
    QCOMPARE(threshSec[4].toDouble(), 10.0);

    // Gotcha #1: bicalib.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Copy the referenced input files
    // (resolved relative to the reference .par's directory, since the
    // reference itself uses "../data/..." relative paths) into an isolated
    // work dir under short local names and point the regenerated .par at
    // those names instead, keeping every path well under 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString secondarySrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["secondaryFile"].toString()));
    QString primarySrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["primaryFile"].toString()));
    QVERIFY2(QFile::exists(secondarySrc), qPrintable("Resolved secondaryFile does not exist: " + secondarySrc));
    QVERIFY2(QFile::exists(primarySrc), qPrintable("Resolved primaryFile does not exist: " + primarySrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(secondarySrc, workDir.filePath("ydata.dat")));
    QVERIFY(QFile::copy(primarySrc, workDir.filePath("cluster.dat")));
    (*values)["secondaryFile"] = "ydata.dat";
    (*values)["primaryFile"] = "cluster.dat";
    (*values)["outfile"] = "bicalib.out";
    (*values)["calFile"] = "bicalib.cal";
    (*values)["repFile"] = "bicalib.rep";

    QString parPath = workDir.filePath("bicalib.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: bicalib.f has no `call getarg(1,str)` (confirmed by
    // grepping the source) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f. Passing "bicalib.par" as a process argument does nothing;
    // the process blocks on stdin. And an anonymous pipe (what
    // QProcess::write()/ProcessRunner would use) doesn't satisfy this
    // Fortran runtime's unit-5 read reliably either — it must be a real
    // file handle. So bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("bicalib.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "bicalib.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including both counted-list threshold lines.
    QVERIFY2(stdoutText.contains("column for secondary variable"),
             qPrintable("Missing secondary-column echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("column for prim, sec, wt"),
             qPrintable("Missing prim/sec/wt-column echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("# of primary cutoffs"),
             qPrintable("Missing primary-cutoff-count echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("primary cutoffs"),
             qPrintable("Missing primary-cutoffs echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("# of sec cutoffs"),
             qPrintable("Missing secondary-cutoff-count echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("secondary cutoffs"),
             qPrintable("Missing secondary-cutoffs echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("bicalib.exe crashed, output:\n" + stdoutText));
    QCOMPARE(process.exitCode(), 0);
    QVERIFY(QFile::exists(workDir.filePath("bicalib.out")));
    QVERIFY(QFile::exists(workDir.filePath("bicalib.cal")));
    QVERIFY(QFile::exists(workDir.filePath("bicalib.rep")));
    QFileInfo outInfo(workDir.filePath("bicalib.out"));
    QVERIFY2(outInfo.size() > 0, "bicalib.out was created but is empty");
}

QTEST_MAIN(TestSchemaBicalib)
#include "test_schema_bicalib.moc"
