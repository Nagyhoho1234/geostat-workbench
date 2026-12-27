#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestSchemaMaps : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsParallelCountedListsAndWeightMatrix();
};

void TestSchemaMaps::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/maps.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("maps"));
    QCOMPARE(schema->executable, QStringLiteral("maps"));
    QCOMPARE(schema->title, QStringLiteral("MAPS"));

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    // The primary output field must be named "outfile" (plan-wide rule).
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile != nullptr);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("maps.dat"));

    // Defaults sourced verbatim from Statios/WinGslib/p5a2.par lines 1027-1046.
    const ParameterField *infile = findField("infile");
    QVERIFY(infile != nullptr);
    QCOMPARE(infile->type, FieldType::FilePath);
    QCOMPARE(infile->defaultValue.toString(), QStringLiteral("SIS.dat"));

    struct { QString name; double expected; } gridFields[] = {
        {"nx", 335}, {"xmin", -159500.0}, {"xsize", 1000.0},
        {"ny", 215}, {"ymin", -109500.0}, {"ysize", 1000.0},
        {"nz", 1},   {"zmin", 0.0},       {"zsize", 1.0},
    };
    for (const auto &gf : gridFields) {
        const ParameterField *f = findField(gf.name);
        QVERIFY2(f != nullptr, qPrintable(gf.name));
        QCOMPARE(f->defaultValue.toDouble(), gf.expected);
    }

    const ParameterField *nreal = findField("nreal");
    QVERIFY(nreal != nullptr);
    QCOMPARE(nreal->defaultValue.toInt(), 1);

    const ParameterField *ncat = findField("ncat");
    QVERIFY(ncat != nullptr);
    QCOMPARE(ncat->type, FieldType::Int);
    QCOMPARE(ncat->defaultValue.toInt(), 2);

    const ParameterField *condfl = findField("condfl");
    QVERIFY(condfl != nullptr);
    QCOMPARE(condfl->type, FieldType::FilePath);
    QCOMPARE(condfl->defaultValue.toString(), QStringLiteral("Ind.dat"));

    struct { QString name; int expected; } condCols[] = {
        {"icolx", 2}, {"icoly", 3}, {"icolz", 0}, {"icolcat", 5},
    };
    for (const auto &cc : condCols) {
        const ParameterField *f = findField(cc.name);
        QVERIFY2(f != nullptr, qPrintable(cc.name));
        QCOMPARE(f->defaultValue.toInt(), cc.expected);
    }

    const ParameterField *condwt = findField("condwt");
    QVERIFY(condwt != nullptr);
    QCOMPARE(condwt->defaultValue.toDouble(), 4.0);

    const ParameterField *niter = findField("niter");
    QVERIFY(niter != nullptr);
    QCOMPARE(niter->defaultValue.toInt(), 1);

    struct { QString name; int expected; } windowFields[] = {
        {"nwx", 5}, {"nwy", 5}, {"nwz", 1},
    };
    for (const auto &wf : windowFields) {
        const ParameterField *f = findField(wf.name);
        QVERIFY2(f != nullptr, qPrintable(wf.name));
        QCOMPARE(f->defaultValue.toInt(), wf.expected);
    }

    // The fixed 5x5 smoothing-window weight matrix (p5a2.par lines 1042-1046).
    struct { QString name; double expected; } matrixFields[] = {
        {"wp2_1", 1.0}, {"wp2_2", 1.0}, {"wp2_3", 1.0}, {"wp2_4", 1.0}, {"wp2_5", 1.0},
        {"wp1_1", 1.0}, {"wp1_2", 2.0}, {"wp1_3", 3.0}, {"wp1_4", 2.0}, {"wp1_5", 1.0},
        {"w0_1", 1.0},  {"w0_2", 3.0},  {"w0_3", 5.0},  {"w0_4", 3.0},  {"w0_5", 1.0},
        {"wm1_1", 1.0}, {"wm1_2", 2.0}, {"wm1_3", 3.0}, {"wm1_4", 2.0}, {"wm1_5", 1.0},
        {"wm2_1", 1.0}, {"wm2_2", 1.0}, {"wm2_3", 1.0}, {"wm2_4", 1.0}, {"wm2_5", 1.0},
    };
    for (const auto &mf : matrixFields) {
        const ParameterField *f = findField(mf.name);
        QVERIFY2(f != nullptr, qPrintable(mf.name));
        QCOMPARE(f->type, FieldType::Float);
        QCOMPARE(f->defaultValue.toDouble(), mf.expected);
    }

    // Sequence shape: three parallel countedList entries (categories,
    // targetProportions, targetFactors) all sharing the same countField
    // ("ncat"), plus 5 fixed "line" entries of 5 fields each for the weight
    // matrix (not a repeatGroup — the matrix is modeled as fixed 5x5, per
    // Task 52 brief instruction, since the only reference file gives no
    // evidence the dimensions genuinely vary with nwx/nwy).
    int countedListCount = 0, repeatGroupCount = 0, lineCount = 0;
    QVector<const SequenceEntry *> countedLists;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::CountedList) { ++countedListCount; countedLists.append(&e); }
        else if (e.kind == SequenceKind::RepeatGroup) ++repeatGroupCount;
    }
    QCOMPARE(countedListCount, 3);
    QCOMPARE(repeatGroupCount, 0);

    QCOMPARE(countedLists.size(), 3);
    QCOMPARE(countedLists[0]->countedListName, QStringLiteral("categories"));
    QCOMPARE(countedLists[0]->itemType, FieldType::Int);
    QCOMPARE(countedLists[1]->countedListName, QStringLiteral("targetProportions"));
    QCOMPARE(countedLists[1]->itemType, FieldType::Float);
    QCOMPARE(countedLists[2]->countedListName, QStringLiteral("targetFactors"));
    QCOMPARE(countedLists[2]->itemType, FieldType::Float);
    for (const SequenceEntry *e : countedLists)
        QCOMPARE(e->countField, QStringLiteral("ncat"));

    // Weight matrix: 5 fixed "line" entries of 5 Float fields each,
    // immediately after the "size of smoothing window W" line.
    int weightLineIdx = -1;
    for (int i = 0; i < schema->sequence.size(); ++i) {
        if (schema->sequence[i].kind == SequenceKind::Line &&
            schema->sequence[i].lineFields.size() == 3 &&
            schema->sequence[i].lineFields[0] == "nwx") {
            weightLineIdx = i;
            break;
        }
    }
    QVERIFY2(weightLineIdx >= 0, "Could not locate the smoothing-window-size line");
    QVERIFY(weightLineIdx + 5 < schema->sequence.size());
    QVector<QVector<QString>> expectedRows = {
        {"wp2_1", "wp2_2", "wp2_3", "wp2_4", "wp2_5"},
        {"wp1_1", "wp1_2", "wp1_3", "wp1_4", "wp1_5"},
        {"w0_1", "w0_2", "w0_3", "w0_4", "w0_5"},
        {"wm1_1", "wm1_2", "wm1_3", "wm1_4", "wm1_5"},
        {"wm2_1", "wm2_2", "wm2_3", "wm2_4", "wm2_5"},
    };
    for (int r = 0; r < 5; ++r) {
        const SequenceEntry &row = schema->sequence[weightLineIdx + 1 + r];
        QCOMPARE(row.kind, SequenceKind::Line);
        QCOMPARE(row.lineFields, expectedRows[r]);
    }
}

