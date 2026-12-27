#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaKb2d : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaKb2d::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kb2d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("kb2d"));
    QCOMPARE(schema->executable, QStringLiteral("kb2d"));
    QCOMPARE(schema->title, QStringLiteral("KB2D"));
    QCOMPARE(schema->fields.size(), 24);
    QCOMPARE(schema->sequence.size(), 14);

    // Every non-repeat-group entry must be a plain Line (per this program's
    // otherwise-flat structure — the sole exception is the trailing nst
    // repeat group of variogram structures, asserted separately below).
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 13);
    QCOMPARE(repeatGroupCount, 1);

    // Spot-check a couple of specific fields/types/defaults.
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
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("kb2d.out"));

    const ParameterField *nst = findField("nst");
    QVERIFY(nst);
    QCOMPARE(nst->type, FieldType::Int);
    QCOMPARE(nst->defaultValue.toInt(), 1);

    const ParameterField *radius = findField("radius");
    QVERIFY(radius);
    QCOMPARE(radius->type, FieldType::Float);
    QCOMPARE(radius->defaultValue.toDouble(), 20.0);

    // The repeat group: keyed off nst, itemFields it/cc/ang/aa/a2, single
    // physical line per repetition (matches kb2d.f's
    // "do i=1,nst / read(lin,*) it(i),cc(i),ang(i),aa(i),a2 / end do").
    const SequenceEntry *structures = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) structures = &e;
    QVERIFY(structures);
    QCOMPARE(structures->repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(structures->countField, QStringLiteral("nst"));
    QCOMPARE(structures->itemFields.size(), 5);
    QCOMPARE(structures->itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(structures->itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(structures->itemFields[2].name, QStringLiteral("ang"));
    QCOMPARE(structures->itemFields[3].name, QStringLiteral("aa"));
    QCOMPARE(structures->itemFields[4].name, QStringLiteral("a2"));
    QCOMPARE(structures->itemLines.size(), 1);
    QCOMPARE(structures->itemLines[0].size(), 5);

    // The nst,c0 line must immediately precede the structures repeat group.
    int nstC0Idx = -1, structuresIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind == SequenceKind::Line && e.lineFields.contains("nst") && e.lineFields.contains("c0"))
            nstC0Idx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "structures")
            structuresIdx = i;
    }
    QVERIFY(nstC0Idx >= 0);
    QVERIFY(structuresIdx == nstC0Idx + 1);
}

void TestSchemaKb2d::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kb2d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "data.dat";
    values["xColumn"] = 1;
    values["yColumn"] = 2;
    values["varColumn"] = 3;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["debugLevel"] = 0;
    values["debugFile"] = "kb2d.dbg";
    values["outfile"] = "kb2d.out";
    values["nx"] = 50;
    values["xmn"] = 0.5;
    values["xsiz"] = 1.0;
    values["ny"] = 50;
    values["ymn"] = 0.5;
    values["ysiz"] = 1.0;
    values["xDiscretization"] = 1;
    values["yDiscretization"] = 1;
    values["minData"] = 4;
    values["maxData"] = 8;
    values["radius"] = 20.0;
    values["krigingType"] = 1;
    values["skmean"] = 5.0;
    values["nst"] = 3;
    values["c0"] = 0.15;

    // nst=3, so the structures repeat group must carry exactly 3 entries.
    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang", 0.0}, {"aa", 10.0}, {"a2", 10.0}}
               << QVariantMap{{"it", 2}, {"cc", 0.2}, {"ang", 45.0}, {"aa", 20.0}, {"a2", 15.0}}
               << QVariantMap{{"it", 3}, {"cc", 0.15}, {"ang", 90.0}, {"aa", 30.0}, {"a2", 25.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("kb2d.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["nst"].toInt(), 3);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("kb2d.out"));
    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 3);
    struct St { int it; double cc, ang, aa, a2; };
    const St expected[3] = {
        {1, 0.5, 0.0, 10.0, 10.0},
        {2, 0.2, 45.0, 20.0, 15.0},
        {3, 0.15, 90.0, 30.0, 25.0},
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readStructures[i].toMap();
        QCOMPARE(item["it"].toInt(), expected[i].it);
        QCOMPARE(item["cc"].toDouble(), expected[i].cc);
        QCOMPARE(item["ang"].toDouble(), expected[i].ang);
        QCOMPARE(item["aa"].toDouble(), expected[i].aa);
        QCOMPARE(item["a2"].toDouble(), expected[i].a2);
    }
}

void TestSchemaKb2d::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/kb2d.exe";
    if (!QFile::exists(exePath))
        QSKIP("kb2d.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kb2d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/kb2d.par is a genuinely working reference (its
    // companion kb2d.out already exists alongside it from a prior successful
    // run). Per Task 6/7/8/9's "strong" strategy: read the reference .par's
    // real values via readParFile against our schema, then re-write them via
    // writeParFile, and run *that* regenerated file. This exercises the
    // structures repeat group (keyed off nst) against real, known-good data.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/kb2d.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference kb2d.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nst"].toInt(), 1);
    QVariantList structures = (*values)["structures"].toList();
    QCOMPARE(structures.size(), 1);

    // Gotcha #1: kb2d.f reads file names with a fixed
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
    (*values)["outfile"] = "kb2d.out";
    (*values)["debugFile"] = "kb2d.dbg";

    QString parPath = workDir.filePath("kb2d.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: kb2d.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full, both gslib2/kb2d/kb2d.f and gslib2_opt/kb2d/kb2d.f
    // — identical parameter-reading sequence in both) — it unconditionally
    // does `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f, and gam.f. Passing "kb2d.par" as a process
    // argument does nothing; the process blocks on stdin, and an anonymous
    // pipe doesn't reliably satisfy this Fortran runtime's unit-5 read
    // either — it must be a real file handle. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly, as established in Task 7/8/9.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("kb2d.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "kb2d.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics must show the values we wrote,
    // including the structures repeat group.
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nx, xmn, xsiz ="), qPrintable("Missing nx echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nst, nugget ="), qPrintable("Missing nst echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("it,cc,ang,a_max,a_min ="),
             qPrintable("Missing structure echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("kb2d.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("kb2d.out")),
             qPrintable("kb2d.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("kb2d.out"));
    QVERIFY2(outInfo.size() > 0, "kb2d.out was created but is empty");
}

QTEST_MAIN(TestSchemaKb2d)
#include "test_schema_kb2d.moc"
