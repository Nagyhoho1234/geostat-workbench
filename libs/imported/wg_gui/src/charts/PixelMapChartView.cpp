#include "PixelMapChartView.h"
#include <QVBoxLayout>
#include <QImage>
#include <QColor>
#include <algorithm>
#include <cmath>

PixelMapChartView::PixelMapChartView(QWidget *parent) : QWidget(parent) {
    m_label = new QLabel(this);
    m_label->setAlignment(Qt::AlignCenter);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_label);
}

QColor PixelMapChartView::colorForNum(int colorNum) const {
    // Procedurally generate a visually distinct color for any colorNum,
    // rather than indexing into a small fixed table that aliases once
    // colorNum exceeds the table size (schemas/pixelplt.json's ncat has
    // no enforced upper bound, so this genuinely happens in practice).
    // Golden-angle hue stepping (~137 degrees per step) decorrelates
    // consecutive hues so adjacent colorNum values don't look similar
    // either.
    int hue = ((colorNum - 1) * 137) % 360;
    if (hue < 0)
        hue += 360;
    return QColor::fromHsv(hue, 200, 220);
}

void PixelMapChartView::showError(const QString &message) {
    m_hasData = false;
    m_pixmap = QPixmap();
    m_label->setPixmap(QPixmap());
    m_label->setText(message);
}

QSize PixelMapChartView::pixmapSize() const {
    return m_hasData ? m_pixmap.size() : QSize();
}

QColor PixelMapChartView::pixelColorAt(int gridX, int gridY) const {
    if (!m_hasData)
        return QColor();
    QImage image = m_pixmap.toImage();
    int py = image.height() - 1 - gridY; // undo setData()'s bottom-up flip
    if (gridX < 0 || gridX >= image.width() || py < 0 || py >= image.height())
        return QColor();
    return image.pixelColor(gridX, py);
}

void PixelMapChartView::setData(const GeoEasData &data, int column, int nx, int ny,
                                 bool categorical, const QVector<Category> &categories) {
    if (column < 0 || column >= data.variableNames.size()) {
        showError("Column out of range");
        return;
    }
    if (nx <= 0 || ny <= 0) {
        showError("Invalid grid dimensions");
        return;
    }
    const int cellCount = nx * ny;
    if (data.rows.size() < cellCount) {
        showError("Not enough rows for nx*ny grid");
        return;
    }

    QVector<double> values;
    values.reserve(cellCount);
    for (int i = 0; i < cellCount; ++i) {
        const auto &row = data.rows[i];
        values << (column < row.size() ? row[column] : 0.0);
    }

    // GW-ADAPT: NaN = no data (Workbench grids, UNEST mapped on import):
    // excluded from the gray-ramp range and painted light pink.
    double minVal = 0.0, maxVal = 0.0;
    bool haveFinite = false;
    for (double v : values) {
        if (!std::isfinite(v))
            continue;
        if (!haveFinite) { minVal = maxVal = v; haveFinite = true; }
        minVal = std::min(minVal, v);
        maxVal = std::max(maxVal, v);
    }

    QImage image(nx, ny, QImage::Format_RGB32);
    for (int i = 0; i < cellCount; ++i) {
        int gx = i % nx;
        int gy = i / nx;
        int py = ny - 1 - gy; // flip: grid row 0 ("bottom") paints at image bottom

        QColor color;
        if (!std::isfinite(values[i])) {   // GW-ADAPT: no-data cell
            color = QColor(255, 200, 200);
        } else if (categorical) {
            color = Qt::lightGray;
            int code = int(std::lround(values[i]));
            for (const auto &cat : categories) {
                if (cat.code == code) {
                    color = colorForNum(cat.colorNum);
                    break;
                }
            }
        } else {
            double t = (maxVal > minVal) ? (values[i] - minVal) / (maxVal - minVal) : 0.0;
            int gray = int(std::round(t * 255));
            color = QColor(gray, gray, gray);
        }
        image.setPixelColor(gx, py, color);
    }

    m_pixmap = QPixmap::fromImage(image);
    m_label->setText(QString());
    m_label->setPixmap(m_pixmap);
    m_hasData = true;
}
