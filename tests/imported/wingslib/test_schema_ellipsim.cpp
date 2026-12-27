#include <QtTest/QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <QRegularExpression>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaEllipsim : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void writeParFileMatchesRealFormat();
    void runsRealExecutableIfAvailable();
};

// ---------------------------------------------------------------------------
// Task 14 finding (see schemas/ellipsim.json's "_note" fields for full detail):
//
// The Task 14 brief hinted the ellipsoid repeat group's count might be a fixed
// constant, or tied to an earlier "number of categories" field the p5a2.par
// demo doesn't make obvious. Neither is true. Reading ellipsim.f's
// parameter-reading section directly (lines 84-133) shows:
//
//   nelp  = 0
//   sumwt = 0.0
//2  read(lin,*,end=3,err=98) (tmp(i),i=1,7)
//   nelp = nelp + 1
//   ... (unpack tmp into aa/anis1/anis2/ang1/ang2/ang3/wt arrays) ...
//   go to 2
//3  close(lin)
//
// This is a plain do-while-not-EOF loop: it reads ellipsoid geometry lines
// until the read hits real end-of-file (label 3) or a parse error (label 98,
// "stop 'ERROR in data file'"). There is no earlier field read that holds
// this count, and MAXELP=25 (line 32) is only a compile-time array bound,
// never itself read from the file or compared against nelp inside the loop.
// Confirmed against FOUR independent real .par files (Statios/WinGslib/p5a2.par
// lines 146-159, gslib2_opt/ellipsim/ellipsim.par,
// gslib2_opt/ellipsim/test/ellipsim.par, gslib2_opt/smoke_test/ellipsim.par):
// all four have exactly 3 ellipsoid lines with NO preceding count line.
//
// This is genuinely unlike every other repeatGroup in this plan (kb2d's nst,
// anneal's ndir, ...), which all have a real count field read from the file
// immediately before their repeat group. Because ProgramSchema's RepeatGroup
// (see src/core/ParFile.cpp) always sources its repeat count from an earlier
// field's *parsed* value, and this program's file format has no such field,
// the schema models the count as a UI-only "numEllipsoids" field that is
// never written as a "line" entry -- this makes writeParFile's output match
// the real format exactly (no spurious count line), but as a direct
// consequence, readParFile's generic RepeatGroup reader cannot recover the
// ellipsoid list from a real ellipsim.par (numEllipsoids defaults to 0, since
// no line ever populates it during a read). This limitation is demonstrated
// explicitly below rather than concealed by a fabricated success.
// ---------------------------------------------------------------------------

