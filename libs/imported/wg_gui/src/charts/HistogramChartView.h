#pragma once
#include "ChartView.h"

// GSLIB HISTPLT: bins one column's values into a fixed-width-bin histogram
// rendered as a QBarSeries/QBarSet.
class HistogramChartView : public ChartView {
    Q_OBJECT
public:
    explicit HistogramChartView(QWidget *parent = nullptr);
    void setData(const GeoEasData &data, int column) override;

    // Number of bins built by the most recent setData() call (0 if setData
    // hasn't been called, or the last call failed). Lets tests verify the
    // histogram was constructed without asserting on pixel output.
    int binCount() const;

private:
    int m_binCount = 0;
};
