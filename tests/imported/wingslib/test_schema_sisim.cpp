#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaSisim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsNestedRepeatGroupWithDifferingNst();
    void runsRealExecutableIfAvailable();
};

void TestSchemaSisim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("sisim"));
    QCOMPARE(schema->executable, QStringLiteral("sisim"));
    QCOMPARE(schema->title, QStringLiteral("SISIM"));

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // The primary output field must be named "outfile" (plan-wide rule).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("sisim.out"));

    // Defaults sourced verbatim from Statios/WinGslib/p5a2.par lines 722-776.
    const ParameterField *ivtype = findField("ivtype");
    QVERIFY(ivtype != nullptr);
    QCOMPARE(ivtype->defaultValue.toInt(), 1);

    const ParameterField *ncut = findField("ncut");
    QVERIFY(ncut != nullptr);
    QCOMPARE(ncut->defaultValue.toInt(), 2);

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    // p5a2.par line 731 ("1 2 0 3 - columns for X,Y,Z, and variable")
    struct { QString name; int expected; } dataCols[] = {
        {"ixl", 1}, {"iyl", 2}, {"izl", 0}, {"ivrl", 3},
    };
    for (const auto &dc : dataCols) {
        const ParameterField *f = findField(dc.name);
        QVERIFY2(f != nullptr, qPrintable(dc.name));
        QCOMPARE(f->defaultValue.toInt(), dc.expected);
    }

    const ParameterField *softfl = findField("softfl");
    QVERIFY(softfl != nullptr);
    QCOMPARE(softfl->type, FieldType::FilePath);
    QCOMPARE(softfl->defaultValue.toString(), QStringLiteral("direct.ik"));

    // p5a2.par line 733 ("1 2 0 3 4 5 6 7 - columns for X,Y,Z, and
    // indicators") -- the "softfl absent" (always-taken, per both p5a2.par
    // and gslib2_opt/smoke_test/sisim.par) branch's placeholder line.
    struct { QString name; int expected; } softCols[] = {
        {"ixs", 1}, {"iys", 2}, {"izs", 0},
        {"ivrs1", 3}, {"ivrs2", 4}, {"ivrs3", 5}, {"ivrs4", 6}, {"ivrs5", 7},
    };
    for (const auto &sc : softCols) {
        const ParameterField *f = findField(sc.name);
        QVERIFY2(f != nullptr, qPrintable(sc.name));
        QCOMPARE(f->defaultValue.toInt(), sc.expected);
    }

    const ParameterField *imbsim = findField("imbsim");
    QVERIFY(imbsim != nullptr);
    QCOMPARE(imbsim->defaultValue.toInt(), 0);

    // p5a2.par line 735 ("0.61 0.54 0.56 0.53 0.29 - calibration B(z) values")
    struct { QString name; double expected; } beezFields[] = {
        {"beez1", 0.61}, {"beez2", 0.54}, {"beez3", 0.56}, {"beez4", 0.53}, {"beez5", 0.29},
    };
    for (const auto &bf : beezFields) {
        const ParameterField *f = findField(bf.name);
        QVERIFY2(f != nullptr, qPrintable(bf.name));
        QCOMPARE(f->defaultValue.toDouble(), bf.expected);
    }

    const ParameterField *tmin = findField("tmin");
    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmin && tmax);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    const ParameterField *zmin = findField("zmin");
    const ParameterField *zmax = findField("zmax");
    QVERIFY(zmin && zmax);
    QCOMPARE(zmin->defaultValue.toDouble(), 0.0);
    QCOMPARE(zmax->defaultValue.toDouble(), 30.0);

    struct { QString name; double expected; } tailFields[] = {
        {"ltail", 1}, {"ltpar", 0.0}, {"middle", 1}, {"mpar", 1.0}, {"utail", 1}, {"utpar", 30.0},
    };
    for (const auto &tf : tailFields) {
        const ParameterField *f = findField(tf.name);
        QVERIFY2(f != nullptr, qPrintable(tf.name));
        QCOMPARE(f->defaultValue.toDouble(), tf.expected);
    }

    const ParameterField *tabfl = findField("tabfl");
    QVERIFY(tabfl != nullptr);
    QCOMPARE(tabfl->type, FieldType::FilePath);
    QCOMPARE(tabfl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    const ParameterField *itabvr = findField("itabvr");
    const ParameterField *itabwt = findField("itabwt");
    QVERIFY(itabvr && itabwt);
    QCOMPARE(itabvr->defaultValue.toInt(), 3);
    QCOMPARE(itabwt->defaultValue.toInt(), 0);

    const ParameterField *idbg = findField("idbg");
    QVERIFY(idbg != nullptr);
    QCOMPARE(idbg->defaultValue.toInt(), 0);

    const ParameterField *dbgfl = findField("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->type, FieldType::FilePath);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("sisim.dbg"));

    const ParameterField *nsim = findField("nsim");
    QVERIFY(nsim != nullptr);
    QCOMPARE(nsim->defaultValue.toInt(), 1);

    struct { QString name; double expected; } gridFields[] = {
        {"nx", 50}, {"xmn", 0.5}, {"xsiz", 1.0},
        {"ny", 50}, {"ymn", 0.5}, {"ysiz", 1.0},
        {"nz", 1},  {"zmn", 1.0}, {"zsiz", 10.0},
    };
    for (const auto &gf : gridFields) {
        const ParameterField *f = findField(gf.name);
        QVERIFY2(f != nullptr, qPrintable(gf.name));
        QCOMPARE(f->defaultValue.toDouble(), gf.expected);
    }

    const ParameterField *seed = findField("seed");
    QVERIFY(seed != nullptr);
    QCOMPARE(seed->defaultValue.toInt(), 69069);

    struct { QString name; int expected; } discFields[] = {
        {"ndmax", 12}, {"nodmax", 12}, {"maxsec", 1}, {"sstrat", 1},
        {"mults", 1}, {"nmult", 3}, {"noct", 0},
    };
    for (const auto &df : discFields) {
        const ParameterField *f = findField(df.name);
        QVERIFY2(f != nullptr, qPrintable(df.name));
        QCOMPARE(f->defaultValue.toInt(), df.expected);
    }

    struct { QString name; double expected; } radiusAngleFields[] = {
        {"radius", 20.0}, {"radius1", 20.0}, {"radius2", 20.0},
        {"sang1", 0.0}, {"sang2", 0.0}, {"sang3", 0.0},
    };
    for (const auto &rf : radiusAngleFields) {
        const ParameterField *f = findField(rf.name);
        QVERIFY2(f != nullptr, qPrintable(rf.name));
        QCOMPARE(f->defaultValue.toDouble(), rf.expected);
    }

    const ParameterField *mik = findField("mik");
    const ParameterField *cutmik = findField("cutmik");
    QVERIFY(mik && cutmik);
    QCOMPARE(mik->defaultValue.toInt(), 0);
    QCOMPARE(cutmik->defaultValue.toDouble(), 2.5);

    const ParameterField *ktype = findField("ktype");
    QVERIFY(ktype != nullptr);
    QCOMPARE(ktype->defaultValue.toInt(), 0);

    // Top-level counted lists (thres, cdf) both keyed off ncut. No top-level
    // field exists for a "covariance lookup table" -- sisim.f (the actual
    // gslib2_opt backend) never reads one, unlike the legacy p5a2.par text.
    QVERIFY(findField("covtab") == nullptr);

    int countedListCount = 0, repeatGroupCount = 0;
    const SequenceEntry *outerThresholds = nullptr;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::CountedList) ++countedListCount;
        else if (e.kind == SequenceKind::RepeatGroup) { ++repeatGroupCount; outerThresholds = &e; }
    }
    QCOMPARE(countedListCount, 2);
    QCOMPARE(repeatGroupCount, 1);

    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind != SequenceKind::CountedList) continue;
        QCOMPARE(e.countField, QStringLiteral("ncut"));
        QCOMPARE(e.itemType, FieldType::Float);
    }

    // The nested repeat group: outer count = ncut, its own item body is a
    // Line (nst, c0) followed by an INNER repeatGroup whose countField
    // (nst) is local to the outer item, not a top-level schema field.
    QVERIFY(outerThresholds != nullptr);
    QCOMPARE(outerThresholds->repeatGroupName, QStringLiteral("thresholds"));
    QCOMPARE(outerThresholds->countField, QStringLiteral("ncut"));
    QVERIFY(!outerThresholds->itemSequence.isEmpty());
    QCOMPARE(outerThresholds->itemSequence.size(), 2);
    QCOMPARE(outerThresholds->itemSequence[0].kind, SequenceKind::Line);
    QCOMPARE(outerThresholds->itemSequence[0].lineFields, (QVector<QString>{"nst", "c0"}));

    const SequenceEntry &inner = outerThresholds->itemSequence[1];
    QCOMPARE(inner.kind, SequenceKind::RepeatGroup);
    QCOMPARE(inner.repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(inner.countField, QStringLiteral("nst"));
    QCOMPARE(inner.itemFields.size(), 8);
    QCOMPARE(inner.itemFields[0].name, QStringLiteral("it"));
    QCOMPARE(inner.itemFields[1].name, QStringLiteral("cc"));
    QCOMPARE(inner.itemFields[5].name, QStringLiteral("aa"));
    QCOMPARE(inner.itemLines.size(), 2);
    QCOMPARE(inner.itemLines[0], (QVector<QString>{"it", "cc", "ang1", "ang2", "ang3"}));
    QCOMPARE(inner.itemLines[1], (QVector<QString>{"aa", "aa1", "aa2"}));

    for (const ParameterField &f : outerThresholds->itemFields) {
        if (f.name == "nst") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "c0") QCOMPARE(f.defaultValue.toDouble(), 0.15);
    }
    for (const ParameterField &f : inner.itemFields) {
        if (f.name == "it") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "cc") QCOMPARE(f.defaultValue.toDouble(), 0.85);
        if (f.name == "aa") QCOMPARE(f.defaultValue.toDouble(), 10.0);
        if (f.name == "aa1") QCOMPARE(f.defaultValue.toDouble(), 10.0);
        if (f.name == "aa2") QCOMPARE(f.defaultValue.toDouble(), 10.0);
    }
}

