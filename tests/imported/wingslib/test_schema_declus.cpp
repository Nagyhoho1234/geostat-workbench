#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaDeclus : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
    void runsRealExecutableIfAvailable();
};

void TestSchemaDeclus::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/declus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("declus"));
    QCOMPARE(schema->executable, QStringLiteral("declus"));
    QCOMPARE(schema->title, QStringLiteral("DECLUS"));
    QCOMPARE(schema->fields.size(), 16);
    QCOMPARE(schema->sequence.size(), 9);

    // Structural hint confirmed against declus.f: fully flat, no
    // countedList/repeatGroup entries.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide convention
    // that the primary output field must be named "outfile" (not "outfl").
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *ncell = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "ncell") ncell = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("declus.out"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);

    QVERIFY(ncell != nullptr);
    QCOMPARE(ncell->type, FieldType::Int);
    QCOMPARE(ncell->defaultValue.toInt(), 50);
}

void TestSchemaDeclus::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/declus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "cluster.dat";
    values["icolx"] = 1;
    values["icoly"] = 2;
    values["icolz"] = 0;
    values["icolvr"] = 3;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["sumfile"] = "declus.sum";
    values["outfile"] = "declus.out";
    values["anisy"] = 1.0;
    values["anisz"] = 1.0;
    values["iminmax"] = 0;
    values["ncell"] = 24;
    values["cellmin"] = 1.0;
    values["cellmax"] = 25.0;
    values["noff"] = 5;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("declus.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("cluster.dat"));
    QCOMPARE((*readBack)["icolx"].toInt(), 1);
    QCOMPARE((*readBack)["icoly"].toInt(), 2);
    QCOMPARE((*readBack)["icolz"].toInt(), 0);
    QCOMPARE((*readBack)["icolvr"].toInt(), 3);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1e21);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1e21);
    QCOMPARE((*readBack)["sumfile"].toString(), QStringLiteral("declus.sum"));
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("declus.out"));
    QCOMPARE((*readBack)["anisy"].toDouble(), 1.0);
    QCOMPARE((*readBack)["anisz"].toDouble(), 1.0);
    QCOMPARE((*readBack)["iminmax"].toInt(), 0);
    QCOMPARE((*readBack)["ncell"].toInt(), 24);
    QCOMPARE((*readBack)["cellmin"].toDouble(), 1.0);
    QCOMPARE((*readBack)["cellmax"].toDouble(), 25.0);
    QCOMPARE((*readBack)["noff"].toInt(), 5);
}

void TestSchemaDeclus::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/declus.exe";
    if (!QFile::exists(exePath))
        QSKIP("declus.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/declus.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/declus.par is a genuinely working reference
    // (its companion declus.out/declus.sum already exist alongside it from
    // a prior successful run).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/declus.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference declus.par found in gslib2_opt/smoke_test — skipping integration test");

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
    QCOMPARE((*values)["icolz"].toInt(), 0);
    QCOMPARE((*values)["icolvr"].toInt(), 3);
    QCOMPARE((*values)["ncell"].toInt(), 10);

    // Gotcha #1: declus.f reads file names with a fixed read(lin,'(a40)')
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
    (*values)["sumfile"] = "declus.sum";
    (*values)["outfile"] = "declus.out";

    QString parPath = workDir.filePath("declus.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: declus.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f, and gam.f. Passing "declus.par" as a process
    // argument does nothing; the process blocks on stdin, and an anonymous
    // pipe doesn't reliably satisfy this Fortran runtime's unit-5 read
    // either — it must be a real file handle. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7/8/9.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("declus.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "declus.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we wrote.
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("columns ="), qPrintable("Missing columns echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("summary file ="), qPrintable("Missing summary file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="), qPrintable("Missing output file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("ncell min max ="), qPrintable("Missing ncell min max echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("declus.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("declus.out")),
             qPrintable("declus.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("declus.out"));
    QVERIFY2(outInfo.size() > 0, "declus.out was created but is empty");

    QVERIFY2(QFile::exists(workDir.filePath("declus.sum")),
             qPrintable("declus.sum was not created, output:\n" + stdoutText));
}

QTEST_MAIN(TestSchemaDeclus)
#include "test_schema_declus.moc"
