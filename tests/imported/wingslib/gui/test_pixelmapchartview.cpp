#include <QtTest/QtTest>
#include "data/GeoEasData.h"
#include "gui/charts/PixelMapChartView.h"

class TestPixelMapChartView : public QObject {
    Q_OBJECT
private slots:
    void buildsPixmapFromContinuousGrid();
    void buildsPixmapFromCategoricalGrid();
    void reportsErrorOnColumnOutOfRange();
    void reportsErrorWhenNotEnoughRows();
    void categoriesBeyondFourteenGetDistinctColors();
};

namespace {
// Builds a 3x3 gridded GeoEasData with a single "value" column, populated
// row-major (x fastest) as GSLIB's pixelplt expects.
GeoEasData makeGrid3x3(const QVector<double> &values) {
    GeoEasData data;
    data.title = "test grid";
    data.variableNames << "value";
    for (double v : values)
        data.rows << QVector<double>{v};
    return data;
}
}

void TestPixelMapChartView::buildsPixmapFromContinuousGrid() {
    // 3x3 grid, values 0..8 -- a simple ramp.
    GeoEasData data = makeGrid3x3({0, 1, 2, 3, 4, 5, 6, 7, 8});

    PixelMapChartView view;
    QVERIFY(!view.hasData());

    view.setData(data, 0, /*nx=*/3, /*ny=*/3);

    QVERIFY(view.hasData());
    QCOMPARE(view.pixmapSize(), QSize(3, 3));
}

void TestPixelMapChartView::buildsPixmapFromCategoricalGrid() {
    // 3x3 grid of category codes 1..4 (repeating).
    GeoEasData data = makeGrid3x3({1, 2, 3, 4, 1, 2, 3, 4, 1});

    QVector<PixelMapChartView::Category> categories = {
        {1, 3, "Code_1"},
        {2, 1, "Code_2"},
        {3, 6, "Code_3"},
        {4, 10, "Code_4"},
    };

    PixelMapChartView view;
    view.setData(data, 0, /*nx=*/3, /*ny=*/3, /*categorical=*/true, categories);

    QVERIFY(view.hasData());
    QCOMPARE(view.pixmapSize(), QSize(3, 3));
}

void TestPixelMapChartView::reportsErrorOnColumnOutOfRange() {
    GeoEasData data = makeGrid3x3({0, 1, 2, 3, 4, 5, 6, 7, 8});

    PixelMapChartView view;
    view.setData(data, /*column=*/5, 3, 3);

    QVERIFY(!view.hasData());
    QVERIFY(!view.pixmapSize().isValid());
}

void TestPixelMapChartView::reportsErrorWhenNotEnoughRows() {
    // Only 5 rows, but a 3x3 grid needs 9.
    GeoEasData data = makeGrid3x3({0, 1, 2, 3, 4});

    PixelMapChartView view;
    view.setData(data, 0, 3, 3);

    QVERIFY(!view.hasData());
}

void TestPixelMapChartView::categoriesBeyondFourteenGetDistinctColors() {
    // Regression test for the palette-aliasing bug: colorNum values more
    // than 14 apart used to alias to the same color under the old fixed
    // 14-entry table with modulo wraparound (colorNum 15 == colorNum 1).
    // colorForNum() now generates colors procedurally, so far-apart
    // colorNum values must render distinctly.
    GeoEasData data = makeGrid3x3({1, 2, 0, 0, 0, 0, 0, 0, 0});

    QVector<PixelMapChartView::Category> categories = {
        {1, 1, "Code_1"},
        {2, 15, "Code_2"}, // 15 == 1 (mod 14) under the old fixed 14-entry table
    };

    PixelMapChartView view;
    view.setData(data, 0, /*nx=*/3, /*ny=*/3, /*categorical=*/true, categories);

    QVERIFY(view.hasData());
    QColor color1 = view.pixelColorAt(0, 0);  // grid cell holding code 1
    QColor color15 = view.pixelColorAt(1, 0); // grid cell holding code 2 (colorNum=15)
    QVERIFY(color1 != color15);
}

QTEST_MAIN(TestPixelMapChartView)
#include "test_pixelmapchartview.moc"
