#include <QtTest/QtTest>
#include <QSignalSpy>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestSchemaBacktr : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void runsRealExecutableIfAvailable();
};

void TestSchemaBacktr::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/backtr.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->executable, QStringLiteral("backtr"));
    QCOMPARE(schema->fields.size(), 12);
    QCOMPARE(schema->sequence.size(), 8);
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);
}

void TestSchemaBacktr::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/backtr.exe";
    if (!QFile::exists(exePath))
        QSKIP("backtr.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/backtr.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/backtr.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference backtr.par found in gslib2_opt — skipping integration test");

    // Stronger integration-test strategy: rather than copying gslib2_opt's
    // reference backtr.par and its directory's files verbatim and running
    // them as-is (which would only prove the executable itself still works,
    // not that our authored schema correctly round-trips through
    // readParFile/writeParFile), read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file. This proves the schema's field
    // order/types actually match the real .par format closely enough to
    // parse gslib2_opt's own known-good example and reproduce a file the
    // real executable still accepts.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));

    // The reference .par's FilePath fields are relative to gslib2_opt's
    // backtr/ directory (e.g. "../nscore/nscore.out", which points at a
    // sibling directory of backtr/). Resolving those to *absolute* paths
    // was tried first and does NOT work: this classic GSLIB Fortran source
    // reads file names with a fixed `read(lin,'(a40)')` format — a hard
    // 40-character limit — and this machine's absolute path
    // ("C:/Codename_EpicFury/gslib2_opt/nscore/nscore.out", 50 chars) gets
    // silently truncated to "C:/Codename_EpicFury/gslib2_opt/nscore/n",
    // which then fails to open. Worse, the program's error path calls a
    // bare `stop` with no exit code, so the process still exits 0 despite
    // never writing backtr.out — a real footgun this test guards against
    // below by also asserting the output file exists, not just exit code.
    // The fix: copy the two referenced input files into the isolated work
    // dir under their own short names and point the regenerated .par at
    // those local names instead, keeping every path well under 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString nscoreSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["nscorefile"].toString()));
    QString transSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["transfile"].toString()));
    QVERIFY2(QFile::exists(nscoreSrc), qPrintable("Resolved nscorefile does not exist: " + nscoreSrc));
    QVERIFY2(QFile::exists(transSrc), qPrintable("Resolved transfile does not exist: " + transSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(nscoreSrc, workDir.filePath("nscore.out")));
    QVERIFY(QFile::copy(transSrc, workDir.filePath("nscore.trn")));
    (*values)["nscorefile"] = "nscore.out";
    (*values)["transfile"] = "nscore.trn";
    // GW-ADAPT: smoke_test/backtr.par sets zmax = 20, below the last value of
    // nscore.trn (58.32); backtr then stops without output. Use a valid
    // maximum (and upper-tail parameter) so the run exercises the schema.
    (*values)["zmax"] = 60.0;
    (*values)["upperTailParam"] = 60.0;

    QString parPath = workDir.filePath("backtr.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    runner.run(exePath, {"backtr.par"}, workDir.path());
    QVERIFY(finishedSpy.wait(10000));
    QCOMPARE(finishedSpy.first().first().toInt(), 0);
    QVERIFY(QFile::exists(workDir.filePath("backtr.out")));
}

QTEST_MAIN(TestSchemaBacktr)
#include "test_schema_backtr.moc"
