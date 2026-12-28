#include "charts/grid_slice_view.hpp"

#include "gui/charts/PixelMapChartView.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::ui::charts {

GridSliceView::GridSliceView(const Project& project, QWidget* parent) : QWidget(parent), project_(project) {
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout();
    band_box_ = new QComboBox(this);
    real_box_ = new QSpinBox(this);
    real_box_->setPrefix(tr("realization "));
    axis_box_ = new QComboBox(this);
    axis_box_->addItem(tr("XY (level)"), static_cast<int>(SliceAxis::XY));
    axis_box_->addItem(tr("XZ (north section)"), static_cast<int>(SliceAxis::XZ));
    axis_box_->addItem(tr("YZ (east section)"), static_cast<int>(SliceAxis::YZ));
    slider_ = new QSlider(Qt::Horizontal, this);
    pos_label_ = new QLabel(this);
    bar->addWidget(band_box_);
    bar->addWidget(real_box_);
    bar->addWidget(axis_box_);
    bar->addWidget(slider_, 1);
    bar->addWidget(pos_label_);
    layout->addLayout(bar);
    pixmap_ = new PixelMapChartView(this);
    layout->addWidget(pixmap_, 1);
    range_label_ = new QLabel(this);
    layout->addWidget(range_label_);

    connect(band_box_, &QComboBox::currentIndexChanged, this, [this](int i) { if (!updating_) setBand(i); });
    connect(real_box_, &QSpinBox::valueChanged, this, [this](int v) { if (!updating_) setRealization(v - 1); });
    connect(axis_box_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (!updating_) setAxis(static_cast<SliceAxis>(axis_box_->itemData(i).toInt()));
    });
    connect(slider_, &QSlider::valueChanged, this, [this](int v) { if (!updating_) setSliceIndex(v); });
    rebuildControls();
}

const GridDef* GridSliceView::def() const {
    if (!snapshot_) return nullptr;
    if (const auto* g = std::get_if<Grid>(snapshot_.get())) return &g->def;
    if (const auto* s = std::get_if<GridStack>(snapshot_.get())) return &s->def();
    if (const auto* m = std::get_if<VariogramMap>(snapshot_.get())) return &m->lag_grid;
    return nullptr;
}

bool GridSliceView::setSource(ObjectId id) {
    source_ = id;
    snapshot_ = project_.snapshot(id);
    band_ = 0;
    real_ = 0;
    index_ = 0;
    axis_ = SliceAxis::XY;
    if (!def()) {
        snapshot_.reset();
        error_ = tr("Not a grid, realization stack or variogram map");
        rebuildControls();
        return false;
    }
    rebuildControls();
    redraw();
    return error_.isEmpty();
}

void GridSliceView::refresh() {
    if (!source_) return;
    snapshot_ = project_.snapshot(*source_);
    if (!def()) {
        snapshot_.reset();
        error_ = tr("The object was removed");
        rebuildControls();
        return;
    }
    band_ = std::clamp(band_, 0, std::max(0, bandCount() - 1));
    real_ = std::clamp<std::int64_t>(real_, 0, std::max<std::int64_t>(0, realizationCount() - 1));
    index_ = std::clamp<std::int64_t>(index_, 0, std::max<std::int64_t>(0, sliceCount() - 1));
    rebuildControls();
    redraw();
}

int GridSliceView::bandCount() const {
    if (!snapshot_) return 0;
    if (const auto* g = std::get_if<Grid>(snapshot_.get())) return static_cast<int>(g->bands.size());
    return 1;
}

std::int64_t GridSliceView::realizationCount() const {
    if (!snapshot_) return 0;
    if (const auto* s = std::get_if<GridStack>(snapshot_.get())) return s->realizations();
    return 1;
}

std::int64_t GridSliceView::sliceCount() const {
    const GridDef* d = def();
    return d ? slice_count(*d, axis_) : 0;
}

void GridSliceView::setBand(int band) {
    if (band < 0 || band >= bandCount() || band == band_) return;
    band_ = band;
    redraw();
}

void GridSliceView::setRealization(std::int64_t ireal) {
    if (ireal < 0 || ireal >= realizationCount() || ireal == real_) return;
    real_ = ireal;
    redraw();
}

void GridSliceView::setAxis(SliceAxis axis) {
    if (axis == axis_) return;
    axis_ = axis;
    index_ = 0;
    rebuildControls();
    redraw();
}

