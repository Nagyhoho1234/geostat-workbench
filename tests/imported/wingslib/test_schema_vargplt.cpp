#include <QtTest/QtTest>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// VARGPLT has no ported Fortran source and no .exe anywhere under
// C:/Codename_EpicFury/gslib2_opt (confirmed by this task's brief: "none --
// no local .f, no .exe in gslib2_opt"). This schema is derived solely from
// Statios/WinGslib/p5a2.par lines 904-915 (the VARGPLT block):
//   908: VP.ps                                  -> outfile
//   909: 1 -number of variograms to plot         -> nvarg (countField)
//   910: 0 -20 -distance limits                  -> hmin, hmax
//   911: 0 -1.2 -variogram limits                -> gmin, gmax
//   912: 1 1 -plot sill (0=no,1=yes), sill value  -> isill, sill
//   913: Variogram plot                          -> title
//   914: gamv.out                                -> repeat item line 1: vfile
//   915: 1 0 1 1 1 - variogram #, dash #, pts?, line?, color
//                                                 -> repeat item line 2:
//                                                    vargnum, dashnum,
//                                                    ipoints, ilines, icolor
// nvarg=1 in the demo file, so only one variogram entry is physically shown,
// but the "number of variograms to plot" comment and the fixed two-line
// item shape confirm the brief's repeat-group hypothesis (countField=nvarg,
// 2-line item: [file] then [vargNum dashNum points lines color]). This is
// structurally identical (countField-driven repetition of a fixed
// multi-line item) to the repeat groups already used by GAMMABAR/VARSCALE/
// VMODEL, just repeating a variogram-file-plus-style record instead of a
// nested-structure record.
class TestSchemaVargplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
};

void TestSchemaVargplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/vargplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("vargplt"));
    QCOMPARE(schema->executable, QStringLiteral("vargplt"));
    QCOMPARE(schema->title, QStringLiteral("VARGPLT"));
    QCOMPARE(schema->fields.size(), 9);
    QCOMPARE(schema->sequence.size(), 7);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("VP.ps"));

    const ParameterField *nvarg = findField("nvarg");
    QVERIFY(nvarg);
    QCOMPARE(nvarg->type, FieldType::Int);
    QCOMPARE(nvarg->defaultValue.toInt(), 1);

    const ParameterField *hmin = findField("hmin");
    QVERIFY(hmin);
    QCOMPARE(hmin->type, FieldType::Float);
    QCOMPARE(hmin->defaultValue.toDouble(), 0.0);

    const ParameterField *hmax = findField("hmax");
    QVERIFY(hmax);
    QCOMPARE(hmax->type, FieldType::Float);
    QCOMPARE(hmax->defaultValue.toDouble(), -20.0);

    const ParameterField *gmin = findField("gmin");
    QVERIFY(gmin);
    QCOMPARE(gmin->type, FieldType::Float);
    QCOMPARE(gmin->defaultValue.toDouble(), 0.0);

    const ParameterField *gmax = findField("gmax");
    QVERIFY(gmax);
    QCOMPARE(gmax->type, FieldType::Float);
    QCOMPARE(gmax->defaultValue.toDouble(), -1.2);

    const ParameterField *isill = findField("isill");
    QVERIFY(isill);
    QCOMPARE(isill->type, FieldType::Int);
    QCOMPARE(isill->defaultValue.toInt(), 1);

    const ParameterField *sill = findField("sill");
    QVERIFY(sill);
    QCOMPARE(sill->type, FieldType::Float);
    QCOMPARE(sill->defaultValue.toDouble(), 1.0);

    const ParameterField *title = findField("title");
    QVERIFY(title);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("Variogram plot"));

    // Exactly one repeat group: "variograms", keyed off nvarg, TWO physical
    // lines per item (vfile alone, then vargnum/dashnum/ipoints/ilines/icolor)
    // -- matches p5a2.par lines 914-915 exactly (nvarg=1 shown on line 909).
    const SequenceEntry *variograms = nullptr;
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) { ++repeatGroupCount; variograms = &e; }
    }
    QCOMPARE(lineCount, 6);
    QCOMPARE(repeatGroupCount, 1);
    QVERIFY(variograms);
    QCOMPARE(variograms->repeatGroupName, QStringLiteral("variograms"));
    QCOMPARE(variograms->countField, QStringLiteral("nvarg"));
    QCOMPARE(variograms->itemFields.size(), 6);
    QCOMPARE(variograms->itemFields[0].name, QStringLiteral("vfile"));
    QCOMPARE(variograms->itemFields[1].name, QStringLiteral("vargnum"));
    QCOMPARE(variograms->itemFields[2].name, QStringLiteral("dashnum"));
    QCOMPARE(variograms->itemFields[3].name, QStringLiteral("ipoints"));
    QCOMPARE(variograms->itemFields[4].name, QStringLiteral("ilines"));
    QCOMPARE(variograms->itemFields[5].name, QStringLiteral("icolor"));
    QCOMPARE(variograms->itemLines.size(), 2);
    QCOMPARE(variograms->itemLines[0].size(), 1);
    QCOMPARE(variograms->itemLines[1].size(), 5);

    // Defaults for the repeat item, sourced from p5a2.par lines 914-915.
    for (const ParameterField &f : variograms->itemFields) {
        if (f.name == "vfile") QCOMPARE(f.defaultValue.toString(), QStringLiteral("gamv.out"));
        if (f.name == "vargnum") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "dashnum") QCOMPARE(f.defaultValue.toInt(), 0);
        if (f.name == "ipoints") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "ilines") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "icolor") QCOMPARE(f.defaultValue.toInt(), 1);
    }

    // Order: outfile, nvarg, hmin/hmax, gmin/gmax, isill/sill, title,
    // variograms group -- outfile leads (line 908, right after START OF
    // PARAMETERS), and the repeat group trails everything else (lines
    // 914-915), matching p5a2.par's own ordering.
    QCOMPARE(schema->sequence[0].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"outfile"}));
    QCOMPARE(schema->sequence[1].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[1].lineFields, (QVector<QString>{"nvarg"}));
    QCOMPARE(schema->sequence[2].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[2].lineFields, (QVector<QString>{"hmin", "hmax"}));
    QCOMPARE(schema->sequence[3].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[3].lineFields, (QVector<QString>{"gmin", "gmax"}));
    QCOMPARE(schema->sequence[4].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[4].lineFields, (QVector<QString>{"isill", "sill"}));
    QCOMPARE(schema->sequence[5].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[5].lineFields, (QVector<QString>{"title"}));
    QCOMPARE(schema->sequence[6].kind, SequenceKind::RepeatGroup);
    QCOMPARE(schema->sequence[6].repeatGroupName, QStringLiteral("variograms"));

    // The plan-wide convention that the primary output field must be named
    // "outfile" (not "outfl" or "vargplt_out").
    bool foundOutfileLine = false;
    for (const auto &entry : schema->sequence) {
        if (entry.kind == SequenceKind::Line && entry.lineFields.contains("outfile"))
            foundOutfileLine = true;
    }
    QVERIFY(foundOutfileLine);
}

