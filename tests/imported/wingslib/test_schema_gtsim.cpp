#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaGtsim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaGtsim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gtsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("gtsim"));
    QCOMPARE(schema->executable, QStringLiteral("gtsim"));
    QCOMPARE(schema->title, QStringLiteral("GTSIM"));
    QCOMPARE(schema->fields.size(), 8);
    QCOMPARE(schema->sequence.size(), 7);

    // Every entry is a plain Line except the ncat-keyed categories repeat
    // group (gtsim.f: 'do i=1,ncat / read(lin,*) cat(i),pdf(i) / end do').
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 6);
    QCOMPARE(repeatGroupCount, 1);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *infile = findField("infile");
    QVERIFY(infile);
    QCOMPARE(infile->type, FieldType::FilePath);
    QCOMPARE(infile->defaultValue.toString(), QStringLiteral("sgsim.out"));

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("gtsim.out"));

    const ParameterField *nsim = findField("nsim");
    QVERIFY(nsim);
    QCOMPARE(nsim->type, FieldType::Int);
    QCOMPARE(nsim->defaultValue.toInt(), 1);

    const ParameterField *nx = findField("nx");
    QVERIFY(nx);
    QCOMPARE(nx->type, FieldType::Int);
    QCOMPARE(nx->defaultValue.toInt(), 50);

    const ParameterField *ny = findField("ny");
    QVERIFY(ny);
    QCOMPARE(ny->defaultValue.toInt(), 50);

    const ParameterField *nz = findField("nz");
    QVERIFY(nz);
    QCOMPARE(nz->defaultValue.toInt(), 1);

    const ParameterField *ncat = findField("ncat");
    QVERIFY(ncat);
    QCOMPARE(ncat->type, FieldType::Int);
    QCOMPARE(ncat->defaultValue.toInt(), 3);

    // iprop is present (gtsim.f reads it unconditionally right after the
    // categories loop) but the ncat-1-repeated local-proportion-curve
    // file/column pairs gated behind iprop==1 are intentionally NOT modeled
    // — see the "_note" on this entry and the Task 15 report for why
    // (arithmetic count "ncat-1" cannot be expressed via this codebase's
    // countField mechanism, and p5a2.par's own reference default ships with
    // iprop=0, so gtsim.f's reader never consumes those lines by default).
    const ParameterField *iprop = findField("iprop");
    QVERIFY(iprop);
    QCOMPARE(iprop->type, FieldType::Int);
    QCOMPARE(iprop->defaultValue.toInt(), 0);

    // The repeat group: keyed off ncat, itemFields category/proportion, one
    // physical line per repetition.
    const SequenceEntry *categories = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) categories = &e;
    QVERIFY(categories);
    QCOMPARE(categories->repeatGroupName, QStringLiteral("categories"));
    QCOMPARE(categories->countField, QStringLiteral("ncat"));
    QCOMPARE(categories->itemFields.size(), 2);
    QCOMPARE(categories->itemFields[0].name, QStringLiteral("category"));
    QCOMPARE(categories->itemFields[0].type, FieldType::Float);
    QCOMPARE(categories->itemFields[1].name, QStringLiteral("proportion"));
    QCOMPARE(categories->itemFields[1].type, FieldType::Float);
    QCOMPARE(categories->itemLines.size(), 1);
    QCOMPARE(categories->itemLines[0].size(), 2);

    // The ncat line must immediately precede the categories repeat group,
    // and the iprop line must immediately follow it.
    int ncatIdx = -1, categoriesIdx = -1, ipropIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind == SequenceKind::Line && e.lineFields.contains("ncat"))
            ncatIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "categories")
            categoriesIdx = i;
        if (e.kind == SequenceKind::Line && e.lineFields.contains("iprop"))
            ipropIdx = i;
    }
    QVERIFY(ncatIdx >= 0);
    QVERIFY(categoriesIdx == ncatIdx + 1);
    QVERIFY(ipropIdx == categoriesIdx + 1);
}

