#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/HistogramChartView.h"

class TestHistogramChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsHistogramFromRealSampleData();
};

void TestHistogramChartView::buildsHistogramFromRealSampleData() {
    QString error;
    auto data = parseGeoEasFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat", &error);
    QVERIFY2(data.has_value(), qPrintable(error));

    HistogramChartView view;
    view.setData(*data, 0); // "value" column
    QVERIFY(view.binCount() > 0);
}

QTEST_MAIN(TestHistogramChartView)
#include "test_histogramchartview.moc"
