#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaCokb3d : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFixedRepeatGroupsWithDifferingStructureCounts();
    void runsRealExecutableIfAvailable();
};

void TestSchemaCokb3d::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/cokb3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("cokb3d"));
    QCOMPARE(schema->executable, QStringLiteral("cokb3d"));
    QCOMPARE(schema->title, QStringLiteral("COKB3D"));

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // Plan-wide rule: primary output field must be named "outfile".
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("cokb3d.out"));

    // Fields unchanged between the old (p5a2.par) and new (newcokb3d.f)
    // formats are sourced from Statios/WinGslib/p5a2.par lines 86-121.
    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl != nullptr);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("somedata.dat"));

    // Columns line default (nvr=1, ixl,iyl,izl,ivrl1) is sourced from
    // gslib2_opt/smoke_test/cokb3d.par instead -- the only reference file
    // this schema's fixed 4-field line can round-trip through readParFile
    // (p5a2.par's nvr=2 example needs a 5th token the engine's Line reader
    // would reject when reading the real 4-token smoke_test file back).
    struct { QString name; int expected; } cols[] = {
        {"nvr", 1}, {"ixl", 1}, {"iyl", 2}, {"izl", 0}, {"ivrl1", 3},
    };
    for (const auto &c : cols) {
        const ParameterField *f = findField(c.name);
        QVERIFY2(f != nullptr, qPrintable(c.name));
        QCOMPARE(f->defaultValue.toInt(), c.expected);
    }
    QVERIFY(findField("ivrl2") == nullptr);

    const ParameterField *tmin = findField("tmin");
    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmin && tmax);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    const ParameterField *icoloc = findField("icoloc");
    QVERIFY(icoloc != nullptr);
    QCOMPARE(icoloc->defaultValue.toInt(), 0);

    const ParameterField *secfl = findField("secfl");
    QVERIFY(secfl != nullptr);
    QCOMPARE(secfl->type, FieldType::FilePath);
    QCOMPARE(secfl->defaultValue.toString(), QStringLiteral("somedata.dat"));

    const ParameterField *icoll = findField("icoll");
    QVERIFY(icoll != nullptr);
    QCOMPARE(icoll->defaultValue.toInt(), 4);

    // ilvm/lvmfl/icollvm have NO equivalent in p5a2.par's older format --
    // sourced from gslib2_opt/smoke_test/cokb3d.par instead.
    const ParameterField *ilvm = findField("ilvm");
    QVERIFY(ilvm != nullptr);
    QCOMPARE(ilvm->defaultValue.toInt(), 0);
    const ParameterField *lvmfl = findField("lvmfl");
    QVERIFY(lvmfl != nullptr);
    QCOMPARE(lvmfl->type, FieldType::FilePath);
    QCOMPARE(lvmfl->defaultValue.toString(), QStringLiteral("lvmfl.dat"));
    const ParameterField *icollvm = findField("icollvm");
    QVERIFY(icollvm != nullptr);
    QCOMPARE(icollvm->defaultValue.toInt(), 1);

    const ParameterField *idbg = findField("idbg");
    QVERIFY(idbg != nullptr);
    QCOMPARE(idbg->defaultValue.toInt(), 0);
    const ParameterField *dbgfl = findField("dbgfl");
    QVERIFY(dbgfl != nullptr);
    QCOMPARE(dbgfl->defaultValue.toString(), QStringLiteral("cokb3d.dbg"));

    struct { QString name; double expected; } gridFields[] = {
        {"nx", 50}, {"xmn", 0.5}, {"xsiz", 1.0},
        {"ny", 50}, {"ymn", 0.5}, {"ysiz", 1.0},
        {"nz", 10}, {"zmn", 0.5}, {"zsiz", 1.0},
    };
    for (const auto &gf : gridFields) {
        const ParameterField *f = findField(gf.name);
        QVERIFY2(f != nullptr, qPrintable(gf.name));
        QCOMPARE(f->defaultValue.toDouble(), gf.expected);
    }

    struct { QString name; int expected; } discFields[] = {
        {"nxdis", 1}, {"nydis", 1}, {"nzdis", 1},
        {"ndmin", 1}, {"ndmaxp", 12}, {"ndmaxs", 8},
    };
    for (const auto &df : discFields) {
        const ParameterField *f = findField(df.name);
        QVERIFY2(f != nullptr, qPrintable(df.name));
        QCOMPARE(f->defaultValue.toInt(), df.expected);
    }

    // radiusp/radius1/radius2 and radiuss/radius1/radius2 reuse Fortran
    // variable names across both lines -- schema fields are distinctly
    // named pradius1/pradius2 and sradius1/sradius2.
    struct { QString name; double expected; } radiusFields[] = {
        {"radiusp", 25.0}, {"pradius1", 25.0}, {"pradius2", 25.0},
        {"radiuss", 10.0}, {"sradius1", 10.0}, {"sradius2", 10.0},
        {"sang1", 0.0}, {"sang2", 0.0}, {"sang3", 0.0},
    };
    for (const auto &rf : radiusFields) {
        const ParameterField *f = findField(rf.name);
        QVERIFY2(f != nullptr, qPrintable(rf.name));
        QCOMPARE(f->defaultValue.toDouble(), rf.expected);
    }

    const ParameterField *ktype = findField("ktype");
    QVERIFY(ktype != nullptr);
    QCOMPARE(ktype->defaultValue.toInt(), 2);

    // smoke_test/cokb3d.par's mean line ("5.0  5.0  0.00  0.00", icoloc=1
    // branch) reads exactly 2 values per newcokb3d.f's read statement, so
    // vmean1/vmean2 default to 5.0/5.0 (not 0.0/0.0) -- this is the field
    // whose default previously silently bled from the wrong source
    // (p5a2.par's incompatible-format mean line) despite the schema's own
    // _note claiming the smoke_test value; asserting here to prevent
    // regression.
    const ParameterField *vmean1 = findField("vmean1");
    const ParameterField *vmean2 = findField("vmean2");
    QVERIFY(vmean1 != nullptr);
    QVERIFY(vmean2 != nullptr);
    QCOMPARE(vmean1->defaultValue.toDouble(), 5.0);
    QCOMPARE(vmean2->defaultValue.toDouble(), 5.0);

    // Fields after ktype/vmean are sourced from smoke_test/cokb3d.par (the
    // ONLY working reference for this format version) per this task's
    // brief, not p5a2.par.
    const ParameterField *imodel = findField("imodel");
    QVERIFY(imodel != nullptr);
    QCOMPARE(imodel->defaultValue.toInt(), 2);

    const ParameterField *colocorr = findField("colocorr");
    const ParameterField *var2 = findField("var2");
    const ParameterField *var1 = findField("var1");
    QVERIFY(colocorr && var2 && var1);
    QCOMPARE(colocorr->defaultValue.toDouble(), 0.5);
    QCOMPARE(var2->defaultValue.toDouble(), 9.0);
    QCOMPARE(var1->defaultValue.toDouble(), 9.0);

    struct { QString name; double expected; } secFields[] = {
        {"secI", 2}, {"secJ", 2}, {"secNst", 1}, {"secC0", 0.2},
    };
    for (const auto &sf : secFields) {
        const ParameterField *f = findField(sf.name);
        QVERIFY2(f != nullptr, qPrintable(sf.name));
        QCOMPARE(f->defaultValue.toDouble(), sf.expected);
    }

    struct { QString name; double expected; } residFields[] = {
        {"residI", 1}, {"residJ", 1}, {"residNst", 1}, {"residC0", 0.2},
    };
    for (const auto &rf : residFields) {
        const ParameterField *f = findField(rf.name);
        QVERIFY2(f != nullptr, qPrintable(rf.name));
        QCOMPARE(f->defaultValue.toDouble(), rf.expected);
    }

    // Two FIXED, distinctly-named top-level repeatGroups (not one nested
    // inside the other, and not an artificial repeatGroup-of-2) -- per
    // this task's brief's explicit precedent for genuinely-fixed-count
    // blocks.
    int repeatGroupCount = 0;
    const SequenceEntry *secondaryEntry = nullptr;
    const SequenceEntry *residualEntry = nullptr;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind != SequenceKind::RepeatGroup) continue;
        ++repeatGroupCount;
        if (e.repeatGroupName == "secondaryStructures") secondaryEntry = &e;
        if (e.repeatGroupName == "residualStructures") residualEntry = &e;
    }
    QCOMPARE(repeatGroupCount, 2);
    QVERIFY(secondaryEntry != nullptr);
    QVERIFY(residualEntry != nullptr);
    QCOMPARE(secondaryEntry->countField, QStringLiteral("secNst"));
    QCOMPARE(residualEntry->countField, QStringLiteral("residNst"));
    // Neither uses the nested itemSequence form -- both are flat itemLines.
    QVERIFY(secondaryEntry->itemSequence.isEmpty());
    QVERIFY(residualEntry->itemSequence.isEmpty());
    QCOMPARE(secondaryEntry->itemFields.size(), 8);
    QCOMPARE(residualEntry->itemFields.size(), 8);
    QCOMPARE(secondaryEntry->itemLines.size(), 2);
    QCOMPARE(secondaryEntry->itemLines[0], (QVector<QString>{"it", "cc", "ang1", "ang2", "ang3"}));
    QCOMPARE(secondaryEntry->itemLines[1], (QVector<QString>{"aa", "aa1", "aa2"}));
    QCOMPARE(residualEntry->itemLines[0], (QVector<QString>{"it", "cc", "ang1", "ang2", "ang3"}));
    QCOMPARE(residualEntry->itemLines[1], (QVector<QString>{"aa", "aa1", "aa2"}));
}

