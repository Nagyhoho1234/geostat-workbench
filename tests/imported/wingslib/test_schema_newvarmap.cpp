#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaNewvarmap : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaNewvarmap::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/newvarmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("newvarmap"));
    QCOMPARE(schema->executable, QStringLiteral("newvarmap"));
    QCOMPARE(schema->title, QStringLiteral("NEWVARMAP"));
    QCOMPARE(schema->fields.size(), 28);
    QCOMPARE(schema->sequence.size(), 15);

    // One trailing RepeatGroup (variograms), everything else a plain Line --
    // same structural shape as schemas/varmap.json, plus one extra Line
    // (the nxt/nyt/nzt tolerance triplet not present in varmap.f at all).
    int repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
        else QCOMPARE(e.kind, SequenceKind::Line);
    }
    QCOMPARE(repeatGroupCount, 1);
    QCOMPARE(schema->sequence.last().kind, SequenceKind::RepeatGroup);

    const SequenceEntry &variograms = schema->sequence.last();
    QCOMPARE(variograms.repeatGroupName, QStringLiteral("variograms"));
    QCOMPARE(variograms.countField, QStringLiteral("nvarg"));
    QCOMPARE(variograms.itemFields.size(), 3);
    QCOMPARE(variograms.itemLines.size(), 1);
    QCOMPARE(variograms.itemLines[0].size(), 3);

    // The nxt/nyt/nzt line must appear as its own dedicated Line entry
    // between dxlag/dylag/dzlag and minnp -- the genuine structural
    // addition versus varmap.f that justifies this schema's existence.
    bool foundTolLine = false;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line && e.lineFields.size() == 3 &&
            e.lineFields[0] == "nxt" && e.lineFields[1] == "nyt" && e.lineFields[2] == "nzt") {
            foundTolLine = true;
        }
    }
    QVERIFY2(foundTolLine, "Expected a dedicated [nxt, nyt, nzt] Line entry");

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // Plan-wide convention: primary output field must be named "outfile".
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("newvarmap.out"));

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("data.dat"));

    // Defaults sourced from gslib2_opt/smoke_test/newvarmap.par (p5a2.par
    // has no NEWVARMAP block at all).
    const ParameterField *nxlag = findField("nxlag");
    QVERIFY(nxlag != nullptr);
    QCOMPARE(nxlag->defaultValue.toInt(), 10);

    const ParameterField *dxlag = findField("dxlag");
    QVERIFY(dxlag != nullptr);
    QCOMPARE(dxlag->type, FieldType::Float);
    QCOMPARE(dxlag->defaultValue.toDouble(), 5.0);

    const ParameterField *nxt = findField("nxt");
    const ParameterField *nyt = findField("nyt");
    const ParameterField *nzt = findField("nzt");
    QVERIFY(nxt && nyt && nzt);
    QCOMPARE(nxt->type, FieldType::Int);
    QCOMPARE(nxt->defaultValue.toInt(), 1);
    QCOMPARE(nyt->defaultValue.toInt(), 1);
    QCOMPARE(nzt->defaultValue.toInt(), 0);
}

void TestSchemaNewvarmap::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/newvarmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["nvar"] = 1;
    values["column"] = 3;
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
    values["icolz"] = 0;
    values["outfile"] = "newvarmap.out";
    values["nxlag"] = 10;
    values["nylag"] = 10;
    values["nzlag"] = 0;
    values["dxlag"] = 5.0;
    values["dylag"] = 5.0;
    values["dzlag"] = 1.0;
    // Nonzero tolerances distinguishable from 0 to prove the round trip
    // isn't accidentally passing on all-default/zero values.
    values["nxt"] = 2;
    values["nyt"] = 3;
    values["nzt"] = 1;
    values["minnp"] = 1;
    values["isill"] = 0;
    values["nvarg"] = 2;

    QVariantList variograms;
    variograms << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 1}}
               << QVariantMap{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 4}};
    values["variograms"] = variograms;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("newvarmap.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("data.dat"));
    QCOMPARE((*readBack)["nxlag"].toInt(), 10);
    QCOMPARE((*readBack)["nxt"].toInt(), 2);
    QCOMPARE((*readBack)["nyt"].toInt(), 3);
    QCOMPARE((*readBack)["nzt"].toInt(), 1);
    QCOMPARE((*readBack)["minnp"].toInt(), 1);

    QCOMPARE((*readBack)["nvarg"].toInt(), 2);
    QVariantList readVariograms = (*readBack)["variograms"].toList();
    QCOMPARE(readVariograms.size(), 2);
    QCOMPARE(readVariograms[0].toMap()["variogramType"].toInt(), 1);
    QCOMPARE(readVariograms[1].toMap()["variogramType"].toInt(), 4);
}

void TestSchemaNewvarmap::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/newvarmap.exe";
    if (!QFile::exists(exePath))
        QSKIP("newvarmap.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/newvarmap.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/newvarmap.par is a genuinely working reference
    // (its companion newvarmap.out already exists alongside it from a prior
    // successful run, non-trivial at 37607 bytes; its datafl "data.dat" is
    // in the same directory).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/newvarmap.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference newvarmap.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nxlag"].toInt(), 10);
    QCOMPARE((*values)["nylag"].toInt(), 10);
    QCOMPARE((*values)["nzlag"].toInt(), 0);
    QCOMPARE((*values)["nxt"].toInt(), 1);
    QCOMPARE((*values)["nyt"].toInt(), 1);
    QCOMPARE((*values)["nzt"].toInt(), 0);
    QCOMPARE((*values)["nvarg"].toInt(), 1);

    // Gotcha #1: newvarmap.f reads file names with a fixed
    // read(lin,'(a40)') format -- a hard 40-character limit -- so long
    // absolute paths silently truncate. Copy the referenced input file into
    // the isolated work dir under a short local name.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["outfile"] = "newvarmap.out";

    QString parPath = workDir.filePath("newvarmap.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: newvarmap.f has no getarg (confirmed by reading the source
    // in full) -- it unconditionally does read(*,'(a40)') str, exactly like
    // varmap.f. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established for
    // schemas/varmap.json's own integration test.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("newvarmap.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "newvarmap.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics (readparm subroutine of
    // newvarmap.f) must show the values we wrote, including the new
    // tolerance line (line 167: 'xtol, ytol, ztol = ').
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nx,ny,nz ="), qPrintable("Missing nx,ny,nz echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nxlag,nylag,nzlag ="), qPrintable("Missing nxlag echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("xtol, ytol, ztol ="),
             qPrintable("Missing xtol/ytol/ztol echo (the genuine new field), got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of variograms ="),
             qPrintable("Missing nvarg echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 -- exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("newvarmap.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("newvarmap.out")),
             qPrintable("newvarmap.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("newvarmap.out"));
    QVERIFY2(outInfo.size() > 0, "newvarmap.out was created but is empty");
}

QTEST_MAIN(TestSchemaNewvarmap)
#include "test_schema_newvarmap.moc"
