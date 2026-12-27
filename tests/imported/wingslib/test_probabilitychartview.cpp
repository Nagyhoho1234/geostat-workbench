#include <QtTest/QtTest>
#include <cmath>
#include "data/GeoEasData.h"
#include "gui/charts/ProbabilityChartView.h"

class TestProbabilityChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsProbabilityPlotFromRealSampleData();
    void buildsLogScaledProbabilityPlot();
    void reportsErrorForOutOfRangeColumn();
    void repeatedSetDataDoesNotAccumulateAxes();
    void probitMatchesKnownStandardNormalQuantiles();
};

void TestProbabilityChartView::buildsProbabilityPlotFromRealSampleData() {
    QString error;
    auto data = parseGeoEasFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat", &error);
    QVERIFY2(data.has_value(), qPrintable(error));

    ProbabilityChartView view;
    view.setData(*data, 0); // "value" column
    QCOMPARE(view.pointCount(), 5); // sample_geoeas.dat has 5 rows
}

void TestProbabilityChartView::buildsLogScaledProbabilityPlot() {
    QString error;
    auto data = parseGeoEasFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat", &error);
    QVERIFY2(data.has_value(), qPrintable(error));

    ProbabilityChartView view;
    view.setLogScale(true);
    view.setData(*data, 0); // all-positive "value" column (1.0-5.0)
    QCOMPARE(view.pointCount(), 5);
}

void TestProbabilityChartView::reportsErrorForOutOfRangeColumn() {
    QString error;
    auto data = parseGeoEasFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat", &error);
    QVERIFY2(data.has_value(), qPrintable(error));

    ProbabilityChartView view;
    view.setData(*data, 99); // out of range
    QCOMPARE(view.pointCount(), 0);
}

void TestProbabilityChartView::repeatedSetDataDoesNotAccumulateAxes() {
    QString error;
    auto data = parseGeoEasFile(QString(WINGSLIB_FIXTURES_DIR) + "/sample_geoeas.dat", &error);
    QVERIFY2(data.has_value(), qPrintable(error));

    ProbabilityChartView view;
    // Alternate log/linear scaling across repeated setData() calls -- the
    // intended usage pattern for setLogScale() -- and verify the chart
    // never accumulates stale axes from previous calls.
    for (int i = 0; i < 5; ++i) {
        view.setLogScale(i % 2 == 0);
        view.setData(*data, 0); // "value" column
        QCOMPARE(view.pointCount(), 5);
        QCOMPARE(view.axisCount(), 2);
    }
}

void TestProbabilityChartView::probitMatchesKnownStandardNormalQuantiles() {
    QVERIFY(std::abs(ProbabilityChartView::probit(0.5) - 0.0) < 1e-3);
    QVERIFY(std::abs(ProbabilityChartView::probit(0.975) - 1.959964) < 1e-3);
    QVERIFY(std::abs(ProbabilityChartView::probit(0.025) - (-1.959964)) < 1e-3);
    QVERIFY(std::abs(ProbabilityChartView::probit(0.841345) - 1.0) < 1e-3);
    QVERIFY(std::abs(ProbabilityChartView::probit(0.158655) - (-1.0)) < 1e-3);
}

QTEST_MAIN(TestProbabilityChartView)
#include "test_probabilitychartview.moc"
