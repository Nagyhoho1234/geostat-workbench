#include <QtTest/QtTest>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// PIXELPLT has no ported Fortran source and no .exe anywhere under
// C:/Codename_EpicFury/gslib2_opt (verified: no pixelplt.* of any kind
// there). The brief for this program explicitly calls for "schema +
// round-trip test only, no integration test". This schema is derived
// solely from Statios/WinGslib/p5a2.par lines 451-476 (the PIXELPLT block,
// START OF PARAMETERS through the 4-category example at lines 473-476;
// the color-code footnote at lines 477-482 is documentation text, not a
// parameter, and is excluded from the schema).
class TestSchemaPixelplt : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsRepeatGroup();
};

void TestSchemaPixelplt::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/pixelplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("pixelplt"));
    QCOMPARE(schema->executable, QStringLiteral("pixelplt"));
    QCOMPARE(schema->title, QStringLiteral("PIXELPLT"));
    QCOMPARE(schema->fields.size(), 27);
    QCOMPARE(schema->sequence.size(), 19);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *datafl = findField("datafl");
    QVERIFY(datafl);
    QCOMPARE(datafl->type, FieldType::FilePath);
    QCOMPARE(datafl->defaultValue.toString(), QStringLiteral("true.dat"));

    const ParameterField *icolvr = findField("icolvr");
    QVERIFY(icolvr);
    QCOMPARE(icolvr->type, FieldType::Int);
    QCOMPARE(icolvr->defaultValue.toInt(), 1);

    const ParameterField *tmin = findField("tmin");
    QVERIFY(tmin);
    QCOMPARE(tmin->type, FieldType::Float);
    QCOMPARE(tmin->defaultValue.toDouble(), -1e21);

    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmax);
    QCOMPARE(tmax->type, FieldType::Float);
    QCOMPARE(tmax->defaultValue.toDouble(), 1e21);

    // Plan-wide convention: primary output field must be named "outfile".
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("pixelplt.ps"));

    const ParameterField *ireal = findField("ireal");
    QVERIFY(ireal);
    QCOMPARE(ireal->type, FieldType::Int);
    QCOMPARE(ireal->defaultValue.toInt(), 1);

    const ParameterField *nx = findField("nx");
    QVERIFY(nx);
    QCOMPARE(nx->type, FieldType::Int);
    QCOMPARE(nx->defaultValue.toInt(), 50);
    const ParameterField *xmn = findField("xmn");
    QVERIFY(xmn);
    QCOMPARE(xmn->type, FieldType::Float);
    QCOMPARE(xmn->defaultValue.toDouble(), 0.5);
    const ParameterField *xsiz = findField("xsiz");
    QVERIFY(xsiz);
    QCOMPARE(xsiz->type, FieldType::Float);
    QCOMPARE(xsiz->defaultValue.toDouble(), 1.0);

    const ParameterField *ny = findField("ny");
    QVERIFY(ny);
    QCOMPARE(ny->defaultValue.toInt(), 50);
    const ParameterField *ymn = findField("ymn");
    QVERIFY(ymn);
    QCOMPARE(ymn->defaultValue.toDouble(), 0.5);
    const ParameterField *ysiz = findField("ysiz");
    QVERIFY(ysiz);
    QCOMPARE(ysiz->defaultValue.toDouble(), 1.0);

    const ParameterField *nz = findField("nz");
    QVERIFY(nz);
    QCOMPARE(nz->defaultValue.toInt(), 1);
    const ParameterField *zmn = findField("zmn");
    QVERIFY(zmn);
    QCOMPARE(zmn->defaultValue.toDouble(), 0.0);
    const ParameterField *zsiz = findField("zsiz");
    QVERIFY(zsiz);
    QCOMPARE(zsiz->defaultValue.toDouble(), 1.0);

    const ParameterField *iorient = findField("iorient");
    QVERIFY(iorient);
    QCOMPARE(iorient->type, FieldType::Int);
    QCOMPARE(iorient->defaultValue.toInt(), 1);

    const ParameterField *islice = findField("islice");
    QVERIFY(islice);
    QCOMPARE(islice->type, FieldType::Int);
    QCOMPARE(islice->defaultValue.toInt(), 1);

    const ParameterField *title = findField("title");
    QVERIFY(title);
    QCOMPARE(title->type, FieldType::String);
    QCOMPARE(title->defaultValue.toString(), QStringLiteral("2-D plot"));

    const ParameterField *xlab = findField("xlab");
    QVERIFY(xlab);
    QCOMPARE(xlab->type, FieldType::String);
    QCOMPARE(xlab->defaultValue.toString(), QStringLiteral("X"));

    const ParameterField *ylab = findField("ylab");
    QVERIFY(ylab);
    QCOMPARE(ylab->type, FieldType::String);
    QCOMPARE(ylab->defaultValue.toString(), QStringLiteral("Y"));

    const ParameterField *ilog = findField("ilog");
    QVERIFY(ilog);
    QCOMPARE(ilog->type, FieldType::Int);
    QCOMPARE(ilog->defaultValue.toInt(), 0);

    const ParameterField *icolor = findField("icolor");
    QVERIFY(icolor);
    QCOMPARE(icolor->type, FieldType::Int);
    QCOMPARE(icolor->defaultValue.toInt(), 1);

    const ParameterField *icat = findField("icat");
    QVERIFY(icat);
    QCOMPARE(icat->type, FieldType::Int);
    QCOMPARE(icat->defaultValue.toInt(), 0);

    const ParameterField *gmin = findField("gmin");
    QVERIFY(gmin);
    QCOMPARE(gmin->defaultValue.toDouble(), 0.0);
    const ParameterField *gmax = findField("gmax");
    QVERIFY(gmax);
    QCOMPARE(gmax->defaultValue.toDouble(), 20.0);
    const ParameterField *ginc = findField("ginc");
    QVERIFY(ginc);
    QCOMPARE(ginc->defaultValue.toDouble(), 1.0);

    const ParameterField *ncat = findField("ncat");
    QVERIFY(ncat);
    QCOMPARE(ncat->type, FieldType::Int);
    QCOMPARE(ncat->defaultValue.toInt(), 4);

    // Exactly one repeat group: "categories", keyed off ncat, ONE physical
    // line per item ("code colorNum label") -- matches p5a2.par lines
    // 473-476 exactly (4 categories shown there: "1 3 Code_1" etc.).
    const SequenceEntry *categories = nullptr;
    int lineCount = 0, repeatGroupCount = 0;
    for (const SequenceEntry &e : schema->sequence) {
        if (e.kind == SequenceKind::Line) ++lineCount;
        else if (e.kind == SequenceKind::RepeatGroup) { ++repeatGroupCount; categories = &e; }
    }
    QCOMPARE(lineCount, 18);
    QCOMPARE(repeatGroupCount, 1);
    QVERIFY(categories);
    QCOMPARE(categories->repeatGroupName, QStringLiteral("categories"));
    QCOMPARE(categories->countField, QStringLiteral("ncat"));
    QCOMPARE(categories->itemFields.size(), 3);
    QCOMPARE(categories->itemFields[0].name, QStringLiteral("code"));
    QCOMPARE(categories->itemFields[0].type, FieldType::Int);
    QCOMPARE(categories->itemFields[1].name, QStringLiteral("colorNum"));
    QCOMPARE(categories->itemFields[1].type, FieldType::Int);
    QCOMPARE(categories->itemFields[2].name, QStringLiteral("label"));
    QCOMPARE(categories->itemFields[2].type, FieldType::String);
    QCOMPARE(categories->itemLines.size(), 1);
    QCOMPARE(categories->itemLines[0].size(), 3);

    // Defaults for the category item sourced from p5a2.par line 473
    // ("1 3 Code_1", the first of the four example categories).
    QCOMPARE(categories->itemFields[0].defaultValue.toInt(), 1);
    QCOMPARE(categories->itemFields[1].defaultValue.toInt(), 3);
    QCOMPARE(categories->itemFields[2].defaultValue.toString(), QStringLiteral("Code_1"));

    // The repeat group is the last sequence entry, following the "ncat"
    // line, matching p5a2.par's layout (categorical count then category
    // lines).
    QCOMPARE(schema->sequence.last().kind, SequenceKind::RepeatGroup);
    QCOMPARE(schema->sequence.last().repeatGroupName, QStringLiteral("categories"));
}

