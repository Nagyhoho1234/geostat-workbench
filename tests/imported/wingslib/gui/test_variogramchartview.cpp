#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/VariogramChartView.h"

class TestVariogramChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsSeriesFromRealSampleGamvOut();
    void setDataOverrideIsNoOpWithError();
};

void TestVariogramChartView::buildsSeriesFromRealSampleGamvOut() {
    VariogramChartView view;
    view.loadVariogramFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_gamv.out");
    // Fixture has two "direction" header blocks -> two series.
    QCOMPARE(view.seriesCount(), 2);
}

void TestVariogramChartView::setDataOverrideIsNoOpWithError() {
    GeoEasData data;
    data.title = "unused";
    VariogramChartView view;
    // Should not crash and should not build any variogram series; it's a
    // showError() no-op per the ChartView contract.
    view.setData(data, 0);
    QCOMPARE(view.seriesCount(), 0);
}

QTEST_MAIN(TestVariogramChartView)
#include "test_variogramchartview.moc"
