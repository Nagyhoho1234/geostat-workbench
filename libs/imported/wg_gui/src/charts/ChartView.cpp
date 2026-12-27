#include "ChartView.h"
#include <QVBoxLayout>

ChartView::ChartView(QWidget *parent) : QWidget(parent) {
    m_chart = new QChart();
    m_chartView = new QChartView(m_chart, this);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_chartView);
}

void ChartView::showError(const QString &message) {
    m_chart->removeAllSeries();
    m_chart->setTitle(message);
}