void TestSchemaGtsim::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gtsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["infile"] = "sgsim.out";
    values["outfile"] = "gtsim.out";
    values["nsim"] = 1;
    values["nx"] = 50;
    values["ny"] = 50;
    values["nz"] = 1;
    values["ncat"] = 3;

    QVariantList categories;
    categories << QVariantMap{{"category", 1.0}, {"proportion", 0.25}}
               << QVariantMap{{"category", 2.0}, {"proportion", 0.25}}
               << QVariantMap{{"category", 3.0}, {"proportion", 0.50}};
    values["categories"] = categories;
    values["iprop"] = 0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("gtsim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncat"].toInt(), 3);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("gtsim.out"));
    QCOMPARE((*readBack)["iprop"].toInt(), 0);
    QVariantList readCategories = (*readBack)["categories"].toList();
    QCOMPARE(readCategories.size(), 3);
    struct Cat { double category, proportion; };
    const Cat expected[3] = {
        {1.0, 0.25},
        {2.0, 0.25},
        {3.0, 0.50},
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readCategories[i].toMap();
        QCOMPARE(item["category"].toDouble(), expected[i].category);
        QCOMPARE(item["proportion"].toDouble(), expected[i].proportion);
    }
}

void TestSchemaGtsim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/gtsim.exe";
    if (!QFile::exists(exePath))
        QSKIP("gtsim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gtsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/gtsim.par is a genuinely working reference (its
    // companion gtsim.out already exists alongside it from a prior
    // successful run, and sgsim.out — its required input — lives right next
    // to it). Per Task 6/7/8/9's "strong" strategy: read the reference
    // .par's real values via readParFile against our schema, then re-write
    // them via writeParFile, and run *that* regenerated file. This exercises
    // the categories repeat group (keyed off ncat) against real, known-good
    // data, with iprop=0 (proportion curves disabled) exactly as the
    // reference and p5a2.par both ship it.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/gtsim.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference gtsim.par found in gslib2_opt/smoke_test — skipping integration test");

    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ncat"].toInt(), 3);
    QCOMPARE((*values)["iprop"].toInt(), 0);
    QVariantList categories = (*values)["categories"].toList();
    QCOMPARE(categories.size(), 3);

    // Gotcha #1: gtsim.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Copy the referenced input file into
    // the isolated work dir under a short local name and point the
    // regenerated .par at that name instead, keeping every path well under
    // 40 chars.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["infile"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved infile does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("sgsim.out")));
    (*values)["infile"] = "sgsim.out";
    (*values)["outfile"] = "gtsim.out";

    QString parPath = workDir.filePath("gtsim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: gtsim.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f, gam.f, and kb2d.f. Passing "gtsim.par" as a
    // process argument does nothing; the process blocks on stdin, and an
    // anonymous pipe doesn't reliably satisfy this Fortran runtime's unit-5
    // read either — it must be a real file handle. Bypass ProcessRunner and
    // use QProcess::setStandardInputFile() directly, as established in
    // Task 7/8/9/17.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("gtsim.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(15000), "gtsim.exe did not exit within 15s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics must show the values we wrote,
    // including the categories repeat group and the iprop flag.
    QVERIFY2(stdoutText.contains("data file ="), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file"), qPrintable("Missing output file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of realizations ="), qPrintable("Missing nsim echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nx,ny,nz ="), qPrintable("Missing nx,ny,nz echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of categories ="), qPrintable("Missing ncat echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("category and pdf:"), qPrintable("Missing category/pdf echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("proportion curves (0=no, 1=yes) ="),
             qPrintable("Missing iprop echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("gtsim.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("gtsim.out")),
             qPrintable("gtsim.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("gtsim.out"));
    QVERIFY2(outInfo.size() > 0, "gtsim.out was created but is empty");
}

QTEST_MAIN(TestSchemaGtsim)
#include "test_schema_gtsim.moc"
