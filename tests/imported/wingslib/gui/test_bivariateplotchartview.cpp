#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/BivariatePlotChartView.h"

class TestBivariatePlotChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsScatterFromTwoColumns();
    void baseSetDataDelegatesToColumnPlusOne();
    void reportsErrorForOutOfRangeColumn();
};

static GeoEasData makeXyData() {
    GeoEasData data;
    data.title = "test bivariate data";
    data.variableNames = {"x", "y"};
    data.rows = {
        {1.0, 2.0},
        {2.0, 4.0},
        {3.0, 6.0},
        {4.0, 8.0},
        {5.0, 10.0},
    };
    return data;
}

void TestBivariatePlotChartView::buildsScatterFromTwoColumns() {
    GeoEasData data = makeXyData();

    BivariatePlotChartView view;
    view.setData(data, 0, 1);
    QCOMPARE(view.pointCount(), 5);
}

void TestBivariatePlotChartView::baseSetDataDelegatesToColumnPlusOne() {
    GeoEasData data = makeXyData();

    // The base ChartView::setData(data, column) override must delegate to
    // the two-column overload using column+1 as the second column.
    BivariatePlotChartView view;
    view.setData(data, 0);
    QCOMPARE(view.pointCount(), 5);
}

void TestBivariatePlotChartView::reportsErrorForOutOfRangeColumn() {
    GeoEasData data = makeXyData();

    BivariatePlotChartView view;
    view.setData(data, 0, 5); // column2 out of range
    QCOMPARE(view.pointCount(), 0);
}

QTEST_MAIN(TestBivariatePlotChartView)
#include "test_bivariateplotchartview.moc"
