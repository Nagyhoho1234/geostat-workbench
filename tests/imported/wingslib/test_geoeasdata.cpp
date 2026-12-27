#include <QtTest/QtTest>
#include "data/GeoEasData.h"

class TestGeoEasData : public QObject {
    Q_OBJECT
private slots:
    void parsesSampleFile();
    void reportsErrorOnMissingFile();
};

void TestGeoEasData::parsesSampleFile() {
    QString error;
    auto data = parseGeoEasFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat", &error);
    QVERIFY2(data.has_value(), qPrintable(error));
    QCOMPARE(data->title, QStringLiteral("Gridded Realization"));
    QCOMPARE(data->variableNames, (QStringList{"value"}));
    QCOMPARE(data->rows.size(), 5);
    QCOMPARE(data->rows[0].size(), 1);
    QCOMPARE(data->rows[0][0], 1.0);
    QCOMPARE(data->rows[4][0], 5.0);
}

void TestGeoEasData::reportsErrorOnMissingFile() {
    QString error;
    auto data = parseGeoEasFile("does/not/exist.dat", &error);
    QVERIFY(!data.has_value());
    QVERIFY(!error.isEmpty());
}

QTEST_MAIN(TestGeoEasData)
#include "test_geoeasdata.moc"
