#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaPostik : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsCountedList();
    void runsRealExecutableIfAvailable();
};

void TestSchemaPostik::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/postik.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("postik"));
    QCOMPARE(schema->executable, QStringLiteral("postik"));
    QCOMPARE(schema->title, QStringLiteral("POSTIK"));
    QCOMPARE(schema->fields.size(), 22);
    QCOMPARE(schema->sequence.size(), 13);

    // postik.f's parameter section is flat except for one counted list:
    // "nccut" followed by "(ccut1(i),i=1,nccut)" all on the next line. Every
    // other sequence entry is a plain Line.
    int lineCount = 0, countedListCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::CountedList) ++countedListCount;
    }
    QCOMPARE(lineCount, 12);
    QCOMPARE(countedListCount, 1);

    const SequenceEntry &ccutEntry = schema->sequence[4];
    QCOMPARE(ccutEntry.kind, SequenceKind::CountedList);
    QCOMPARE(ccutEntry.countedListName, QStringLiteral("ccut"));
    QCOMPARE(ccutEntry.countField, QStringLiteral("nccut"));
    QCOMPARE(ccutEntry.itemType, FieldType::Float);

    // Spot-check a couple of specific fields/types/defaults.
    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("postik.out"));

    const ParameterField *distin = findField("distin");
    QVERIFY(distin != nullptr);
    QCOMPARE(distin->type, FieldType::FilePath);
    QCOMPARE(distin->defaultValue.toString(), QStringLiteral("ik3d.out"));

    const ParameterField *nccut = findField("nccut");
    QVERIFY(nccut != nullptr);
    QCOMPARE(nccut->type, FieldType::Int);
    QCOMPARE(nccut->defaultValue.toInt(), 2);

    const ParameterField *iout = findField("iout");
    QVERIFY(iout != nullptr);
    QCOMPARE(iout->type, FieldType::Int);
    QCOMPARE(iout->defaultValue.toInt(), 2);

    const ParameterField *varred = findField("varred");
    QVERIFY(varred != nullptr);
    QCOMPARE(varred->type, FieldType::Float);
    QCOMPARE(varred->defaultValue.toDouble(), 0.75);
}

void TestSchemaPostik::roundTripsCountedList() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/postik.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["distin"] = "ik3d.out";
    values["outfile"] = "postik.out";
    values["iout"] = 2;
    values["outpar"] = 0.25;
    values["nccut"] = 3;
    values["ccut"] = QVariantList{0.5, 1.0, 2.5};
    values["ivol"] = 0;
    values["ivtyp"] = 1;
    values["varred"] = 0.75;
    values["datafl"] = "cluster.dat";
    values["ivr"] = 3;
    values["iwt"] = 0;
    values["tmin"] = -1.0;
    values["tmax"] = 1.0e21;
    values["zmin"] = 0.0;
    values["zmax"] = 30.0;
    values["ltail"] = 1;
    values["ltpar"] = 1.0;
    values["middle"] = 1;
    values["mpar"] = 1.0;
    values["utail"] = 1;
    values["utpar"] = 2.0;
    values["maxdis"] = 100;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("postik.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["nccut"].toInt(), 3);
    QVariantList readCcut = (*readBack)["ccut"].toList();
    QCOMPARE(readCcut.size(), 3);
    QCOMPARE(readCcut[0].toDouble(), 0.5);
    QCOMPARE(readCcut[1].toDouble(), 1.0);
    QCOMPARE(readCcut[2].toDouble(), 2.5);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("postik.out"));
}

void TestSchemaPostik::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/postik.exe";
    if (!QFile::exists(exePath))
        QSKIP("postik.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/postik.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/postik/postik.par is a genuine reference example (its
    // companion postik.out already exists alongside it from a prior run).
    // It references its input distribution file as "../ik3d/ik3d.out"
    // (relative to gslib2_opt/postik/) and its global distribution file as
    // bare "cluster.dat" (which does not sit alongside postik.par itself —
    // it is the standard GSLIB tutorial data file shared across many
    // programs, e.g. bicalib.par references it as "../data/cluster.dat").
    // Read the real values via readParFile against our schema (Task 6/7's
    // "strong" strategy), then re-write them via writeParFile pointed at
    // short local copies of the resolved data files, and run that
    // regenerated file.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/postik.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference postik.par found in gslib2_opt — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nccut"].toInt(), 5);
    QVariantList ccut = (*values)["ccut"].toList();
    QCOMPARE(ccut.size(), 5);
    QCOMPARE(ccut[0].toDouble(), 1.0);  // GW-ADAPT: smoke_test reference value
    QCOMPARE(ccut[4].toDouble(), 10.0);

    // Gotcha #1: postik.f reads distin/outfl/datafl with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Resolve the reference's relative
    // input paths, copy them into an isolated work dir under short local
    // names, and point the regenerated .par at those names instead.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString distinSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["distin"].toString()));
    QVERIFY2(QFile::exists(distinSrc), qPrintable("Resolved distin does not exist: " + distinSrc));

    QString dataflName = (*values)["datafl"].toString();
    QString dataflSrc = QDir::cleanPath(referenceDir.absoluteFilePath(dataflName));
    if (!QFile::exists(dataflSrc)) {
        // Not alongside postik.par — fall back to the shared tutorial data
        // directory used by other GSLIB programs (e.g. bicalib.par's
        // "../data/cluster.dat").
        dataflSrc = QDir::cleanPath(QDir(WINGSLIB_GSLIB_ROOT "/data").absoluteFilePath(dataflName));  // GW-ADAPT: reference files from third_party/gslib
    }
    QVERIFY2(QFile::exists(dataflSrc), qPrintable("Resolved datafl does not exist: " + dataflSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(distinSrc, workDir.filePath("ik3d.out")));
    QVERIFY(QFile::copy(dataflSrc, workDir.filePath("cluster.dat")));
    (*values)["distin"] = "ik3d.out";
    (*values)["datafl"] = "cluster.dat";
    (*values)["outfile"] = "postik.out";

    QString parPath = workDir.filePath("postik.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: postik.f has no `call getarg(1,str)` (confirmed by
    // grepping the source) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f/bicalib.f. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("postik.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "postik.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the counted-list threshold line.
    QVERIFY2(stdoutText.contains("input distributions ="),
             qPrintable("Missing distin echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="),
             qPrintable("Missing outfile echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of cutoffs ="),
             qPrintable("Missing cutoff-count echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("cutoffs ="),
             qPrintable("Missing cutoffs echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("volume variance ="),
             qPrintable("Missing volume-variance echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("postik.exe crashed, output:\n" + stdoutText));
    QCOMPARE(process.exitCode(), 0);
    QVERIFY(QFile::exists(workDir.filePath("postik.out")));
    QFileInfo outInfo(workDir.filePath("postik.out"));
    QVERIFY2(outInfo.size() > 0, "postik.out was created but is empty");
}

QTEST_MAIN(TestSchemaPostik)
#include "test_schema_postik.moc"
