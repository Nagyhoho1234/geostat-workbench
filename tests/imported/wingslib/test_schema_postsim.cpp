#include <QtTest/QtTest>
#include <QSignalSpy>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"
#include "core/ProcessRunner.h"

class TestSchemaPostsim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
    void runsRealExecutableIfAvailable();
};

void TestSchemaPostsim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/postsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("postsim"));
    QCOMPARE(schema->executable, QStringLiteral("postsim"));
    QCOMPARE(schema->title, QStringLiteral("POSTSIM"));
    QCOMPARE(schema->fields.size(), 9);
    QCOMPARE(schema->sequence.size(), 6);

    // Structural hint confirmed against postsim.f: fully flat, no
    // countedList/repeatGroup entries (unlike Task 17/KB2D, where the
    // "Flat" hint was wrong — postsim.f's read sequence really is 6 plain
    // reads in a row with no do-loop over a count field).
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    // Spot-check a few specific fields, including the plan-wide convention
    // that the primary output field must be named "outfile" (not "outfl").
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *tmin = nullptr;
    const ParameterField *iout = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "tmin") tmin = &f;
        if (f.name == "iout") iout = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("postsim.out"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("sgsim.out"));

    // postsim.f declares a single scalar `tmin` (read(lin,*,err=97) tmin) —
    // NOT a tmin/tmax pair like declus.f, gam.f, or kb2d.f. The reference
    // .par files conventionally still show two numbers on that line
    // ("-1e21 1e21 - trimming limits"), but Fortran list-directed read into
    // a single scalar only consumes the first token and silently discards
    // the rest, so only one field is modeled here to match what the source
    // actually reads.
    QVERIFY(tmin != nullptr);
    QCOMPARE(tmin->type, FieldType::Float);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);

    QVERIFY(iout != nullptr);
    QCOMPARE(iout->type, FieldType::Int);
    QCOMPARE(iout->defaultValue.toInt(), 2);
}

void TestSchemaPostsim::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/postsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "sgsim.out";
    values["nsim"] = 2;
    values["tmin"] = -1e21;
    values["nx"] = 50;
    values["ny"] = 50;
    values["nz"] = 1;
    values["outfile"] = "postsim.out";
    values["iout"] = 1;
    values["outpar"] = 0.5;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("postsim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("sgsim.out"));
    QCOMPARE((*readBack)["nsim"].toInt(), 2);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1e21);
    QCOMPARE((*readBack)["nx"].toInt(), 50);
    QCOMPARE((*readBack)["ny"].toInt(), 50);
    QCOMPARE((*readBack)["nz"].toInt(), 1);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("postsim.out"));
    QCOMPARE((*readBack)["iout"].toInt(), 1);
    QCOMPARE((*readBack)["outpar"].toDouble(), 0.5);
}

void TestSchemaPostsim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/postsim.exe";
    if (!QFile::exists(exePath))
        QSKIP("postsim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/postsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/postsim.par is a genuinely working reference
    // (its companion postsim.out and the sgsim.out realizations it reads
    // already exist alongside it from a prior successful run).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/postsim.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference postsim.par found in gslib2_opt/smoke_test — skipping integration test");

    // Strong strategy (Task 6-9): read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file. This proves the schema's field
    // order/types actually match the real .par format closely enough to
    // parse gslib2_opt's own known-good example and reproduce a file the
    // real executable still accepts. It also exercises the tmin line, which
    // has two tokens in the reference file ("-1.0e21 1.0e21") but our schema
    // only models one field for it — readParFile only requires "at least"
    // as many tokens as fields, so the second token is correctly ignored.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nsim"].toInt(), 2);
    QCOMPARE((*values)["tmin"].toDouble(), -1.0e21);
    QCOMPARE((*values)["nx"].toInt(), 50);
    QCOMPARE((*values)["ny"].toInt(), 50);
    QCOMPARE((*values)["iout"].toInt(), 1);

    // Gotcha #1: postsim.f reads file names with a fixed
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
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("sgsim.out")));
    (*values)["datafl"] = "sgsim.out";
    (*values)["outfile"] = "postsim.out";

    QString parPath = workDir.filePath("postsim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3 check: postsim.f DOES have `call getarg(1,str)` (confirmed
    // by reading the source in full), unlike declus.f/kb2d.f/anneal.f/
    // bicalib.f/gam.f, which all fall back to reading the .par filename from
    // stdin. So postsim can be driven with ProcessRunner passing the .par
    // filename as a plain CLI argument, exactly like backtr.f/nscore.f.
    ProcessRunner runner;
    QSignalSpy finishedSpy(&runner, &ProcessRunner::finished);
    runner.run(exePath, {"postsim.par"}, workDir.path());
    QVERIFY(finishedSpy.wait(15000));
    QCOMPARE(finishedSpy.first().first().toInt(), 0);

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(QFile::exists(workDir.filePath("postsim.out")),
             qPrintable("postsim.out was not created in " + workDir.path()));
    QFileInfo outInfo(workDir.filePath("postsim.out"));
    QVERIFY2(outInfo.size() > 0, "postsim.out was created but is empty");
}

QTEST_MAIN(TestSchemaPostsim)
#include "test_schema_postsim.moc"