void TestSchemaPixelplt::roundTripsRepeatGroup() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/pixelplt.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafl"] = "mygrid.dat";
    values["icolvr"] = 2;
    values["tmin"] = -1e21;
    values["tmax"] = 1e21;
    values["outfile"] = "mypixel.ps";
    values["ireal"] = 1;
    values["nx"] = 40;
    values["xmn"] = 0.5;
    values["xsiz"] = 2.0;
    values["ny"] = 30;
    values["ymn"] = 0.5;
    values["ysiz"] = 2.0;
    values["nz"] = 1;
    values["zmn"] = 0.0;
    values["zsiz"] = 1.0;
    values["iorient"] = 1;
    values["islice"] = 1;
    // ParFile's whitespace-tokenized reader can't round-trip a multi-word
    // String value (same constraint documented in test_schema_locmap.cpp's
    // "title" round-trip) -- use a single token here.
    values["title"] = "CategoricalPlot";
    values["xlab"] = "Easting";
    values["ylab"] = "Northing";
    values["ilog"] = 0;
    values["icolor"] = 1;
    values["icat"] = 1;
    values["gmin"] = 0.0;
    values["gmax"] = 20.0;
    values["ginc"] = 1.0;

    // 5 categories, non-trivial and distinct from the schema's own defaults
    // (which model ncat=4), to genuinely exercise the repeat group rather
    // than merely echo the defaults back.
    values["ncat"] = 5;
    QVariantList categories;
    categories << QVariantMap{{"code", 1}, {"colorNum", 3}, {"label", "Sand"}}
               << QVariantMap{{"code", 2}, {"colorNum", 1}, {"label", "Silt"}}
               << QVariantMap{{"code", 3}, {"colorNum", 6}, {"label", "Clay"}}
               << QVariantMap{{"code", 4}, {"colorNum", 10}, {"label", "Shale"}}
               << QVariantMap{{"code", 5}, {"colorNum", 5}, {"label", "Limestone"}};
    values["categories"] = categories;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("pixelplt.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafl"].toString(), QStringLiteral("mygrid.dat"));
    QCOMPARE((*readBack)["icolvr"].toInt(), 2);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1e21);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1e21);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("mypixel.ps"));
    QCOMPARE((*readBack)["ireal"].toInt(), 1);
    QCOMPARE((*readBack)["nx"].toInt(), 40);
    QCOMPARE((*readBack)["xmn"].toDouble(), 0.5);
    QCOMPARE((*readBack)["xsiz"].toDouble(), 2.0);
    QCOMPARE((*readBack)["ny"].toInt(), 30);
    QCOMPARE((*readBack)["ymn"].toDouble(), 0.5);
    QCOMPARE((*readBack)["ysiz"].toDouble(), 2.0);
    QCOMPARE((*readBack)["nz"].toInt(), 1);
    QCOMPARE((*readBack)["zmn"].toDouble(), 0.0);
    QCOMPARE((*readBack)["zsiz"].toDouble(), 1.0);
    QCOMPARE((*readBack)["iorient"].toInt(), 1);
    QCOMPARE((*readBack)["islice"].toInt(), 1);
    QCOMPARE((*readBack)["title"].toString(), QStringLiteral("CategoricalPlot"));
    QCOMPARE((*readBack)["xlab"].toString(), QStringLiteral("Easting"));
    QCOMPARE((*readBack)["ylab"].toString(), QStringLiteral("Northing"));
    QCOMPARE((*readBack)["ilog"].toInt(), 0);
    QCOMPARE((*readBack)["icolor"].toInt(), 1);
    QCOMPARE((*readBack)["icat"].toInt(), 1);
    QCOMPARE((*readBack)["gmin"].toDouble(), 0.0);
    QCOMPARE((*readBack)["gmax"].toDouble(), 20.0);
    QCOMPARE((*readBack)["ginc"].toDouble(), 1.0);
    QCOMPARE((*readBack)["ncat"].toInt(), 5);

    QVariantList readCategories = (*readBack)["categories"].toList();
    QCOMPARE(readCategories.size(), 5);
    struct Cat { int code, colorNum; const char *label; };
    const Cat expected[5] = {
        {1, 3, "Sand"},
        {2, 1, "Silt"},
        {3, 6, "Clay"},
        {4, 10, "Shale"},
        {5, 5, "Limestone"},
    };
    for (int i = 0; i < 5; ++i) {
        QVariantMap item = readCategories[i].toMap();
        QCOMPARE(item["code"].toInt(), expected[i].code);
        QCOMPARE(item["colorNum"].toInt(), expected[i].colorNum);
        QCOMPARE(item["label"].toString(), QString::fromLatin1(expected[i].label));
    }
}

QTEST_MAIN(TestSchemaPixelplt)
#include "test_schema_pixelplt.moc"
