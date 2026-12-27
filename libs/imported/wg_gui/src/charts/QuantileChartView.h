#pragma once
#include "ChartView.h"

// GSLIB QPPLT: plots two columns' values against each other as a scatter
// series. In Q-Q mode (qqorpp=0, the default) each column's values are
// sorted independently and paired up by rank, so the resulting cloud
// compares the two columns' *quantiles* directly. In P-P mode (qqorpp=1)
// each column's empirical CDF is evaluated at a shared set of points (both
// columns' own sorted values pooled together -- not deduplicated, so a
// value present in both columns contributes two coincident evaluation
// points) and the two CDFs are plotted against each other on a fixed
// [0,1]x[0,1] grid -- this compares distribution *shape* rather than raw
// values, so two same-shaped-but-differently-scaled distributions plot as
// the y=x diagonal.
class QuantileChartView : public ChartView {
    Q_OBJECT
public:
    explicit QuantileChartView(QWidget *parent = nullptr);

    // Satisfies ChartView's pure-virtual single-column contract by pairing
    // `column` with `column + 1`.
    void setData(const GeoEasData &data, int column) override;

    // Real two-column entry point: builds a Q-Q (default) or, if ppMode is
    // true, a P-P scatter plot (see class comment) from column1 (X) and
    // column2 (Y).
    void setData(const GeoEasData &data, int column1, int column2, bool ppMode = false);

    // Number of points plotted by the most recent setData() call (0 if
    // setData hasn't been called, or the last call failed). Lets tests
    // verify the plot was constructed without asserting on pixel output.
    int pointCount() const;

private:
    int m_pointCount = 0;
};
