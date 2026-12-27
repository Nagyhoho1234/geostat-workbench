#include <QtTest/QtTest>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// GAMMABAR has no ported Fortran source and no .exe anywhere under
// C:/Codename_EpicFury/gslib2_opt (verified: only gam/gamv/xgam exist there,
// no gammabar.f/.exe/.par of any kind). The brief for this program
// explicitly calls for "Schema + round-trip test only, no process-execution
// test" -- unlike the LOCMAP sibling task, which discovered its assumed
// "no backend" premise was wrong, GAMMABAR's absence is confirmed here.
// This schema is derived solely from Statios/WinGslib/p5a2.par lines
// 963-972 (the GAMMABAR block, which uses '\' as its comment marker instead
// of '-' -- no effect on the schema, just human-readable labels), and
// cross-checked structurally against schemas/vmodel.json, whose nst-keyed
// repeat group reads the identical two-physical-lines-per-structure shape
// (it/cc/ang1/ang2/ang3 then a_hmax/a_hmin/a_vert) from vmodel.f's own
// verified Fortran source.
class TestSchemaGammabar : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
};

void TestSchemaGammabar::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gammabar.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("gammabar"));
    QCOMPARE(schema->executable, QStringLiteral("gammabar"));
    QCOMPARE(schema->title, QStringLiteral("GAMMABAR"));
    QCOMPARE(schema->fields.size(), 6);
    QCOMPARE(schema->sequence.size(), 4);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *xsiz = findField("xsiz");
    QVERIFY(xsiz);
    QCOMPARE(xsiz->type, FieldType::Float);
    QCOMPARE(xsiz->defaultValue.toDouble(), 10.0);

    const ParameterField *ysiz = findField("ysiz");
    QVERIFY(ysiz);
    QCOMPARE(ysiz->type, FieldType::Float);
    QCOMPARE(ysiz->defaultValue.toDouble(), 10.0);

    const ParameterField *zsiz = findField("zsiz");
    QVERIFY(zsiz);
    QCOMPARE(zsiz->type, FieldType::Float);
    QCOMPARE(zsiz->defaultValue.toDouble(), 10.0);

    const ParameterField *nst = findField("nst");
    QVERIFY(nst);
    QCOMPARE(nst->type, FieldType::Int);
    QCOMPARE(nst->defaultValue.toInt(), 2);

    const ParameterField *c0 = findField("c0");
    QVERIFY(c0);
    QCOMPARE(c0->type, FieldType::Float);
    QCOMPARE(c0->defaultValue.toDouble(), 0.2);

    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("gammabar.out"));

    // Exactly one repeat group: "structures", keyed off nst, TWO physical
    // lines per item (it/cc/ang1/ang2/ang3 then a_hmax/a_hmin/a_vert) --
    // matches p5a2.par lines 968-971 exactly (nst=2 shown there).
    const SequenceEntry *structures = nullptr;
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) { ++repeatGroupCount; structures = &e; }
    }
    QCOMPARE(lineCount, 3);
    QCOMPARE(repeatGroupCount, 1);
    QVERIFY(structures);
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
    QCOMPARE(structures->itemLines.size(), 2);
    QCOMPARE(structures->itemLines[0].size(), 5);
    QCOMPARE(structures->itemLines[1].size(), 3);

    // Defaults for structure items sourced from p5a2.par lines 968-971
    // (both nested structures share identical values there).
    for (const ParameterField &f : structures->itemFields) {
        if (f.name == "it") QCOMPARE(f.defaultValue.toInt(), 1);
        if (f.name == "cc") QCOMPARE(f.defaultValue.toDouble(), 0.4);
        if (f.name == "ang1") QCOMPARE(f.defaultValue.toDouble(), 0.0);
        if (f.name == "ang2") QCOMPARE(f.defaultValue.toDouble(), 0.0);
        if (f.name == "ang3") QCOMPARE(f.defaultValue.toDouble(), 0.0);
        if (f.name == "aa") QCOMPARE(f.defaultValue.toDouble(), 15.0);
        if (f.name == "aa1") QCOMPARE(f.defaultValue.toDouble(), 15.0);
        if (f.name == "aa2") QCOMPARE(f.defaultValue.toDouble(), 15.0);
    }

    // Order: block size line, nst/c0 line, structures group, outfile line
    // -- outfile trails the structures in p5a2.par (line 972), unlike most
    // other GSLIB programs where the output file leads.
    QCOMPARE(schema->sequence[0].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"xsiz", "ysiz", "zsiz"}));
    QCOMPARE(schema->sequence[1].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[1].lineFields, (QVector<QString>{"nst", "c0"}));
    QCOMPARE(schema->sequence[2].kind, SequenceKind::RepeatGroup);
    QCOMPARE(schema->sequence[2].repeatGroupName, QStringLiteral("structures"));
    QCOMPARE(schema->sequence[3].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[3].lineFields, (QVector<QString>{"outfile"}));
}

void TestSchemaGammabar::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/gammabar.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["xsiz"] = 25.0;
    values["ysiz"] = 12.5;
    values["zsiz"] = 3.0;
    values["nst"] = 3;
    values["c0"] = 0.1;
    values["outfile"] = "mybar.out";

    // nst=3, non-trivial and distinct from the schema's own defaults (which
    // model nst=2), to genuinely exercise the repeat group rather than
    // merely echo the defaults back.
    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.3}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 20.0}, {"aa1", 10.0}, {"aa2", 5.0}}
               << QVariantMap{{"it", 2}, {"cc", 0.35}, {"ang1", 30.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 40.0}, {"aa1", 20.0}, {"aa2", 10.0}}
               << QVariantMap{{"it", 3}, {"cc", 0.25}, {"ang1", 60.0}, {"ang2", 15.0}, {"ang3", 0.0},
                               {"aa", 80.0}, {"aa1", 30.0}, {"aa2", 15.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("gammabar.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["xsiz"].toDouble(), 25.0);
    QCOMPARE((*readBack)["ysiz"].toDouble(), 12.5);
    QCOMPARE((*readBack)["zsiz"].toDouble(), 3.0);
    QCOMPARE((*readBack)["nst"].toInt(), 3);
    QCOMPARE((*readBack)["c0"].toDouble(), 0.1);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("mybar.out"));

    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 3);
    struct St { int it; double cc, ang1, ang2, ang3, aa, aa1, aa2; };
    const St expected[3] = {
        {1, 0.3, 0.0, 0.0, 0.0, 20.0, 10.0, 5.0},
        {2, 0.35, 30.0, 0.0, 0.0, 40.0, 20.0, 10.0},
        {3, 0.25, 60.0, 15.0, 0.0, 80.0, 30.0, 15.0},
    };
    for (int i = 0; i < 3; ++i) {
        QVariantMap item = readStructures[i].toMap();
        QCOMPARE(item["it"].toInt(), expected[i].it);
        QCOMPARE(item["cc"].toDouble(), expected[i].cc);
        QCOMPARE(item["ang1"].toDouble(), expected[i].ang1);
        QCOMPARE(item["ang2"].toDouble(), expected[i].ang2);
        QCOMPARE(item["ang3"].toDouble(), expected[i].ang3);
        QCOMPARE(item["aa"].toDouble(), expected[i].aa);
        QCOMPARE(item["aa1"].toDouble(), expected[i].aa1);
        QCOMPARE(item["aa2"].toDouble(), expected[i].aa2);
    }
}

QTEST_MAIN(TestSchemaGammabar)
#include "test_schema_gammabar.moc"
