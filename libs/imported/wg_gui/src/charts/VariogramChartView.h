#pragma once
#include "ChartView.h"
#include <QPointF>   // GW-ADAPT
#include <QVector>   // GW-ADAPT

// GSLIB VARGPLT: renders one or more experimental variograms read from a
// gamv.out-style output file (fixed-column FORTRAN text, NOT Geo-EAS
// format). Each variogram direction in the file becomes its own
// QLineSeries plotting gamma (y) against lag distance (x).
class VariogramChartView : public ChartView {
    Q_OBJECT
public:
    explicit VariogramChartView(QWidget *parent = nullptr);

    // VariogramChartView does not consume GeoEasData; this override exists
    // only to satisfy ChartView's pure-virtual contract. It reports an
    // error via showError() and otherwise does nothing. Use
    // loadVariogramFile() to actually populate the chart.
    void setData(const GeoEasData &data, int column) override;

    // Parses a gamv.out-style variogram output file at `path` and builds
    // one QLineSeries per direction/title header found, added to m_chart.
    // Calls showError() if the file can't be opened or no series could be
    // built.
    void loadVariogramFile(const QString &path);

    // Number of variogram series built by the most recent
    // loadVariogramFile() call (0 if it hasn't been called, or the last
    // call failed). Lets tests verify parsing without asserting on pixel
    // output.
    int seriesCount() const;

    // GW-ADAPT: in-memory entry point for the Workbench (session
    // ExperimentalVariogram curves and model overlays) instead of a gamv.out
    // file. Experimental curves are drawn as lines with point markers, model
    // curves as dashed lines without markers. Empty series are skipped;
    // showError() when nothing is left. seriesCount() counts both kinds,
    // modelSeriesCount() only the model curves.
    struct Series {
        QString name;
        QVector<QPointF> points;   // (lag distance, gamma)
        bool model = false;
    };
    void setVariogramSeries(const QString &title, const QVector<Series> &series);
    int modelSeriesCount() const;

private:
    int m_seriesCount = 0;
    int m_modelSeriesCount = 0;   // GW-ADAPT
};
