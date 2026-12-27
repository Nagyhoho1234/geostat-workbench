#pragma once
#include "ChartView.h"

// GSLIB LOCMAP: a "posted-value map" — points plotted at their real X,Y
// coordinates, bucketed into a handful of QScatterSeries by the value
// column so each bucket renders with a different color/marker size. This
// is NOT a true GIS map, just a styled X/Y scatter of posted values.
class LocationMapChartView : public ChartView {
    Q_OBJECT
public:
    explicit LocationMapChartView(QWidget *parent = nullptr);

    // Base-class contract: delegates to the three-column overload below,
    // treating `column`/`column+1`/`column+2` as X/Y/value.
    void setData(const GeoEasData &data, int column) override;

    // Real logic: plot xColumn vs. yColumn, bucketed by valueColumn.
    void setData(const GeoEasData &data, int xColumn, int yColumn, int valueColumn);

    // Number of value-based buckets (QScatterSeries) built by the most
    // recent setData() call (0 if setData hasn't been called, or the last
    // call failed). Lets tests verify the map was constructed without
    // asserting on pixel output.
    int bucketCount() const;

    // Total number of points plotted by the most recent setData() call.
    int pointCount() const;

private:
    int m_bucketCount = 0;
    int m_pointCount = 0;
};
