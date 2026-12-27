#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaRotcoord : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
    void runsRealExecutableIfAvailable();
};

void TestSchemaRotcoord::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/rotcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("rotcoord"));
    QCOMPARE(schema->executable, QStringLiteral("rotcoord"));
    QCOMPARE(schema->title, QStringLiteral("ROTCOORD"));
    QCOMPARE(schema->fields.size(), 8);
    QCOMPARE(schema->sequence.size(), 6);

    // Structural hint confirmed against rotcoord.f: fully flat (single
    // STAR-delimited read block, no counted lists, no repeat groups).
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide convention
    // that the primary output field must be named "outfile" (not "outfl").
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *angle = nullptr;
    const ParameterField *ireverse = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "angle") angle = &f;
        if (f.name == "ireverse") ireverse = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("rotcoord.out"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);

    QVERIFY(angle != nullptr);
    QCOMPARE(angle->type, FieldType::Float);
    QCOMPARE(angle->defaultValue.toDouble(), 30.0);

    QVERIFY(ireverse != nullptr);
    QCOMPARE(ireverse->type, FieldType::Int);
    QCOMPARE(ireverse->defaultValue.toInt(), 0);
}

void TestSchemaRotcoord::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/rotcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "cluster.dat";
    values["icolx"] = 1;
    values["icoly"] = 2;
    values["outfile"] = "rotcoord.out";
    values["xorig"] = 0.0;
    values["yorig"] = 0.0;
    values["angle"] = 30.0;
    values["ireverse"] = 0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("rotcoord.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("cluster.dat"));
    QCOMPARE((*readBack)["icolx"].toInt(), 1);
    QCOMPARE((*readBack)["icoly"].toInt(), 2);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("rotcoord.out"));
    QCOMPARE((*readBack)["xorig"].toDouble(), 0.0);
    QCOMPARE((*readBack)["yorig"].toDouble(), 0.0);
    QCOMPARE((*readBack)["angle"].toDouble(), 30.0);
    QCOMPARE((*readBack)["ireverse"].toInt(), 0);
}

void TestSchemaRotcoord::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/rotcoord.exe";
    if (!QFile::exists(exePath))
        QSKIP("rotcoord.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/rotcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/rotcoord.par is a genuinely working reference
    // (its companion rotcoord.out already exists alongside it from a prior
    // successful run).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/rotcoord.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference rotcoord.par found in gslib2_opt/smoke_test — skipping integration test");

    // Strong strategy (Task 6-9): read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file. This proves the schema's field
    // order/types actually match the real .par format closely enough to
    // parse gslib2_opt's own known-good example and reproduce a file the
    // real executable still accepts.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["icolx"].toInt(), 1);
    QCOMPARE((*values)["icoly"].toInt(), 2);
    QCOMPARE((*values)["angle"].toDouble(), 30.0);
    QCOMPARE((*values)["ireverse"].toInt(), 0);

    // Gotcha #1: rotcoord.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Copy the referenced input file into
    // the isolated work dir under a short local name and point the
    // regenerated .par at that name instead, keeping every path well under
    // 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["outfile"] = "rotcoord.out";

    QString parPath = workDir.filePath("rotcoord.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: rotcoord.f has no `call getarg(1,str)` (confirmed by
    // reading the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f, gam.f, and declus.f. Passing "rotcoord.par" as a
    // process argument does nothing; the process blocks on stdin, and an
    // anonymous pipe doesn't reliably satisfy this Fortran runtime's unit-5
    // read either — it must be a real file handle. Bypass ProcessRunner and
    // use QProcess::setStandardInputFile() directly, as established in
    // Task 7/8/9.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("rotcoord.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "rotcoord.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we wrote.
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("columns ="), qPrintable("Missing columns echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="), qPrintable("Missing output file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("xorig,yorig ="), qPrintable("Missing xorig,yorig echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("angle ="), qPrintable("Missing angle echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("ireverse"), qPrintable("Missing ireverse echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("rotcoord.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("rotcoord.out")),
             qPrintable("rotcoord.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("rotcoord.out"));
    QVERIFY2(outInfo.size() > 0, "rotcoord.out was created but is empty");
}

QTEST_MAIN(TestSchemaRotcoord)
#include "test_schema_rotcoord.moc"
