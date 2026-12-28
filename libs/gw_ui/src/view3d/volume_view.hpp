#pragma once
// =============================================================================
//  view3d/volume_view.hpp — 3D view of a Grid band or a GridStack
//  realization (WS12): three orthogonal slice views and a 3D view
// =============================================================================
//  VTK is not part of the dependency set (vcpkg.json), so the 3D view is drawn
//  with QPainter (decision E-WS12-1): an orthographic camera (azimuth,
//  elevation, vertical exaggeration) and textured quads. A planar rectangle
//  maps to the screen by an affine transform under parallel projection, so
//  each face is one QPainter::drawImage with a QTransform; faces are sorted
//  far to near (painter's algorithm), which is exact for the axis-aligned
//  quads drawn here (planes are split at their intersection lines).
//
//    Slices mode  the three planes through the cursor cell (XY level,
//                 XZ north section, YZ east section)
//    Block mode   the whole voxel block by its visible outer faces
//    Cutaway mode the block cut at the cursor: along each axis the part on
//                 the far side of the cursor from the camera is kept
//                 (cursor cell included), so the cut faces face the viewer
//
//  Slice views (2D) show the same three planes with the cursor cross; a click
//  moves the cursor. NaN cells are transparent (3D) / light grey (2D). The
//  colour scale is shared (min..max of the finite values of the shown band
//  or realization, or a fixed range).
//
//  The view keeps a snapshot of the object; it follows the session's project
//  through ProjectEvents (Modified reloads, Removed shows a message; a project
//  replacement clears the view). It never calls into the project from its
//  destructor, so it may outlive the Session. renderImage() draws the 3D view
//  offscreen (tests, export).
// =============================================================================

#include "gw/model/project.hpp"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QWidget>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class QComboBox;
class QLabel;
class QSpinBox;
class QDoubleSpinBox;

namespace gw::ui {
class Session;
}

namespace gw::ui::view3d {

enum class Plane { XY, XZ, YZ };    // XY = constant z (level), XZ = constant y, YZ = constant x
enum class Mode { Slices, Block, Cutaway };

// Colour scale (perceptual, viridis-like); t is clamped to [0, 1].
[[nodiscard]] QRgb scale_color(double t) noexcept;

// One band of a grid in float32 (GSLIB order) with its value range.
struct Volume {
    GridDef def;
    std::vector<float> values;
    double vmin = 0.0, vmax = 1.0;   // finite values; equal when constant
    std::int64_t finite = 0;
};
[[nodiscard]] Volume make_volume(const GridDef&, std::span<const double>);
[[nodiscard]] Volume make_volume(const GridDef&, std::span<const float>);

// Image of one plane: width = cells along the first axis (x for XY/XZ, y for
// YZ), height = cells along the second axis, row 0 = the highest coordinate
// (north / top up). NaN cells are transparent.
[[nodiscard]] QImage plane_image(const Volume&, Plane, std::int64_t index, double vmin, double vmax);

// Orthographic camera.
struct Camera {
    double azimuth = 30.0;      // degrees, rotation of the scene about z (view from the south-west at 30–60)
    double elevation = 30.0;    // degrees above the horizon
    double exaggeration = 1.0;  // vertical
};

// Draws the 3D view of `vol` into `target` (inside rect). cursor = (ix, iy, iz).
void render_volume(QPainter& p, const QRectF& rect, const Volume& vol, Mode mode,
                   const std::array<std::int64_t, 3>& cursor, const Camera& cam, double vmin, double vmax);

class SliceCanvas;
class VolumeCanvas;

class VolumeView : public QWidget {
    Q_OBJECT
public:
    explicit VolumeView(Session* session, QWidget* parent = nullptr);
    ~VolumeView() override;

    // Grid or GridStack; false (and errorText()) for anything else.
    bool setSource(ObjectId id);
    void refresh();
    void setBand(int band);                   // Grid
    void setRealization(std::int64_t ireal);  // GridStack (0-based)
    void setMode(Mode mode);
    void setCursor(std::int64_t ix, std::int64_t iy, std::int64_t iz);
    void setCamera(const Camera& cam);
    // Fixed colour range; std::nullopt = the shown values' min..max.
    void setColorRange(std::optional<std::pair<double, double>> range);

