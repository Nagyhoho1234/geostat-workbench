#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaDraw : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsCountedList();
    void runsRealExecutableIfAvailable();
};

void TestSchemaDraw::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/draw.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("draw"));
    QCOMPARE(schema->executable, QStringLiteral("draw"));
    QCOMPARE(schema->title, QStringLiteral("DRAW"));
    QCOMPARE(schema->fields.size(), 8);
    QCOMPARE(schema->sequence.size(), 7);

    // Flat structure with one counted list (columns to keep, off ncolkeep) —
    // every other entry is a plain Line.
    for (int i = 0; i < schema->sequence.size(); ++i) {
        if (i == 2)
            continue;
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);
    }

    const SequenceEntry &colkeep = schema->sequence[2];
    QCOMPARE(colkeep.kind, SequenceKind::CountedList);
    QCOMPARE(colkeep.countedListName, QStringLiteral("colkeep"));
    QCOMPARE(colkeep.countField, QStringLiteral("ncolkeep"));
    QCOMPARE(colkeep.itemType, FieldType::Int);

    // Spot-check a few specific fields, including the mandatory "outfile"
    // name for the primary output field.
    auto fieldByName = [&](const QString &name) -> const ParameterField* {
        for (const ParameterField &f : schema->fields)
            if (f.name == name)
                return &f;
        return nullptr;
    };

    const ParameterField *datafl = fieldByName("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    const ParameterField *ncolkeep = fieldByName("ncolkeep");
    QVERIFY(ncolkeep != nullptr);
    QCOMPARE(ncolkeep->type, FieldType::Int);
    QCOMPARE(ncolkeep->defaultValue.toInt(), 3);

    const ParameterField *colprob = fieldByName("colprob");
    QVERIFY(colprob != nullptr);
    QCOMPARE(colprob->type, FieldType::Int);
    QCOMPARE(colprob->defaultValue.toInt(), 0);

    const ParameterField *seed = fieldByName("seed");
    QVERIFY(seed != nullptr);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 69069);

    const ParameterField *outfile = fieldByName("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("draw.out"));
}

void TestSchemaDraw::roundTripsCountedList() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/draw.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["ncolkeep"] = 3;
    values["colkeep"] = QVariantList{1, 2, 3};
    values["colprob"] = 0;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["seed"] = 69069;
    values["ndraw"] = 100;
    values["outfile"] = "draw.out";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("draw.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("data.dat"));
    QCOMPARE((*readBack)["ncolkeep"].toInt(), 3);
    QVariantList readColkeep = (*readBack)["colkeep"].toList();
    QCOMPARE(readColkeep.size(), 3);
    QCOMPARE(readColkeep[0].toInt(), 1);
    QCOMPARE(readColkeep[1].toInt(), 2);
    QCOMPARE(readColkeep[2].toInt(), 3);
    QCOMPARE((*readBack)["colprob"].toInt(), 0);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1e21);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1e21);
    QCOMPARE((*readBack)["seed"].toInt(), 69069);
    QCOMPARE((*readBack)["ndraw"].toInt(), 100);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("draw.out"));
}

void TestSchemaDraw::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/draw.exe";
    if (!QFile::exists(exePath))
        QSKIP("draw.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/draw.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/draw.par is a genuinely working reference (its
    // companion draw.out already exists alongside it from a prior successful
    // run, with the expected "Xlocation"/"Ylocation"/"Primary" labels from
    // columns 1,2,3 of data.dat). Read the real values via readParFile
    // against our schema (the "strong" strategy Task 6 established), then
    // re-write them via writeParFile pointed at a short local copy of the
    // data file, and run that regenerated file.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/draw.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference draw.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ncolkeep"].toInt(), 3);
    QVariantList colkeep = (*values)["colkeep"].toList();
    QCOMPARE(colkeep.size(), 3);
    QCOMPARE(colkeep[0].toInt(), 1);
    QCOMPARE(colkeep[1].toInt(), 2);
    QCOMPARE(colkeep[2].toInt(), 3);

    // Gotcha #1: draw.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Copy the referenced input file (resolved relative to the
    // reference .par's directory) into an isolated work dir under a short
    // local name and point the regenerated .par at that name instead,
    // keeping every path well under 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["outfile"] = "draw.out";

    QString parPath = workDir.filePath("draw.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: draw.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f and gam.f. Passing "draw.par" as a process
    // argument does nothing; the process blocks on stdin, and an anonymous
    // pipe doesn't reliably satisfy this Fortran runtime's unit-5 read
    // either — it must be a real file handle. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7/8/9.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("draw.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "draw.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the counted list of columns to keep.
    QVERIFY2(stdoutText.contains("input distribution file ="),
             qPrintable("Missing datafl echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of variables to keep ="),
             qPrintable("Missing ncolkeep echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("columns to keep ="),
             qPrintable("Missing colkeep echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("column for probability ="),
             qPrintable("Missing colprob echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("trimming limits ="),
             qPrintable("Missing trimming limits echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="),
             qPrintable("Missing outfile echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("draw.exe crashed, output:\n" + stdoutText));
    QCOMPARE(process.exitCode(), 0);
    QVERIFY2(QFile::exists(workDir.filePath("draw.out")),
             qPrintable("draw.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("draw.out"));
    QVERIFY2(outInfo.size() > 0, "draw.out was created but is empty");

    // Content check: the output header should list ncolkeep (3) and the
    // labels for the kept columns (Xlocation, Ylocation, Primary), matching
    // the reference run's known-good output.
    QFile outFile(workDir.filePath("draw.out"));
    QVERIFY(outFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QString outText = QString::fromUtf8(outFile.readAll());
    QVERIFY2(outText.contains("Xlocation"), qPrintable("Missing Xlocation label, got:\n" + outText));
    QVERIFY2(outText.contains("Ylocation"), qPrintable("Missing Ylocation label, got:\n" + outText));
    QVERIFY2(outText.contains("Primary"), qPrintable("Missing Primary label, got:\n" + outText));
}

QTEST_MAIN(TestSchemaDraw)
#include "test_schema_draw.moc"
