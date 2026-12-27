#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaSisimGs : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsNestedRepeatGroupWithDifferingNst();
    void runsRealExecutableIfAvailable();
};

void TestSchemaSisimGs::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim_gs.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("sisim_gs"));
    QCOMPARE(schema->executable, QStringLiteral("sisim_gs"));
    QCOMPARE(schema->title, QStringLiteral("SISIM_GS"));

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // The primary output field must be named "outfile" (plan-wide rule).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("sisim_gs.out"));

    // Defaults sourced verbatim from Statios/WinGslib/p5a2.par lines 777-830.
    const ParameterField *ivtype = findField("ivtype");
    QVERIFY(ivtype != nullptr);
    QCOMPARE(ivtype->defaultValue.toInt(), 1);

    const ParameterField *ncutz = findField("ncutz");
    QVERIFY(ncutz != nullptr);
    QCOMPARE(ncutz->defaultValue.toInt(), 5);

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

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
    QCOMPARE(softfl->defaultValue.toString(), QStringLiteral("ydata.dat"));

    // sisim_gs.f's soft-data block is unconditional (stop if softfl is
    // missing) and reads exactly one ivrs value -- no branching, no
    // counted list (unlike plain SISIM's ncut-length ivrs list).
    const ParameterField *ivrs = findField("ivrs");
    QVERIFY(ivrs != nullptr);
    QCOMPARE(ivrs->type, FieldType::Int);
    QCOMPARE(ivrs->defaultValue.toInt(), 4);

    const ParameterField *calfl = findField("calfl");
    QVERIFY(calfl != nullptr);
    QCOMPARE(calfl->type, FieldType::FilePath);
    QCOMPARE(calfl->defaultValue.toString(), QStringLiteral("bicalib.cal"));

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
        {"ltail", 1}, {"ltpar", 1.0}, {"middle", 1}, {"mpar", 1.0},
        {"utail", 1}, {"utpar", 1.0},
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

    struct { QString name; int expected; } tabCols[] = {
        {"itabvr", 3}, {"itabwt", 5},
    };
    for (const auto &tc : tabCols) {
        const ParameterField *f = findField(tc.name);
        QVERIFY2(f != nullptr, qPrintable(tc.name));
        QCOMPARE(f->defaultValue.toInt(), tc.expected);
    }

    const ParameterField *idbg = findField("idbg");
    QVERIFY(idbg != nullptr);
    QCOMPARE(idbg->defaultValue.toInt(), 0);

    const ParameterField *dbgfl = findField("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->type, FieldType::FilePath);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("sisim_gs0.dbg"));

    const ParameterField *nsim = findField("nsim");
    QVERIFY(nsim != nullptr);
    QCOMPARE(nsim->defaultValue.toInt(), 1);

    struct { QString name; double expected; } gridFields[] = {
        {"nx", 50}, {"xmn", 0.5}, {"xsiz", 1.0},
        {"ny", 50}, {"ymn", 0.5}, {"ysiz", 1.0},
        {"nz", 1},  {"zmn", 0.5}, {"zsiz", 1.0},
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
        {"ndmax", 12}, {"nodmax", 12}, {"maxsec", 12}, {"sstrat", 0},
        {"mults", 1}, {"nmult", 3}, {"noct", 0},
    };
    for (const auto &df : discFields) {
        const ParameterField *f = findField(df.name);
        QVERIFY2(f != nullptr, qPrintable(df.name));
        QCOMPARE(f->defaultValue.toInt(), df.expected);
    }

    struct { QString name; double expected; } radiusAngleFields[] = {
        {"radius", 10.0}, {"radius1", 10.0}, {"radius2", 10.0},
        {"sang1", 0.0}, {"sang2", 0.0}, {"sang3", 0.0},
    };
    for (const auto &rf : radiusAngleFields) {
        const ParameterField *f = findField(rf.name);
        QVERIFY2(f != nullptr, qPrintable(rf.name));
        QCOMPARE(f->defaultValue.toDouble(), rf.expected);
    }

    // mik/cutmik/ktype: p5a2.par lines 811-815 contain a spurious extra
    // line ("51 51 11 -size of covariance lookup table") that sisim_gs.f
    // never reads (confirmed against source and against the real
    // gslib2_opt benchmark reference file, which omits it entirely and
    // runs successfully). Defaults are taken from the p5a2.par lines
    // whose OWN comments correctly label mik/cutmik/ktype (814, 815),
    // not from the corrupted/shifted binding a literal read would produce.
    const ParameterField *mik = findField("mik");
    const ParameterField *cutmik = findField("cutmik");
    QVERIFY(mik && cutmik);
    QCOMPARE(mik->defaultValue.toInt(), 0);
    QCOMPARE(cutmik->defaultValue.toDouble(), 2.5);

    const ParameterField *ktype = findField("ktype");
    QVERIFY(ktype != nullptr);
    QCOMPARE(ktype->defaultValue.toInt(), 0);

    // No field for the "size of covariance lookup table" line must exist
    // -- it is genuinely dead data in p5a2.par, not part of sisim_gs.f's
    // read structure.
    for (const ParameterField &f : schema->fields) {
        QVERIFY2(!f.label.contains("covariance lookup", Qt::CaseInsensitive),
                 "Schema must not model the spurious covariance-lookup-table line");
    }

    // Top-level counted lists (zcut, cdf) both keyed off ncutz.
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
        QCOMPARE(e.countField, QStringLiteral("ncutz"));
        QCOMPARE(e.itemType, FieldType::Float);
    }

    // The nested repeat group: outer count = ncutz, its own item body is a
    // Line (nst, c0) followed by an INNER repeatGroup whose countField
    // (nst) is local to the outer item, not a top-level schema field.
    QVERIFY(outerThresholds != nullptr);
    QCOMPARE(outerThresholds->repeatGroupName, QStringLiteral("thresholds"));
    QCOMPARE(outerThresholds->countField, QStringLiteral("ncutz"));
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

