#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaPfsim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsCountedList();
    void runsRealExecutableIfAvailable();
};

void TestSchemaPfsim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/pfsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("pfsim"));
    QCOMPARE(schema->executable, QStringLiteral("pfsim"));
    QCOMPARE(schema->title, QStringLiteral("PFSIM"));
    QCOMPARE(schema->fields.size(), 27);
    QCOMPARE(schema->sequence.size(), 19);

    // outfile must exist and be a FilePath (plan-wide, non-negotiable field name).
    bool foundOutfile = false;
    for (const ParameterField &f : schema->fields) {
        if (f.name == "outfile") {
            foundOutfile = true;
            QCOMPARE(f.type, FieldType::FilePath);
            QCOMPARE(f.defaultValue.toString(), QStringLiteral("pfsim.out"));
        }
    }
    QVERIFY(foundOutfile);

    // Every entry is a plain line except index 3, the counted-list of
    // thresholds/categories keyed off ncat (index 2's line).
    for (int i = 0; i < schema->sequence.size(); ++i) {
        if (i == 3)
            continue;
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);
    }

    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"ivtype"}));
    QCOMPARE(schema->sequence[1].lineFields, (QVector<QString>{"indic"}));
    QCOMPARE(schema->sequence[2].lineFields, (QVector<QString>{"ncat"}));

    const SequenceEntry &thresholds = schema->sequence[3];
    QCOMPARE(thresholds.kind, SequenceKind::CountedList);
    QCOMPARE(thresholds.countedListName, QStringLiteral("thresholds"));
    QCOMPARE(thresholds.countField, QStringLiteral("ncat"));
    QCOMPARE(thresholds.itemType, FieldType::Float);

    QCOMPARE(schema->sequence[4].lineFields, (QVector<QString>{"globalDistFile"}));
    QCOMPARE(schema->sequence[5].lineFields, (QVector<QString>{"ivr", "iwt"}));
    QCOMPARE(schema->sequence[6].lineFields, (QVector<QString>{"zmin", "zmax"}));
    QCOMPARE(schema->sequence[7].lineFields, (QVector<QString>{"ltail", "ltpar"}));
    QCOMPARE(schema->sequence[8].lineFields, (QVector<QString>{"middle", "mpar"}));
    QCOMPARE(schema->sequence[9].lineFields, (QVector<QString>{"utail", "utpar"}));
    QCOMPARE(schema->sequence[10].lineFields, (QVector<QString>{"condDistFile"}));
    QCOMPARE(schema->sequence[11].lineFields, (QVector<QString>{"icol1", "icol2"}));
    QCOMPARE(schema->sequence[12].lineFields, (QVector<QString>{"tmin", "tmax"}));
    QCOMPARE(schema->sequence[13].lineFields, (QVector<QString>{"pFieldFile"}));
    QCOMPARE(schema->sequence[14].lineFields, (QVector<QString>{"ipcol"}));
    QCOMPARE(schema->sequence[15].lineFields, (QVector<QString>{"igaus"}));
    QCOMPARE(schema->sequence[16].lineFields, (QVector<QString>{"outfile"}));
    QCOMPARE(schema->sequence[17].lineFields, (QVector<QString>{"nsim"}));
    QCOMPARE(schema->sequence[18].lineFields, (QVector<QString>{"nx", "ny", "nz"}));

    // p5a2.par lines 428-450 defaults (Statios/WinGslib/p5a2.par), not a
    // substitute reference file.
    auto defaultOf = [&](const char *name) {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return f.defaultValue;
        return QVariant();
    };
    QCOMPARE(defaultOf("ivtype").toInt(), 1);
    QCOMPARE(defaultOf("indic").toInt(), 0);
    QCOMPARE(defaultOf("ncat").toInt(), 5);
    QCOMPARE(defaultOf("globalDistFile").toString(), QStringLiteral("cluster.dat"));
    QCOMPARE(defaultOf("ivr").toInt(), 3);
    QCOMPARE(defaultOf("iwt").toInt(), 0);
    QCOMPARE(defaultOf("zmin").toDouble(), 0.0);
    QCOMPARE(defaultOf("zmax").toDouble(), 30.0);
    QCOMPARE(defaultOf("ltail").toInt(), 1);
    QCOMPARE(defaultOf("ltpar").toDouble(), 1.0);
    QCOMPARE(defaultOf("middle").toInt(), 1);
    QCOMPARE(defaultOf("mpar").toDouble(), 1.0);
    QCOMPARE(defaultOf("utail").toInt(), 1);
    QCOMPARE(defaultOf("utpar").toDouble(), 2.0);
    QCOMPARE(defaultOf("condDistFile").toString(), QStringLiteral("kt3d.out"));
    QCOMPARE(defaultOf("icol1").toInt(), 1);
    QCOMPARE(defaultOf("icol2").toInt(), 2);
    QCOMPARE(defaultOf("tmin").toDouble(), -1e21);
    QCOMPARE(defaultOf("tmax").toDouble(), 1e21);
    QCOMPARE(defaultOf("pFieldFile").toString(), QStringLiteral("sgsim.out"));
    QCOMPARE(defaultOf("ipcol").toInt(), 1);
    QCOMPARE(defaultOf("igaus").toInt(), 0);
    QCOMPARE(defaultOf("nsim").toInt(), 1);
    QCOMPARE(defaultOf("nx").toInt(), 50);
    QCOMPARE(defaultOf("ny").toInt(), 50);
    QCOMPARE(defaultOf("nz").toInt(), 1);
}

