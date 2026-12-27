#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/LocationMapChartView.h"

class TestLocationMapChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsLocationMapFromThreeColumnData();
    void reportsErrorForOutOfRangeColumn();
    void baseSetDataDelegatesToThreeColumnOverload();
};

void TestLocationMapChartView::buildsLocationMapFromThreeColumnData() {
    GeoEasData data;
    data.title = "Synthetic location map data";
    data.variableNames = {"x", "y", "value"};
    data.rows = {
        {0.0, 0.0, 1.0},
        {1.0, 1.0, 2.0},
        {2.0, 2.0, 3.0},
        {3.0, 3.0, 4.0},
        {4.0, 4.0, 5.0},
        {5.0, 5.0, 10.0},
    };

    LocationMapChartView view;
    view.setData(data, 0, 1, 2);
    QCOMPARE(view.pointCount(), 6);
    QVERIFY(view.bucketCount() > 0);
}

void TestLocationMapChartView::reportsErrorForOutOfRangeColumn() {
    GeoEasData data;
    data.title = "Synthetic location map data";
    data.variableNames = {"x", "y", "value"};
    data.rows = {{0.0, 0.0, 1.0}};

    LocationMapChartView view;
    view.setData(data, 0, 1, 5); // valueColumn out of range
    QCOMPARE(view.pointCount(), 0);
    QCOMPARE(view.bucketCount(), 0);
}

void TestLocationMapChartView::baseSetDataDelegatesToThreeColumnOverload() {
    GeoEasData data;
    data.title = "Synthetic location map data";
    data.variableNames = {"x", "y", "value"};
    data.rows = {
        {0.0, 0.0, 1.0},
        {1.0, 1.0, 2.0},
        {2.0, 2.0, 3.0},
    };

    LocationMapChartView view;
    view.setData(data, 0); // base override: uses columns 0,1,2 as x,y,value
    QCOMPARE(view.pointCount(), 3);
    QVERIFY(view.bucketCount() > 0);
}

QTEST_MAIN(TestLocationMapChartView)
#include "test_locationmapchartview.moc"
