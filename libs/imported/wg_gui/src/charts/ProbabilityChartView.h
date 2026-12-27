#pragma once
#include "ChartView.h"

// GSLIB PROBPLT: plots one column's sorted values against their cumulative
// probability position (Hazen plotting position: (i+0.5)/N) using a
// QScatterSeries. The value axis is log-scaled (QLogValueAxis) or linear
// (QValueAxis) depending on the probplt.json schema's `ilog` field
// (0=arithmetic, 1=log); the probability axis is a probit-transformed
// (inverse standard normal CDF) axis in z-score space, labeled at
// conventional percentile marks, so normally-distributed data plots as a
// straight line as it would on real probability paper.
class ProbabilityChartView : public ChartView {
    Q_OBJECT
public:
    explicit ProbabilityChartView(QWidget *parent = nullptr);

    // Selects log (true) vs arithmetic (false) scaling for the value axis,
    // mirroring probplt.json's `ilog` field. Call before setData(); defaults
    // to arithmetic (false) to match ilog's schema default of 0.
    void setLogScale(bool logScale);

    void setData(const GeoEasData &data, int column) override;

    // Number of points plotted by the most recent setData() call (0 if
    // setData hasn't been called, or the last call failed). Lets tests
    // verify the plot was constructed without asserting on pixel output.
    int pointCount() const;

    // Number of axes currently attached to the chart. Should always be 2
    // (one value axis, one probability axis) after a successful setData()
    // call, and must stay at 2 across repeated setData() calls rather than
    // accumulating stale axes from previous calls. Test-only accessor.
    int axisCount() const;

    // Inverse standard normal CDF (probit function), i.e. z such that
    // Phi(z) = p, for p in (0, 1). Uses Peter Acklam's rational
    // approximation (accurate to within about 1.15e-9). Exposed as a
    // public static method so it's unit-testable independent of the chart
    // machinery.
    static double probit(double p);

private:
    bool m_logScale = false;
    int m_pointCount = 0;
};
