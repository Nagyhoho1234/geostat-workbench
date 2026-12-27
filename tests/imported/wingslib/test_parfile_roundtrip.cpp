#include <QtTest/QtTest>
#include "core/ProgramSchema.h"
#include "core/ParFile.h"

class TestParFileRoundtrip : public QObject {
    Q_OBJECT
private slots:
    void writeThenReadYieldsSameValues();
};

void TestParFileRoundtrip::writeThenReadYieldsSameValues() {
    QString error;
    auto schema = loadProgramSchema(QString(WINGSLIB_SCHEMAS_DIR) + "/addcoord.json", &error);
    QVERIFY2(schema.has_value(), qPrintable(error));

    QVariantMap original;
    original["datafile"] = "addcoord.dat";
    original["outfile"] = "addcoord.out";
    original["realization"] = 1;
    original["nx"] = 4; original["xmn"] = 5.0; original["xsiz"] = 10.0;
    original["ny"] = 4; original["ymn"] = 2.5; original["ysiz"] = 5.0;
    original["nz"] = 2; original["zmn"] = 0.5; original["zsiz"] = 1.0;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString path = dir.filePath("addcoord.par");
    QVERIFY2(writeParFile(*schema, original, path, &error), qPrintable(error));

    auto readBack = readParFile(*schema, path, &error);
    QVERIFY2(readBack.has_value(), qPrintable(error));

    QCOMPARE((*readBack)["datafile"].toString(), original["datafile"].toString());
    QCOMPARE((*readBack)["outfile"].toString(), original["outfile"].toString());
    QCOMPARE((*readBack)["realization"].toInt(), original["realization"].toInt());
    QCOMPARE((*readBack)["nx"].toInt(), original["nx"].toInt());
    QCOMPARE((*readBack)["xmn"].toDouble(), original["xmn"].toDouble());
    QCOMPARE((*readBack)["xsiz"].toDouble(), original["xsiz"].toDouble());
    QCOMPARE((*readBack)["nz"].toInt(), original["nz"].toInt());
    QCOMPARE((*readBack)["zsiz"].toDouble(), original["zsiz"].toDouble());
}

QTEST_MAIN(TestParFileRoundtrip)
#include "test_parfile_roundtrip.moc"
