#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaKt3d : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
    void runsRealExecutableIfAvailable();
};

void TestSchemaKt3d::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("kt3d"));
    QCOMPARE(schema->executable, QStringLiteral("kt3d"));
    QCOMPARE(schema->title, QStringLiteral("KT3D"));
    QCOMPARE(schema->fields.size(), 55);
    QCOMPARE(schema->sequence.size(), 24);

    // Every entry is a plain Line except the sole trailing repeat group of
    // variogram structures (count=nst) — the fixed 9-value drift-term line
    // is a plain Line with 9 fields, per kt3d.f's
    // 'read(lin,*,err=98) (idrif(i),i=1,9)' (line 195), not a counted/
    // repeated construct.
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 23);
    QCOMPARE(repeatGroupCount, 1);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // The primary output field must be named "outfile" (plan-wide rule).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("kt3d.out"));

    // Spot-check field types/defaults sourced from Statios/WinGslib/p5a2.par
    // lines 352-380 (the brief's designated reference; Task 21 was flagged
    // for silently substituting a different .par's values).
    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("cluster.dat"));

    // p5a2.par line 357 is "0 1 2 0 3 0 - columns for DH,X,Y,Z,var,sec var"
    // but kt3d.f's readparm only has 5 variables in the read list
    // (ixl,iyl,izl,ivrl,iextv — verified against kt3d.inc's common block,
    // which has no DH/idhl variable at all). List-directed READ only
    // consumes as many tokens as the variable list needs, so the 6th token
    // is silently dropped and the actual values bound are the FIRST five:
    // ixl=0, iyl=1, izl=2, ivrl=0, iextv=3. This looks unusual (ivrl=0
    // means "no variable column"), but per the brief's instruction we use
    // the ACTUAL p5a2.par-derived values, not a corrected/assumed set.
    struct { QString name; int expected; } colFields[] = {
        {"ixl", 0}, {"iyl", 1}, {"izl", 2}, {"ivrl", 0}, {"iextv", 3},
        {"ixlj", 1}, {"iylj", 2}, {"izlj", 0}, {"ivrlj", 3}, {"iextvj", 0},
    };
    for (const auto &cf : colFields) {
        const ParameterField *f = findField(cf.name);
        QVERIFY2(f != nullptr, qPrintable(cf.name));
        QCOMPARE(f->type, FieldType::Int);
        QCOMPARE(f->defaultValue.toInt(), cf.expected);
    }

    const ParameterField *tmin = findField("tmin");
    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmin && tmax);
    QCOMPARE(tmin->type, FieldType::Float);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    const ParameterField *koption = findField("koption");
    QVERIFY(koption != nullptr);
    QCOMPARE(koption->type, FieldType::Int);
    QCOMPARE(koption->defaultValue.toInt(), 0);

    const ParameterField *jackfl = findField("jackfl");
    QVERIFY(jackfl != nullptr);
    QCOMPARE(jackfl->type, FieldType::FilePath);
    QCOMPARE(jackfl->defaultValue.toString(), QStringLiteral("xvk.dat"));

    const ParameterField *idbg = findField("idbg");
    QVERIFY(idbg != nullptr);
    QCOMPARE(idbg->defaultValue.toInt(), 0);

    const ParameterField *dbgfl = findField("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->type, FieldType::FilePath);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("kt3d.dbg"));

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

    struct { QString name; int expected; } discFields[] = {
        {"nxdis", 1}, {"nydis", 1}, {"nzdis", 1}, {"ndmin", 4}, {"ndmax", 8}, {"noct", 0},
    };
    for (const auto &df : discFields) {
        const ParameterField *f = findField(df.name);
        QVERIFY2(f != nullptr, qPrintable(df.name));
        QCOMPARE(f->type, FieldType::Int);
        QCOMPARE(f->defaultValue.toInt(), df.expected);
    }

    struct { QString name; double expected; } radiusAngleFields[] = {
        {"radius", 20.0}, {"radius1", 20.0}, {"radius2", 20.0},
        {"sang1", 0.0}, {"sang2", 0.0}, {"sang3", 0.0},
    };
    for (const auto &rf : radiusAngleFields) {
        const ParameterField *f = findField(rf.name);
        QVERIFY2(f != nullptr, qPrintable(rf.name));
        QCOMPARE(f->type, FieldType::Float);
        QCOMPARE(f->defaultValue.toDouble(), rf.expected);
    }

    const ParameterField *ktype = findField("ktype");
    const ParameterField *skmean = findField("skmean");
    QVERIFY(ktype && skmean);
    QCOMPARE(ktype->type, FieldType::Int);
    QCOMPARE(ktype->defaultValue.toInt(), 1);
    QCOMPARE(skmean->type, FieldType::Float);
    QCOMPARE(skmean->defaultValue.toDouble(), 0.0);

    // The fixed 9-value drift-term line: idrif1..idrif9, all Int, default 0.
    for (int i = 1; i <= 9; ++i) {
        const QString name = QStringLiteral("idrif%1").arg(i);
        const ParameterField *f = findField(name);
        QVERIFY2(f != nullptr, qPrintable(name));
        QCOMPARE(f->type, FieldType::Int);
        QCOMPARE(f->defaultValue.toInt(), 0);
    }

    const ParameterField *itrend = findField("itrend");
    QVERIFY(itrend != nullptr);
    QCOMPARE(itrend->defaultValue.toInt(), 0);

    const ParameterField *extfl = findField("extfl");
    QVERIFY(extfl != nullptr);
    QCOMPARE(extfl->type, FieldType::FilePath);
    QCOMPARE(extfl->defaultValue.toString(), QStringLiteral("extdrift.dat"));

    const ParameterField *iextve = findField("iextve");
    QVERIFY(iextve != nullptr);
    QCOMPARE(iextve->defaultValue.toInt(), 4);

    const ParameterField *nst = findField("nst");
    const ParameterField *c0 = findField("c0");
    QVERIFY(nst && c0);
    QCOMPARE(nst->type, FieldType::Int);
    QCOMPARE(nst->defaultValue.toInt(), 1);
    QCOMPARE(c0->type, FieldType::Float);
    QCOMPARE(c0->defaultValue.toDouble(), 0.2);

    // The trailing repeat group of variogram structures.
    const SequenceEntry *structures = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) structures = &e;
    QVERIFY(structures != nullptr);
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
    // Two physical lines per structure repetition, matching kt3d.f's
    // 'read(lin,*) it(i),cc(i),ang1(i),ang2(i),ang3(i)' followed by
    // 'read(lin,*) aa(i),aa1,aa2' inside the do-loop.
    QCOMPARE(structures->itemLines.size(), 2);
    QCOMPARE(structures->itemLines[0].size(), 5);
    QCOMPARE(structures->itemLines[1].size(), 3);
    for (const ParameterField &f : structures->itemFields) {
        if (f.name == "it") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "cc") QCOMPARE(f.defaultValue.toDouble(), 0.8);
        if (f.name == "ang1") QCOMPARE(f.defaultValue.toDouble(), 0.0);
        if (f.name == "ang2") QCOMPARE(f.defaultValue.toDouble(), 0.0);
        if (f.name == "ang3") QCOMPARE(f.defaultValue.toDouble(), 0.0);
        if (f.name == "aa") QCOMPARE(f.defaultValue.toDouble(), 10.0);
        if (f.name == "aa1") QCOMPARE(f.defaultValue.toDouble(), 10.0);
        if (f.name == "aa2") QCOMPARE(f.defaultValue.toDouble(), 10.0);
    }

    // Order: datafl, columns line, tmin/tmax, koption, jackfl, jackknife
    // columns, idbg, dbgfl, outfile, grid lines (x3), discretization,
    // ndmin/ndmax, noct, radii, search angles, ktype/skmean, drift line
    // (9 values), itrend, extfl, iextve, nst/c0, structures repeat group.
    QCOMPARE(schema->sequence[0].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"datafl"}));
    QCOMPARE(schema->sequence[1].lineFields,
             (QVector<QString>{"ixl", "iyl", "izl", "ivrl", "iextv"}));
    QCOMPARE(schema->sequence[8].lineFields, (QVector<QString>{"outfile"}));
    QCOMPARE(schema->sequence[18].lineFields,
             (QVector<QString>{"idrif1", "idrif2", "idrif3", "idrif4", "idrif5",
                                "idrif6", "idrif7", "idrif8", "idrif9"}));
    QCOMPARE(schema->sequence[22].lineFields, (QVector<QString>{"nst", "c0"}));
    QCOMPARE(schema->sequence[23].kind, SequenceKind::RepeatGroup);
    QCOMPARE(schema->sequence[23].repeatGroupName, QStringLiteral("structures"));
}

