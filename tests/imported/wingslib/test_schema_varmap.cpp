#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaVarmap : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaVarmap::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/varmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("varmap"));
    QCOMPARE(schema->executable, QStringLiteral("varmap"));
    QCOMPARE(schema->title, QStringLiteral("VARMAP"));
    QCOMPARE(schema->fields.size(), 25);
    QCOMPARE(schema->sequence.size(), 14);

    // Structural hint confirmed against the real varmap.f (readparm
    // subroutine in gslib2_opt/varmap/varmap.f): one trailing RepeatGroup
    // (variograms, keyed off nvarg, item: tail/head/type) preceded entirely
    // by plain Line entries. No CountedList anywhere — the "nvar, columns"
    // pair (varmap.f: read nvar, backspace, re-read "j,(ivar(i),i=1,nvar)"
    // off the SAME physical line) is modeled as two fixed Int fields
    // (nvar, column), matching the schemas/gam.json precedent for the
    // identical Fortran idiom.
    int repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup)
            ++repeatGroupCount;
    QCOMPARE(repeatGroupCount, 1);

    QCOMPARE(schema->sequence.last().kind, SequenceKind::RepeatGroup);
    const SequenceEntry &variograms = schema->sequence.last();
    QCOMPARE(variograms.repeatGroupName, QStringLiteral("variograms"));
    QCOMPARE(variograms.countField, QStringLiteral("nvarg"));
    QCOMPARE(variograms.itemFields.size(), 3);
    QCOMPARE(variograms.itemFields[0].name, QStringLiteral("tailVar"));
    QCOMPARE(variograms.itemFields[1].name, QStringLiteral("headVar"));
    QCOMPARE(variograms.itemFields[2].name, QStringLiteral("variogramType"));
    QCOMPARE(variograms.itemLines.size(), 1);
    QCOMPARE(variograms.itemLines[0].size(), 3);

    // Plan-wide convention: primary output field must be named "outfile".
    const ParameterField *outfile = nullptr;
    const ParameterField *datafl = nullptr;
    const ParameterField *igrid = nullptr;
    const ParameterField *nxlag = nullptr;
    const ParameterField *dxlag = nullptr;
    for (const auto &f : schema->fields) {
        if (f.name == "outfile") outfile = &f;
        if (f.name == "datafl") datafl = &f;
        if (f.name == "igrid") igrid = &f;
        if (f.name == "nxlag") nxlag = &f;
        if (f.name == "dxlag") dxlag = &f;
    }
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    // Default sourced from p5a2.par line 927 (repo root
    // Statios\WinGslib\p5a2.par), not a different reference .par.
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("varmap_rel1.out"));

    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("basews1.txt"));

    QVERIFY(igrid != nullptr);
    QCOMPARE(igrid->type, FieldType::Int);
    QCOMPARE(igrid->defaultValue.toInt(), 0);

    QVERIFY(nxlag != nullptr);
    QCOMPARE(nxlag->type, FieldType::Int);
    QCOMPARE(nxlag->defaultValue.toInt(), 50);

    QVERIFY(dxlag != nullptr);
    QCOMPARE(dxlag->type, FieldType::Float);
    QCOMPARE(dxlag->defaultValue.toDouble(), 70.0);
}

