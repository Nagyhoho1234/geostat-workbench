#include "ProbabilityChartView.h"
#include <QtCharts/QScatterSeries>
#include <QtCharts/QValueAxis>
#include <QtCharts/QLogValueAxis>
#include <QtCharts/QCategoryAxis>
#include <algorithm>
#include <cmath>
#include <limits>

ProbabilityChartView::ProbabilityChartView(QWidget *parent) : ChartView(parent) {}

void ProbabilityChartView::setLogScale(bool logScale) {
    m_logScale = logScale;
}

double ProbabilityChartView::probit(double p) {
    // Peter Acklam's rational approximation for the inverse standard normal
    // CDF. Coefficients as published at
    // https://web.archive.org/web/2010/http://home.online.no/~pjacklam/notes/invnorm/
    // (accurate to about 1.15e-9 relative error over (0, 1)).
    static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02,
                                -2.759285104469687e+02, 1.383577518672690e+02,
                                -3.066479806614716e+01, 2.506628277459239e+00};
    static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02,
                                -1.556989798598866e+02, 6.680131188771972e+01,
                                -1.328068155288572e+01};
    static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01,
                                -2.400758277161838e+00, -2.549732539343734e+00,
                                4.374664141464968e+00, 2.938163982698783e+00};
    static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01,
                                2.445134137142996e+00, 3.754408661907416e+00};

    const double pLow = 0.02425;
    const double pHigh = 1.0 - pLow;

    if (p <= 0.0)
        return -std::numeric_limits<double>::infinity();
    if (p >= 1.0)
        return std::numeric_limits<double>::infinity();

    double q, r;
    if (p < pLow) {
        // Lower region rational approximation.
        q = std::sqrt(-2.0 * std::log(p));
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
               ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    } else if (p <= pHigh) {
        // Central region rational approximation.
        q = p - 0.5;
        r = q * q;
        return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
               (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
    } else {
        // Upper region rational approximation.
        q = std::sqrt(-2.0 * std::log(1.0 - p));
        return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
                ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
}

void ProbabilityChartView::setData(const GeoEasData &data, int column) {
    if (column < 0 || column >= data.variableNames.size()) {
        m_pointCount = 0;
        showError("Column out of range");
        return;
    }
    QVector<double> values;
    for (const auto &row : data.rows)
        if (column < row.size())
            values << row[column];
    if (values.isEmpty()) {
        m_pointCount = 0;
        showError("No numeric data");
        return;
    }

    if (m_logScale) {
        // QLogValueAxis requires strictly positive values; non-positive
        // values can't be placed on a log scale, so drop them.
        values.erase(std::remove_if(values.begin(), values.end(),
                                     [](double v) { return v <= 0.0; }),
                     values.end());
        if (values.isEmpty()) {
            m_pointCount = 0;
            showError("No positive data for log scaling");
            return;
        }
    }

    std::sort(values.begin(), values.end());
    const int n = values.size();
    m_pointCount = n;

    auto *series = new QScatterSeries();
    series->setName(data.variableNames[column]);
    series->setMarkerSize(6.0);
    double zMin = std::numeric_limits<double>::infinity();
    double zMax = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < n; ++i) {
        // Hazen plotting position: for N sorted values, point i (0-based)
        // gets probability (i+0.5)/N. Transform through the probit function
        // (inverse standard normal CDF) so normally-distributed data plots
        // as a straight line, as on real normal-probability paper.
        double p = (i + 0.5) / n;
        double z = probit(p);
        series->append(values[i], z);
        zMin = std::min(zMin, z);
        zMax = std::max(zMax, z);
    }

    m_chart->removeAllSeries();

    // Remove and delete any axes left over from a previous setData() call.
    // removeAllSeries() removes/deletes the series but does not touch axes
    // attached to the chart, so without this, repeated setData() calls
    // (e.g. the intended setLogScale()-then-re-render usage pattern) leak
    // axis objects and leave stale axes attached alongside the new ones.
    const auto oldAxes = m_chart->axes();
    for (QAbstractAxis *axis : oldAxes) {
        m_chart->removeAxis(axis);
        delete axis;
    }

    m_chart->addSeries(series);
    m_chart->setTitle("Probability Plot: " + data.variableNames[column]);

    QAbstractAxis *valueAxis;
    if (m_logScale) {
        auto *logAxis = new QLogValueAxis();
        logAxis->setBase(10.0);
        logAxis->setTitleText(data.variableNames[column]);
        valueAxis = logAxis;
    } else {
        auto *linAxis = new QValueAxis();
        linAxis->setTitleText(data.variableNames[column]);
        valueAxis = linAxis;
    }

    // Probability axis in probit (z-score) space. QCategoryAxis with
    // AxisLabelsPositionOnValue places each appended label AT its boundary
    // value rather than centering it within a range, which gives us
    // labeled ticks at arbitrary z-score positions -- exactly the
    // "conventional percentile marks on a z-score axis" behavior plain
    // QValueAxis doesn't support directly.
    auto *probAxis = new QCategoryAxis();
    probAxis->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
    probAxis->setTitleText("Cumulative Probability (%)");
    static const double kTickPercents[] = {1.0, 5.0, 25.0, 50.0, 75.0, 95.0, 99.0};
    for (double pct : kTickPercents)
        probAxis->append(QString::number(pct) + "%", probit(pct / 100.0));

    // Extend the visible range to cover the actual data if it falls outside
    // the conventional 1%-99% tick range (e.g. small samples, or samples
    // with extreme plotting positions).
    double rangeMin = std::min(zMin, probit(kTickPercents[0] / 100.0));
    constexpr int kTickCount = sizeof(kTickPercents) / sizeof(kTickPercents[0]);
    double rangeMax = std::max(zMax, probit(kTickPercents[kTickCount - 1] / 100.0));
    probAxis->setRange(rangeMin, rangeMax);

    m_chart->addAxis(valueAxis, Qt::AlignBottom);
    m_chart->addAxis(probAxis, Qt::AlignLeft);
    series->attachAxis(valueAxis);
    series->attachAxis(probAxis);
}

int ProbabilityChartView::pointCount() const {
    return m_pointCount;
}

int ProbabilityChartView::axisCount() const {
    return m_chart->axes().size();
}
