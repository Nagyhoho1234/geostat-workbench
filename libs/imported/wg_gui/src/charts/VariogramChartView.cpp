#include "VariogramChartView.h"
#include <QtCharts/QLineSeries>
#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <QPen>   // GW-ADAPT

VariogramChartView::VariogramChartView(QWidget *parent) : ChartView(parent) {}

void VariogramChartView::setData(const GeoEasData & /*data*/, int /*column*/) {
    showError("VariogramChartView does not consume GeoEasData; use loadVariogramFile() instead");
}

void VariogramChartView::loadVariogramFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_seriesCount = 0;
        showError("Could not open variogram file: " + path);
        return;
    }

    // Each direction in a gamv.out-style file starts with one free-text
    // title/header line, followed by nlag+2 whitespace-separated data lines
    // of the form: lagIndex distance gamma numPairs headMean tailMean
    // (optionally followed by headVariance/tailVariance for covariance-type
    // variograms, which we ignore). A line is treated as a data line only
    // if it has at least 6 tokens and its first four tokens parse as
    // lagIndex(int)/distance(double)/gamma(double)/numPairs(int); anything
    // else (including blank lines) starts a new series or is skipped.
    static const QRegularExpression whitespace("\\s+");
    QVector<QLineSeries *> parsedSeries;
    QLineSeries *currentSeries = nullptr;

    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;

        const QStringList tokens = trimmed.split(whitespace, Qt::SkipEmptyParts);

        bool isDataLine = false;
        double distance = 0.0;
        double gamma = 0.0;
        if (tokens.size() >= 6) {
            bool okLag = false, okDist = false, okGamma = false, okNump = false;
            tokens[0].toInt(&okLag);
            distance = tokens[1].toDouble(&okDist);
            gamma = tokens[2].toDouble(&okGamma);
            tokens[3].toInt(&okNump);
            isDataLine = okLag && okDist && okGamma && okNump;
        }

        if (!isDataLine) {
            // Title/header line: begin a new series named after it.
            currentSeries = new QLineSeries();
            currentSeries->setName(trimmed);
            parsedSeries << currentSeries;
            continue;
        }

        if (!currentSeries) {
            // Data line encountered before any header; skip defensively
            // rather than crash.
            continue;
        }
        currentSeries->append(distance, gamma);
    }

    m_chart->removeAllSeries();
    m_seriesCount = 0;
    m_modelSeriesCount = 0;   // GW-ADAPT
    for (QLineSeries *series : parsedSeries) {
        if (series->count() == 0) {
            delete series;
            continue;
        }
        m_chart->addSeries(series);
        ++m_seriesCount;
    }

    if (m_seriesCount == 0) {
        showError("No variogram series found in file");
        return;
    }

    m_chart->setTitle("Variogram: " + path);
    m_chart->createDefaultAxes();
}

int VariogramChartView::seriesCount() const {
    return m_seriesCount;
}

// GW-ADAPT: see the header.
void VariogramChartView::setVariogramSeries(const QString &title, const QVector<Series> &series) {
    m_chart->removeAllSeries();
    m_seriesCount = 0;
    m_modelSeriesCount = 0;
    for (const Series &s : series) {
        if (s.points.isEmpty())
            continue;
        auto *line = new QLineSeries();
        line->setName(s.name);
        line->append(QList<QPointF>(s.points.cbegin(), s.points.cend()));
        if (s.model) {
            QPen pen = line->pen();
            pen.setStyle(Qt::DashLine);
            line->setPen(pen);
            ++m_modelSeriesCount;
        } else {
            line->setPointsVisible(true);
        }
        m_chart->addSeries(line);
        ++m_seriesCount;
    }
    if (m_seriesCount == 0) {
        showError("No variogram series to show");
        return;
    }
    m_chart->setTitle(title);
    m_chart->createDefaultAxes();
}

// GW-ADAPT
int VariogramChartView::modelSeriesCount() const {
    return m_modelSeriesCount;
}