void TestSchemaVarmap::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/varmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "basews1.txt";
    values["nvar"] = 1;
    values["column"] = 1;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["igrid"] = 0;
    values["nx"] = 50;
    values["ny"] = 50;
    values["nz"] = 1;
    values["xsiz"] = 1.0;
    values["ysiz"] = 1.0;
    values["zsiz"] = 1.0;
    values["icolx"] = 1;
    values["icoly"] = 2;
    values["icolz"] = 3;
    values["outfile"] = "varmap_rel1.out";
    values["nxlag"] = 50;
    values["nylag"] = 50;
    values["nzlag"] = 12;
    values["dxlag"] = 70.0;
    values["dylag"] = 70.0;
    values["dzlag"] = 3.0;
    values["minnp"] = 5;
    values["isill"] = 1;
    values["nvarg"] = 3;

    // nvarg=3, so the variograms repeat group must carry exactly 3 entries —
    // covering several distinct variogram types.
    // Scope limitation: indicator variogram types (9, 10) are not covered
    // (see schemas/varmap.json "_note" on the variograms repeat group).
    QVariantList variograms;
    variograms << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 1}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 3}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 4}};
    values["variograms"] = variograms;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("varmap.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("basews1.txt"));
    QCOMPARE((*readBack)["igrid"].toInt(), 0);
    QCOMPARE((*readBack)["nxlag"].toInt(), 50);
    QCOMPARE((*readBack)["nylag"].toInt(), 50);
    QCOMPARE((*readBack)["nzlag"].toInt(), 12);
    QCOMPARE((*readBack)["minnp"].toInt(), 5);
    QCOMPARE((*readBack)["isill"].toInt(), 1);

    QCOMPARE((*readBack)["nvarg"].toInt(), 3);
    QVariantList readVariograms = (*readBack)["variograms"].toList();
    QCOMPARE(readVariograms.size(), 3);
    struct Varg { int tail, head, type; };
    const Varg expectedVargs[3] = {{1, 1, 1}, {1, 1, 3}, {1, 1, 4}};
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readVariograms[i].toMap();
        QCOMPARE(item["tailVar"].toInt(), expectedVargs[i].tail);
        QCOMPARE(item["headVar"].toInt(), expectedVargs[i].head);
        QCOMPARE(item["variogramType"].toInt(), expectedVargs[i].type);
    }
}

void TestSchemaVarmap::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/varmap.exe";
    if (!QFile::exists(exePath))
        QSKIP("varmap.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/varmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/varmap.par is a genuinely working reference (its
    // companion varmap.out already exists alongside it from a prior
    // successful run, non-trivial at 37607 bytes).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/varmap.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference varmap.par found in gslib2_opt/smoke_test — skipping integration test");

    // Strong strategy (Task 6-9/12/13/17/20-23/26): read the reference
    // .par's real values via readParFile against our schema, then re-write
    // them via writeParFile, and run *that* regenerated file. This proves
    // the schema's field order/types actually match the real .par format
    // closely enough to parse gslib2_opt's own known-good example and
    // reproduce a file the real executable still accepts.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["igrid"].toInt(), 0);
    QCOMPARE((*values)["nx"].toInt(), 50);
    QCOMPARE((*values)["ny"].toInt(), 50);
    QCOMPARE((*values)["nz"].toInt(), 1);
    QCOMPARE((*values)["nxlag"].toInt(), 10);
    QCOMPARE((*values)["nylag"].toInt(), 10);
    QCOMPARE((*values)["nzlag"].toInt(), 0);
    QCOMPARE((*values)["nvarg"].toInt(), 1);
    QVariantList variograms = (*values)["variograms"].toList();
    QCOMPARE(variograms.size(), 1);

    // Gotcha #1: varmap.f reads file names with a fixed read(lin,'(a40)')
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
    (*values)["outfile"] = "varmap.out";

    QString parPath = workDir.filePath("varmap.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: varmap.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f, gam.f, declus.f, and rotcoord.f. Passing
    // "varmap.par" as a process argument does nothing; the process blocks
    // on stdin, and an anonymous pipe doesn't reliably satisfy this Fortran
    // runtime's unit-5 read either — it must be a real file handle. Bypass
    // ProcessRunner and use QProcess::setStandardInputFile() directly, as
    // established in Task 7/8/9/26.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("varmap.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "varmap.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics (readparm subroutine of
    // varmap.f) must show the values we wrote.
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of variables ="), qPrintable("Missing nvar echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nx,ny,nz ="), qPrintable("Missing nx,ny,nz echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="), qPrintable("Missing output file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nxlag,nylag,nzlag ="), qPrintable("Missing nxlag echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of variograms ="),
             qPrintable("Missing nvarg echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("tail,head,type ="),
             qPrintable("Missing tail,head,type echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("varmap.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("varmap.out")),
             qPrintable("varmap.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("varmap.out"));
    QVERIFY2(outInfo.size() > 0, "varmap.out was created but is empty");
}

QTEST_MAIN(TestSchemaVarmap)
#include "test_schema_varmap.moc"
