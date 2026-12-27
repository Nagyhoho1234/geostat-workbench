#pragma once
#include <QWidget>
#include <QtCharts/QChart>
#include <QtCharts/QChartView>
#include "data/GeoEasData.h"

// Shared base for all Part 5 chart views (histogram, scatter, probability
// plot, etc.). Owns a single QChart/QChartView pair and defines the common
// contract subclasses implement: setData() to (re)populate the chart from a
// GeoEasData column, and showError() to render a friendly message in place
// of a chart when the requested data can't be plotted (bad column index, no
// numeric rows, ...).
class ChartView : public QWidget {
    Q_OBJECT
public:
    explicit ChartView(QWidget *parent = nullptr);

    // Populate (or repopulate) the chart from the given column of `data`.
    // Implementations should call showError() instead of throwing/asserting
    // when the column is out of range or has no usable data.
    virtual void setData(const GeoEasData &data, int column) = 0;

protected:
    // Clears any series and sets the chart title to `message`, so an
    // invalid request still renders a visible, non-crashing widget.
    void showError(const QString &message);

    QChart *m_chart;
    QChartView *m_chartView;
};
