#include <QtTest/QtTest>
#include <QSignalSpy>
#include <QDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestProcessRunner : public QObject {
private slots:
    void runsRealAddcoordExecutable();
    void runsRealBicalibExecutableViaStdin();

private:
    Q_OBJECT
};

void TestProcessRunner::runsRealAddcoordExecutable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/addcoord.exe";
    if (!QFile::exists(exePath))
        QSKIP("GSLIB Reborn addcoord.exe not found at WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(QString(WINGSLIB_FIXTURES_DIR) + "/addcoord.dat", workDir.filePath("addcoord.dat")));

    QVariantMap values;
    values["datafile"] = "addcoord.dat";
    values["outfile"] = "addcoord.out";
    values["realization"] = 1;
    values["nx"] = 4; values["xmn"] = 5.0; values["xsiz"] = 10.0;
    values["ny"] = 4; values["ymn"] = 2.5; values["ysiz"] = 5.0;
    values["nz"] = 2; values["zmn"] = 0.5; values["zsiz"] = 1.0;

    QString parPath = workDir.filePath("addcoord.par");
    QVERIFY2(writeParFile(*schema, values, parPath, &error), qPrintable(error));

    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    QSignalSpy outputSpy(&runner, &ProcessRunner::outputLine);

    runner.run(exePath, {"addcoord.par"}, workDir.path());

    QVERIFY(finishedSpy.wait(10000));
    QCOMPARE(finishedSpy.first().first().toInt(), 0);
    QVERIFY(outputSpy.count() > 0);
    QVERIFY(QFile::exists(workDir.filePath("addcoord.out")));

    QFile outFile(workDir.filePath("addcoord.out"));
    QVERIFY(outFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QStringList outLines = QString::fromUtf8(outFile.readAll()).split('\n', Qt::SkipEmptyParts);
    QCOMPARE(outLines.size(), 33); // 1 header + 32 data rows (4*4*2 grid)
}

void TestProcessRunner::runsRealBicalibExecutableViaStdin() {
    // bicalib.f has no `call getarg(1,str)` (confirmed by grepping the
    // source for this task's getarg audit) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f. This proves ProcessRunner::runViaStdin() (the new
    // stdin-invocation code path) end-to-end against a real,
    // already-integration-tested backend (see
    // tests/test_schema_bicalib.cpp, which proves the identical pattern at
    // the raw QProcess level) — but this time going through ProcessRunner
    // itself, exercising the fix described in
    // .superpowers/sdd/feature-processrunner-stdin-invocation.md.
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/bicalib.exe";
    if (!QFile::exists(exePath))
        QSKIP("bicalib.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/bicalib.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->invocation, InvocationMode::Stdin);

    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/bicalib.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference bicalib.par found in gslib2_opt — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));

    // Gotcha (per test_schema_bicalib.cpp): bicalib.f reads file names with
    // a fixed read(lin,'(a40)') format — a hard 40-character limit — so
    // long absolute paths silently truncate. Copy the referenced input
    // files into an isolated work dir under short local names.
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

    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    QSignalSpy failedSpy(&runner, &ProcessRunner::failedToStart);
    QSignalSpy outputSpy(&runner, &ProcessRunner::outputLine);

    runner.runViaStdin(exePath, "bicalib.par", workDir.path());

    QVERIFY2(finishedSpy.wait(15000), "bicalib.exe did not finish within 15s via ProcessRunner::runViaStdin");
    QCOMPARE(failedSpy.count(), 0);
    QCOMPARE(finishedSpy.first().first().toInt(), 0);
    QVERIFY(outputSpy.count() > 0);

    // Gotcha #2 (per test_schema_bicalib.cpp): GSLIB's error paths use a
    // bare Fortran `stop`, which still exits with code 0 — exit code 0
    // alone never proves success. Assert on the primary output artifacts.
    QVERIFY(QFile::exists(workDir.filePath("bicalib.out")));
    QVERIFY(QFile::exists(workDir.filePath("bicalib.cal")));
}

QTEST_MAIN(TestProcessRunner)
#include "test_processrunner.moc"
