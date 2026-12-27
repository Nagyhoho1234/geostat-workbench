#include <QtTest/QtTest>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestParFileWrite : public QObject {
    Q_OBJECT
private slots:
    void writesAddcoordParFile();
    void omitsCommentsWhenWriteCommentsFalseAndStillRoundTrips();
};

void TestParFileWrite::writesAddcoordParFile() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "addcoord.dat";
    values["outfile"] = "addcoord.out";
    values["realization"] = 1;
    values["nx"] = 4; values["xmn"] = 5.0; values["xsiz"] = 10.0;
    values["ny"] = 4; values["ymn"] = 2.5; values["ysiz"] = 5.0;
    values["nz"] = 2; values["zmn"] = 0.5; values["zsiz"] = 1.0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString outPath = dir.filePath("addcoord.par");

    QVERIFY2(writeParFile(*schema, values, outPath, &error), qPrintable(error));

    QFile written(outPath);
    QVERIFY(written.open(QIODevice::ReadOnly | QIODevice::Text));
    QStringList lines = QString::fromUtf8(written.readAll()).split('\n');
    // First 4 chars of some line must be STAR (Fortran marker), before the parameter lines.
    int startIdx = -1;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines[i].left(4) == "STAR") { startIdx = i; break; }
    }
    QVERIFY(startIdx >= 0);
    QVERIFY(lines[startIdx + 1].startsWith("addcoord.dat"));
    QVERIFY(lines[startIdx + 2].startsWith("addcoord.out"));
    QVERIFY(lines[startIdx + 3].trimmed().startsWith("1"));
    QVERIFY(lines[startIdx + 4].simplified().startsWith("4 5 10"));
}

void TestParFileWrite::omitsCommentsWhenWriteCommentsFalseAndStillRoundTrips() {
    // feature-appconfig-wiring.md item 1 / AppConfig::showComments: writing
    // with writeComments=false must omit every line's trailing
    // "    -label1,label2,..." comment, and the result must still read back
    // identically via readParFile -- readSequence's Line case only ever
    // consumes entry.lineFields.size() tokens off each line and never looks
    // past them, so it never depended on the comment being there.
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap values;
    values["datafile"] = "addcoord.dat";
    values["outfile"] = "addcoord.out";
    values["realization"] = 1;
    values["nx"] = 4; values["xmn"] = 5.0; values["xsiz"] = 10.0;
    values["ny"] = 4; values["ymn"] = 2.5; values["ysiz"] = 5.0;
    values["nz"] = 2; values["zmn"] = 0.5; values["zsiz"] = 1.0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString outPath = dir.filePath("addcoord_nocomments.par");

    QVERIFY2(writeParFile(*schema, values, outPath, &error, /*writeComments=*/false), qPrintable(error));

    QFile written(outPath);
    QVERIFY(written.open(QIODevice::ReadOnly | QIODevice::Text));
    QString contents = QString::fromUtf8(written.readAll());
    written.close();

    // None of addcoord's field values used above contain a literal '-', so
    // any '-' left in the file could only be a leftover trailing comment
    // marker -- there must be none.
    QVERIFY2(!contents.contains('-'), qPrintable("Expected no '-label' comments, got:\n" + contents));

    auto readBack = readParFile(*schema, outPath, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));
    QCOMPARE((*readBack)["datafile"].toString(), QStringLiteral("addcoord.dat"));
    QCOMPARE((*readBack)["outfile"].toString(), QStringLiteral("addcoord.out"));
    QCOMPARE((*readBack)["realization"].toInt(), 1);
    QCOMPARE((*readBack)["nx"].toInt(), 4);
    QCOMPARE((*readBack)["xmn"].toDouble(), 5.0);
    QCOMPARE((*readBack)["xsiz"].toDouble(), 10.0);
    QCOMPARE((*readBack)["ny"].toInt(), 4);
    QCOMPARE((*readBack)["nz"].toInt(), 2);
    QCOMPARE((*readBack)["zmn"].toDouble(), 0.5);
    QCOMPARE((*readBack)["zsiz"].toDouble(), 1.0);
}

QTEST_MAIN(TestParFileWrite)
#include "test_parfile_write.moc"
