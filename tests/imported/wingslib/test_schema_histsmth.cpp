#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestSchemaHistsmth : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaHistsmth::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histsmth.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("histsmth"));
    QCOMPARE(schema->executable, QStringLiteral("histsmth"));
    QCOMPARE(schema->title, QStringLiteral("HISTSMTH"));
    QCOMPARE(schema->fields.size(), 30);
    QCOMPARE(schema->sequence.size(), 17);

    // Every non-repeat-group entry must be a plain Line — histsmth.f's
    // readparm is otherwise flat. The sole exception is the trailing nuq
    // repeat group of (cdf,z) user-quantile pairs, asserted separately below.
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 16);
    QCOMPARE(repeatGroupCount, 1);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *datafile = findField("datafile");
    QVERIFY(datafile);
    QCOMPARE(datafile->type, FieldType::FilePath);
    QCOMPARE(datafile->defaultValue.toString(), QStringLiteral("data.dat"));

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("histsmth.out"));

    const ParameterField *psfile = findField("psfile");
    QVERIFY(psfile);
    QCOMPARE(psfile->type, FieldType::FilePath);
    QCOMPARE(psfile->defaultValue.toString(), QStringLiteral("histsmth.ps"));

    const ParameterField *title = findField("title");
    QVERIFY(title);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Histogram smoothing"));

    const ParameterField *nclass = findField("nclass");
    QVERIFY(nclass);
    QCOMPARE(nclass->type, FieldType::Int);
    QCOMPARE(nclass->defaultValue.toInt(), 100);

    const ParameterField *zmax = findField("zmax");
    QVERIFY(zmax);
    QCOMPARE(zmax->type, FieldType::Float);
    QCOMPARE(zmax->defaultValue.toDouble(), 100.0);

    const ParameterField *seed = findField("seed");
    QVERIFY(seed);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 69069);

    const ParameterField *wtSmth = findField("wtSmth");
    QVERIFY(wtSmth);
    QCOMPARE(wtSmth->type, FieldType::Float);
    QCOMPARE(wtSmth->defaultValue.toDouble(), 2.0);

    const ParameterField *nuq = findField("nuq");
    QVERIFY(nuq);
    QCOMPARE(nuq->type, FieldType::Int);
    QCOMPARE(nuq->defaultValue.toInt(), 0);

    // The two FIXED 4-value lines the Task 16 brief's structural hint calls
    // out (on/off flags, weighting) must be plain 4-field lines, not
    // repeated/counted constructs.
    bool foundFlagsLine = false, foundWeightsLine = false;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind != SequenceKind::Line) continue;
        if (e.lineFields.size() == 4 && e.lineFields.contains("flagMean") &&
            e.lineFields.contains("flagVar") && e.lineFields.contains("flagSmth") &&
            e.lineFields.contains("flagQuan"))
            foundFlagsLine = true;
        if (e.lineFields.size() == 4 && e.lineFields.contains("wtMean") &&
            e.lineFields.contains("wtVar") && e.lineFields.contains("wtSmth") &&
            e.lineFields.contains("wtQuan"))
            foundWeightsLine = true;
    }
    QVERIFY(foundFlagsLine);
    QVERIFY(foundWeightsLine);

    // The repeat group: keyed off nuq, itemFields cdf/zValue, single
    // physical line per repetition (matches histsmth.f's
    // "do i=1,nuq / read(lin,*) qval(i),tzz / end do").
    const SequenceEntry *userQuantiles = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) userQuantiles = &e;
    QVERIFY(userQuantiles);
    QCOMPARE(userQuantiles->repeatGroupName, QStringLiteral("userQuantiles"));
    QCOMPARE(userQuantiles->countField, QStringLiteral("nuq"));
    QCOMPARE(userQuantiles->itemFields.size(), 2);
    QCOMPARE(userQuantiles->itemFields[0].name, QStringLiteral("cdf"));
    QCOMPARE(userQuantiles->itemFields[1].name, QStringLiteral("zValue"));
    QCOMPARE(userQuantiles->itemLines.size(), 1);
    QCOMPARE(userQuantiles->itemLines[0].size(), 2);

    // The nuq line must immediately precede the userQuantiles repeat group.
    int nuqIdx = -1, groupIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind == SequenceKind::Line && e.lineFields.size() == 1 && e.lineFields.contains("nuq"))
            nuqIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "userQuantiles")
            groupIdx = i;
    }
    QVERIFY(nuqIdx >= 0);
    QVERIFY(groupIdx == nuqIdx + 1);
}

