#include <QtTest/QtTest>
#include <QSignalSpy>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestSchemaTrans : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsConditionalLocalDataGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaTrans::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/trans.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("trans"));
    QCOMPARE(schema->executable, QStringLiteral("trans"));
    QCOMPARE(schema->title, QStringLiteral("TRANS"));
    QCOMPARE(schema->fields.size(), 25);
    QCOMPARE(schema->sequence.size(), 16);

    // trans.f's parameter block is flat EXCEPT for a trailing block that is
    // only read `if(ldata.eq.1)` (localfl, icoll, wtfac, seed) — the brief's
    // "Flat" hint does not hold for that tail. It is not a *counted* list
    // (there's no "N" field the user enters) and not a fixed-count repeat
    // either; it's a 0-or-1 conditional block gated on the `ldata` flag
    // itself. The RepeatGroup primitive (N repetitions, N = int value of a
    // named field) fits this exactly when N is constrained to 0 or 1, so
    // this schema models it as a RepeatGroup with countField "ldata" rather
    // than force-fitting it into a flat sequence of lines.
    for (int i = 0; i < schema->sequence.size() - 1; ++i)
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);

    const SequenceEntry &localData = schema->sequence.last();
    QCOMPARE(localData.kind, SequenceKind::RepeatGroup);
    QCOMPARE(localData.repeatGroupName, QStringLiteral("localData"));
    QCOMPARE(localData.countField, QStringLiteral("ldata"));
    QCOMPARE(localData.itemFields.size(), 4);
    QCOMPARE(localData.itemFields[0].name, QStringLiteral("localfl"));
    QCOMPARE(localData.itemFields[1].name, QStringLiteral("icoll"));
    QCOMPARE(localData.itemFields[2].name, QStringLiteral("wtfac"));
    QCOMPARE(localData.itemFields[3].name, QStringLiteral("seed"));
    QCOMPARE(localData.itemLines.size(), 4); // each item field is its own physical line

    // Spot-check a few specific fields, including the mandatory "outfile"
    // naming convention for the primary output field.
    const ParameterField &ivtype = schema->fields[0];
    QCOMPARE(ivtype.name, QStringLiteral("ivtype"));
    QCOMPARE(ivtype.type, FieldType::Int);
    QCOMPARE(ivtype.defaultValue.toInt(), 1);

    bool foundOutfile = false;
    for (const ParameterField &f : schema->fields) {
        if (f.name == "outfile") {
            foundOutfile = true;
            QCOMPARE(f.type, FieldType::FilePath);
            QCOMPARE(f.defaultValue.toString(), QStringLiteral("trans.out"));
        }
    }
    QVERIFY2(foundOutfile, "Schema must have a field named 'outfile' for the primary output");
}

void TestSchemaTrans::roundTripsConditionalLocalDataGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/trans.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["ivtype"] = 1;
    values["distin"] = "true.dat";
    values["ivr"] = 1;
    values["iwt"] = 0;
    values["datafl"] = "cluster.dat";
    values["ivrd"] = 3;
    values["iwtd"] = 0;
    values["tmin"] = -1.0e21;
    values["tmax"] = 1.0e21;
    values["outfile"] = "trans.out";
    values["nsim"] = 1;
    values["nx"] = 50;
    values["ny"] = 50;
    values["nz"] = 1;
    values["wx"] = 2;
    values["wy"] = 2;
    values["wz"] = 0;
    values["nxyz"] = 1000;
    values["zmin"] = 0.0;
    values["zmax"] = 75.0;
    values["ltail"] = 1;
    values["ltpar"] = 1.0;
    values["utail"] = 1;
    values["utpar"] = 75.0;

    // First round-trip with ldata=1: the local-data block must be present
    // and carry exactly one repetition.
    values["ldata"] = 1;
    QVariantList localData;
    localData << QVariantMap{{"localfl", "kt3d.out"}, {"icoll", 2}, {"wtfac", 0.5}, {"seed", 69069}};
    values["localData"] = localData;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("trans_ldata1.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));
    QCOMPARE((*readBack)["ldata"].toInt(), 1);
    QVariantList readLocalData = (*readBack)["localData"].toList();
    QCOMPARE(readLocalData.size(), 1);
    QVariantMap item = readLocalData[0].toMap();
    QCOMPARE(item["localfl"].toString(), QStringLiteral("kt3d.out"));
    QCOMPARE(item["icoll"].toInt(), 2);
    QCOMPARE(item["wtfac"].toDouble(), 0.5);
    QCOMPARE(item["seed"].toInt(), 69069);

    // Second round-trip with ldata=0: the local-data block must be entirely
    // absent (zero repetitions), matching trans.f's `if(ldata.eq.1)` guard
    // that skips those four reads altogether.
    values["ldata"] = 0;
    values["localData"] = QVariantList{};
    QString path0 = dir.filePath("trans_ldata0.par");
    QVERIFY2(writeParFile(*schema, values, path0, &error), qPrintable(error));

    auto readBack0 = readParFile(*schema, path0, &error);
    QVERIFY2(readBack0.has_value(), qPrintable(error));
    QCOMPARE((*readBack0)["ldata"].toInt(), 0);
    QVariantList readLocalData0 = (*readBack0)["localData"].toList();
    QCOMPARE(readLocalData0.size(), 0);
}