void TestSchemaPfsim::roundTripsCountedList() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/pfsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // Exactly the p5a2.par lines 428-450 values (Statios/WinGslib/p5a2.par).
    QVariantMap values;
    values["ivtype"] = 1;
    values["indic"] = 0;
    values["ncat"] = 5;
    values["thresholds"] = QVariantList{0.5, 1.0, 2.5, 5.0, 10.0};
    values["globalDistFile"] = "cluster.dat";
    values["ivr"] = 3;
    values["iwt"] = 0;
    values["zmin"] = 0.0;
    values["zmax"] = 30.0;
    values["ltail"] = 1;
    values["ltpar"] = 1.0;
    values["middle"] = 1;
    values["mpar"] = 1.0;
    values["utail"] = 1;
    values["utpar"] = 2.0;
    values["condDistFile"] = "kt3d.out";
    values["icol1"] = 1;
    values["icol2"] = 2;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["pFieldFile"] = "sgsim.out";
    values["ipcol"] = 1;
    values["igaus"] = 0;
    values["outfile"] = "pfsim.out";
    values["nsim"] = 1;
    values["nx"] = 50;
    values["ny"] = 50;
    values["nz"] = 1;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("pfsim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncat"].toInt(), 5);
    QVariantList readThresholds = (*readBack)["thresholds"].toList();
    QCOMPARE(readThresholds.size(), 5);
    QCOMPARE(readThresholds[0].toDouble(), 0.5);
    QCOMPARE(readThresholds[1].toDouble(), 1.0);
    QCOMPARE(readThresholds[2].toDouble(), 2.5);
    QCOMPARE(readThresholds[3].toDouble(), 5.0);
    QCOMPARE(readThresholds[4].toDouble(), 10.0);

    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("pfsim.out"));
    QCOMPARE((*readBack)["nx"].toInt(), 50);
    QCOMPARE((*readBack)["ny"].toInt(), 50);
    QCOMPARE((*readBack)["nz"].toInt(), 1);
}

void TestSchemaPfsim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/pfsim.exe";
    if (!QFile::exists(exePath))
        QSKIP("pfsim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/pfsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/pfsim.par is a genuinely working reference (its
    // companion pfsim.out already exists alongside it from a prior
    // successful run, together with the data.dat/pfsim_input.dat/gaussian.out
    // it actually reads). Read the real values via readParFile against our
    // schema (stronger proof than copying the reference .par verbatim), then
    // re-write them via writeParFile pointed at short local copies of the
    // data files, and run that regenerated file.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/pfsim.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference pfsim.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ivtype"].toInt(), 1);
    QCOMPARE((*values)["indic"].toInt(), 0);
    QCOMPARE((*values)["ncat"].toInt(), 5);
    QVariantList thresholds = (*values)["thresholds"].toList();
    QCOMPARE(thresholds.size(), 5);
    QCOMPARE(thresholds[0].toDouble(), 1.0);
    QCOMPARE(thresholds[4].toDouble(), 10.0);
    QCOMPARE((*values)["icol1"].toInt(), 1);
    QCOMPARE((*values)["icol2"].toInt(), 2);
    QCOMPARE((*values)["nx"].toInt(), 50);
    QCOMPARE((*values)["ny"].toInt(), 50);
    QCOMPARE((*values)["nz"].toInt(), 1);

    // Gotcha #1: pfsim.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Copy the referenced input files (resolved relative to the
    // reference .par's own directory) into an isolated work dir under short
    // local names and point the regenerated .par at those names instead.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString globalDistSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["globalDistFile"].toString()));
    QString condDistSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["condDistFile"].toString()));
    QString pFieldSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["pFieldFile"].toString()));
    QVERIFY2(QFile::exists(globalDistSrc), qPrintable("Resolved globalDistFile does not exist: " + globalDistSrc));
    QVERIFY2(QFile::exists(condDistSrc), qPrintable("Resolved condDistFile does not exist: " + condDistSrc));
    QVERIFY2(QFile::exists(pFieldSrc), qPrintable("Resolved pFieldFile does not exist: " + pFieldSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(globalDistSrc, workDir.filePath("data.dat")));
    QVERIFY(QFile::copy(condDistSrc, workDir.filePath("pfsim_input.dat")));
    QVERIFY(QFile::copy(pFieldSrc, workDir.filePath("gaussian.out")));
    (*values)["globalDistFile"] = "data.dat";
    (*values)["condDistFile"] = "pfsim_input.dat";
    (*values)["pFieldFile"] = "gaussian.out";
    (*values)["outfile"] = "pfsim.out";

    QString parPath = workDir.filePath("pfsim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: pfsim.f has no `call getarg(1,str)` (confirmed by grepping
    // the source) — it unconditionally does `read (*,'(a40)') str` to get
    // the .par filename, exactly like anneal.f/bicalib.f. Bypass
    // ProcessRunner and use QProcess::setStandardInputFile() directly, as
    // established in Task 7.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("pfsim.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "pfsim.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics must show the values we wrote.
    QVERIFY2(stdoutText.contains("tabulated quantiles"),
             qPrintable("Missing tabulated-quantiles echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("input columns:"),
             qPrintable("Missing input-columns echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("data file ="),
             qPrintable("Missing data-file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("column numbers ="),
             qPrintable("Missing column-numbers echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("input p-field file"),
             qPrintable("Missing p-field-file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="),
             qPrintable("Missing output-file echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("pfsim.exe crashed, output:\n" + stdoutText));
    QCOMPARE(process.exitCode(), 0);
    QVERIFY(QFile::exists(workDir.filePath("pfsim.out")));
    QFileInfo outInfo(workDir.filePath("pfsim.out"));
    QVERIFY2(outInfo.size() > 1000, "pfsim.out was created but is too small to be a real 50x50x1 realization");
}

QTEST_MAIN(TestSchemaPfsim)
#include "test_schema_pfsim.moc"