void TestSchemaCokb3d::roundTripsFixedRepeatGroupsWithDifferingStructureCounts() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/cokb3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "data.dat";
    values["nvr"] = 1;
    values["ixl"] = 1; values["iyl"] = 2; values["izl"] = 0; values["ivrl1"] = 3;
    values["tmin"] = -1e21; values["tmax"] = 1e21;
    values["icoloc"] = 1;
    values["secfl"] = "grid.dat";
    values["icoll"] = 2;
    values["ilvm"] = 0;
    values["lvmfl"] = "lvmfl.dat";
    values["icollvm"] = 1;
    values["idbg"] = 0;
    values["dbgfl"] = "cokb3d.dbg";
    values["outfile"] = "cokb3d.out";
    values["nx"] = 50; values["xmn"] = 0.5; values["xsiz"] = 1.0;
    values["ny"] = 50; values["ymn"] = 0.5; values["ysiz"] = 1.0;
    values["nz"] = 1;  values["zmn"] = 0.5; values["zsiz"] = 1.0;
    values["nxdis"] = 1; values["nydis"] = 1; values["nzdis"] = 1;
    values["ndmin"] = 1; values["ndmaxp"] = 10; values["ndmaxs"] = 1;
    values["radiusp"] = 20.0; values["pradius1"] = 20.0; values["pradius2"] = 20.0;
    values["radiuss"] = 10.0; values["sradius1"] = 10.0; values["sradius2"] = 10.0;
    values["sang1"] = 0.0; values["sang2"] = 0.0; values["sang3"] = 0.0;
    values["ktype"] = 0;
    values["vmean1"] = 5.0; values["vmean2"] = 5.0;
    values["imodel"] = 2;
    values["colocorr"] = 0.5;
    values["var2"] = 9.0;
    values["var1"] = 9.0;

    // The crux of this test: the secondary structure block has TWO nested
    // structures, the residual structure block has only ONE -- differing
    // counts between the two independent, fixed (non-count-driven-outer)
    // repeatGroups, proving the engine keeps their countFields (secNst
    // and residNst) genuinely independent rather than sharing state. A
    // round trip where both blocks happened to use nst=1 (like
    // smoke_test/cokb3d.par itself) would not prove this.
    values["secI"] = 2; values["secJ"] = 2;
    values["secNst"] = 2; values["secC0"] = 0.2;
    QVariantList secondaryStructures;
    secondaryStructures << QVariantMap{{"it", 1}, {"cc", 0.5}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                        {"aa", 10.0}, {"aa1", 10.0}, {"aa2", 10.0}}
                        << QVariantMap{{"it", 2}, {"cc", 0.3}, {"ang1", 30.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                        {"aa", 25.0}, {"aa1", 15.0}, {"aa2", 20.0}};
    values["secondaryStructures"] = secondaryStructures;

    values["residI"] = 1; values["residJ"] = 1;
    values["residNst"] = 1; values["residC0"] = 0.1;
    QVariantList residualStructures;
    residualStructures << QVariantMap{{"it", 1}, {"cc", 0.8}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                                       {"aa", 12.0}, {"aa1", 12.0}, {"aa2", 12.0}};
    values["residualStructures"] = residualStructures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("cokb3d.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["secNst"].toInt(), 2);
    QVariantList readSec = (*readBack)["secondaryStructures"].toList();
    QCOMPARE(readSec.size(), 2);
    QCOMPARE(readSec[0].toMap()["it"].toInt(), 1);
    QCOMPARE(readSec[0].toMap()["aa"].toDouble(), 10.0);
    QCOMPARE(readSec[1].toMap()["it"].toInt(), 2);
    QCOMPARE(readSec[1].toMap()["ang1"].toDouble(), 30.0);
    QCOMPARE(readSec[1].toMap()["aa"].toDouble(), 25.0);

    QCOMPARE((*readBack)["residNst"].toInt(), 1);
    QVariantList readResid = (*readBack)["residualStructures"].toList();
    QCOMPARE(readResid.size(), 1);
    QCOMPARE(readResid[0].toMap()["it"].toInt(), 1);
    QCOMPARE(readResid[0].toMap()["cc"].toDouble(), 0.8);
    QCOMPARE(readResid[0].toMap()["aa"].toDouble(), 12.0);

    QCOMPARE((*readBack)["secI"].toInt(), 2);
    QCOMPARE((*readBack)["secJ"].toInt(), 2);
    QCOMPARE((*readBack)["residI"].toInt(), 1);
    QCOMPARE((*readBack)["residJ"].toInt(), 1);
    QCOMPARE((*readBack)["imodel"].toInt(), 2);
    QCOMPARE((*readBack)["colocorr"].toDouble(), 0.5);
}

void TestSchemaCokb3d::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/cokb3d.exe";
    if (!QFile::exists(exePath))
        QSKIP("cokb3d.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/cokb3d.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/cokb3d.par is a genuinely working reference for
    // the CURRENT (imodel==2 / MM2) parameter format, paired with data.dat
    // and grid.dat in the same directory.
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/cokb3d.par";  // GW-ADAPT: reference files from third_party/gslib
    QString referenceData = WINGSLIB_GSLIB_SMOKE_DIR "/data.dat";  // GW-ADAPT: reference files from third_party/gslib
    QString referenceGrid = WINGSLIB_GSLIB_SMOKE_DIR "/grid.dat";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar) || !QFile::exists(referenceData) || !QFile::exists(referenceGrid))
        QSKIP("No reference cokb3d.par/data.dat/grid.dat found in gslib2_opt/smoke_test — skipping integration test");

    // Per the established "strong" strategy: read the reference .par's real
    // values via readParFile against our schema, then re-write them via
    // writeParFile, and run *that* regenerated file.
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nvr"].toInt(), 1);
    QCOMPARE((*values)["icoloc"].toInt(), 1);
    QCOMPARE((*values)["imodel"].toInt(), 2);
    QCOMPARE((*values)["secNst"].toInt(), 1);
    QCOMPARE((*values)["residNst"].toInt(), 1);
    QVariantList secStructs = (*values)["secondaryStructures"].toList();
    QVariantList residStructs = (*values)["residualStructures"].toList();
    QCOMPARE(secStructs.size(), 1);
    QCOMPARE(residStructs.size(), 1);
    QCOMPARE(secStructs[0].toMap()["aa"].toDouble(), 10.0);
    QCOMPARE(residStructs[0].toMap()["aa"].toDouble(), 10.0);

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    // Gotcha #1: newcokb3d.f reads file names with a fixed
    // read(lin,'(a40)') format — a hard 40-character limit — so long
    // absolute paths silently truncate. Use short relative filenames in
    // this isolated work dir.
    QVERIFY(QFile::copy(referenceData, workDir.filePath("data.dat")));
    QVERIFY(QFile::copy(referenceGrid, workDir.filePath("grid.dat")));
    (*values)["datafl"] = "data.dat";
    // icoloc=1 (this reference) means secfl IS opened at runtime
    // (newcokb3d.f line 742-750: 'if(icoloc.eq.1) ... open(llsec,file=secfl...)').
    (*values)["secfl"] = "grid.dat";
    (*values)["dbgfl"] = "cokb3d.dbg";
    (*values)["outfile"] = "cokb3d.out";
    // ilvm=0 in this reference, so lvmfl is never opened
    // (newcokb3d.f line 697: 'if(ilvm.eq.1) ... open(llsec,file=lvmfl...)').
    // Leave lvmfl as read from the reference file untouched.

    QString parPath = workDir.filePath("cokb3d.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: newcokb3d.f has no call getarg(1,str) (confirmed by
    // reading the source in full, lines 85-100) — it unconditionally does
    // read (*,'(a40)') str to get the .par filename. Use
    // QProcess::setStandardInputFile() as established for ik3d/kt3d/gam.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("cokb3d.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(60000), "cokb3d.exe did not exit within 60s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's
    // own "echo back what I read" diagnostics must show the values we
    // wrote (newcokb3d.f lines 113, 128, 133, 218, 221).
    QVERIFY2(stdoutText.contains("data file"), qPrintable("Missing data file echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("co-located cokriging flag"), qPrintable("Missing icoloc echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("collocated cokriging file"), qPrintable("Missing secfl echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("imodel type"), qPrintable("Missing imodel echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("correlation coefficient"), qPrintable("Missing colocorr echo, got:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 — exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("cokb3d.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("cokb3d.out")),
             qPrintable("cokb3d.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("cokb3d.out"));
    QVERIFY2(outInfo.size() > 0, "cokb3d.out was created but is empty");
}

QTEST_MAIN(TestSchemaCokb3d)
#include "test_schema_cokb3d.moc"
