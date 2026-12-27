#include "LocationMapChartView.h"
#include <QtCharts/QScatterSeries>
#include <QtCharts/QValueAxis>
#include <algorithm>

LocationMapChartView::LocationMapChartView(QWidget *parent) : ChartView(parent) {}

void LocationMapChartView::setData(const GeoEasData &data, int column) {
    setData(data, column, column + 1, column + 2);
}

void LocationMapChartView::setData(const GeoEasData &data, int xColumn, int yColumn, int valueColumn) {
    const int numVars = data.variableNames.size();
    if (xColumn < 0 || xColumn >= numVars || yColumn < 0 || yColumn >= numVars
        || valueColumn < 0 || valueColumn >= numVars) {
        m_bucketCount = 0;
        m_pointCount = 0;
        showError("Column out of range");
        return;
    }

    struct Point { double x; double y; double v; };
    QVector<Point> points;
    for (const auto &row : data.rows)
        if (xColumn < row.size() && yColumn < row.size() && valueColumn < row.size())
            points << Point{row[xColumn], row[yColumn], row[valueColumn]};

    if (points.isEmpty()) {
        m_bucketCount = 0;
        m_pointCount = 0;
        showError("No numeric data");
        return;
    }
    m_pointCount = points.size();

    double minVal = points[0].v;
    double maxVal = points[0].v;
    for (const auto &p : points) {
        minVal = std::min(minVal, p.v);
        maxVal = std::max(maxVal, p.v);
    }

    // Bucket points into a handful of value ranges so each bucket can be
    // rendered as its own QScatterSeries with a distinct color/marker size
    // — a simple stand-in for LOCMAP's gray/color-scale posted-value map.
    const int kBuckets = 4;
    const double range = maxVal - minVal;
    QVector<QScatterSeries *> series(kBuckets, nullptr);
    QVector<int> countsPerBucket(kBuckets, 0);
    static const qreal kMarkerSizes[kBuckets] = {6.0, 9.0, 12.0, 15.0};

    for (const auto &p : points) {
        int bucket = range > 0 ? qMin(kBuckets - 1, int((p.v - minVal) / range * kBuckets)) : 0;
        if (!series[bucket]) {
            auto *s = new QScatterSeries();
            s->setName(QString("Bucket %1").arg(bucket + 1));
            s->setMarkerSize(kMarkerSizes[bucket]);
            series[bucket] = s;
        }
        series[bucket]->append(p.x, p.y);
        countsPerBucket[bucket]++;
    }

    m_chart->removeAllSeries();
    m_bucketCount = 0;
    for (int b = 0; b < kBuckets; ++b) {
        if (series[b]) {
            m_chart->addSeries(series[b]);
            ++m_bucketCount;
        }
    }
    m_chart->setTitle(QString("Location Map: %1 vs %2 (%3)")
                           .arg(data.variableNames[xColumn], data.variableNames[yColumn],
                                data.variableNames[valueColumn]));
    m_chart->createDefaultAxes();
}

int LocationMapChartView::bucketCount() const {
    return m_bucketCount;
}

int LocationMapChartView::pointCount() const {
    return m_pointCount;
}
