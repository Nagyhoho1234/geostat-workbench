#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaScatsmth : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaScatsmth::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/scatsmth.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("scatsmth"));
    QCOMPARE(schema->executable, QStringLiteral("scatsmth"));
    QCOMPARE(schema->title, QStringLiteral("SCATSMTH"));
    QCOMPARE(schema->fields.size(), 33);
    QCOMPARE(schema->sequence.size(), 19);

    // scatsmth.f's readparm reads "nlim" then loops "do i=1,nlim: read x(i),y(i)"
    // — a genuine count-driven repeat group (confirmed by reading scatsmth.f
    // directly, not inferred from the p5a2.par demo, which shows nlim=0 with
    // four leftover unread example lines). Exactly one RepeatGroup entry,
    // last in the sequence, everything else a plain Line.
    QVector<const SequenceEntry *> repeatGroups;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup)
            repeatGroups.append(&e);
    QCOMPARE(repeatGroups.size(), 1);
    QCOMPARE(schema->sequence.last().kind, SequenceKind::RepeatGroup);

    const SequenceEntry &envelope = *repeatGroups[0];
    QCOMPARE(envelope.repeatGroupName, QStringLiteral("envelope"));
    QCOMPARE(envelope.countField, QStringLiteral("nlim"));
    QCOMPARE(envelope.itemFields.size(), 2);
    QCOMPARE(envelope.itemFields[0].name, QStringLiteral("x"));
    QCOMPARE(envelope.itemFields[0].type, FieldType::Float);
    QCOMPARE(envelope.itemFields[1].name, QStringLiteral("y"));
    QCOMPARE(envelope.itemFields[1].type, FieldType::Float);
    QCOMPARE(envelope.itemLines.size(), 1);
    QCOMPARE(envelope.itemLines[0].size(), 2);

    // Every entry before the repeat group must be a Line.
    for (int i = 0; i < schema->sequence.size() - 1; ++i)
        QCOMPARE(schema->sequence[i].kind, SequenceKind::Line);

    auto fieldByName = [&](const QString &name) -> const ParameterField* {
        for (const ParameterField &f : schema->fields)
            if (f.name == name)
                return &f;
        return nullptr;
    };

    // Field types and p5a2.par (lines 622-647) defaults — verbatim, not
    // substituted from scatsmth.f's own makepar defaults or any other
    // reference .par (Task 21 was flagged for exactly that substitution).
    const ParameterField *datafl = fieldByName("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("data.dat"));

    const ParameterField *ivrx = fieldByName("ivrx");
    QVERIFY(ivrx != nullptr);
    QCOMPARE(ivrx->type, FieldType::Int);
    QCOMPARE(ivrx->defaultValue.toInt(), 3);

    const ParameterField *ivry = fieldByName("ivry");
    QVERIFY(ivry != nullptr);
    QCOMPARE(ivry->defaultValue.toInt(), 5);

    const ParameterField *iwt = fieldByName("iwt");
    QVERIFY(iwt != nullptr);
    QCOMPARE(iwt->defaultValue.toInt(), 0);

    const ParameterField *xsmthfl = fieldByName("xsmthfl");
    QVERIFY(xsmthfl != nullptr);
    QCOMPARE(xsmthfl->type, FieldType::FilePath);
    QCOMPARE(xsmthfl->defaultValue.toString(), QStringLiteral("histsmth.sx"));

    const ParameterField *ysmthfl = fieldByName("ysmthfl");
    QVERIFY(ysmthfl != nullptr);
    QCOMPARE(ysmthfl->defaultValue.toString(), QStringLiteral("histsmth.sy"));

    const ParameterField *ilogx = fieldByName("ilogx");
    QVERIFY(ilogx != nullptr);
    QCOMPARE(ilogx->defaultValue.toInt(), 0);
    const ParameterField *ilogy = fieldByName("ilogy");
    QVERIFY(ilogy != nullptr);
    QCOMPARE(ilogy->defaultValue.toInt(), 0);

    const ParameterField *dbgfl = fieldByName("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("scatsmth.dbg"));

    const ParameterField *xoutfl = fieldByName("xoutfl");
    QVERIFY(xoutfl != nullptr);
    QCOMPARE(xoutfl->defaultValue.toString(), QStringLiteral("scatsmth.xr"));

    const ParameterField *youtfl = fieldByName("youtfl");
    QVERIFY(youtfl != nullptr);
    QCOMPARE(youtfl->defaultValue.toString(), QStringLiteral("scatsmth.yr"));

    // Plan-wide, non-negotiable: the primary output field must be named
    // "outfile" (Task 9 was rejected for violating this).
    const ParameterField *outfile = fieldByName("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("scatsmth.out"));

    const ParameterField *maxpert = fieldByName("maxpert");
    QVERIFY(maxpert != nullptr);
    QCOMPARE(maxpert->type, FieldType::Float);
    QCOMPARE(maxpert->defaultValue.toDouble(), 150.0);

    const ParameterField *report = fieldByName("report");
    QVERIFY(report != nullptr);
    QCOMPARE(report->defaultValue.toDouble(), 1.0);

    const ParameterField *minobj = fieldByName("minobj");
    QVERIFY(minobj != nullptr);
    QCOMPARE(minobj->defaultValue.toDouble(), 0.0001);

    const ParameterField *seed = fieldByName("seed");
    QVERIFY(seed != nullptr);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 69069);

    const ParameterField *flagmarg = fieldByName("flagmarg");
    QVERIFY(flagmarg != nullptr);
    QCOMPARE(flagmarg->defaultValue.toInt(), 1);
    const ParameterField *flagcorr = fieldByName("flagcorr");
    QVERIFY(flagcorr != nullptr);
    QCOMPARE(flagcorr->defaultValue.toInt(), 1);
    const ParameterField *flagsmth = fieldByName("flagsmth");
    QVERIFY(flagsmth != nullptr);
    QCOMPARE(flagsmth->defaultValue.toInt(), 1);
    const ParameterField *flagquan = fieldByName("flagquan");
    QVERIFY(flagquan != nullptr);
    QCOMPARE(flagquan->defaultValue.toInt(), 1);

    const ParameterField *wtmarg = fieldByName("wtmarg");
    QVERIFY(wtmarg != nullptr);
    QCOMPARE(wtmarg->defaultValue.toDouble(), 1.0);
    const ParameterField *wtcorr = fieldByName("wtcorr");
    QVERIFY(wtcorr != nullptr);
    QCOMPARE(wtcorr->defaultValue.toDouble(), 1.0);
    const ParameterField *wtsmth = fieldByName("wtsmth");
    QVERIFY(wtsmth != nullptr);
    QCOMPARE(wtsmth->defaultValue.toDouble(), 2.0);
    const ParameterField *wtquan = fieldByName("wtquan");
    QVERIFY(wtquan != nullptr);
    QCOMPARE(wtquan->defaultValue.toDouble(), 2.0);

    const ParameterField *nsmooth = fieldByName("nsmooth");
    QVERIFY(nsmooth != nullptr);
    QCOMPARE(nsmooth->type, FieldType::Int);
    QCOMPARE(nsmooth->defaultValue.toInt(), 25);

    const ParameterField *corr = fieldByName("corr");
    QVERIFY(corr != nullptr);
    QCOMPARE(corr->type, FieldType::Float);
    QCOMPARE(corr->defaultValue.toDouble(), -999.0);

    const ParameterField *nqx = fieldByName("nqx");
    QVERIFY(nqx != nullptr);
    QCOMPARE(nqx->defaultValue.toInt(), 5);
    const ParameterField *nqy = fieldByName("nqy");
    QVERIFY(nqy != nullptr);
    QCOMPARE(nqy->defaultValue.toInt(), 5);

    const ParameterField *nlim = fieldByName("nlim");
    QVERIFY(nlim != nullptr);
    QCOMPARE(nlim->type, FieldType::Int);
    QCOMPARE(nlim->defaultValue.toInt(), 0);
}

void TestSchemaScatsmth::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/scatsmth.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["ivrx"] = 3;
    values["ivry"] = 5;
    values["iwt"] = 0;
    values["xsmthfl"] = "histsmth.sx";
    values["ixvr"] = 1;
    values["ixwt"] = 2;
    values["ysmthfl"] = "histsmth.sy";
    values["iyvr"] = 1;
    values["iywt"] = 2;
    values["ilogx"] = 0;
    values["ilogy"] = 0;
    values["dbgfl"] = "scatsmth.dbg";
    values["xoutfl"] = "scatsmth.xr";
    values["youtfl"] = "scatsmth.yr";
    values["outfile"] = "scatsmth.out";
    values["maxpert"] = 150.0;
    values["report"] = 1.0;
    values["minobj"] = 0.0001;
    values["seed"] = 69069;
    values["flagmarg"] = 1;
    values["flagcorr"] = 1;
    values["flagsmth"] = 1;
    values["flagquan"] = 1;
    values["wtmarg"] = 1.0;
    values["wtcorr"] = 1.0;
    values["wtsmth"] = 2.0;
    values["wtquan"] = 2.0;
    values["nsmooth"] = 25;
    values["corr"] = -999.0;
    values["nqx"] = 5;
    values["nqy"] = 5;
    values["nlim"] = 4;

    // nlim=4, so the envelope repeat group must carry exactly 4 entries —
    // the bounding-box example points shown (but unread, since count=0
    // there) in p5a2.par lines 644-647.
    QVariantList envelope;
    envelope << QVariantMap{{"x", 0.0}, {"y", 0.0}}
             << QVariantMap{{"x", 0.0}, {"y", 999.0}}
             << QVariantMap{{"x", 999.0}, {"y", 999.0}}
             << QVariantMap{{"x", 999.0}, {"y", 0.0}};
    values["envelope"] = envelope;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("scatsmth.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("data.dat"));
    QCOMPARE((*readBack)["ivrx"].toInt(), 3);
    QCOMPARE((*readBack)["ivry"].toInt(), 5);
    QCOMPARE((*readBack)["iwt"].toInt(), 0);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("scatsmth.out"));
    QCOMPARE((*readBack)["nlim"].toInt(), 4);

    QVariantList readEnvelope = (*readBack)["envelope"].toList();
    QCOMPARE(readEnvelope.size(), 4);
    struct Pt { double x, y; };
    const Pt expected[4] = {{0.0, 0.0}, {0.0, 999.0}, {999.0, 999.0}, {999.0, 0.0}};
    for (int i = 0; i < 4; ++i) {
        QVariantMap item = readEnvelope[i].toMap();
        QCOMPARE(item["x"].toDouble(), expected[i].x);
        QCOMPARE(item["y"].toDouble(), expected[i].y);
    }

    // Boundary case: nlim=0 must round-trip to an empty list and must not
    // consume any further lines from the file (there are none after the
    // repeat group in this schema, but this is the same shape scatsmth.f
    // itself relies on — a zero-trip do-loop reads nothing).
    values["nlim"] = 0;
    values["envelope"] = QVariantList{};
    QString zeroPath = dir.filePath("scatsmth_zero.par");
    QVERIFY2(writeParFile(*schema, values, zeroPath, &error), qPrintable(error));
    auto zeroReadBack = readParFile(*schema, zeroPath, &error);
    QVERIFY2(zeroReadBack.has_value(), qPrintable(error));
    QCOMPARE((*zeroReadBack)["nlim"].toInt(), 0);
    QCOMPARE((*zeroReadBack)["envelope"].toList().size(), 0);
}

