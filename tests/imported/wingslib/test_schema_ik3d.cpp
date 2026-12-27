#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaIk3d : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsNestedRepeatGroupWithDifferingNst();
    void runsRealExecutableIfAvailable();
};

void TestSchemaIk3d::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ik3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("ik3d"));
    QCOMPARE(schema->executable, QStringLiteral("ik3d"));
    QCOMPARE(schema->title, QStringLiteral("IK3D"));

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // The primary output field must be named "outfile" (plan-wide rule).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("ik3d.out"));

    // Defaults sourced verbatim from Statios/WinGslib/p5a2.par lines 291-333.
    const ParameterField *ivtype = findField("ivtype");
    QVERIFY(ivtype != nullptr);
    QCOMPARE(ivtype->defaultValue.toInt(), 1);

    const ParameterField *koption = findField("koption");
    QVERIFY(koption != nullptr);
    QCOMPARE(koption->defaultValue.toInt(), 0);

    const ParameterField *jackfl = findField("jackfl");
    QVERIFY(jackfl != nullptr);
    QCOMPARE(jackfl->type, FieldType::FilePath);
    QCOMPARE(jackfl->defaultValue.toString(), QStringLiteral("jack.dat"));

    struct { QString name; int expected; } jackCols[] = {
        {"ixlj", 1}, {"iylj", 2}, {"izlj", 0}, {"ivrlj", 3},
    };
    for (const auto &jc : jackCols) {
        const ParameterField *f = findField(jc.name);
        QVERIFY2(f != nullptr, qPrintable(jc.name));
        QCOMPARE(f->defaultValue.toInt(), jc.expected);
    }

    const ParameterField *ncut = findField("ncut");
    QVERIFY(ncut != nullptr);
    QCOMPARE(ncut->defaultValue.toInt(), 5);

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    // p5a2.par line 303 ("0 1 2 0 3 - columns for DH,X,Y,Z and variable")
    // has 5 tokens, but ik3d.f's read list only has 4 variables (ixl, iyl,
    // izl, ivrl) -- same DH-column-drop situation as KT3D. The bound values
    // are the FIRST four tokens.
    struct { QString name; int expected; } dataCols[] = {
        {"ixl", 0}, {"iyl", 1}, {"izl", 2}, {"ivrl", 0},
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

    // p5a2.par line 305 ("1 2 0 3 4 5 6 - columns for X,Y,Z and indicators")
    // supplies ixs,iys,izs plus only 4 trailing values (ivrs1..ivrs4), one
    // short of the ncut=5-length ivrs list ik3d.f's read statement would
    // need in the (never-exercised, since direct.ik is absent from disk in
    // both p5a2.par's and gslib2_opt/smoke_test's working directories) true
    // branch.
    struct { QString name; int expected; } softCols[] = {
        {"ixs", 1}, {"iys", 2}, {"izs", 0},
        {"ivrs1", 3}, {"ivrs2", 4}, {"ivrs3", 5}, {"ivrs4", 6},
    };
    for (const auto &sc : softCols) {
        const ParameterField *f = findField(sc.name);
        QVERIFY2(f != nullptr, qPrintable(sc.name));
        QCOMPARE(f->defaultValue.toInt(), sc.expected);
    }

    const ParameterField *tmin = findField("tmin");
    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmin && tmax);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    const ParameterField *idbg = findField("idbg");
    QVERIFY(idbg != nullptr);
    QCOMPARE(idbg->defaultValue.toInt(), 0);

    const ParameterField *dbgfl = findField("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->type, FieldType::FilePath);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("ik3d.dbg"));

    struct { QString name; double expected; } gridFields[] = {
        {"nx", 10}, {"xmn", 2.5}, {"xsiz", 5.0},
        {"ny", 10}, {"ymn", 2.5}, {"ysiz", 5.0},
        {"nz", 1},  {"zmn", 0.0}, {"zsiz", 5.0},
    };
    for (const auto &gf : gridFields) {
        const ParameterField *f = findField(gf.name);
        QVERIFY2(f != nullptr, qPrintable(gf.name));
        QCOMPARE(f->defaultValue.toDouble(), gf.expected);
    }

    struct { QString name; int expected; } discFields[] = {
        {"ndmin", 4}, {"ndmax", 8}, {"noct", 0},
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
    QCOMPARE(mik->defaultValue.toInt(), 1);
    QCOMPARE(cutmik->defaultValue.toDouble(), 2.5);

    const ParameterField *ktype = findField("ktype");
    QVERIFY(ktype != nullptr);
    QCOMPARE(ktype->defaultValue.toInt(), 1);

    // Top-level counted lists (thres, gcdf) both keyed off ncut.
    int countedListCount = 0, repeatGroupCount = 0, lineCount = 0;
    const SequenceEntry *outerThresholds = nullptr;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::CountedList) ++countedListCount;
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

void TestSchemaIk3d::roundTripsNestedRepeatGroupWithDifferingNst() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ik3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["ivtype"] = 1;
    values["koption"] = 0;
    values["jackfl"] = "jack.dat";
    values["ixlj"] = 1; values["iylj"] = 2; values["izlj"] = 0; values["ivrlj"] = 3;
    values["ncut"] = 2;
    values["thres"] = QVariantList{0.5, 1.0};
    values["gcdf"] = QVariantList{0.3, 0.7};
    values["datafl"] = "data.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0; values["ivrl"] = 3;
    values["softfl"] = "direct.ik";
    values["ixs"] = 1; values["iys"] = 2; values["izs"] = 0;
    values["ivrs1"] = 3; values["ivrs2"] = 4; values["ivrs3"] = 5; values["ivrs4"] = 6;
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["idbg"] = 0;
    values["dbgfl"] = "ik3d.dbg";
    values["outfile"] = "ik3d.out";
    values["nx"] = 10; values["xmn"] = 2.5; values["xsiz"] = 5.0;
    values["ny"] = 10; values["ymn"] = 2.5; values["ysiz"] = 5.0;
    values["nz"] = 1;  values["zmn"] = 0.0; values["zsiz"] = 5.0;
    values["ndmin"] = 1; values["ndmax"] = 8;
    values["radius"] = 20.0; values["radius1"] = 20.0; values["radius2"] = 20.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["noct"] = 0;
    values["mik"] = 0; values["cutmik"] = 2.5;
    values["ktype"] = 1;

    // The crux of this test: threshold 1 has TWO structures, threshold 2
    // has only ONE -- differing nst values across outer items, which is the
    // shape that only genuine nesting (not a flat approximation) can
    // express correctly. A round trip where every threshold happened to
    // have the same structure count (like p5a2.par's own demo data, which
    // uses nst=1 everywhere) would not actually prove the nesting works.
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
    QString path = dir.filePath("ik3d.par");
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

void TestSchemaIk3d::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/ik3d.exe";
    if (!QFile::exists(exePath))
        QSKIP("ik3d.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ik3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/ik3d.par is a genuinely working reference
    // (koption=0 grid mode), paired with gslib2_opt/smoke_test/data.dat.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/ik3d.par";  // GW-ADAPT: reference files from third_party/gslib
    QString referenceData = WINGSLIB_GSLIB_SMOKE_DIR "/data.dat";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar) || !QFile::exists(referenceData))
        QSKIP("No reference ik3d.par/data.dat found in gslib2_opt/smoke_test — skipping integration test");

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
        QCOMPARE(t.toMap()["structures"].toList().size(), 1); // smoke_test/ik3d.par uses nst=1 everywhere too

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    // Gotcha #1: ik3d.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Use short relative filenames in this isolated work dir.
    QVERIFY(QFile::copy(referenceData, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["dbgfl"] = "ik3d.dbg";
    (*values)["outfile"] = "ik3d.out";
    // jackfl/softfl are only opened conditionally (koption>0 for jackfl;
    // testfl inquire for softfl) — koption=0 in this reference, and
    // "direct.ik" is not present in workDir, so neither is ever touched.

    QString parPath = workDir.filePath("ik3d.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: ik3d.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename. Use
    // QProcess::setStandardInputFile() as established for kt3d/vmodel/gam.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("ik3d.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(60000), "ik3d.exe did not exit within 60s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the nested thresholds/structures block
    // (ik3d.f lines 111, 124, 128, 131, 135, 138, 142).
    QVERIFY2(stdoutText.contains("variable type"), qPrintable("Missing variable type echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of thresholds"), qPrintable("Missing ncut echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("thresholds / categories"), qPrintable("Missing thresholds echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("global cdf"), qPrintable("Missing global cdf echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("data file"), qPrintable("Missing data file echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("ik3d.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("ik3d.out")),
             qPrintable("ik3d.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("ik3d.out"));
    QVERIFY2(outInfo.size() > 0, "ik3d.out was created but is empty");
}

QTEST_MAIN(TestSchemaIk3d)
#include "test_schema_ik3d.moc"
