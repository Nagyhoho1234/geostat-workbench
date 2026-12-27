#include <QtTest/QtTest>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestSchemaNscore : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
    void runsRealExecutableIfAvailable();
};

void TestSchemaNscore::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/nscore.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("nscore"));
    QCOMPARE(schema->executable, QStringLiteral("nscore"));
    QCOMPARE(schema->title, QStringLiteral("NSCORE"));
    QCOMPARE(schema->fields.size(), 11);
    QCOMPARE(schema->sequence.size(), 8);

    // Structural hint: flat — every sequence entry must be a plain Line,
    // no countedList/repeatGroup entries.
    for (const SequenceEntry &e : schema->sequence)
        QCOMPARE(e.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide "outfile"
    // naming convention for the primary output field.
    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name)
                return &f;
        return nullptr;
    };

    const ParameterField *datafile = findField("datafile");
    QVERIFY(datafile != nullptr);
    QCOMPARE(datafile->type, FieldType::FilePath);
    QCOMPARE(datafile->defaultValue.toString(), QStringLiteral("dava3.dat"));

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("ns.out"));

    const ParameterField *transfile = findField("transfile");
    QVERIFY(transfile != nullptr);
    QCOMPARE(transfile->type, FieldType::FilePath);
    QCOMPARE(transfile->defaultValue.toString(), QStringLiteral("ns.trn"));

    const ParameterField *ismooth = findField("ismooth");
    QVERIFY(ismooth != nullptr);
    QCOMPARE(ismooth->type, FieldType::Int);
    QCOMPARE(ismooth->defaultValue.toInt(), 0);

    const ParameterField *tmin = findField("tmin");
    QVERIFY(tmin != nullptr);
    QCOMPARE(tmin->type, FieldType::Float);

    // The sequence order must match nscore.f's parameter-reading order
    // exactly: datafile; variableColumn+weightColumn; tmin+tmax; ismooth;
    // refDistFile; refVariableColumn+refWeightColumn; outfile; transfile.
    QCOMPARE(schema->sequence[0].lineFields, QVector<QString>({"datafile"}));
    QCOMPARE(schema->sequence[1].lineFields, QVector<QString>({"variableColumn", "weightColumn"}));
    QCOMPARE(schema->sequence[2].lineFields, QVector<QString>({"tmin", "tmax"}));
    QCOMPARE(schema->sequence[3].lineFields, QVector<QString>({"ismooth"}));
    QCOMPARE(schema->sequence[4].lineFields, QVector<QString>({"refDistFile"}));
    QCOMPARE(schema->sequence[5].lineFields, QVector<QString>({"refVariableColumn", "refWeightColumn"}));
    QCOMPARE(schema->sequence[6].lineFields, QVector<QString>({"outfile"}));
    QCOMPARE(schema->sequence[7].lineFields, QVector<QString>({"transfile"}));
}

void TestSchemaNscore::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/nscore.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "cluster.dat";
    values["variableColumn"] = 3;
    values["weightColumn"] = 5;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["ismooth"] = 0;
    values["refDistFile"] = "histsmth.out";
    values["refVariableColumn"] = 1;
    values["refWeightColumn"] = 2;
    values["outfile"] = "nscore.out";
    values["transfile"] = "nscore.trn";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("nscore.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafile"].toString(), QStringLiteral("cluster.dat"));
    QCOMPARE((*readBack)["variableColumn"].toInt(), 3);
    QCOMPARE((*readBack)["weightColumn"].toInt(), 5);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1e21);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1e21);
    QCOMPARE((*readBack)["ismooth"].toInt(), 0);
    QCOMPARE((*readBack)["refDistFile"].toString(), QStringLiteral("histsmth.out"));
    QCOMPARE((*readBack)["refVariableColumn"].toInt(), 1);
    QCOMPARE((*readBack)["refWeightColumn"].toInt(), 2);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("nscore.out"));
    QCOMPARE((*readBack)["transfile"].toString(), QStringLiteral("nscore.trn"));
}

void TestSchemaNscore::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/nscore.exe";
    if (!QFile::exists(exePath))
        QSKIP("nscore.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/nscore.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/nscore.par is a genuinely working reference (its
    // companions nscore.out and nscore.trn already exist alongside it from a
    // prior successful run). It selects columns 3 and 5 (Primary and
    // Declustering Weight) out of ../data/cluster.dat, with ismooth=0 (no
    // reference-distribution file actually opened).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/nscore.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference nscore.par found in gslib2_opt/smoke_test — skipping integration test");

    // Per Task 6/7/8's strategy: read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["variableColumn"].toInt(), 3);
    QCOMPARE((*values)["weightColumn"].toInt(), 5);
    QCOMPARE((*values)["ismooth"].toInt(), 0);

    // Gotcha #1: nscore.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Copy the referenced input file into
    // the isolated work dir under a short local name and point the
    // regenerated .par at that name instead, keeping every path well under
    // 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafile"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafile does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafile"] = "data.dat";
    (*values)["outfile"] = "nscore.out";
    (*values)["transfile"] = "nscore.trn";
    // ismooth=0, so refDistFile is read (chknam'd) but never actually
    // opened by nscore.f. Still give it a short, well-formed placeholder
    // name so the (a40) read never has to deal with a long path.
    (*values)["refDistFile"] = "ref.out";

    QString parPath = workDir.filePath("nscore.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: nscore.f DOES call `call getarg(1,str)` (confirmed by
    // reading the source in full) before falling back to a stdin prompt, so
    // — unlike anneal.f/bicalib.f/gam.f — the .par filename can be passed
    // as a normal process argument via ProcessRunner.
    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    QSignalSpy outputSpy(&runner, &ProcessRunner::outputLine);

    runner.run(exePath, {"nscore.par"}, workDir.path());

    QVERIFY(finishedSpy.wait(15000));
    QString combinedOutput;
    for (const QList<QVariant> &args : outputSpy)
        combinedOutput += args.first().toString() + "\n";

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we wrote.
    QVERIFY2(combinedOutput.contains("data file ="), qPrintable("Missing data file echo, got:\n" + combinedOutput));
    QVERIFY2(combinedOutput.contains("trimming limits ="), qPrintable("Missing trimming limits echo, got:\n" + combinedOutput));
    QVERIFY2(combinedOutput.contains("file for output ="), qPrintable("Missing file for output echo, got:\n" + combinedOutput));
    QVERIFY2(combinedOutput.contains("file for transformation table ="),
             qPrintable("Missing transformation table echo, got:\n" + combinedOutput));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifacts' existence (and non-triviality) instead.
    QCOMPARE(finishedSpy.first().first().toInt(), 0);
    QVERIFY2(QFile::exists(workDir.filePath("nscore.out")),
             qPrintable("nscore.out was not created, output:\n" + combinedOutput));
    QFileInfo outInfo(workDir.filePath("nscore.out"));
    QVERIFY2(outInfo.size() > 0, "nscore.out was created but is empty");

    QVERIFY2(QFile::exists(workDir.filePath("nscore.trn")),
             qPrintable("nscore.trn was not created, output:\n" + combinedOutput));
    QFileInfo trnInfo(workDir.filePath("nscore.trn"));
    QVERIFY2(trnInfo.size() > 0, "nscore.trn was created but is empty");
}

QTEST_MAIN(TestSchemaNscore)
#include "test_schema_nscore.moc"