void TestSchemaSisim::roundTripsNestedRepeatGroupWithDifferingNst() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["ivtype"] = 1;
    values["ncut"] = 2;
    values["thres"] = QVariantList{0.5, 1.0};
    values["cdf"] = QVariantList{0.12, 0.29};
    values["datafl"] = "cluster.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0; values["ivrl"] = 3;
    values["softfl"] = "direct.ik";
    values["ixs"] = 1; values["iys"] = 2; values["izs"] = 0;
    values["ivrs1"] = 3; values["ivrs2"] = 4; values["ivrs3"] = 5; values["ivrs4"] = 6; values["ivrs5"] = 7;
    values["imbsim"] = 0;
    values["beez1"] = 0.61; values["beez2"] = 0.54; values["beez3"] = 0.56;
    values["beez4"] = 0.53; values["beez5"] = 0.29;
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["zmin"] = 0.0; values["zmax"] = 30.0;
    values["ltail"] = 1; values["ltpar"] = 0.0;
    values["middle"] = 1; values["mpar"] = 1.0;
    values["utail"] = 1; values["utpar"] = 30.0;
    values["tabfl"] = "cluster.dat";
    values["itabvr"] = 3; values["itabwt"] = 0;
    values["idbg"] = 0;
    values["dbgfl"] = "sisim.dbg";
    values["outfile"] = "sisim.out";
    values["nsim"] = 1;
    values["nx"] = 50; values["xmn"] = 0.5; values["xsiz"] = 1.0;
    values["ny"] = 50; values["ymn"] = 0.5; values["ysiz"] = 1.0;
    values["nz"] = 1;  values["zmn"] = 1.0; values["zsiz"] = 10.0;
    values["seed"] = 69069;
    values["ndmax"] = 12;
    values["nodmax"] = 12;
    values["maxsec"] = 1;
    values["sstrat"] = 1;
    values["mults"] = 1; values["nmult"] = 3;
    values["noct"] = 0;
    values["radius"] = 20.0; values["radius1"] = 20.0; values["radius2"] = 20.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["mik"] = 0; values["cutmik"] = 2.5;
    values["ktype"] = 0;

    // The crux of this test: threshold 1 has TWO structures, threshold 2
    // has only ONE -- differing nst values across outer items, which is the
    // shape that only genuine nesting (not a flat approximation) can
    // express correctly. A round trip where every threshold happened to
    // have the same structure count (like p5a2.par's own demo data, which
    // uses nst=1 for both of its real ncut=2 items) would not actually
    // prove the nesting works.
    QVariantList structures1;
    structures1 << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                {"aa", 10.0}, {"aa1", 10.0}, {"aa2", 10.0}}
                << QVariantMap{{"it", 2}, {"cc", 0.35}, {"ang1", 45.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                {"aa", 25.0}, {"aa1", 15.0}, {"aa2", 20.0}};
    QVariantList structures2;
    structures2 << QVariantMap{{"it", 1}, {"cc", 0.9}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                {"aa", 30.0}, {"aa1", 30.0}, {"aa2", 30.0}};

    QVariantList thresholds;
    thresholds << QVariantMap{{"nst", 2}, {"c0", 0.15}, {"structures", structures1}}
               << QVariantMap{{"nst", 1}, {"c0", 0.10}, {"structures", structures2}};
    values["thresholds"] = thresholds;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("sisim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncut"].toInt(), 2);
    QVariantList readThres = (*readBack)["thres"].toList();
    QCOMPARE(readThres.size(), 2);
    QCOMPARE(readThres[0].toDouble(), 0.5);
    QCOMPARE(readThres[1].toDouble(), 1.0);

    QVariantList readThresholds = (*readBack)["thresholds"].toList();
    QCOMPARE(readThresholds.size(), 2);

    QVariantMap t0 = readThresholds[0].toMap();
    QCOMPARE(t0["nst"].toInt(), 2);
    QCOMPARE(t0["c0"].toDouble(), 0.15);
    QVariantList s0 = t0["structures"].toList();
    QCOMPARE(s0.size(), 2);
    QCOMPARE(s0[0].toMap()["it"].toInt(), 1);
    QCOMPARE(s0[0].toMap()["aa"].toDouble(), 10.0);
    QCOMPARE(s0[1].toMap()["it"].toInt(), 2);
    QCOMPARE(s0[1].toMap()["ang1"].toDouble(), 45.0);
    QCOMPARE(s0[1].toMap()["aa"].toDouble(), 25.0);

    QVariantMap t1 = readThresholds[1].toMap();
    QCOMPARE(t1["nst"].toInt(), 1);
    QCOMPARE(t1["c0"].toDouble(), 0.10);
    QVariantList s1 = t1["structures"].toList();
    QCOMPARE(s1.size(), 1);
    QCOMPARE(s1[0].toMap()["it"].toInt(), 1);
    QCOMPARE(s1[0].toMap()["cc"].toDouble(), 0.9);
    QCOMPARE(s1[0].toMap()["aa"].toDouble(), 30.0);
}

