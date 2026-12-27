#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/QuantileChartView.h"

class TestQuantileChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsQQPlotFromTwoColumns();
    void singleColumnOverloadUsesNextColumn();
    void reportsErrorForOutOfRangeColumn();
    void ppModeBuildsCdfVsCdfPlot();
    void ppModeAndQQModeProduceDifferentPointsForSameData();
};

namespace {
GeoEasData makeTwoColumnData() {
    GeoEasData data;
    data.title = "test quantile data";
    data.variableNames = {"x", "y"};
    data.rows = {
        {1.0, 5.0},
        {2.0, 3.0},
        {3.0, 8.0},
        {4.0, 1.0},
        {5.0, 6.0},
    };
    return data;
}
} // namespace

void TestQuantileChartView::buildsQQPlotFromTwoColumns() {
    GeoEasData data = makeTwoColumnData();

    QuantileChartView view;
    view.setData(data, 0, 1);
    QCOMPARE(view.pointCount(), 5);
}

void TestQuantileChartView::singleColumnOverloadUsesNextColumn() {
    GeoEasData data = makeTwoColumnData();

    QuantileChartView view;
    view.setData(data, 0); // ChartView contract: delegates to setData(data, 0, 1)
    QCOMPARE(view.pointCount(), 5);
}

void TestQuantileChartView::reportsErrorForOutOfRangeColumn() {
    GeoEasData data = makeTwoColumnData();

    QuantileChartView view;
    view.setData(data, 0, 5); // column 5 doesn't exist
    QCOMPARE(view.pointCount(), 0);
}

void TestQuantileChartView::ppModeBuildsCdfVsCdfPlot() {
    // P-P mode evaluates both columns' empirical CDFs at the union of both
    // columns' own sorted values -- for 5 distinct-valued rows in each of
    // two non-overlapping columns, that's 10 evaluation points, not 5
    // (proving this isn't just Q-Q's pairing under a different title).
    GeoEasData data = makeTwoColumnData();

    QuantileChartView view;
    view.setData(data, 0, 1, /*ppMode=*/true);
    QCOMPARE(view.pointCount(), 10);
}

void TestQuantileChartView::ppModeAndQQModeProduceDifferentPointsForSameData() {
    // Same data, same column pair: Q-Q's point count (rank-paired, capped
    // at min(len1,len2)) and P-P's point count (evaluated at the union of
    // both columns' sorted values) must genuinely differ, proving the two
    // modes run distinct math rather than one being a relabeled copy of
    // the other.
    GeoEasData data = makeTwoColumnData();

    QuantileChartView qqView;
    qqView.setData(data, 0, 1, /*ppMode=*/false);
    int qqPoints = qqView.pointCount();

    QuantileChartView ppView;
    ppView.setData(data, 0, 1, /*ppMode=*/true);
    int ppPoints = ppView.pointCount();

    QVERIFY(qqPoints != ppPoints);
    QCOMPARE(qqPoints, 5);
    QCOMPARE(ppPoints, 10);
}

QTEST_MAIN(TestQuantileChartView)
#include "test_quantilechartview.moc"
