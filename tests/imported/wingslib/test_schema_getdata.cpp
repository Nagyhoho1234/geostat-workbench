#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaGetdata : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
};

void TestSchemaGetdata::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/getdata.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("getdata"));
    QCOMPARE(schema->executable, QStringLiteral("getdata"));
    QCOMPARE(schema->title, QStringLiteral("GETDATA"));
    QCOMPARE(schema->fields.size(), 7);
    QCOMPARE(schema->sequence.size(), 6);

    // No Fortran source for GETDATA is bundled anywhere under gslib2_opt
    // (checked both the exact program name and near-variants) so
    // p5a2.par lines 219-232 are the sole ground truth. Every entry is a
    // plain Line except the nwells-keyed "wells" repeat group.
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(lineCount, 5);
    QCOMPARE(repeatGroupCount, 1);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("sample.dat"));

    const ParameterField *icolwell = findField("icolwell");
    QVERIFY(icolwell);
    QCOMPARE(icolwell->type, FieldType::Int);
    QCOMPARE(icolwell->defaultValue.toInt(), 1);

    const ParameterField *icoldepth = findField("icoldepth");
    QVERIFY(icoldepth);
    QCOMPARE(icoldepth->type, FieldType::Int);
    QCOMPARE(icoldepth->defaultValue.toInt(), 4);

    const ParameterField *tmin = findField("tmin");
    QVERIFY(tmin);
    QCOMPARE(tmin->type, FieldType::Float);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);

    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmax);
    QCOMPARE(tmax->type, FieldType::Float);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    // Plan-wide convention: the primary output field must be named
    // "outfile" (Task 9 was rejected for violating this).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("getdata.out"));

    const ParameterField *nwells = findField("nwells");
    QVERIFY(nwells);
    QCOMPARE(nwells->type, FieldType::Int);
    QCOMPARE(nwells->defaultValue.toInt(), 5);

    // The repeat group: keyed off nwells, 5 itemFields (wellID plus the
    // four existing/restored top/base values), one physical line per well
    // (p5a2.par lines 228-232: "101 0.0 75.0 0.0 100.0 - well, existing
    // top/base, restored top/base").
    const SequenceEntry *wells = nullptr;
    for (const SequenceEntry &e : schema->sequence)
        if (e.kind == SequenceKind::RepeatGroup) wells = &e;
    QVERIFY(wells);
    QCOMPARE(wells->repeatGroupName, QStringLiteral("wells"));
    QCOMPARE(wells->countField, QStringLiteral("nwells"));
    QCOMPARE(wells->itemFields.size(), 5);
    QCOMPARE(wells->itemFields[0].name, QStringLiteral("wellID"));
    QCOMPARE(wells->itemFields[0].type, FieldType::Int);
    QCOMPARE(wells->itemFields[1].name, QStringLiteral("existTop"));
    QCOMPARE(wells->itemFields[1].type, FieldType::Float);
    QCOMPARE(wells->itemFields[2].name, QStringLiteral("existBase"));
    QCOMPARE(wells->itemFields[2].type, FieldType::Float);
    QCOMPARE(wells->itemFields[3].name, QStringLiteral("restTop"));
    QCOMPARE(wells->itemFields[3].type, FieldType::Float);
    QCOMPARE(wells->itemFields[4].name, QStringLiteral("restBase"));
    QCOMPARE(wells->itemFields[4].type, FieldType::Float);
    QCOMPARE(wells->itemLines.size(), 1);
    QCOMPARE(wells->itemLines[0].size(), 5);

    // The nwells line must immediately precede the wells repeat group.
    int nwellsIdx = -1, wellsIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        const SequenceEntry &e = schema->sequence[i];
        if (e.kind == SequenceKind::Line && e.lineFields.contains("nwells"))
            nwellsIdx = i;
        if (e.kind == SequenceKind::RepeatGroup && e.repeatGroupName == "wells")
            wellsIdx = i;
    }
    QVERIFY(nwellsIdx >= 0);
    QVERIFY(wellsIdx == nwellsIdx + 1);
}

void TestSchemaGetdata::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/getdata.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "wells_raw.dat";
    values["icolwell"] = 1;
    values["icoldepth"] = 4;
    values["tmin"] = -990.0;
    values["tmax"] = 1.0e21;
    values["outfile"] = "wells_restored.out";
    values["nwells"] = 4;

    QVariantList wells;
    wells << QVariantMap{{"wellID", 101}, {"existTop", 0.0}, {"existBase", 75.0}, {"restTop", 0.0}, {"restBase", 100.0}}
          << QVariantMap{{"wellID", 207}, {"existTop", 12.5}, {"existBase", 88.25}, {"restTop", 5.0}, {"restBase", 150.75}}
          << QVariantMap{{"wellID", 318}, {"existTop", -10.0}, {"existBase", 40.0}, {"restTop", -20.0}, {"restBase", 60.0}}
          << QVariantMap{{"wellID", 429}, {"existTop", 100.0}, {"existBase", 225.5}, {"restTop", 90.0}, {"restBase", 300.0}};
    values["wells"] = wells;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("getdata.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("wells_raw.dat"));
    QCOMPARE((*readBack)["icolwell"].toInt(), 1);
    QCOMPARE((*readBack)["icoldepth"].toInt(), 4);
    QCOMPARE((*readBack)["tmin"].toDouble(), -990.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("wells_restored.out"));
    QCOMPARE((*readBack)["nwells"].toInt(), 4);

    QVariantList readWells = (*readBack)["wells"].toList();
    QCOMPARE(readWells.size(), 4);
    struct Well { int wellID; double existTop, existBase, restTop, restBase; };
    const Well expected[4] = {
        {101, 0.0, 75.0, 0.0, 100.0},
        {207, 12.5, 88.25, 5.0, 150.75},
        {318, -10.0, 40.0, -20.0, 60.0},
        {429, 100.0, 225.5, 90.0, 300.0},
    };
    for (int i = 0; i < 4; ++i) {
        QVariantMap item = readWells[i].toMap();
        QCOMPARE(item["wellID"].toInt(), expected[i].wellID);
        QCOMPARE(item["existTop"].toDouble(), expected[i].existTop);
        QCOMPARE(item["existBase"].toDouble(), expected[i].existBase);
        QCOMPARE(item["restTop"].toDouble(), expected[i].restTop);
        QCOMPARE(item["restBase"].toDouble(), expected[i].restBase);
    }
}

QTEST_MAIN(TestSchemaGetdata)
#include "test_schema_getdata.moc"