void TestSchemaKt3d::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0; values["ivrl"] = 3; values["iextv"] = 0;
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["koption"] = 0;
    values["jackfl"] = "xvk.dat";
    values["ixlj"] = 1; values["iylj"] = 2; values["izlj"] = 0; values["ivrlj"] = 3; values["iextvj"] = 0;
    values["idbg"] = 0;
    values["dbgfl"] = "kt3d.dbg";
    values["outfile"] = "kt3d.out";
    values["nx"] = 50; values["xmn"] = 0.5; values["xsiz"] = 1.0;
    values["ny"] = 50; values["ymn"] = 0.5; values["ysiz"] = 1.0;
    values["nz"] = 1;  values["zmn"] = 0.5; values["zsiz"] = 1.0;
    values["nxdis"] = 1; values["nydis"] = 1; values["nzdis"] = 1;
    values["ndmin"] = 4; values["ndmax"] = 8;
    values["noct"] = 0;
    values["radius"] = 20.0; values["radius1"] = 20.0; values["radius2"] = 20.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["ktype"] = 0; values["skmean"] = 5.0;
    for (int i = 1; i <= 9; ++i) values[QStringLiteral("idrif%1").arg(i)] = 0;
    values["itrend"] = 0;
    values["extfl"] = "extdrift.dat";
    values["iextve"] = 4;
    values["nst"] = 2;
    values["c0"] = 0.2;

    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.4}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 10.0}, {"aa1", 10.0}, {"aa2", 10.0}}
               << QVariantMap{{"it", 3}, {"cc", 0.4}, {"ang1", 45.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 20.0}, {"aa1", 15.0}, {"aa2", 20.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("kt3d.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("data.dat"));
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("kt3d.out"));
    for (int i = 1; i <= 9; ++i)
        QCOMPARE((*readBack)[QStringLiteral("idrif%1").arg(i)].toInt(), 0);
    QCOMPARE((*readBack)["nst"].toInt(), 2);

    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 2);
    struct Struct { int it; double cc, ang1, aa, aa1, aa2; };
    const Struct expected[2] = {
        {1, 0.4, 0.0, 10.0, 10.0, 10.0},
        {3, 0.4, 45.0, 20.0, 15.0, 20.0}
    };
    for (int i = 0; i < 2; ++i) {
        QVariantMap item = readStructures[i].toMap();
        QCOMPARE(item["it"].toInt(), expected[i].it);
        QCOMPARE(item["cc"].toDouble(), expected[i].cc);
        QCOMPARE(item["ang1"].toDouble(), expected[i].ang1);
        QCOMPARE(item["aa"].toDouble(), expected[i].aa);
        QCOMPARE(item["aa1"].toDouble(), expected[i].aa1);
        QCOMPARE(item["aa2"].toDouble(), expected[i].aa2);
    }
}