void TestSchemaMaps::roundTripsParallelCountedListsAndWeightMatrix() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/maps.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["infile"] = "SIS.dat";
    values["outfile"] = "maps.dat";
    values["nx"] = 335; values["xmin"] = -159500.0; values["xsize"] = 1000.0;
    values["ny"] = 215; values["ymin"] = -109500.0; values["ysize"] = 1000.0;
    values["nz"] = 1;   values["zmin"] = 0.0;       values["zsize"] = 1.0;
    values["nreal"] = 1;

    // count > 1, exercising all three parallel counted lists sharing the
    // same countField ("ncat") — the crux of this task.
    values["ncat"] = 3;
    values["categories"] = QVariantList{0, 1, 2};
    values["targetProportions"] = QVariantList{0.2, 0.3, 0.5};
    values["targetFactors"] = QVariantList{1.0, 1.5, 0.8};

    values["condfl"] = "Ind.dat";
    values["icolx"] = 2; values["icoly"] = 3; values["icolz"] = 0; values["icolcat"] = 5;
    values["condwt"] = 4.0;
    values["niter"] = 1;
    values["nwx"] = 5; values["nwy"] = 5; values["nwz"] = 1;

    values["wp2_1"] = 1.0; values["wp2_2"] = 1.0; values["wp2_3"] = 1.0; values["wp2_4"] = 1.0; values["wp2_5"] = 1.0;
    values["wp1_1"] = 1.0; values["wp1_2"] = 2.0; values["wp1_3"] = 3.0; values["wp1_4"] = 2.0; values["wp1_5"] = 1.0;
    values["w0_1"] = 1.0;  values["w0_2"] = 3.0;  values["w0_3"] = 5.0;  values["w0_4"] = 3.0;  values["w0_5"] = 1.0;
    values["wm1_1"] = 1.0; values["wm1_2"] = 2.0; values["wm1_3"] = 3.0; values["wm1_4"] = 2.0; values["wm1_5"] = 1.0;
    values["wm2_1"] = 1.0; values["wm2_2"] = 1.0; values["wm2_3"] = 1.0; values["wm2_4"] = 1.0; values["wm2_5"] = 1.0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("maps.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["infile"].toString(), QStringLiteral("SIS.dat"));
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("maps.dat"));
    QCOMPARE((*readBack)["nx"].toInt(), 335);
    QCOMPARE((*readBack)["xmin"].toDouble(), -159500.0);
    QCOMPARE((*readBack)["xsize"].toDouble(), 1000.0);
    QCOMPARE((*readBack)["ny"].toInt(), 215);
    QCOMPARE((*readBack)["nz"].toInt(), 1);
    QCOMPARE((*readBack)["nreal"].toInt(), 1);

    QCOMPARE((*readBack)["ncat"].toInt(), 3);

    QVariantList readCategories = (*readBack)["categories"].toList();
    QCOMPARE(readCategories.size(), 3);
    QCOMPARE(readCategories[0].toInt(), 0);
    QCOMPARE(readCategories[1].toInt(), 1);
    QCOMPARE(readCategories[2].toInt(), 2);

    QVariantList readProportions = (*readBack)["targetProportions"].toList();
    QCOMPARE(readProportions.size(), 3);
    QCOMPARE(readProportions[0].toDouble(), 0.2);
    QCOMPARE(readProportions[1].toDouble(), 0.3);
    QCOMPARE(readProportions[2].toDouble(), 0.5);

    QVariantList readFactors = (*readBack)["targetFactors"].toList();
    QCOMPARE(readFactors.size(), 3);
    QCOMPARE(readFactors[0].toDouble(), 1.0);
    QCOMPARE(readFactors[1].toDouble(), 1.5);
    QCOMPARE(readFactors[2].toDouble(), 0.8);

    QCOMPARE((*readBack)["condfl"].toString(), QStringLiteral("Ind.dat"));
    QCOMPARE((*readBack)["icolx"].toInt(), 2);
    QCOMPARE((*readBack)["icoly"].toInt(), 3);
    QCOMPARE((*readBack)["icolz"].toInt(), 0);
    QCOMPARE((*readBack)["icolcat"].toInt(), 5);
    QCOMPARE((*readBack)["condwt"].toDouble(), 4.0);
    QCOMPARE((*readBack)["niter"].toInt(), 1);
    QCOMPARE((*readBack)["nwx"].toInt(), 5);
    QCOMPARE((*readBack)["nwy"].toInt(), 5);
    QCOMPARE((*readBack)["nwz"].toInt(), 1);

    QCOMPARE((*readBack)["wp2_3"].toDouble(), 1.0);
    QCOMPARE((*readBack)["wp1_3"].toDouble(), 3.0);
    QCOMPARE((*readBack)["w0_1"].toDouble(), 1.0);
    QCOMPARE((*readBack)["w0_3"].toDouble(), 5.0);
    QCOMPARE((*readBack)["w0_5"].toDouble(), 1.0);
    QCOMPARE((*readBack)["wm1_3"].toDouble(), 3.0);
    QCOMPARE((*readBack)["wm2_3"].toDouble(), 1.0);
}

QTEST_MAIN(TestSchemaMaps)
#include "test_schema_maps.moc"