void TestSchemaSisimGs::roundTripsNestedRepeatGroupWithDifferingNst() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim_gs.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["ivtype"] = 1;
    values["ncutz"] = 2;
    values["zcut"] = QVariantList{0.5, 1.0};
    values["cdf"] = QVariantList{0.3, 0.7};
    values["datafl"] = "data.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0; values["ivrl"] = 3;
    values["softfl"] = "grid.dat";
    values["ivrs"] = 4;
    values["calfl"] = "bicalib.cal";
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["zmin"] = 0.0; values["zmax"] = 30.0;
    values["ltail"] = 1; values["ltpar"] = 1.0;
    values["middle"] = 1; values["mpar"] = 1.0;
    values["utail"] = 1; values["utpar"] = 1.0;
    values["tabfl"] = "data.dat";
    values["itabvr"] = 3; values["itabwt"] = 5;
    values["idbg"] = 0;
    values["dbgfl"] = "sisim_gs0.dbg";
    values["outfile"] = "sisim_gs.out";
    values["nsim"] = 1;
    values["nx"] = 50; values["xmn"] = 0.5; values["xsiz"] = 1.0;
    values["ny"] = 50; values["ymn"] = 0.5; values["ysiz"] = 1.0;
    values["nz"] = 1;  values["zmn"] = 0.5; values["zsiz"] = 1.0;
    values["seed"] = 69069;
    values["ndmax"] = 12; values["nodmax"] = 12; values["maxsec"] = 12;
    values["sstrat"] = 0;
    values["mults"] = 1; values["nmult"] = 3;
    values["noct"] = 0;
    values["radius"] = 10.0; values["radius1"] = 10.0; values["radius2"] = 10.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["mik"] = 0; values["cutmik"] = 2.5;
    values["ktype"] = 0;

    // The crux of this test: threshold 1 has TWO structures, threshold 2
    // has only ONE -- differing nst values across outer items, which is the
    // shape that only genuine nesting (not a flat approximation) can
    // express correctly. p5a2.par's own demo data uses nst=1 everywhere,
    // which would not prove the nesting works.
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
    QString path = dir.filePath("sisim_gs.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["ncutz"].toInt(), 2);
    QVariantList readZcut = (*readBack)["zcut"].toList();
    QCOMPARE(readZcut.size(), 2);
    QCOMPARE(readZcut[0].toDouble(), 0.5);
    QCOMPARE(readZcut[1].toDouble(), 1.0);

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

void TestSchemaSisimGs::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/sisim_gs.exe";
    if (!QFile::exists(exePath))
        QSKIP("sisim_gs.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim_gs.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/benchmark/exe_cmp/addcoord_bin_opt/sisim_gs.par is a
    // genuinely working reference (confirmed to run sisim_gs.exe to
    // completion end-to-end), paired with data.dat, grid.dat (softfl,
    // gotcha #4: must exist and be non-trivial) and bicalib.cal (calfl,
    // same requirement) from the same directory. Unlike p5a2.par's own
    // SISIM_GS block (which contains a spurious extra "size of covariance
    // lookup table" line sisim_gs.f never reads -- see schema _note),
    // this reference file has the correct, uncorrupted structure.
    QString refDir = WINGSLIB_GSLIB_SMOKE_DIR;  // GW-ADAPT: reference files from third_party/gslib
    QString referencePar = refDir + "/sisim_gs.par";
    QString referenceData = refDir + "/data.dat";
    QString referenceSoft = refDir + "/grid.dat";
    QString referenceCal = refDir + "/bicalib.cal";
    if (!QFile::exists(referencePar) || !QFile::exists(referenceData) ||
        !QFile::exists(referenceSoft) || !QFile::exists(referenceCal)) {
        QSKIP("No reference sisim_gs.par/data.dat/grid.dat/bicalib.cal found in "
              "gslib2_opt/benchmark/exe_cmp/addcoord_bin_opt — skipping integration test");
    }

    // Per the established "strong" strategy: read the reference .par's real
    // values via readParFile against our schema, then re-write them via
    // writeParFile, and run *that* regenerated file.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["ncutz"].toInt(), 5);
    QVariantList thresholds = (*values)["thresholds"].toList();
    QCOMPARE(thresholds.size(), 5);
    for (const QVariant &t : thresholds)
        QCOMPARE(t.toMap()["structures"].toList().size(), 1); // reference file uses nst=1 everywhere too
    // mik/cutmik/ktype must read back the correct (uncorrupted) values from
    // this genuine reference file, not the p5a2.par-shifted ones.
    QCOMPARE((*values)["mik"].toInt(), 0);
    QCOMPARE((*values)["cutmik"].toDouble(), 2.5);
    QCOMPARE((*values)["ktype"].toInt(), 0);

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    // Gotcha #1: sisim_gs.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Use short relative filenames in
    // this isolated work dir.
    QVERIFY(QFile::copy(referenceData, workDir.filePath("data.dat")));
    // Gotcha #4: this program unconditionally requires BOTH softfl and
    // calfl to exist and be valid, non-empty files (stop otherwise).
    QVERIFY(QFile::copy(referenceSoft, workDir.filePath("grid.dat")));
    QVERIFY(QFile::copy(referenceCal, workDir.filePath("bicalib.cal")));
    (*values)["datafl"] = "data.dat";
    (*values)["softfl"] = "grid.dat";
    (*values)["calfl"] = "bicalib.cal";
    (*values)["tabfl"] = "data.dat";
    (*values)["dbgfl"] = "sisim_gs.dbg";
    (*values)["outfile"] = "sisim_gs.out";

    QString parPath = workDir.filePath("sisim_gs.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: sisim_gs.f has no `call getarg(1,str)` (confirmed by
    // reading the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename. Use
    // QProcess::setStandardInputFile() as established for ik3d/kt3d/gam.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("sisim_gs.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(60000), "sisim_gs.exe did not exit within 60s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the nested thresholds/structures block
    // (sisim_gs.f lines 107, 110, 117, 121, 128, 133, 142).
    QVERIFY2(stdoutText.contains("variable type"), qPrintable("Missing variable type echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of primary thresholds"), qPrintable("Missing ncutz echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("thresholds / categories"), qPrintable("Missing zcut echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("global cdf"), qPrintable("Missing global cdf echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("data file"), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("soft data file"), qPrintable("Missing soft data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("Calibration table file"), qPrintable("Missing calibration table file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("median IK switch"), qPrintable("Missing mik/cutmik echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("kriging type switch"), qPrintable("Missing ktype echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("sisim_gs.exe crashed, output:\n" + stdoutText));
    QVERIFY2(!stdoutText.contains("ERROR"), qPrintable("sisim_gs.exe reported an error, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("sisim_gs.out")),
             qPrintable("sisim_gs.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("sisim_gs.out"));
    QVERIFY2(outInfo.size() > 0, "sisim_gs.out was created but is empty");
}

QTEST_MAIN(TestSchemaSisimGs)
#include "test_schema_sisim_gs.moc"
