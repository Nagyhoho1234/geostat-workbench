#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/ScatterChartView.h"

class TestScatterChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsScatterFromTwoColumns();
    void baseSetDataUsesNextColumn();
    void reportsErrorForOutOfRangeColumn();
};

void TestScatterChartView::buildsScatterFromTwoColumns() {
    GeoEasData data;
    data.title = "synthetic scatter data";
    data.variableNames = {"x", "y"};
    data.rows = {
        {1.0, 2.0},
        {2.0, 4.0},
        {3.0, 6.0},
        {4.0, 8.0},
        {5.0, 10.0},
    };

    ScatterChartView view;
    view.setData(data, 0, 1);
    QCOMPARE(view.pointCount(), 5);
}

void TestScatterChartView::baseSetDataUsesNextColumn() {
    GeoEasData data;
    data.title = "synthetic scatter data";
    data.variableNames = {"x", "y"};
    data.rows = {
        {1.0, 2.0},
        {2.0, 4.0},
        {3.0, 6.0},
    };

    ScatterChartView view;
    view.setData(data, 0); // base override should delegate to setData(data, 0, 1)
    QCOMPARE(view.pointCount(), 3);
}

void TestScatterChartView::reportsErrorForOutOfRangeColumn() {
    GeoEasData data;
    data.title = "synthetic scatter data";
    data.variableNames = {"x", "y"};
    data.rows = {
        {1.0, 2.0},
        {2.0, 4.0},
    };

    ScatterChartView view;
    view.setData(data, 0, 5); // column2 out of range
    QCOMPARE(view.pointCount(), 0);
}

QTEST_MAIN(TestScatterChartView)
#include "test_scatterchartview.moc"
