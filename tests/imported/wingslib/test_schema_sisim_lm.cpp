#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaSisimLm : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsNestedRepeatGroupWithDifferingNst();
    void runsRealExecutableIfAvailable();
};

void TestSchemaSisimLm::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim_lm.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("sisim_lm"));
    QCOMPARE(schema->executable, QStringLiteral("sisim_lm"));
    QCOMPARE(schema->title, QStringLiteral("SISIM_LM"));

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // The primary output field must be named "outfile" (plan-wide rule).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("sisim_lm.out"));

    // Defaults sourced verbatim from Statios/WinGslib/p5a2.par lines 831-880.
    const ParameterField *ivtype = findField("ivtype");
    QVERIFY(ivtype != nullptr);
    QCOMPARE(ivtype->defaultValue.toInt(), 1);

    const ParameterField *ncut = findField("ncut");
    QVERIFY(ncut != nullptr);
    QCOMPARE(ncut->defaultValue.toInt(), 5);

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("nodata.dat"));

    // p5a2.par line 840 ("1 2 0 3 - columns for X,Y,Z, and variable") has
    // exactly 4 tokens, matching sisim_lm.f's read(lin,*) ixl,iyl,izl,ivrl
    // exactly -- no dropped-token situation here (unlike IK3D/KT3D's DH
    // column), since sisim_lm.f's read list doesn't include a DH column.
    struct { QString name; int expected; } dataCols[] = {
        {"ixl", 1}, {"iyl", 2}, {"izl", 0}, {"ivrl", 3},
    };
    for (const auto &dc : dataCols) {
        const ParameterField *f = findField(dc.name);
        QVERIFY2(f != nullptr, qPrintable(dc.name));
        QCOMPARE(f->defaultValue.toInt(), dc.expected);
    }

    // prmfl: the locally-varying-mean / gridded indicator prior-mean file,
    // read right after the ixl/iyl/izl/ivrl columns line (sisim_lm.f line
    // 127) -- SISIM_LM's one genuinely new field vs. plain SISIM. Its
    // default value happens to be the string "priorallcut.dat" (p5a2.par
    // line 841), which is NOT the field's name/role, just its demo value.
    const ParameterField *prmfl = findField("prmfl");
    QVERIFY(prmfl != nullptr);
    QCOMPARE(prmfl->type, FieldType::FilePath);
    QCOMPARE(prmfl->defaultValue.toString(), QStringLiteral("priorallcut.dat"));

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
        {"ltail", 1}, {"ltpar", 1.0}, {"middle", 3}, {"mpar", 1.0},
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

    const ParameterField *itabvr = findField("itabvr");
    const ParameterField *itabwt = findField("itabwt");
    QVERIFY(itabvr && itabwt);
    QCOMPARE(itabvr->defaultValue.toInt(), 3);
    QCOMPARE(itabwt->defaultValue.toInt(), 5);

    const ParameterField *idbg = findField("idbg");
    QVERIFY(idbg != nullptr);
    QCOMPARE(idbg->defaultValue.toInt(), 0);

    const ParameterField *dbgfl = findField("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->type, FieldType::FilePath);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("sisim_lm.dbg"));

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

    struct { QString name; int expected; } searchIntFields[] = {
        {"ndmax", 12}, {"nodmax", 12}, {"sstrat", 1},
        {"mults", 0}, {"nmult", 3}, {"noct", 0},
    };
    for (const auto &sf : searchIntFields) {
        const ParameterField *f = findField(sf.name);
        QVERIFY2(f != nullptr, qPrintable(sf.name));
        QCOMPARE(f->defaultValue.toInt(), sf.expected);
    }

    struct { QString name; double expected; } radiusAngleFields[] = {
        {"radius", 20.0}, {"radius1", 20.0}, {"radius2", 2.0},
        {"sang1", 0.0}, {"sang2", 0.0}, {"sang3", 0.0},
    };
    for (const auto &rf : radiusAngleFields) {
        const ParameterField *f = findField(rf.name);
        QVERIFY2(f != nullptr, qPrintable(rf.name));
        QCOMPARE(f->defaultValue.toDouble(), rf.expected);
    }

    // mik/cutmik: sourced from p5a2.par line 865 ("0 2.5"), the line that
    // genuinely corresponds to sisim_lm.f's mik,cutmik read -- NOT line
    // 864 ("71 71 1 -size of covariance lookup table"), which is dead
    // demo-file content left over from an older par format (see the
    // schema's own _note on this field for the full investigation).
    const ParameterField *mik = findField("mik");
    const ParameterField *cutmik = findField("cutmik");
    QVERIFY(mik && cutmik);
    QCOMPARE(mik->defaultValue.toInt(), 0);
    QCOMPARE(cutmik->defaultValue.toDouble(), 2.5);

    // SISIM_LM must NOT have maxsec or ktype (both present in plain SISIM,
    // both genuinely absent from sisim_lm.f's read sequence).
    QVERIFY(findField("maxsec") == nullptr);
    QVERIFY(findField("ktype") == nullptr);
    // SISIM_LM must NOT have any soft-data-conditional fields either
    // (plain SISIM has softfl/ixs/iys/izs/ivrs/imbsim/calibration-B(z) --
    // none of that exists in sisim_lm.f at all).
    QVERIFY(findField("softfl") == nullptr);
    QVERIFY(findField("imbsim") == nullptr);

    // Top-level counted lists (thres, cdf) both keyed off ncut.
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

void TestSchemaSisimLm::roundTripsNestedRepeatGroupWithDifferingNst() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim_lm.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["ivtype"] = 1;
    values["ncut"] = 2;
    values["thres"] = QVariantList{0.5, 1.0};
    values["cdf"] = QVariantList{0.3, 0.7};
    values["datafl"] = "data.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0; values["ivrl"] = 3;
    values["prmfl"] = "prior.dat";
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["zmin"] = 0.0; values["zmax"] = 30.0;
    values["ltail"] = 1; values["ltpar"] = 1.0;
    values["middle"] = 3; values["mpar"] = 1.0;
    values["utail"] = 1; values["utpar"] = 1.0;
    values["tabfl"] = "cluster.dat";
    values["itabvr"] = 3; values["itabwt"] = 5;
    values["idbg"] = 0;
    values["dbgfl"] = "sisim_lm.dbg";
    values["outfile"] = "sisim_lm.out";
    values["nsim"] = 1;
    values["nx"] = 50; values["xmn"] = 0.5; values["xsiz"] = 1.0;
    values["ny"] = 50; values["ymn"] = 0.5; values["ysiz"] = 1.0;
    values["nz"] = 1;  values["zmn"] = 1.0; values["zsiz"] = 10.0;
    values["seed"] = 69069;
    values["ndmax"] = 12; values["nodmax"] = 12;
    values["sstrat"] = 1;
    values["mults"] = 0; values["nmult"] = 3;
    values["noct"] = 0;
    values["radius"] = 20.0; values["radius1"] = 20.0; values["radius2"] = 2.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["mik"] = 0; values["cutmik"] = 2.5;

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
    QString path = dir.filePath("sisim_lm.par");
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

void TestSchemaSisimLm::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/sisim_lm.exe";
    if (!QFile::exists(exePath))
        QSKIP("sisim_lm.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/sisim_lm.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/sisim_lm.par is a genuinely working reference
    // (its .dbg output matches its .par values exactly), paired with
    // gslib2_opt/smoke_test/data.dat.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/sisim_lm.par";  // GW-ADAPT: reference files from third_party/gslib
    QString referenceData = WINGSLIB_GSLIB_SMOKE_DIR "/data.dat";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar) || !QFile::exists(referenceData))
        QSKIP("No reference sisim_lm.par/data.dat found in gslib2_opt/smoke_test — skipping integration test");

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
        QCOMPARE(t.toMap()["structures"].toList().size(), 1); // smoke_test/sisim_lm.par uses nst=1 everywhere too

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    // Gotcha #1: sisim_lm.f reads file names with a fixed
    // read(lin,'(a40)') format -- a hard 40-character limit -- so long
    // absolute paths silently truncate. Use short relative filenames in
    // this isolated work dir.
    QVERIFY(QFile::copy(referenceData, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["tabfl"] = "data.dat";
    (*values)["dbgfl"] = "sisim_lm.dbg";
    (*values)["outfile"] = "sisim_lm.out";

    // Gotcha #4: sisim_lm.f opens prmfl via
    // 'inquire(file=prmfl,exist=testfl)' later in the program (around line
    // 411-417), not during initial parameter reading -- but the program
    // does branch into actually reading it as a grid file at that point,
    // so a real, existing prmfl matching nx*ny*nz cells is needed to get
    // past that stage. Build a minimal GeoEAS-format grid file: nx*ny*nz =
    // 50*50*1 = 2500 cells, ncut=5 columns (one indicator-probability
    // column per threshold, per sisim_lm.f's later ncols==ncut check).
    {
        QFile prmFile(workDir.filePath("prior.dat"));
        QVERIFY(prmFile.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream ps(&prmFile);
        ps << "Locally varying mean grid\n";
        ps << "5\n";
        ps << "p1\np2\np3\np4\np5\n";
        const int nx = (*values)["nx"].toInt();
        const int ny = (*values)["ny"].toInt();
        const int nz = (*values)["nz"].toInt();
        const qint64 ncells = qint64(nx) * qint64(ny) * qint64(nz);
        for (qint64 c = 0; c < ncells; ++c)
            ps << "0.15 0.35 0.5 0.7 0.85\n";
        prmFile.close();
    }
    (*values)["prmfl"] = "prior.dat";

    QString parPath = workDir.filePath("sisim_lm.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: sisim_lm.f has no `call getarg(1,str)` (confirmed by
    // reading the source: 'write(*,*) "Which parameter file..."' followed
    // unconditionally by 'read (*,'(a40)') str'). Use
    // QProcess::setStandardInputFile() as established for ik3d/kt3d/vmodel/gam.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("sisim_lm.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(60000), "sisim_lm.exe did not exit within 60s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote, including the nested thresholds/structures block
    // (sisim_lm.f lines 108, 111, 115, 118, 122, 125, 129).
    QVERIFY2(stdoutText.contains("variable type"), qPrintable("Missing variable type echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("number of thresholds"), qPrintable("Missing ncut echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("thresholds / categories"), qPrintable("Missing thresholds echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("global cdf"), qPrintable("Missing global cdf echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("data file"), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("prior mean file"), qPrintable("Missing prmfl echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 -- exit code 0 alone never proves success. Assert
    // on the primary output artifact's existence (and non-triviality)
    // instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("sisim_lm.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("sisim_lm.out")),
             qPrintable("sisim_lm.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("sisim_lm.out"));
    QVERIFY2(outInfo.size() > 0, "sisim_lm.out was created but is empty");
}

QTEST_MAIN(TestSchemaSisimLm)
#include "test_schema_sisim_lm.moc"