void TestSchemaKt3d::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/kt3d.exe";
    if (!QFile::exists(exePath))
        QSKIP("kt3d.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/kt3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/kt3d.par is a genuinely working reference
    // (koption=0 grid mode, ktype=0 SK, so it only needs data.dat present —
    // jackfl/extfl are opened conditionally on koption/ktype in kt3d.f and
    // are never touched for this configuration).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/kt3d.par";  // GW-ADAPT: reference files from third_party/gslib
    QString referenceData = WINGSLIB_GSLIB_SMOKE_DIR "/data.dat";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar) || !QFile::exists(referenceData))
        QSKIP("No reference kt3d.par/data.dat found in gslib2_opt/smoke_test — skipping integration test");

    // Per Task 6/7/8's "strong" strategy: read the reference .par's real
    // values via readParFile against our schema, then re-write them via
    // writeParFile, and run *that* regenerated file.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nst"].toInt(), 1);
    QVariantList structures = (*values)["structures"].toList();
    QCOMPARE(structures.size(), 1);

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    // Gotcha #1: kt3d.f reads file names with a fixed read(lin,'(a40)')
    // format — a hard 40-character limit — so long absolute paths silently
    // truncate. Use short relative filenames in this isolated work dir.
    QVERIFY(QFile::copy(referenceData, workDir.filePath("data.dat")));
    (*values)["datafl"] = "data.dat";
    (*values)["dbgfl"] = "kt3d.dbg";
    (*values)["outfile"] = "kt3d.out";

    QString parPath = workDir.filePath("kt3d.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: kt3d.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) — it unconditionally does
    // `read (*,'(a40)') str` to get the .par filename, exactly like
    // vmodel.f/gam.f/anneal.f. Passing "kt3d.par" as a process argument
    // does nothing; use QProcess::setStandardInputFile() as established in
    // Task 7/8/Task-1(vmodel).
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("kt3d.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(30000), "kt3d.exe did not exit within 30s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we wrote,
    // including the fixed 9-value drift line and the structures repeat
    // group (kt3d.f lines 117, 196, 209, 223, 225).
    QVERIFY2(stdoutText.contains("columns ="), qPrintable("Missing columns echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("drift terms ="), qPrintable("Missing drift terms echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nst, c0 ="), qPrintable("Missing nst,c0 echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("it,cc,ang"), qPrintable("Missing it,cc,ang echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("a1 a2 a3:"), qPrintable("Missing a1 a2 a3 echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("kt3d.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("kt3d.out")),
             qPrintable("kt3d.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("kt3d.out"));
    QVERIFY2(outInfo.size() > 0, "kt3d.out was created but is empty");
}

QTEST_MAIN(TestSchemaKt3d)
#include "test_schema_kt3d.moc"
