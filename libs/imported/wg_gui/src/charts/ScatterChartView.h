#pragma once
#include "ChartView.h"

// GSLIB SCATPLT: scatter plot of one column (X) against another (Y).
class ScatterChartView : public ChartView {
    Q_OBJECT
public:
    explicit ScatterChartView(QWidget *parent = nullptr);

    // Base-class contract: plot `column` against `column + 1`.
    void setData(const GeoEasData &data, int column) override;

    // Real logic: plot `column1` (X) against `column2` (Y).
    void setData(const GeoEasData &data, int column1, int column2);

    // Number of (x, y) points plotted by the most recent setData() call (0
    // if setData hasn't been called, or the last call failed). Lets tests
    // verify the scatter series was built without asserting on pixel output.
    int pointCount() const;

private:
    int m_pointCount = 0;
};
