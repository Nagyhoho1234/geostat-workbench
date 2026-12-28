#pragma once
// =============================================================================
//  charts/grid_slice_view.hpp — one plane of a Grid band, a GridStack
//  realization or a VariogramMap, drawn with WinGslib's PixelMapChartView
// =============================================================================
//  Controls: band (Grid) or realization (GridStack), plane (XY / XZ / YZ),
//  slice index along the normal axis (with its coordinate). 2D grids show
//  the single XY plane. The view keeps a snapshot of the object, so it stays
//  valid when the project replaces or removes it; refresh() re-reads.
// =============================================================================

#include "charts/session_data.hpp"

#include "gw/model/project.hpp"

#include <QWidget>

#include <memory>
#include <optional>

class PixelMapChartView;
class QComboBox;
class QLabel;
class QSlider;
class QSpinBox;

namespace gw::ui::charts {

class GridSliceView : public QWidget {
    Q_OBJECT
public:
    explicit GridSliceView(const Project& project, QWidget* parent = nullptr);

    // Grid, GridStack or VariogramMap; false (and a message) for anything else.
    bool setSource(ObjectId id);
    void refresh();

    void setBand(int band);                 // Grid only
    void setRealization(std::int64_t ireal); // GridStack only (0-based)
    void setAxis(SliceAxis axis);
    void setSliceIndex(std::int64_t index);

    [[nodiscard]] std::optional<ObjectId> source() const noexcept { return source_; }
    [[nodiscard]] int bandCount() const;
    [[nodiscard]] std::int64_t realizationCount() const;
    [[nodiscard]] std::int64_t sliceCount() const;
    [[nodiscard]] SliceAxis axis() const noexcept { return axis_; }
    [[nodiscard]] std::int64_t sliceIndex() const noexcept { return index_; }
    [[nodiscard]] const GridSlice& currentSlice() const noexcept { return slice_; }
    [[nodiscard]] QString errorText() const { return error_; }
    [[nodiscard]] PixelMapChartView* pixelMap() const noexcept { return pixmap_; }

signals:
    void sliceChanged();

private:
    void rebuildControls();
    void redraw();
    [[nodiscard]] const GridDef* def() const;

    const Project& project_;
    std::optional<ObjectId> source_;
    std::shared_ptr<const ObjectValue> snapshot_;
    int band_ = 0;
    std::int64_t real_ = 0;
    SliceAxis axis_ = SliceAxis::XY;
    std::int64_t index_ = 0;
    GridSlice slice_;
    QString error_;
    bool updating_ = false;

    QComboBox* band_box_ = nullptr;
    QSpinBox* real_box_ = nullptr;
    QComboBox* axis_box_ = nullptr;
    QSlider* slider_ = nullptr;
    QLabel* pos_label_ = nullptr;
    QLabel* range_label_ = nullptr;
    PixelMapChartView* pixmap_ = nullptr;
};

}  // namespace gw::ui::charts
