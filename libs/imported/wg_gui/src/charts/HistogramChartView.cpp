#include "HistogramChartView.h"
#include <QtCharts/QBarSeries>
#include <QtCharts/QBarSet>
#include <QtCharts/QBarCategoryAxis>
#include <QtCharts/QValueAxis>
#include <algorithm>

HistogramChartView::HistogramChartView(QWidget *parent) : ChartView(parent) {}

void HistogramChartView::setData(const GeoEasData &data, int column) {
    if (column < 0 || column >= data.variableNames.size()) {
        m_binCount = 0;
        showError("Column out of range");
        return;
    }
    QVector<double> values;
    for (const auto &row : data.rows)
        if (column < row.size())
            values << row[column];
    if (values.isEmpty()) {
        m_binCount = 0;
        showError("No numeric data");
        return;
    }

    double minVal = *std::min_element(values.begin(), values.end());
    double maxVal = *std::max_element(values.begin(), values.end());
    const int kBins = 10;
    m_binCount = kBins;
    QVector<int> counts(kBins, 0);
    double binWidth = (maxVal - minVal) / kBins;
    for (double v : values) {
        int bin = binWidth > 0 ? qMin(kBins - 1, int((v - minVal) / binWidth)) : 0;
        counts[bin]++;
    }

    auto *barSet = new QBarSet(data.variableNames[column]);
    for (int c : counts)
        *barSet << c;
    auto *series = new QBarSeries();
    series->append(barSet);

    m_chart->removeAllSeries();
    m_chart->addSeries(series);
    m_chart->setTitle("Histogram: " + data.variableNames[column]);
    m_chart->createDefaultAxes();
}

int HistogramChartView::binCount() const {
    return m_binCount;
}