void GridSliceView::setSliceIndex(std::int64_t index) {
    if (index < 0 || index >= sliceCount() || index == index_) return;
    index_ = index;
    redraw();
}

void GridSliceView::rebuildControls() {
    updating_ = true;
    const GridDef* d = def();
    band_box_->clear();
    if (const auto* g = snapshot_ ? std::get_if<Grid>(snapshot_.get()) : nullptr) {
        for (std::size_t i = 0; i < g->bands.size(); ++i)
            band_box_->addItem(i < g->band_names.size() ? QString::fromStdString(g->band_names[i])
                                                        : tr("band %1").arg(i + 1));
        band_box_->setCurrentIndex(band_);
    }
    band_box_->setVisible(band_box_->count() > 1);
    const std::int64_t nreal = realizationCount();
    real_box_->setVisible(snapshot_ && std::holds_alternative<GridStack>(*snapshot_));
    real_box_->setRange(1, static_cast<int>(std::clamp<std::int64_t>(nreal, 1, std::numeric_limits<int>::max())));
    real_box_->setValue(static_cast<int>(real_ + 1));
    axis_box_->setVisible(d && !d->is2d());
    axis_box_->setCurrentIndex(axis_box_->findData(static_cast<int>(axis_)));
    const std::int64_t n = sliceCount();
    slider_->setVisible(n > 1);
    slider_->setRange(0, static_cast<int>(std::max<std::int64_t>(0, n - 1)));
    slider_->setValue(static_cast<int>(index_));
    pos_label_->setVisible(n > 1);
    updating_ = false;
}

void GridSliceView::redraw() {
    error_.clear();
    const GridDef* d = def();
    if (!d) {
        error_ = tr("No grid");
        return;
    }
    Result<GridSlice> r = make_gw_error(gs::core::ErrorCode::InvalidArgument, "gw.ui.bad_band", "no data");
    QString name;
    if (const auto* g = std::get_if<Grid>(snapshot_.get())) {
        if (band_ < static_cast<int>(g->bands.size())) {
            r = extract_slice(*d, std::span<const double>(g->bands[static_cast<std::size_t>(band_)]), axis_, index_);
            name = band_ < static_cast<int>(g->band_names.size())
                       ? QString::fromStdString(g->band_names[static_cast<std::size_t>(band_)])
                       : QStringLiteral("value");
        }
    } else if (const auto* s = std::get_if<GridStack>(snapshot_.get())) {
        auto values = s->read(real_);
        if (values) r = extract_slice(*d, std::span<const float>(values.value()), axis_, index_);
        else r = values.error();
        name = tr("realization %1").arg(real_ + 1);
    } else if (const auto* m = std::get_if<VariogramMap>(snapshot_.get())) {
        r = extract_slice(*d, std::span<const double>(m->values), axis_, index_);
        name = QStringLiteral("gamma");
    }
    if (!r) {
        error_ = QString::fromStdString(r.error().message);
        slice_ = {};
        range_label_->setText(error_);
        return;
    }
    slice_ = std::move(r).value();
    pixmap_->setData(to_geoeas(slice_, name), 0, static_cast<int>(slice_.width), static_cast<int>(slice_.height));

    // Coordinate of the plane along the normal axis, and the value range.
    double coord = 0;
    switch (axis_) {
        case SliceAxis::XY: coord = d->zmn + static_cast<double>(index_) * d->zsiz; break;
        case SliceAxis::XZ: coord = d->ymn + static_cast<double>(index_) * d->ysiz; break;
        case SliceAxis::YZ: coord = d->xmn + static_cast<double>(index_) * d->xsiz; break;
    }
    static const char* normal[] = {"z", "y", "x"};
    pos_label_->setText(QStringLiteral("%1 = %2 (%3/%4)")
                            .arg(QLatin1String(normal[static_cast<int>(axis_)]))
                            .arg(coord, 0, 'g', 8)
                            .arg(index_ + 1)
                            .arg(sliceCount()));
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    std::size_t nodata = 0;
    for (double v : slice_.values) {
        if (!std::isfinite(v)) { ++nodata; continue; }
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    range_label_->setText(lo <= hi ? tr("%1: %2 … %3 (black … white), %4 no-data cells (pink)")
                                         .arg(name).arg(lo, 0, 'g', 6).arg(hi, 0, 'g', 6).arg(nodata)
                                   : tr("%1: no data").arg(name));
    emit sliceChanged();
}

}  // namespace gw::ui::charts