void TestSchemaEllipsim::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ellipsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("ellipsim"));
    QCOMPARE(schema->executable, QStringLiteral("ellipsim"));
    QCOMPARE(schema->title, QStringLiteral("ELLIPSIM"));
    QCOMPARE(schema->fields.size(), 14);
    QCOMPARE(schema->sequence.size(), 8);

    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 7);
    QCOMPARE(repeatGroupCount, 1);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // Plan-wide convention: the primary output field must be named "outfile".
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("ellipsim.out"));

    const ParameterField *nsim = findField("nsim");
    QVERIFY(nsim);
    QCOMPARE(nsim->type, FieldType::Int);
    QCOMPARE(nsim->defaultValue.toInt(), 1);

    const ParameterField *nx = findField("nx");
    QVERIFY(nx);
    QCOMPARE(nx->type, FieldType::Int);
    QCOMPARE(nx->defaultValue.toInt(), 100);

    const ParameterField *seed = findField("seed");
    QVERIFY(seed);
    QCOMPARE(seed->type, FieldType::Int);
    QCOMPARE(seed->defaultValue.toInt(), 69069);

    const ParameterField *targetProportion = findField("targetProportion");
    QVERIFY(targetProportion);
    QCOMPARE(targetProportion->type, FieldType::Float);
    QCOMPARE(targetProportion->defaultValue.toDouble(), 0.25);

    // The UI-only count field: default matches p5a2.par's 3 demo ellipsoids,
    // but per the finding above it must NOT appear in any "line" entry.
    const ParameterField *numEllipsoids = findField("numEllipsoids");
    QVERIFY(numEllipsoids);
    QCOMPARE(numEllipsoids->type, FieldType::Int);
    QCOMPARE(numEllipsoids->defaultValue.toInt(), 3);

    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line)
            QVERIFY2(!e.lineFields.contains(QStringLiteral("numEllipsoids")),
                     "numEllipsoids must never be written as a real line -- "
                     "ellipsim.f's file format has no count line for the ellipsoid group");
    }

    const SequenceEntry *ellipsoids = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) ellipsoids = &e;
    QVERIFY(ellipsoids);
    QCOMPARE(ellipsoids->repeatGroupName, QStringLiteral("ellipsoids"));
    QCOMPARE(ellipsoids->countField, QStringLiteral("numEllipsoids"));
    QCOMPARE(ellipsoids->itemFields.size(), 7);
    QCOMPARE(ellipsoids->itemFields[0].name, QStringLiteral("radius1"));
    QCOMPARE(ellipsoids->itemFields[1].name, QStringLiteral("radius2"));
    QCOMPARE(ellipsoids->itemFields[2].name, QStringLiteral("radius3"));
    QCOMPARE(ellipsoids->itemFields[3].name, QStringLiteral("angle1"));
    QCOMPARE(ellipsoids->itemFields[4].name, QStringLiteral("angle2"));
    QCOMPARE(ellipsoids->itemFields[5].name, QStringLiteral("angle3"));
    QCOMPARE(ellipsoids->itemFields[6].name, QStringLiteral("weight"));
    // p5a2.par lines 157-159's first ellipsoid: "10.0 10.0 4.0 0.0 0.0 0.0 1.0"
    QCOMPARE(ellipsoids->itemFields[0].defaultValue.toDouble(), 10.0);
    QCOMPARE(ellipsoids->itemFields[1].defaultValue.toDouble(), 10.0);
    QCOMPARE(ellipsoids->itemFields[2].defaultValue.toDouble(), 4.0);
    QCOMPARE(ellipsoids->itemFields[6].defaultValue.toDouble(), 1.0);
    QCOMPARE(ellipsoids->itemLines.size(), 1);
    QCOMPARE(ellipsoids->itemLines[0].size(), 7);
}