void TestSchemaTrans::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/trans.exe";
    if (!QFile::exists(exePath))
        QSKIP("trans.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/trans.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/trans/trans.par references "../data/true.dat" and
    // "../data/cluster.dat", which do not exist under gslib2_opt/data in
    // this checkout — it is a template, not a verified-runnable reference.
    // gslib2_opt/smoke_test/trans.par IS genuinely runnable: its companion
    // trans.out already exists alongside it from a prior successful run,
    // and it points at small self-contained files (grid.dat as the
    // reference distribution, data.dat as the distribution to transform)
    // that also live in smoke_test/.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/trans.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference trans.par found in gslib2_opt/smoke_test — skipping integration test");

    // Stronger integration-test strategy (per Task 6): read the reference
    // .par's real values via readParFile against our schema, then re-write
    // them via writeParFile, and run *that* regenerated file. This proves
    // the schema's field order/types (including the conditional
    // ldata-gated RepeatGroup, here with 0 repetitions since the reference
    // .par has ldata=0) actually match the real .par format closely enough
    // to parse gslib2_opt's own known-good example and reproduce a file the
    // real executable still accepts.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ldata"].toInt(), 0);
    QVariantList localData = (*values)["localData"].toList();
    QCOMPARE(localData.size(), 0);

    // Gotcha #1: trans.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Copy the referenced input files
    // into the isolated work dir under short local names and point the
    // regenerated .par at those names instead.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString distinSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["distin"].toString()));
    QString datflSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(distinSrc), qPrintable("Resolved distin does not exist: " + distinSrc));
    QVERIFY2(QFile::exists(datflSrc), qPrintable("Resolved datafl does not exist: " + datflSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(distinSrc, workDir.filePath("grid.dat")));
    QVERIFY(QFile::copy(datflSrc, workDir.filePath("data.dat")));
    (*values)["distin"] = "grid.dat";
    (*values)["datafl"] = "data.dat";
    (*values)["outfile"] = "trans.out";

    QString parPath = workDir.filePath("trans.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: check the source for getarg before assuming stdin
    // redirection is needed. trans.f DOES have `call getarg(1,str)`, so
    // (unlike anneal.f) the .par filename can be passed as an ordinary CLI
    // argument via ProcessRunner, same as backtr's pattern.
    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    runner.run(exePath, {"trans.par"}, workDir.path());
    QVERIFY(finishedSpy.wait(15000));
    QCOMPARE(finishedSpy.first().first().toInt(), 0);

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact (and that it actually has content) too.
    QString outPath = workDir.filePath("trans.out");
    QVERIFY(QFile::exists(outPath));
    QFileInfo outInfo(outPath);
    QVERIFY2(outInfo.size() > 0, "trans.out exists but is empty");
}

QTEST_MAIN(TestSchemaTrans)
#include "test_schema_trans.moc"
