#pragma once
#include "ChartView.h"

// GSLIB BIVPLT: scatter plot of one column (X) against another (Y).
class BivariatePlotChartView : public ChartView {
    Q_OBJECT
public:
    explicit BivariatePlotChartView(QWidget *parent = nullptr);

    // Satisfies ChartView's pure-virtual contract by pairing `column` with
    // `column + 1` as the Y column.
    void setData(const GeoEasData &data, int column) override;

    // Real entry point: plot `column1` (X) against `column2` (Y).
    void setData(const GeoEasData &data, int column1, int column2);

    // Number of points plotted by the most recent setData() call (0 if
    // setData hasn't been called, or the last call failed). Lets tests
    // verify the scatter plot was constructed without asserting on pixel
    // output.
    int pointCount() const;

private:
    int m_pointCount = 0;
};