void TestSchemaEllipsim::writeParFileMatchesRealFormat() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ellipsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // Exact p5a2.par lines 146-159 values (Statios/WinGslib/p5a2.par), per the
    // brief's requirement to use the ACTUAL p5a2.par values as defaults/values,
    // not a different reference file's.
    QVariantMap values;
    values["outfile"] = "ellipsim.out";
    values["nsim"] = 1;
    values["nx"] = 100; values["xmn"] = 0.0; values["xsiz"] = 1.0;
    values["ny"] = 100; values["ymn"] = 0.0; values["ysiz"] = 1.0;
    values["nz"] = 1; values["zmn"] = 0.0; values["zsiz"] = 1.0;
    values["seed"] = 69069;
    values["targetProportion"] = 0.25;
    values["numEllipsoids"] = 3;
    values["ellipsoids"] = QVariantList{
        QVariantMap{{"radius1", 10.0}, {"radius2", 10.0}, {"radius3", 4.0},
                    {"angle1", 0.0}, {"angle2", 0.0}, {"angle3", 0.0}, {"weight", 1.0}},
        QVariantMap{{"radius1", 2.0}, {"radius2", 2.0}, {"radius3", 2.0},
                    {"angle1", 0.0}, {"angle2", 0.0}, {"angle3", 0.0}, {"weight", 1.0}},
        QVariantMap{{"radius1", 1.0}, {"radius2", 1.0}, {"radius3", 1.0},
                    {"angle1", 0.0}, {"angle2", 0.0}, {"angle3", 0.0}, {"weight", 1.0}},
    };

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("ellipsim.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    QFile written(path);
    QVERIFY(written.open(QIODevice::ReadOnly | QIODevice::Text));
    QStringList lines = QString::fromUtf8(written.readAll()).split('\n', Qt::SkipEmptyParts);
    written.close();

    int startIdx = -1;
    for (int i = 0; i < lines.size(); ++i)
        if (lines[i].left(4) == "STAR") { startIdx = i; break; }
    QVERIFY(startIdx >= 0);

    // 7 scalar lines + exactly 3 ellipsoid lines, with NO count line anywhere
    // -- this is the real ellipsim.f file shape (verified against 4
    // independent reference .par files; see the block comment above).
    QCOMPARE(lines.size() - startIdx - 1, 10);

    QStringList dataLines = lines.mid(startIdx + 1);
    QVERIFY2(dataLines[0].trimmed().startsWith("ellipsim.out"), qPrintable(dataLines[0]));
    QVERIFY2(dataLines[1].trimmed().startsWith("1"), qPrintable(dataLines[1]));

    // The 3 ellipsoid lines are the last 3 data lines, each with exactly 7
    // numeric tokens (no leading count token).
    for (int i = 0; i < 3; ++i) {
        QString line = dataLines[dataLines.size() - 3 + i];
        QStringList tokens = line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        // First non-numeric token onward is the "-label" comment; take only
        // the leading numeric run.
        QStringList numericTokens;
        for (const QString &t : tokens) {
            bool ok = false;
            t.toDouble(&ok);
            if (!ok) break;
            numericTokens << t;
        }
        QCOMPARE(numericTokens.size(), 7);
    }
    QCOMPARE(dataLines[dataLines.size() - 3].split(QRegularExpression("\\s+"), Qt::SkipEmptyParts)[0].toDouble(), 10.0);
    QCOMPARE(dataLines[dataLines.size() - 2].split(QRegularExpression("\\s+"), Qt::SkipEmptyParts)[0].toDouble(), 2.0);
    QCOMPARE(dataLines[dataLines.size() - 1].split(QRegularExpression("\\s+"), Qt::SkipEmptyParts)[0].toDouble(), 1.0);

    // Demonstrate (not just assert away) the documented readParFile
    // limitation: numEllipsoids is never written as a line, so on read-back
    // the generic RepeatGroup reader has no way to learn the count and
    // defaults to 0. This is the direct, expected consequence of the file
    // format having no real count field -- not a schema bug.
    QString readError;
    auto readBack = readParFile(*schema, path, &readError);
    QVERIFY2(readBack.has_value(), qPrintable(readError));
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("ellipsim.out"));
    QCOMPARE((*readBack)["targetProportion"].toDouble(), 0.25);
    QVariantList readEllipsoids = (*readBack)["ellipsoids"].toList();
    QCOMPARE(readEllipsoids.size(), 0);
}

