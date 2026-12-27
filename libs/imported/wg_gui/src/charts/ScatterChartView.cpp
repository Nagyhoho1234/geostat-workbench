#include "ScatterChartView.h"
#include <QtCharts/QScatterSeries>
#include <QtCharts/QValueAxis>

ScatterChartView::ScatterChartView(QWidget *parent) : ChartView(parent) {}

void ScatterChartView::setData(const GeoEasData &data, int column) {
    setData(data, column, column + 1);
}

void ScatterChartView::setData(const GeoEasData &data, int column1, int column2) {
    if (column1 < 0 || column1 >= data.variableNames.size() ||
        column2 < 0 || column2 >= data.variableNames.size()) {
        m_pointCount = 0;
        showError("Column out of range");
        return;
    }

    auto *series = new QScatterSeries();
    series->setMarkerSize(8.0);
    for (const auto &row : data.rows)
        if (column1 < row.size() && column2 < row.size())
            series->append(row[column1], row[column2]);

    m_pointCount = series->count();
    if (m_pointCount == 0) {
        delete series;
        showError("No numeric data");
        return;
    }

    m_chart->removeAllSeries();
    m_chart->addSeries(series);
    m_chart->setTitle(data.variableNames[column2] + " vs " + data.variableNames[column1]);
    m_chart->createDefaultAxes();
    if (auto *axisX = qobject_cast<QValueAxis *>(m_chart->axes(Qt::Horizontal).constFirst()))
        axisX->setTitleText(data.variableNames[column1]);
    if (auto *axisY = qobject_cast<QValueAxis *>(m_chart->axes(Qt::Vertical).constFirst()))
        axisY->setTitleText(data.variableNames[column2]);
}

int ScatterChartView::pointCount() const {
    return m_pointCount;
}