void TestSchemaHistsmth::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histsmth.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "data.dat";
    values["varColumn"] = 3;
    values["wtColumn"] = 0;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["title"] = "Histogram smoothing";
    values["psfile"] = "histsmth.ps";
    values["nhist"] = 30;
    values["outfile"] = "histsmth.out";
    values["nclass"] = 100;
    values["zmin"] = 0.0;
    values["zmax"] = 100.0;
    values["ilog"] = 0;
    values["maxpertMult"] = 750.0;
    values["reportMult"] = 50.0;
    values["minObj"] = 0.0001;
    values["seed"] = 69069;
    values["flagMean"] = 1;
    values["flagVar"] = 1;
    values["flagSmth"] = 1;
    values["flagQuan"] = 1;
    values["wtMean"] = 1.0;
    values["wtVar"] = 1.0;
    values["wtSmth"] = 2.0;
    values["wtQuan"] = 2.0;
    values["nsmooth"] = 5;
    values["targetMean"] = -999.0;
    values["targetVariance"] = -999.0;
    values["ndq"] = 5;
    values["nuq"] = 3;

    // nuq=3, so the userQuantiles repeat group must carry exactly 3 entries.
    QVariantList userQuantiles;
    userQuantiles << QVariantMap{{"cdf", 0.1}, {"zValue", 0.5}}
                  << QVariantMap{{"cdf", 0.5}, {"zValue", 1.66}}
                  << QVariantMap{{"cdf", 0.9}, {"zValue", 5.2}};
    values["userQuantiles"] = userQuantiles;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("histsmth.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["nuq"].toInt(), 3);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("histsmth.out"));
    QVariantList readQuantiles = (*readBack)["userQuantiles"].toList();
    QCOMPARE(readQuantiles.size(), 3);
    struct Q { double cdf, z; };
    const Q expected[3] = {
        {0.1, 0.5},
        {0.5, 1.66},
        {0.9, 5.2},
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readQuantiles[i].toMap();
        QCOMPARE(item["cdf"].toDouble(), expected[i].cdf);
        QCOMPARE(item["zValue"].toDouble(), expected[i].z);
    }
}

void TestSchemaHistsmth::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/histsmth.exe";
    if (!QFile::exists(exePath))
        QSKIP("histsmth.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histsmth.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/histsmth.par is a genuinely working reference
    // (its companion histsmth.out/histsmth.ps already exist alongside it
    // from a prior successful run). Per the established "strong" strategy:
    // read the reference .par's real values via readParFile against our
    // schema, then re-write them via writeParFile, and run *that*
    // regenerated file. This proves the schema's field order/types actually
    // match the real .par format closely enough to parse gslib2_opt's own
    // known-good example and reproduce a file the real executable accepts.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/histsmth.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference histsmth.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nuq"].toInt(), 0);
    QVariantList userQuantiles = (*values)["userQuantiles"].toList();
    QCOMPARE(userQuantiles.size(), 0);

    // Gotcha #1: histsmth.f reads file names with a fixed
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
    (*values)["outfile"] = "histsmth.out";
    (*values)["psfile"] = "histsmth.ps";

    QString parPath = workDir.filePath("histsmth.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // histsmth.f DOES call getarg(1,str) before falling back to a stdin
    // prompt (confirmed by reading gslib2_opt/histsmth/histsmth.f in full —
    // unlike anneal.f/kb2d.f/bicalib.f/gam.f, which have no getarg call at
    // all), so the .par filename can be passed as a normal CLI argument via
    // ProcessRunner, same as backtr.f established in Task 6.
    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    runner.run(exePath, {"histsmth.par"}, workDir.path());
    QVERIFY(finishedSpy.wait(15000));
    QCOMPARE(finishedSpy.first().first().toInt(), 0);

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(QFile::exists(workDir.filePath("histsmth.out")),
             "histsmth.out was not created");
    QFileInfo outInfo(workDir.filePath("histsmth.out"));
    QVERIFY2(outInfo.size() > 0, "histsmth.out was created but is empty");
}

QTEST_MAIN(TestSchemaHistsmth)
#include "test_schema_histsmth.moc"