void TestSchemaEllipsim::runsRealExecutableIfAvailable() {
    QString exePath = QString(WINGSLIB_GSLIB_REBORN_BIN_OPT_DIR) + "/ellipsim.exe";
    if (!QFile::exists(exePath))
        QSKIP("ellipsim.exe not found — skipping integration test");

    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/ellipsim.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // gslib2_opt/smoke_test/ellipsim.par is a genuinely working reference
    // (its companion ellipsim.out already exists alongside it from a prior
    // successful run).
    QString referencePar = WINGSLIB_GSLIB_SMOKE_DIR "/ellipsim.par";  // GW-ADAPT: reference files from third_party/gslib
    if (!QFile::exists(referencePar))
        QSKIP("No reference ellipsim.par found in gslib2_opt/smoke_test — skipping integration test");

    // "Strong" strategy (Task 6-9), adapted for this program's structural gap:
    // readParFile correctly recovers the 7 scalar fields via the normal Line
    // entries, but (as documented above and in schemas/ellipsim.json) cannot
    // recover the ellipsoid repeat group's count, since the real file has no
    // count line for it. So the 7 scalars come from readParFile against our
    // schema (proving the schema's field order/types match the real file),
    // and the ellipsoid lines are parsed manually here by reading to EOF --
    // exactly mirroring ellipsim.f's own do-while-not-EOF loop (label 2/3).
    QString readError;
    auto values = readParFile(*schema, referencePar, &readError);
    QVERIFY2(values.has_value(), qPrintable(readError));
    QCOMPARE((*values)["nx"].toInt(), 50);
    QCOMPARE((*values)["ny"].toInt(), 50);
    QCOMPARE((*values)["nz"].toInt(), 1);
    QCOMPARE((*values)["seed"].toInt(), 69069);
    QCOMPARE((*values)["targetProportion"].toDouble(), 0.25);

    QFile refFile(referencePar);
    QVERIFY(refFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QStringList refLines = QString::fromUtf8(refFile.readAll()).split('\n');
    refFile.close();
    int idx = 0;
    while (idx < refLines.size() && refLines[idx].left(4) != "STAR") ++idx;
    idx += 1 + 7; // STAR line, then the 7 scalar lines this schema already verified above
    QVariantList ellipsoids;
    for (; idx < refLines.size(); ++idx) {
        QString trimmed = refLines[idx].trimmed();
        if (trimmed.isEmpty()) continue;
        QStringList tok = refLines[idx].split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        if (tok.size() < 7) break;
        ellipsoids << QVariant(QVariantMap{
            {"radius1", tok[0].toDouble()}, {"radius2", tok[1].toDouble()}, {"radius3", tok[2].toDouble()},
            {"angle1", tok[3].toDouble()}, {"angle2", tok[4].toDouble()}, {"angle3", tok[5].toDouble()},
            {"weight", tok[6].toDouble()}
        });
    }
    QCOMPARE(ellipsoids.size(), 3);
    (*values)["ellipsoids"] = ellipsoids;
    (*values)["numEllipsoids"] = ellipsoids.size();

    // Gotcha #1: ellipsim.f reads outfl with a fixed read(lin,'(a40)') format
    // -- a hard 40-character limit. ellipsim has no other input files (it is
    // a pure simulation generator), so only outfile needs a short relative
    // name in the isolated work dir.
    (*values)["outfile"] = "ellipsim.out";

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    QString parPath = workDir.filePath("ellipsim.par");
    QVERIFY2(writeParFile(*schema, *values, parPath, &error), qPrintable(error));

    // Gotcha #3: ellipsim.f has no `call getarg(1,str)` (confirmed by reading
    // the source in full) -- it unconditionally does `read (*,'(a40)') str`
    // to get the .par filename, exactly like anneal.f, kb2d.f, rotcoord.f,
    // bicalib.f, and gam.f. Bypass ProcessRunner and use
    // QProcess::setStandardInputFile() directly.
    QFile stdinFile(workDir.filePath("stdin.txt"));
    QVERIFY(stdinFile.open(QIODevice::WriteOnly | QIODevice::Text));
    stdinFile.write("ellipsim.par\n");
    stdinFile.close();

    QProcess process;
    process.setWorkingDirectory(workDir.path());
    process.setStandardInputFile(workDir.filePath("stdin.txt"));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exePath, {});
    QVERIFY2(process.waitForFinished(30000), "ellipsim.exe did not exit within 30s");
    QString stdoutText = QString::fromUtf8(process.readAll());

    // Prove the schema/.par round-trip is correct: the real executable's own
    // "echo back what I read" diagnostics must show the values we wrote,
    // including that it found all 3 ellipsoid geometries with no count line.
    QVERIFY2(stdoutText.contains("number of realizations ="), qPrintable("Missing nsim echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("nx, xmn, and xsiz ="), qPrintable("Missing nx echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("random number seed ="), qPrintable("Missing seed echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("target proportion ="), qPrintable("Missing target proportion echo, got:\n" + stdoutText));
    QVERIFY2(stdoutText.contains("possible ellipsoid geometries"),
             qPrintable("Missing ellipsoid geometry count echo, got:\n" + stdoutText));
    QVERIFY2(!stdoutText.contains("ERROR"), qPrintable("ellipsim.exe reported an error:\n" + stdoutText));

    // Gotcha #2: GSLIB's error paths use a bare Fortran `stop`, which still
    // exits with code 0 -- exit code 0 alone never proves success. Assert on
    // the primary output artifact's existence (and non-triviality) instead.
    QVERIFY2(process.exitStatus() != QProcess::CrashExit,
             qPrintable("ellipsim.exe crashed, output:\n" + stdoutText));
    QVERIFY2(QFile::exists(workDir.filePath("ellipsim.out")),
             qPrintable("ellipsim.out was not created, output:\n" + stdoutText));
    QFileInfo outInfo(workDir.filePath("ellipsim.out"));
    QVERIFY2(outInfo.size() > 0, "ellipsim.out was created but is empty");
}

QTEST_MAIN(TestSchemaEllipsim)
#include "test_schema_ellipsim.moc"
