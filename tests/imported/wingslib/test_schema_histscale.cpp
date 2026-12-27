#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

// No Fortran source or compiled executable exists for HISTSCALE anywhere
// under C:/Codename_EpicFury/gslib2_opt (confirmed by direct search before
// authoring this schema -- unlike Task 44/LOCMAP's sibling discovery, the
// plan's "no backend" premise holds here). Schema derived solely from
// Statios/WinGslib/p5a2.par lines 973-982. Schema + round-trip test only,
// no process-execution test.
class TestSchemaHistscale : public QObject {
    Q_OBJECT
private slots:
    void loadsSchema();
    void roundTripsFlatSequence();
};

void TestSchemaHistscale::loadsSchema() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histscale.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));
    QCOMPARE(schema->program, QStringLiteral("histscale"));
    QCOMPARE(schema->executable, QStringLiteral("histscale"));
    QCOMPARE(schema->title, QStringLiteral("HISTSCALE"));
    QCOMPARE(schema->fields.size(), 10);
    QCOMPARE(schema->sequence.size(), 7);

    // Structural hint "Flat" confirmed against p5a2.par lines 973-982: seven
    // physical parameter lines, no counted lists or repeat groups.
    for (const auto &entry : schema->sequence)
        QCOMPARE(entry.kind, SequenceKind::Line);

    auto findField = [&](const QString &name) -> const ParameterField * {
        for (const ParameterField &f : schema->fields)
            if (f.name == name) return &f;
        return nullptr;
    };

    const ParameterField *datafile = findField("datafile");
    QVERIFY(datafile);
    QCOMPARE(datafile->type, FieldType::FilePath);
    QCOMPARE(datafile->defaultValue.toString(), QStringLiteral("red.dat"));

    const ParameterField *varColumn = findField("varColumn");
    QVERIFY(varColumn);
    QCOMPARE(varColumn->type, FieldType::Int);
    QCOMPARE(varColumn->defaultValue.toInt(), 4);

    const ParameterField *wtColumn = findField("wtColumn");
    QVERIFY(wtColumn);
    QCOMPARE(wtColumn->type, FieldType::Int);
    QCOMPARE(wtColumn->defaultValue.toInt(), 0);

    // Third numeric token on p5a2.par line 977 ("4  0  0"), genuinely present
    // (HISTPLT's analogous line has only two tokens) -- kept for lossless
    // round-tripping even though its exact semantics are unknown without a
    // Fortran source.
    const ParameterField *extraColumn = findField("extraColumn");
    QVERIFY(extraColumn);
    QCOMPARE(extraColumn->type, FieldType::Int);
    QCOMPARE(extraColumn->defaultValue.toInt(), 0);

    const ParameterField *tmin = findField("tmin");
    QVERIFY(tmin);
    QCOMPARE(tmin->type, FieldType::Float);
    QCOMPARE(tmin->defaultValue.toDouble(), -1.0);

    const ParameterField *tmax = findField("tmax");
    QVERIFY(tmax);
    QCOMPARE(tmax->type, FieldType::Float);
    QCOMPARE(tmax->defaultValue.toDouble(), 1.0e21);

    const ParameterField *avgStart = findField("avgVariogramStart");
    QVERIFY(avgStart);
    QCOMPARE(avgStart->type, FieldType::Float);
    QCOMPARE(avgStart->defaultValue.toDouble(), 1.0);

    const ParameterField *avgTarget = findField("avgVariogramTarget");
    QVERIFY(avgTarget);
    QCOMPARE(avgTarget->type, FieldType::Float);
    QCOMPARE(avgTarget->defaultValue.toDouble(), 0.57);

    const ParameterField *shape = findField("shape");
    QVERIFY(shape);
    QCOMPARE(shape->type, FieldType::Int);
    QCOMPARE(shape->defaultValue.toInt(), 1);

    // The plan-wide convention: the primary output field must be named
    // "outfile" (not "outfl" or "outfile2").
    const ParameterField *outfile = findField("outfile");
    QVERIFY(outfile);
    QCOMPARE(outfile->type, FieldType::FilePath);
    QCOMPARE(outfile->defaultValue.toString(), QStringLiteral("histscale.out"));

    // Sequence shape: the three-token columns line must sit right after the
    // data file line, and the outfile line must be last.
    QCOMPARE(schema->sequence[0].lineFields, (QVector<QString>{"datafile"}));
    QCOMPARE(schema->sequence[1].lineFields, (QVector<QString>{"varColumn", "wtColumn", "extraColumn"}));
    QCOMPARE(schema->sequence[2].lineFields, (QVector<QString>{"tmin", "tmax"}));
    QCOMPARE(schema->sequence[3].lineFields, (QVector<QString>{"avgVariogramStart"}));
    QCOMPARE(schema->sequence[4].lineFields, (QVector<QString>{"avgVariogramTarget"}));
    QCOMPARE(schema->sequence[5].lineFields, (QVector<QString>{"shape"}));
    QCOMPARE(schema->sequence[6].lineFields, (QVector<QString>{"outfile"}));
}

void TestSchemaHistscale::roundTripsFlatSequence() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/histscale.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    // Genuine non-trivial synthetic values, distinct from the schema
    // defaults, to prove the round trip is real rather than incidentally
    // matching defaults on both sides.
    QVariantMap values;
    values["datafile"] = "red.dat";
    values["varColumn"] = 4;
    values["wtColumn"] = 0;
    values["extraColumn"] = 0;
    values["tmin"] = -1.0;
    values["tmax"] = 1.0e21;
    values["avgVariogramStart"] = 1.000;
    values["avgVariogramTarget"] = 0.570;
    values["shape"] = 3;
    values["outfile"] = "histscale.out";

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("histscale.par");
    QVERIFY2(writeParFile(*schema, values, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafile"].toString(), QStringLiteral("red.dat"));
    QCOMPARE((*readBack)["varColumn"].toInt(), 4);
    QCOMPARE((*readBack)["wtColumn"].toInt(), 0);
    QCOMPARE((*readBack)["extraColumn"].toInt(), 0);
    QCOMPARE((*readBack)["tmin"].toDouble(), -1.0);
    QCOMPARE((*readBack)["tmax"].toDouble(), 1.0e21);
    QCOMPARE((*readBack)["avgVariogramStart"].toDouble(), 1.000);
    QCOMPARE((*readBack)["avgVariogramTarget"].toDouble(), 0.570);
    QCOMPARE((*readBack)["shape"].toInt(), 3);
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("histscale.out"));
}

QTEST_MAIN(TestSchemaHistscale)
#include "test_schema_histscale.moc"