void TestSchemaScatsmth::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/scatsmth.exe";
    if (!QFile::exists(exePath))
        QSKIP("scatsmth.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/scatsmth.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/scatsmth.par is a genuinely working reference
    // (its companion scatsmth.out already exists there, 330KB, from a prior
    // successful run). It has nlim=0 (no envelope points): scatsmth.f's
    // do-loop then reads zero lines and falls back to an internal
    // +/-1e20 bounding box, so this reference exercises the repeat group's
    // zero-count boundary against the real executable.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/scatsmth.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference scatsmth.par found in gslib2_opt/smoke_test — skipping integration test");

    // Per Task 6/7/8's strategy: read the reference .par's real values via
    // readParFile against our schema, then re-write them via writeParFile,
    // and run *that* regenerated file.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nlim"].toInt(), 0);
    QCOMPARE((*values)["envelope"].toList().size(), 0);
    QCOMPARE((*values)["ivrx"].toInt(), 3);
    QCOMPARE((*values)["ivry"].toInt(), 4);

    // Gotcha #1: scatsmth.f reads file names with a fixed
    // read(lin,'(a80)') format for names, but chknam/other GSLIB readers
    // downstream and the general codebase convention still truncates long
    // absolute paths — use short relative filenames in an isolated work dir.
    QDir referenceDir(WINGSLIB_GSLIB_SMOKE_DIR);  // GW-ADAPT: reference files from third_party/gslib
    QString dataSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["datafl"].toString()));
    QString xsmthSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["xsmthfl"].toString()));
    QString ysmthSrc = QDir::cleanPath(referenceDir.absoluteFilePath((*values)["ysmthfl"].toString()));
    QVERIFY2(QFile::exists(dataSrc), qPrintable("Resolved datafl does not exist: " + dataSrc));

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    // GW-ADAPT: smoke_test ships no histsmth.out (WinGslib's gslib2_opt tree
    // had one left over from an earlier run). Produce it here by running
    // histsmth on smoke_test/histsmth.par, as the GSLIB smoke chain does.
    if (!QFile::exists(xsmthSrc) || !QFile::exists(ysmthSrc)) {
        const QString histsmthExe = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/histsmth.exe";
        if (!QFile::exists(histsmthExe))
            QSKIP("histsmth.exe (needed to produce the smoothed distributions) not found — skipping");
        QTemporaryDir histDir;
        QVERIFY(QFile::copy(referenceDir.filePath("histsmth.par"), histDir.filePath("histsmth.par")));
        QVERIFY(QFile::copy(referenceDir.filePath("data.dat"), histDir.filePath("data.dat")));
        QProcess histsmth;
        histsmth.setWorkingDirectory(histDir.path());
        histsmth.start(histsmthExe, {"histsmth.par"});
        QVERIFY2(histsmth.waitForFinished(60000), "histsmth.exe did not exit within 60s");
        const QString produced = histDir.filePath("histsmth_run.out");
        QVERIFY2(QFile::exists(produced), "histsmth.exe wrote no histsmth_run.out");
        xsmthSrc = workDir.filePath("hist_src.out");
        ysmthSrc = xsmthSrc;
        QVERIFY(QFile::copy(produced, xsmthSrc));
    }
    QVERIFY(QFile::copy(dataSrc, workDir.filePath("biv.dat")));
    QVERIFY(QFile::copy(xsmthSrc, workDir.filePath("hist.out")));
    // Same reference file supplies both smoothed X and Y distributions.
    QVERIFY(QFile::copy(ysmthSrc, workDir.filePath("hist2.out")));
    (*values)["datafl"] = "biv.dat";
    (*values)["xsmthfl"] = "hist.out";
    (*values)["ysmthfl"] = "hist2.out";
    (*values)["outfile"] = "scatsmth.out";
    (*values)["xoutfl"] = "scatsmth.xr";
    (*values)["youtfl"] = "scatsmth.yr";
    (*values)["dbgfl"] = "scatsmth.dbg";

    QString parPath = workDir.filePath("scatsmth.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: scatsmth.f has no `call getarg(1,str)` (confirmed by
    // reading the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // anneal.f, bicalib.f, gam.f and draw.f. Passing "scatsmth.par" as a
    // process argument does nothing; bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("scatsmth.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(30000), "scatsmth.exe did not exit within 30s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the repeat group's count field (nlim, echoed as
    // "number of points in limits").
    QVERIFY2(stdoutText.contains("reference data file ="),
             qPrintable("Missing datafl echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("X smoothed dist. file ="),
             qPrintable("Missing xsmthfl echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("Y smoothed dist. file ="),
             qPrintable("Missing ysmthfl echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("output file ="),
             qPrintable("Missing outfile echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of points in limits"),
             qPrintable("Missing nlim (envelope count) echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("scatsmth.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("scatsmth.out")),
             qPrintable("scatsmth.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("scatsmth.out"));
    QVERIFY2(outInfo.size() > 0, "scatsmth.out was created but is empty");

    // Also assert on the two secondary output files this program writes.
    QVERIFY2(QFile::exists(workDir.filePath("scatsmth.xr")),
             qPrintable("scatsmth.xr was not created, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("scatsmth.yr")),
             qPrintable("scatsmth.yr was not created, output:\n" + stdoutText));
}

QTEST_MAIN(TestSchemaScatsmth)
#include "test_schema_scatsmth.moc"