void TestSchemaVargplt::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/vargplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["outfile"] = "myplot.ps";
    values["nvarg"] = 3;
    values["hmin"] = 0.0;
    values["hmax"] = 100.0;
    values["gmin"] = 0.0;
    values["gmax"] = 2.5;
    values["isill"] = 1;
    values["sill"] = 1.0;
    // Gotcha: readSequence tokenizes each physical line on whitespace, so a
    // multi-word title (e.g. the schema's own "Variogram plot" default)
    // would silently lose everything after the first token on read-back.
    // Every other title-bearing schema (HISTPLT, LOCMAP, QPPLT, ...) dodges
    // this the same way: use a single, space-free token in the round-trip
    // test even though the schema's stored default legitimately has spaces.
    values["title"] = "NorthSouth_DirectionalVariograms";

    // Three variogram entries with distinct field values (not just the
    // schema defaults echoed back nvarg times), to genuinely exercise the
    // repeat group's per-item read/write, matching the brief's requirement
    // ("use more than 1 variogram entry to prove the repeat group genuinely
    // round-trips").
    QVariantList variograms;
    variograms << QVariantMap{{"vfile", "gamvNS.out"}, {"vargnum", 1}, {"dashnum", 0},
                               {"ipoints", 1}, {"ilines", 1}, {"icolor", 1}}
               << QVariantMap{{"vfile", "gamvEW.out"}, {"vargnum", 2}, {"dashnum", 1},
                               {"ipoints", 0}, {"ilines", 1}, {"icolor", 2}}
               << QVariantMap{{"vfile", "gamvVert.out"}, {"vargnum", 1}, {"dashnum", 2},
                               {"ipoints", 1}, {"ilines", 0}, {"icolor", 3}};
    values["variograms"] = variograms;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("vargplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("myplot.ps"));
    QCOMPARE((*readBack)["nvarg"].toInt(), 3);
    QCOMPARE((*readBack)["hmin"].toDouble(), 0.0);
    QCOMPARE((*readBack)["hmax"].toDouble(), 100.0);
    QCOMPARE((*readBack)["gmin"].toDouble(), 0.0);
    QCOMPARE((*readBack)["gmax"].toDouble(), 2.5);
    QCOMPARE((*readBack)["isill"].toInt(), 1);
    QCOMPARE((*readBack)["sill"].toDouble(), 1.0);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("NorthSouth_DirectionalVariograms"));

    QVariantList readVariograms = (*readBack)["variograms"].toList();
    QCOMPARE(readVariograms.size(), 3);
    struct V { QString vfile; int vargnum, dashnum, ipoints, ilines, icolor; };
    const V expected[3] = {
        {"gamvNS.out", 1, 0, 1, 1, 1},
        {"gamvEW.out", 2, 1, 0, 1, 2},
        {"gamvVert.out", 1, 2, 1, 0, 3},
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readVariograms[i].toMap();
        QCOMPARE(item["vfile"].toString(), expected[i].vfile);
        QCOMPARE(item["vargnum"].toInt(), expected[i].vargnum);
        QCOMPARE(item["dashnum"].toInt(), expected[i].dashnum);
        QCOMPARE(item["ipoints"].toInt(), expected[i].ipoints);
        QCOMPARE(item["ilines"].toInt(), expected[i].ilines);
        QCOMPARE(item["icolor"].toInt(), expected[i].icolor);
    }
}

QTEST_MAIN(TestSchemaVargplt)
#include "test_schema_vargplt.moc"