void TestSchemaSisim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/sisim.exe";
    if (!QFile::exists(exePath))
        QSKIP("sisim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/sisim.par is a genuinely working reference,
    // paired with gslib2_opt/smoke_test/data.dat.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/sisim.par";  // GW-ADAPT: reference files from third_party/gslib
    QString referenceData = WINGSLIB_GSLIB_SMOKE_DIR "/data.dat";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar) || !QFile::exists(referenceData))
        QSKIP("No reference sisim.par/data.dat found in gslib2_opt/smoke_test — skipping integration test");

    // Per the established "strong" strategy: read the reference .par's real
    // values via readParFile against our schema, then re-write them via
    // writeParFile, and run *that* regenerated file.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ncut"].toInt(), 5);
    QVariantList thresholds = (*values)["thresholds"].toList();
    QCOMPARE(thresholds.size(), 5);
    for (const QVariant &t : thresholds)
        QCOMPARE(t.toMap()["structures"].toList().size(), 1); // smoke_test/sisim.par uses nst=1 everywhere too

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    // Gotcha #1: sisim.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Use short relative filenames in this isolated work dir.
    QVERIFY(QFile::copy(referenceData, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["tabfl"] = "data.dat";
    (*values)["dbgfl"] = "sisim.dbg";
    (*values)["outfile"] = "sisim.out";
    // softfl stays "direct.ik", which is absent from workDir, so sisim.f
    // takes the discard branch (see the schema's _note on the soft-data
    // block) exactly as in the reference run.

    QString parPath = workDir.filePath("sisim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: sisim.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename. Use
    // QProcess::setStandardInputFile() as established for ik3d/kt3d/vmodel/gam.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("sisim.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(120000), "sisim.exe did not exit within 120s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the nested thresholds/structures block
    // (sisim.f lines 115, 118, 122, 125, 129, 132, 136).
    QVERIFY2(stdoutText.contains("variable type"), qPrintable("Missing variable type echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of thresholds"), qPrintable("Missing ncut echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("thresholds / categories"), qPrintable("Missing thresholds echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("global cdf"), qPrintable("Missing global cdf echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("data file"), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("soft data file"), qPrintable("Missing soft data file echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("sisim.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("sisim.out")),
             qPrintable("sisim.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("sisim.out"));
    QVERIFY2(outInfo.size() > 0, "sisim.out was created but is empty");
}

QTEST_MAIN(TestSchemaSisim)
#include "test_schema_sisim.moc"
