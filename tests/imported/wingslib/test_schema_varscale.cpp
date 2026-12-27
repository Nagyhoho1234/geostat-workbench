#include <QtTest/QtTest>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// VARSCALE has no ported Fortran source and no .exe anywhere under
// C:/Codename_EpicFury/gslib2_opt (verified: no varscale.f/.exe/.par of any
// kind exists there). This schema is derived solely from
// Statios/WinGslib/p5a2.par lines 986-993. That block shows "nst, nugget
// effect" as a real field (nst=2, c0=0.2 on line 988), immediately followed
// by nst=2 nested-structure blocks -- contradicting the task-48 brief's
// hypothesis of a fixed-2, non-count-driven pair of structure blocks. Per
// the brief's own fallback instruction ("If you find an actual count field
// you missed, prefer the real repeatGroup construct"), this is modeled as a
// genuine repeatGroup, structurally identical to GAMMABAR (schemas/gammabar.json)
// and VMODEL (schemas/vmodel.json): two physical lines per structure
// (it/cc/ang1/ang2/ang3 then a_hmax/a_hmin/a_vert).
class TestSchemaVarscale : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
};

void TestSchemaVarscale::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/varscale.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("varscale"));
    QCOMPARE(schema->executable, QStringLiteral("varscale"));
    QCOMPARE(schema->title, QStringLiteral("VARSCALE"));
    QCOMPARE(schema->fields.size(), 9);
    QCOMPARE(schema->sequence.size(), 5);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *xsizein = findField("xsizein");
    QVERIFY(xsizein);
    QCOMPARE(xsizein->type, FieldType::Float);
    QCOMPARE(xsizein->defaultValue.toDouble(), 1.0);

    const ParameterField *ysizein = findField("ysizein");
    QVERIFY(ysizein);
    QCOMPARE(ysizein->type, FieldType::Float);
    QCOMPARE(ysizein->defaultValue.toDouble(), 1.0);

    const ParameterField *zsizein = findField("zsizein");
    QVERIFY(zsizein);
    QCOMPARE(zsizein->type, FieldType::Float);
    QCOMPARE(zsizein->defaultValue.toDouble(), 1.0);

    const ParameterField *xsizeout = findField("xsizeout");
    QVERIFY(xsizeout);
    QCOMPARE(xsizeout->type, FieldType::Float);
    QCOMPARE(xsizeout->defaultValue.toDouble(), 10.0);

    const ParameterField *ysizeout = findField("ysizeout");
    QVERIFY(ysizeout);
    QCOMPARE(ysizeout->type, FieldType::Float);
    QCOMPARE(ysizeout->defaultValue.toDouble(), 10.0);

    const ParameterField *zsizeout = findField("zsizeout");
    QVERIFY(zsizeout);
    QCOMPARE(zsizeout->type, FieldType::Float);
    QCOMPARE(zsizeout->defaultValue.toDouble(), 10.0);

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
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("varscale.wgv"));

    // Exactly one repeat group: "structures", keyed off nst, TWO physical
    // lines per item (it/cc/ang1/ang2/ang3 then a_hmax/a_hmin/a_vert) --
    // matches p5a2.par lines 989-992 exactly (nst=2 shown on line 988).
    const SequenceEntry *structures = nullptr;
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) { ++repeatGroupCount; structures = &e; }
    }
    QCOMPARE(lineCount, 4);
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

    // Defaults for structure items sourced from p5a2.par line 989/990 (the
    // first of the two structures shown there: it=1,cc=0.4,ang1=ang2=ang3=0,
    // a_hmax=a_hmin=a_vert=15.0; the second structure on lines 991-992 has
    // identical it/cc/angles but differing ranges of 25.0 -- the schema's
    // single itemFields default set only represents one template, matching
    // the first occurrence).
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

    // Order: input size line, output size line, nst/c0 line, structures
    // group, outfile line -- outfile trails the structures in p5a2.par
    // (line 993), matching GAMMABAR's shape.
    QCOMPARE(schema->sequence[0].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"xsizein", "ysizein", "zsizein"}));
    QCOMPARE(schema->sequence[1].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[1].lineFields, (QVector<QString>{"xsizeout", "ysizeout", "zsizeout"}));
    QCOMPARE(schema->sequence[2].kind, SequenceKind::Line);
    QCOMPARE(schema->sequence[2].lineFields, (QVector<QString>{"nst", "c0"}));
    QCOMPARE(schema->sequence[3].kind, SequenceKind::RepeatGroup);
    QCOMPARE(schema->sequence[3].repeatGroupName, QStringLiteral("structures"));

    // The plan-wide convention that the primary output field must be named
    // "outfile" (not "outfl" or "varscale_out").
    bool foundOutfileLine = false;
    for (const auto &entry : schema->sequence) {
        if (entry.kind == SequenceKind::Line && entry.lineFields.contains("outfile"))
            foundOutfileLine = true;
    }
    QVERIFY(foundOutfileLine);
}

void TestSchemaVarscale::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/varscale.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["xsizein"] = 2.0;
    values["ysizein"] = 2.5;
    values["zsizein"] = 3.0;
    values["xsizeout"] = 20.0;
    values["ysizeout"] = 22.5;
    values["zsizeout"] = 30.0;
    values["nst"] = 2;
    values["c0"] = 0.2;
    values["outfile"] = "myvarscale.wgv";

    // Two structures with distinct ranges, matching p5a2.par's own demo
    // data shape (15.0/15.0/15.0 then 25.0/25.0/25.0), to genuinely
    // exercise the repeat group with realistic per-item values.
    QVariantList structures;
    structures << QVariantMap{{"it", 1}, {"cc", 0.4}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 15.0}, {"aa1", 15.0}, {"aa2", 15.0}}
               << QVariantMap{{"it", 1}, {"cc", 0.4}, {"ang1", 0.0}, {"ang2", 0.0}, {"ang3", 0.0},
                               {"aa", 25.0}, {"aa1", 25.0}, {"aa2", 25.0}};
    values["structures"] = structures;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("varscale.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["xsizein"].toDouble(), 2.0);
    QCOMPARE((*readBack)["ysizein"].toDouble(), 2.5);
    QCOMPARE((*readBack)["zsizein"].toDouble(), 3.0);
    QCOMPARE((*readBack)["xsizeout"].toDouble(), 20.0);
    QCOMPARE((*readBack)["ysizeout"].toDouble(), 22.5);
    QCOMPARE((*readBack)["zsizeout"].toDouble(), 30.0);
    QCOMPARE((*readBack)["nst"].toInt(), 2);
    QCOMPARE((*readBack)["c0"].toDouble(), 0.2);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("myvarscale.wgv"));

    QVariantList readStructures = (*readBack)["structures"].toList();
    QCOMPARE(readStructures.size(), 2);
    struct St { int it; double cc, ang1, ang2, ang3, aa, aa1, aa2; };
    const St expected[2] = {
        {1, 0.4, 0.0, 0.0, 0.0, 15.0, 15.0, 15.0},
        {1, 0.4, 0.0, 0.0, 0.0, 25.0, 25.0, 25.0},
    };
    for (int i = 0; i < 2; ++i) {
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

QTEST_MAIN(TestSchemaVarscale)
#include "test_schema_varscale.moc"
