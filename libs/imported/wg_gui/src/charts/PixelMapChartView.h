#pragma once
#include <QWidget>
#include <QLabel>
#include <QPixmap>
#include <QVector>
#include "data/GeoEasData.h"

// GSLIB PIXELPLT: renders one column of a gridded GeoEasData as an nx*ny
// raster, one pixel per grid cell. Qt Charts has no heatmap/raster series,
// so this is deliberately NOT built on ChartView/QChart (see Task 60
// brief) -- it paints a QPixmap directly and shows it in a QLabel. It
// mirrors ChartView's spirit (a setData() entry point, a showError()
// helper for bad input) but has its own, independent interface: a
// pixel-map plot additionally needs the grid's nx/ny dimensions, which a
// flat GeoEasData column doesn't carry, plus an optional categorical color
// legend (schemas/pixelplt.json's `categories` repeat group).
class PixelMapChartView : public QWidget {
    Q_OBJECT
public:
    // One entry of pixelplt's `categories` repeat group (schemas/pixelplt.json):
    // maps a data value (`code`) to a `colorNum` (looked up in a small fixed
    // palette -- see colorForNum() in the .cpp) with a free-text `label`.
    struct Category {
        int code = 0;
        int colorNum = 0;
        QString label;
    };

    explicit PixelMapChartView(QWidget *parent = nullptr);

    // Populate (or repopulate) the raster from `column` of `data`, reading
    // the first nx*ny rows as an nx*ny grid in GSLIB's standard x-fastest
    // row-major order (the first nx rows are the bottom grid row, x
    // increasing left to right; each further block of nx rows is the next
    // row up) -- so the pixmap is painted bottom-to-top to keep north "up".
    // When `categorical` is true, each cell's value is matched against
    // `categories`' `code` field and colored via its `colorNum`
    // (unmatched values fall back to light gray). When false, cells are
    // colored with a linear-interpolated grayscale ramp over the column's
    // [min, max]. Calls showError() instead of throwing/asserting for an
    // out-of-range column, non-positive nx/ny, or too few rows to fill the
    // grid.
    void setData(const GeoEasData &data, int column, int nx, int ny,
                 bool categorical = false,
                 const QVector<Category> &categories = {});

    // True once setData() has most recently succeeded in building a pixmap.
    bool hasData() const { return m_hasData; }

    // Size (in pixels/grid cells) of the most recently built pixmap;
    // an invalid QSize() if setData() hasn't succeeded yet.
    QSize pixmapSize() const;

    // Color of the cell at grid coordinates (gridX, gridY), using the same
    // bottom-up convention setData() uses internally (gridY=0 is the
    // "bottom" row, matching GSLIB's row-major-from-bottom .par convention).
    // Returns an invalid QColor() if no data has been set or the
    // coordinates are out of range.
    QColor pixelColorAt(int gridX, int gridY) const;

private:
    // Clears any pixmap and shows `message` as text instead, so an invalid
    // request still renders a visible, non-crashing widget.
    void showError(const QString &message);

    // Maps a pixelplt `colorNum` to a QColor via a small fixed palette.
    QColor colorForNum(int colorNum) const;

    QLabel *m_label;
    QPixmap m_pixmap;
    bool m_hasData = false;
};
