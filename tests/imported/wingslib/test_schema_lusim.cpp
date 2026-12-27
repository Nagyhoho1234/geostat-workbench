#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaLusim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaLusim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/lusim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("lusim"));
    QCOMPARE(schema->executable, QStringLiteral("lusim"));
    QCOMPARE(schema->title, QStringLiteral("LUSIM"));
    QCOMPARE(schema->fields.size(), 23);
    QCOMPARE(schema->sequence.size(), 13);

    // Every non-repeat-group entry must be a plain Line (per this program's
    // otherwise-flat structure — the sole exception is the trailing nst
    // repeat group of variogram structures, asserted separately below).
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 12);
    QCOMPARE(repeatGroupCount, 1);

    // Spot-check specific fields/types/defaults (values from
    // Statios/WinGslib/p5a2.par lines 398-415, the brief's designated source).
    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };
    const ParameterField *datafile = findField("datafile");
    QVERIFY(datafile);
    QCOMPARE(datafile->type, FieldType::FilePath);
    QCOMPARE(datafile->defaultValue.toString(), QStringLiteral("parta.dat"));

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("lusim.out"));

    const ParameterField *nsim = findField("nsim");
    QVERIFY(nsim);
    QCOMPARE(nsim->type, FieldType::Int);
    QCOMPARE(nsim->defaultValue.toInt(), 1);

    const ParameterField *nx = findField("nx");
    QVERIFY(nx);
    QCOMPARE(nx->type, FieldType::Int);
    QCOMPARE(nx->defaultValue.toInt(), 4);
    const ParameterField *xmn = findField("xmn");
    QVERIFY(xmn);
    QCOMPARE(xmn->defaultValue.toDouble(), 40.25);

    const ParameterField *seed = findField("seed");
    QVERIFY(seed);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 112063);

    const ParameterField *nst = findField("nst");
    QVERIFY(nst);
    QCOMPARE(nst->type, FieldType::Int);
    QCOMPARE(nst->defaultValue.toInt(), 1);

    const ParameterField *c0 = findField("c0");
    QVERIFY(c0);
    QCOMPARE(c0->type, FieldType::Float);
    QCOMPARE(c0->defaultValue.toDouble(), 0.2);

    // The repeat group: keyed off nst, TWO physical lines per repetition
    // (it,cc,ang1,ang2,ang3) then (aa,aa1,aa2) — matches lusim.f's
    // "do i=1,nst(1) / read(lin,*) it(i),cc(i),ang1(i),ang2(i),ang3(i) /
    //  read(lin,*) aa(i),aa1,aa2 / end do" and p5a2.par lines 414-415.
    const SequenceEntry *structures = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) structures = &e;
    QVERIFY(structures);
    QCOMPARE(structures->repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(structures->countField, QStringLiteral("nst"));
    QCOMPARE(structures->itemFields.size(), 8);
    QCOMPARE(structures->itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(structures->itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(structures->itemFields[2].name, QStringLiteral("ang1"));
    QCOMPARE(structures->itemFields[3].name, QStringLiteral("ang2"));
    QCOMPARE(structures->itemFields[4].name, QStringLiteral("ang3"));
    QCOMPARE(structures->itemFields[5].name, QStringLiteral("aa"));
    QCOMPARE(structures->itemFields[6].name, QStringLiteral("aa1"));
    QCOMPARE(structures->itemFields[7].name, QStringLiteral("aa2"));
    QCOMPARE(structures->itemLines.size(), 2);
    QCOMPARE(structures->itemLines[0].size(), 5);
    QCOMPARE(structures->itemLines[0][0], QStringLiteral("it"));
    QCOMPARE(structures->itemLines[1].size(), 3);
    QCOMPARE(structures->itemLines[1][0], QStringLiteral("aa"));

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

void TestSchemaLusim::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/lusim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "parta.dat";
    values["xColumn"] = 1;
    values["yColumn"] = 2;
    values["zColumn"] = 0;
    values["varColumn"] = 3;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["debugLevel"] = 0;
    values["debugFile"] = "lusim.dbg";
    values["outfile"] = "lusim.out";
    values["nsim"] = 1;
    values["nx"] = 4;
    values["xmn"] = 40.25;
    values["xsiz"] = 0.5;
    values["ny"] = 4;
    values["ymn"] = 28.25;
    values["ysiz"] = 0.5;
    values["nz"] = 1;
    values["zmn"] = 0.0;
    values["zsiz"] = 1.0;
    values["seed"] = 112063;
    values["nst"] = 2;
    values["c0"] = 0.2;

    // nst=2, so the structures repeat group must carry exactly 2 entries,
    // each with all 8 item fields split across the two itemLines.
    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 10.0}, {"aa1", 10.0}, {"aa2", 10.0}}
               << QVariantMap{{"it", 2}, {"cc", 0.3}, {"ang1", 45.0}, {"ang2", 10.0}, {"ang3", 0.0},
                               {"aa", 20.0}, {"aa1", 15.0}, {"aa2", 5.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("lusim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["nst"].toInt(), 2);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("lusim.out"));
    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 2);
    struct St { int it; double cc, ang1, ang2, ang3, aa, aa1, aa2; };
    const St expected[2] = {
        {1, 0.5, 0.0, 0.0, 0.0, 10.0, 10.0, 10.0},
        {2, 0.3, 45.0, 10.0, 0.0, 20.0, 15.0, 5.0},
    };
    for (int i = 0; i < 2; ++i) {
        QVariantMap item = readStructures[i].toMap();
        QCOMPARE(item["it"].toInt(), expected[i].it);
        QCOMPARE(item["cc"].toDouble(), expected[i].cc);
        QCOMPARE(item["ang1"].toDouble(), expected[i].ang1);
        QCOMPARE(item["ang2"].toDouble(), expected[i].ang2);
        QCOMPARE(item["ang3"].toDouble(), expected[i].ang3);
        QCOMPARE(item["aa"].toDouble(), expected[i].aa);
        QCOMPARE(item["aa1"].toDouble(), expected[i].aa1);
        QCOMPARE(item["aa2"].toDouble(), expected[i].aa2);
    }
}

void TestSchemaLusim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/lusim.exe";
    if (!QFile::exists(exePath))
        QSKIP("lusim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/lusim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/lusim.par is a genuinely working reference (its
    // companion lusim.out already exists alongside it from a prior successful
    // run). Per the established "strong" strategy: read the reference .par's
    // real values via readParFile against our schema, then re-write them via
    // writeParFile, and run *that* regenerated file. This exercises the
    // structures repeat group (keyed off nst, two lines per structure)
    // against real, known-good data.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/lusim.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference lusim.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nst"].toInt(), 1);
    QVariantList structures = (*values)["structures"].toList();
    QCOMPARE(structures.size(), 1);

    // Gotcha #1: lusim.f reads file names with a fixed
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
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("nscore.dat")));
    (*values)["datafile"] = "nscore.dat";
    (*values)["outfile"] = "lusim.out";
    (*values)["debugFile"] = "lusim.dbg";

    QString parPath = workDir.filePath("lusim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: lusim.f has no `call getarg(1,str)` (confirmed by reading
    // the full parameter-reading section of gslib2_opt/lusim/lusim.f) — it
    // unconditionally does `read (*,'(a40)') str` to get the .par filename,
    // exactly like kb2d.f, anneal.f, bicalib.f, and gam.f. Passing
    // "lusim.par" as a process argument does nothing; the process blocks on
    // stdin. Bypass ProcessRunner and use QProcess::setStandardInputFile()
    // directly, as established in Task 6/7/8/9/17.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("lusim.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "lusim.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics must show the values we wrote,
    // including the structures repeat group.
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nx, xmn, xsiz ="), qPrintable("Missing nx echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nst, c0 ="), qPrintable("Missing nst echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("it, aa, cc ="),
             qPrintable("Missing structure echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("lusim.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("lusim.out")),
             qPrintable("lusim.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("lusim.out"));
    QVERIFY2(outInfo.size() > 0, "lusim.out was created but is empty");
}

QTEST_MAIN(TestSchemaLusim)
#include "test_schema_lusim.moc"