    [[nodiscard]] std::optional<ObjectId> source() const noexcept { return source_; }
    [[nodiscard]] const Volume& volume() const noexcept { return vol_; }
    [[nodiscard]] Mode mode() const noexcept { return mode_; }
    [[nodiscard]] std::array<std::int64_t, 3> cursor() const noexcept { return cursor_; }
    [[nodiscard]] const Camera& camera() const noexcept { return cam_; }
    [[nodiscard]] std::pair<double, double> colorRange() const;
    [[nodiscard]] double valueAtCursor() const;   // NaN when empty
    [[nodiscard]] int bandCount() const;
    [[nodiscard]] std::int64_t realizationCount() const;
    [[nodiscard]] QString errorText() const { return error_; }
    [[nodiscard]] QImage planeImage(Plane plane) const;   // current cursor plane
    [[nodiscard]] QImage renderImage(const QSize& size) const;
    [[nodiscard]] SliceCanvas* sliceCanvas(Plane plane) const;
    [[nodiscard]] VolumeCanvas* volumeCanvas() const noexcept { return canvas3d_; }

signals:
    void cursorChanged();
    void sourceChanged();

private:
    void onProjectEvents(const QList<ChangeEvent>& events);
    void reload();
    void rebuildControls();
    void updateViews();
    [[nodiscard]] const GridDef* def() const;

    Session* session_;
    std::optional<ObjectId> source_;
    std::shared_ptr<const ObjectValue> snapshot_;
    int band_ = 0;
    std::int64_t real_ = 0;
    Mode mode_ = Mode::Slices;
    std::array<std::int64_t, 3> cursor_{0, 0, 0};
    Camera cam_;
    std::optional<std::pair<double, double>> range_;
    Volume vol_;
    QString error_;
    bool updating_ = false;

    QLabel* title_ = nullptr;
    QComboBox* band_box_ = nullptr;
    QSpinBox* real_box_ = nullptr;
    QComboBox* mode_box_ = nullptr;
    QSpinBox* cur_box_[3] = {nullptr, nullptr, nullptr};
    QDoubleSpinBox* exag_box_ = nullptr;
    QLabel* value_label_ = nullptr;
    QLabel* range_label_ = nullptr;
    SliceCanvas* slices_[3] = {nullptr, nullptr, nullptr};
    VolumeCanvas* canvas3d_ = nullptr;
};

// 2D plane with the cursor cross; click = pick.
class SliceCanvas : public QWidget {
    Q_OBJECT
public:
    SliceCanvas(Plane plane, QWidget* parent = nullptr);
    void setImage(QImage image, double cell_w, double cell_h, QPointF cursor_cell);
    [[nodiscard]] Plane plane() const noexcept { return plane_; }
    [[nodiscard]] const QImage& image() const noexcept { return image_; }
    // Widget point → (u, v) cell of the plane (v counted from the bottom); nullopt outside.
    [[nodiscard]] std::optional<std::pair<std::int64_t, std::int64_t>> cellAt(const QPointF& pos) const;
    [[nodiscard]] QRectF imageRect() const;
    QSize sizeHint() const override { return {240, 200}; }

signals:
    void cellPicked(std::int64_t u, std::int64_t v);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;

private:
    Plane plane_;
    QImage image_;
    double cell_w_ = 1, cell_h_ = 1;
    QPointF cursor_;
};

// 3D view; drag = rotate (azimuth, elevation), wheel = exaggeration.
class VolumeCanvas : public QWidget {
    Q_OBJECT
public:
    explicit VolumeCanvas(VolumeView* view);
    QSize sizeHint() const override { return {320, 260}; }

signals:
    void cameraDragged(double dazimuth, double delevation);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;

private:
    VolumeView* view_;
    QPointF last_;
};

}  // namespace gw::ui::view3d
