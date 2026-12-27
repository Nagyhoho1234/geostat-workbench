#include "QuantileChartView.h"
#include <QtCharts/QScatterSeries>
#include <QtCharts/QValueAxis>
#include <QtCharts/QAbstractAxis>
#include <algorithm>

QuantileChartView::QuantileChartView(QWidget *parent) : ChartView(parent) {}

void QuantileChartView::setData(const GeoEasData &data, int column) {
    setData(data, column, column + 1);
}

void QuantileChartView::setData(const GeoEasData &data, int column1, int column2, bool ppMode) {
    if (column1 < 0 || column1 >= data.variableNames.size() ||
        column2 < 0 || column2 >= data.variableNames.size()) {
        m_pointCount = 0;
        showError("Column out of range");
        return;
    }

    QVector<double> values1;
    QVector<double> values2;
    for (const auto &row : data.rows) {
        if (column1 < row.size())
            values1 << row[column1];
        if (column2 < row.size())
            values2 << row[column2];
    }
    if (values1.isEmpty() || values2.isEmpty()) {
        m_pointCount = 0;
        showError("No numeric data");
        return;
    }

    std::sort(values1.begin(), values1.end());
    std::sort(values2.begin(), values2.end());

    auto *series = new QScatterSeries();
    series->setMarkerSize(8.0);
    int n = 0;

    if (ppMode) {
        // P-P mode: evaluate both columns' empirical CDFs at a shared set
        // of evaluation points (both columns' own sorted values pooled,
        // NOT deduplicated) and plot CDF1(x) against CDF2(x). Unlike Q-Q
        // (which compares raw quantiles directly, so differing scales/
        // ranges show up as an offset line), P-P compares distribution
        // *shape*: two columns with the same distribution shape but
        // different scales still plot as the diagonal y=x line.
        QVector<double> evalPoints = values1;
        evalPoints += values2;
        std::sort(evalPoints.begin(), evalPoints.end());

        series->setName(data.variableNames[column2] + " CDF vs " + data.variableNames[column1] + " CDF");
        for (double x : evalPoints) {
            double cdf1 = double(std::upper_bound(values1.begin(), values1.end(), x) - values1.begin())
                          / values1.size();
            double cdf2 = double(std::upper_bound(values2.begin(), values2.end(), x) - values2.begin())
                          / values2.size();
            series->append(cdf1, cdf2);
        }
        n = evalPoints.size();

        m_chart->removeAllSeries();
        m_chart->addSeries(series);
        m_chart->setTitle("P-P Plot: " + data.variableNames[column1] +
                           " vs " + data.variableNames[column2]);

        // Manual [0,1]x[0,1] axes (the conventional P-P range) rather than
        // createDefaultAxes()'s auto-fit -- remove/delete any axes from a
        // prior setData() call first so repeated Q-Q<->P-P toggling can't
        // accumulate stale axes the way a sibling chart view's bug did.
        for (QAbstractAxis *axis : m_chart->axes()) {
            m_chart->removeAxis(axis);
            delete axis;
        }
        auto *xAxis = new QValueAxis();
        xAxis->setRange(0.0, 1.0);
        xAxis->setTitleText("Cumulative Probability: " + data.variableNames[column1]);
        auto *yAxis = new QValueAxis();
        yAxis->setRange(0.0, 1.0);
        yAxis->setTitleText("Cumulative Probability: " + data.variableNames[column2]);
        m_chart->addAxis(xAxis, Qt::AlignBottom);
        m_chart->addAxis(yAxis, Qt::AlignLeft);
        series->attachAxis(xAxis);
        series->attachAxis(yAxis);
    } else {
        // Q-Q mode: sort each column's values independently, then pair up
        // by rank.
        n = std::min(values1.size(), values2.size());
        series->setName(data.variableNames[column2] + " vs " + data.variableNames[column1]);
        for (int i = 0; i < n; ++i)
            series->append(values1[i], values2[i]);

        m_chart->removeAllSeries();
        // Explicitly clean up any axes a prior P-P call added manually --
        // createDefaultAxes()'s behavior when axes already exist isn't
        // reliable enough to trust for a toggle-back-and-forth path.
        for (QAbstractAxis *axis : m_chart->axes()) {
            m_chart->removeAxis(axis);
            delete axis;
        }
        m_chart->addSeries(series);
        m_chart->setTitle("Q-Q Plot: " + data.variableNames[column1] +
                           " vs " + data.variableNames[column2]);
        m_chart->createDefaultAxes();
    }

    m_pointCount = n;
}

int QuantileChartView::pointCount() const {
    return m_pointCount;
}
