#include "view3d/volume_view.hpp"

#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSpinBox>
#include <QTransform>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace gw::ui::view3d {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

struct P3 {
    double x = 0, y = 0, z = 0;
};
P3 operator+(P3 a, P3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
P3 operator*(P3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }

// Orthographic projection of local box coordinates (origin at the grid's min
// corner, z already exaggerated).
struct Projector {
    double ct, st, cp, sp;
    P3 centre;
    double scale = 1, ox = 0, oy = 0;

    Projector(const Camera& cam, P3 c) : centre(c) {
        const double t = cam.azimuth * std::numbers::pi / 180.0, p = cam.elevation * std::numbers::pi / 180.0;
        ct = std::cos(t);
        st = std::sin(t);
        cp = std::cos(p);
        sp = std::sin(p);
    }
    // (screen x, screen y up, depth: larger = farther)
    [[nodiscard]] std::array<double, 3> view(P3 q) const {
        const double x = q.x - centre.x, y = q.y - centre.y, z = q.z - centre.z;
        const double xr = x * ct - y * st, yr = x * st + y * ct;
        return {xr, yr * sp + z * cp, yr * cp - z * sp};
    }
    [[nodiscard]] QPointF screen(P3 q) const {
        const auto v = view(q);
        return {ox + scale * v[0], oy - scale * v[1]};
    }
    [[nodiscard]] double depth(P3 q) const { return view(q)[2]; }
    // Unit vector from the scene towards the camera, in scene coordinates.
    [[nodiscard]] P3 toward_camera() const { return {-cp * st, -cp * ct, sp}; }
};

struct Quad {
    QImage img;   // row 0 = top of the face (along +b)
    P3 o, a, b;   // corner, edge along image x, edge along image -y
    double depth = 0;
};

void draw_quad(QPainter& p, const Projector& pr, const Quad& q) {
    if (q.img.isNull() || q.img.width() <= 0 || q.img.height() <= 0) return;
    const QPointF tl = pr.screen(q.o + q.b);
    const QPointF tr = pr.screen(q.o + q.b + q.a);
    const QPointF bl = pr.screen(q.o);
    const QPointF A = tr - tl, D = bl - tl;   // image x, image y directions on screen
    const double w = q.img.width(), h = q.img.height();
    const double det = A.x() * D.y() - A.y() * D.x();
    if (std::abs(det) < 1e-6) return;   // edge-on
    QTransform t(A.x() / w, A.y() / w, D.x() / h, D.y() / h, tl.x(), tl.y());
    p.save();
    p.setTransform(t, true);
    p.drawImage(QRectF(0, 0, w, h), q.img);
    p.restore();
}

// Physical placement of a plane's (u, v) cell rectangle.
struct PlaneGeom {
    P3 o, a, b;
};
PlaneGeom plane_geom(const GridDef& d, double ez, Plane plane, double pos, double u0, double u1, double v0,
                     double v1) {
    // pos: coordinate along the normal (local units); u/v in cells.
    switch (plane) {
        case Plane::XY:
            return {{u0 * d.xsiz, v0 * d.ysiz, pos}, {(u1 - u0) * d.xsiz, 0, 0}, {0, (v1 - v0) * d.ysiz, 0}};
        case Plane::XZ:
            return {{u0 * d.xsiz, pos, v0 * d.zsiz * ez}, {(u1 - u0) * d.xsiz, 0, 0}, {0, 0, (v1 - v0) * d.zsiz * ez}};
        case Plane::YZ:
            return {{pos, u0 * d.ysiz, v0 * d.zsiz * ez}, {0, (u1 - u0) * d.ysiz, 0}, {0, 0, (v1 - v0) * d.zsiz * ez}};
    }
    return {};
}

std::array<std::int64_t, 2> plane_size(const GridDef& d, Plane p) {
    switch (p) {
        case Plane::XY: return {d.nx, d.ny};
        case Plane::XZ: return {d.nx, d.nz};
        case Plane::YZ: return {d.ny, d.nz};
    }
    return {1, 1};
}

// Sub-image of the cells u ∈ [u0, u1), v ∈ [v0, v1) of a plane image whose
// pixels are `k` × `k` per cell (row 0 = top).
QImage sub_image(const QImage& img, int k, double u0, double u1, double v0, double v1) {
    const int H = img.height();
    const int x0 = static_cast<int>(std::lround(u0 * k)), x1 = static_cast<int>(std::lround(u1 * k));
    const int y0 = H - static_cast<int>(std::lround(v1 * k)), y1 = H - static_cast<int>(std::lround(v0 * k));
    if (x1 <= x0 || y1 <= y0) return {};
    return img.copy(x0, y0, x1 - x0, y1 - y0);
}

Quad make_quad(const Projector& pr, const QImage& img, int k, const GridDef& d, double ez, Plane plane, double pos,
               double u0, double u1, double v0, double v1) {
    Quad q;
    const auto g = plane_geom(d, ez, plane, pos, u0, u1, v0, v1);
    q.o = g.o;
    q.a = g.a;
    q.b = g.b;
    q.img = sub_image(img, k, u0, u1, v0, v1);
    q.depth = pr.depth(q.o + q.a * 0.5 + q.b * 0.5);
    return q;
}

template <class T>
Volume make_volume_impl(const GridDef& def, std::span<const T> v) {
    Volume vol;
    vol.def = def;
    vol.values.resize(v.size());
    double mn = std::numeric_limits<double>::infinity(), mx = -mn;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const double x = static_cast<double>(v[i]);
        vol.values[i] = static_cast<float>(x);
        if (std::isfinite(x)) {
            mn = std::min(mn, x);
            mx = std::max(mx, x);
            ++vol.finite;
        }
    }
    if (vol.finite > 0) {
        vol.vmin = mn;
        vol.vmax = mx;
    }
    return vol;
}

}  // namespace

QRgb scale_color(double t) noexcept {
    // Viridis-like stops.
    static constexpr double stops[][3] = {
        {68, 1, 84}, {59, 82, 139}, {33, 145, 140}, {94, 201, 98}, {253, 231, 37}};
    if (!std::isfinite(t)) t = 0;
    t = std::clamp(t, 0.0, 1.0) * 4.0;
    const int i = std::min(3, static_cast<int>(t));
    const double f = t - i;
    auto c = [&](int k) { return static_cast<int>(std::lround(stops[i][k] + f * (stops[i + 1][k] - stops[i][k]))); };
    return qRgb(c(0), c(1), c(2));
}

Volume make_volume(const GridDef& def, std::span<const double> v) { return make_volume_impl(def, v); }
Volume make_volume(const GridDef& def, std::span<const float> v) { return make_volume_impl(def, v); }

QImage plane_image(const Volume& vol, Plane plane, std::int64_t index, double vmin, double vmax) {
    const GridDef& d = vol.def;
    if (static_cast<std::int64_t>(vol.values.size()) != d.cell_count()) return {};
    const auto [w, h] = plane_size(d, plane);
    const std::int64_t nmax = plane == Plane::XY ? d.nz : plane == Plane::XZ ? d.ny : d.nx;
    if (index < 0 || index >= nmax) return {};
    QImage img(static_cast<int>(w), static_cast<int>(h), QImage::Format_ARGB32);
    const double span = vmax > vmin ? vmax - vmin : 1.0;
    for (std::int64_t v = 0; v < h; ++v) {
        auto* line = reinterpret_cast<QRgb*>(img.scanLine(static_cast<int>(h - 1 - v)));
        for (std::int64_t u = 0; u < w; ++u) {
            std::int64_t ix = 0, iy = 0, iz = 0;
            switch (plane) {
                case Plane::XY: ix = u; iy = v; iz = index; break;
                case Plane::XZ: ix = u; iy = index; iz = v; break;
                case Plane::YZ: ix = index; iy = u; iz = v; break;
            }
            const double x = vol.values[static_cast<std::size_t>(d.index(ix, iy, iz))];
            line[u] = std::isfinite(x) ? scale_color((x - vmin) / span) : qRgba(0, 0, 0, 0);
        }
    }
    return img;
}

void render_volume(QPainter& p, const QRectF& rect, const Volume& vol, Mode mode,
                   const std::array<std::int64_t, 3>& cursor, const Camera& cam, double vmin, double vmax) {
    const GridDef& d = vol.def;
    if (static_cast<std::int64_t>(vol.values.size()) != d.cell_count() || d.cell_count() == 0) return;
    const double ez = cam.exaggeration > 0 ? cam.exaggeration : 1.0;
    const P3 ext{static_cast<double>(d.nx) * d.xsiz, static_cast<double>(d.ny) * d.ysiz,
                 static_cast<double>(d.nz) * d.zsiz * ez};
    Projector pr(cam, ext * 0.5);
    // Fit the full box.
    double mnx = 1e300, mxx = -1e300, mny = 1e300, mxy = -1e300;
    for (int i = 0; i < 8; ++i) {
        const P3 c{(i & 1) ? ext.x : 0, (i & 2) ? ext.y : 0, (i & 4) ? ext.z : 0};
        const auto v = pr.view(c);
        mnx = std::min(mnx, v[0]);
        mxx = std::max(mxx, v[0]);
        mny = std::min(mny, v[1]);
        mxy = std::max(mxy, v[1]);
    }
    const double margin = 12;
    const double sw = std::max(1e-12, mxx - mnx), sh = std::max(1e-12, mxy - mny);
    pr.scale = std::min((rect.width() - 2 * margin) / sw, (rect.height() - 2 * margin) / sh);
    if (!(pr.scale > 0)) return;
    pr.ox = rect.center().x() - pr.scale * (mnx + mxx) / 2;
    pr.oy = rect.center().y() + pr.scale * (mny + mxy) / 2;

    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.setRenderHint(QPainter::Antialiasing, true);
    std::vector<Quad> quads;
    const auto cx = std::clamp<std::int64_t>(cursor[0], 0, d.nx - 1);
    const auto cy = std::clamp<std::int64_t>(cursor[1], 0, d.ny - 1);
    const auto cz = std::clamp<std::int64_t>(cursor[2], 0, d.nz - 1);

    if (mode == Mode::Slices) {
        // Planes through the cursor cell centres, split at their intersection
        // lines (images at 2 px per cell so the split falls on a pixel edge).
        const int k = 2;
        auto img2 = [&](Plane pl, std::int64_t idx) {
            QImage im = plane_image(vol, pl, idx, vmin, vmax);
            return im.scaled(im.width() * k, im.height() * k, Qt::IgnoreAspectRatio, Qt::FastTransformation);
        };
        const double hx = static_cast<double>(cx) + 0.5, hy = static_cast<double>(cy) + 0.5,
                     hz = static_cast<double>(cz) + 0.5;
        const QImage ixy = img2(Plane::XY, cz), ixz = img2(Plane::XZ, cy), iyz = img2(Plane::YZ, cx);
        const double nx = static_cast<double>(d.nx), ny = static_cast<double>(d.ny), nz = static_cast<double>(d.nz);
        for (auto [u0, u1] : {std::pair{0.0, hx}, std::pair{hx, nx}})
            for (auto [v0, v1] : {std::pair{0.0, hy}, std::pair{hy, ny}})
                quads.push_back(make_quad(pr, ixy, k, d, ez, Plane::XY, hz * d.zsiz * ez, u0, u1, v0, v1));
        for (auto [u0, u1] : {std::pair{0.0, hx}, std::pair{hx, nx}})
            for (auto [v0, v1] : {std::pair{0.0, hz}, std::pair{hz, nz}})
                quads.push_back(make_quad(pr, ixz, k, d, ez, Plane::XZ, hy * d.ysiz, u0, u1, v0, v1));
        for (auto [u0, u1] : {std::pair{0.0, hy}, std::pair{hy, ny}})
            for (auto [v0, v1] : {std::pair{0.0, hz}, std::pair{hz, nz}})
                quads.push_back(make_quad(pr, iyz, k, d, ez, Plane::YZ, hx * d.xsiz, u0, u1, v0, v1));
    } else {
        // Sub-block [x0, x1) × [y0, y1) × [z0, z1) in cells; visible faces only.
        std::int64_t x0 = 0, x1 = d.nx, y0 = 0, y1 = d.ny, z0 = 0, z1 = d.nz;
        const P3 c = pr.toward_camera();
        if (mode == Mode::Cutaway) {
            if (c.x > 0) x1 = cx + 1; else x0 = cx;
            if (c.y > 0) y1 = cy + 1; else y0 = cy;
            if (c.z > 0) z1 = cz + 1; else z0 = cz;
        }
        const double X0 = static_cast<double>(x0), X1 = static_cast<double>(x1), Y0 = static_cast<double>(y0),
                     Y1 = static_cast<double>(y1), Z0 = static_cast<double>(z0), Z1 = static_cast<double>(z1);
        if (c.z > 1e-9)
            quads.push_back(make_quad(pr, plane_image(vol, Plane::XY, z1 - 1, vmin, vmax), 1, d, ez, Plane::XY,
                                      Z1 * d.zsiz * ez, X0, X1, Y0, Y1));
        if (c.z < -1e-9)
            quads.push_back(make_quad(pr, plane_image(vol, Plane::XY, z0, vmin, vmax), 1, d, ez, Plane::XY,
                                      Z0 * d.zsiz * ez, X0, X1, Y0, Y1));
        if (c.y > 1e-9)
            quads.push_back(make_quad(pr, plane_image(vol, Plane::XZ, y1 - 1, vmin, vmax), 1, d, ez, Plane::XZ,
                                      Y1 * d.ysiz, X0, X1, Z0, Z1));
        if (c.y < -1e-9)
            quads.push_back(make_quad(pr, plane_image(vol, Plane::XZ, y0, vmin, vmax), 1, d, ez, Plane::XZ,
                                      Y0 * d.ysiz, X0, X1, Z0, Z1));
        if (c.x > 1e-9)
            quads.push_back(make_quad(pr, plane_image(vol, Plane::YZ, x1 - 1, vmin, vmax), 1, d, ez, Plane::YZ,
                                      X1 * d.xsiz, Y0, Y1, Z0, Z1));
        if (c.x < -1e-9)
            quads.push_back(make_quad(pr, plane_image(vol, Plane::YZ, x0, vmin, vmax), 1, d, ez, Plane::YZ,
                                      X0 * d.xsiz, Y0, Y1, Z0, Z1));
    }
    std::sort(quads.begin(), quads.end(), [](const Quad& a, const Quad& b) { return a.depth > b.depth; });
    for (const auto& q : quads) draw_quad(p, pr, q);

    // Bounding box and axis labels.
    QPen pen(QColor(90, 90, 90));
    pen.setWidthF(1.0);
    p.setPen(pen);
    auto corner = [&](int i) { return P3{(i & 1) ? ext.x : 0, (i & 2) ? ext.y : 0, (i & 4) ? ext.z : 0}; };
    for (int i = 0; i < 8; ++i)
        for (int bit : {1, 2, 4})
            if (!(i & bit)) p.drawLine(pr.screen(corner(i)), pr.screen(corner(i | bit)));
    p.setPen(QColor(40, 40, 40));
    p.drawText(pr.screen(P3{ext.x, 0, 0}) + QPointF(4, 12), QStringLiteral("E"));
    p.drawText(pr.screen(P3{0, ext.y, 0}) + QPointF(4, 12), QStringLiteral("N"));
    p.drawText(pr.screen(P3{0, 0, ext.z}) + QPointF(4, -4), QStringLiteral("Z"));
    p.restore();
}

// ---- SliceCanvas -----------------------------------------------------------------------------

SliceCanvas::SliceCanvas(Plane plane, QWidget* parent) : QWidget(parent), plane_(plane) {
    setMinimumSize(120, 100);
    setObjectName(plane == Plane::XY ? QStringLiteral("sliceXY")
                  : plane == Plane::XZ ? QStringLiteral("sliceXZ")
                                       : QStringLiteral("sliceYZ"));
}

void SliceCanvas::setImage(QImage image, double cell_w, double cell_h, QPointF cursor_cell) {
    image_ = std::move(image);
    cell_w_ = cell_w > 0 ? cell_w : 1;
    cell_h_ = cell_h > 0 ? cell_h : 1;
    cursor_ = cursor_cell;
    update();
}

QRectF SliceCanvas::imageRect() const {
    if (image_.isNull()) return {};
    const double w = image_.width() * cell_w_, h = image_.height() * cell_h_;
    const QRectF area = QRectF(rect()).adjusted(6, 18, -6, -6);
    const double s = std::min(area.width() / w, area.height() / h);
    const QSizeF sz(w * s, h * s);
    return QRectF(area.center() - QPointF(sz.width() / 2, sz.height() / 2), sz);
}

std::optional<std::pair<std::int64_t, std::int64_t>> SliceCanvas::cellAt(const QPointF& pos) const {
    const QRectF r = imageRect();
    if (r.isEmpty() || !r.contains(pos)) return std::nullopt;
    const auto u = static_cast<std::int64_t>((pos.x() - r.left()) / r.width() * image_.width());
    const auto vt = static_cast<std::int64_t>((pos.y() - r.top()) / r.height() * image_.height());
    const std::int64_t v = image_.height() - 1 - vt;
    if (u < 0 || u >= image_.width() || v < 0 || v >= image_.height()) return std::nullopt;
    return std::pair{u, v};
}

void SliceCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().window());
    p.setPen(palette().windowText().color());
    const QString title = plane_ == Plane::XY ? tr("XY level") : plane_ == Plane::XZ ? tr("XZ section") : tr("YZ section");
    p.drawText(QPointF(6, 13), title);
    if (image_.isNull()) return;
    const QRectF r = imageRect();
    p.fillRect(r, QColor(225, 225, 225));
    p.drawImage(r, image_);
    // Cursor cross at the cell centre.
    const double x = r.left() + (cursor_.x() + 0.5) / image_.width() * r.width();
    const double y = r.bottom() - (cursor_.y() + 0.5) / image_.height() * r.height();
    p.setPen(QPen(Qt::red, 1.0));
    p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    p.setPen(QColor(90, 90, 90));
    p.drawRect(r);
}

void SliceCanvas::mousePressEvent(QMouseEvent* e) {
    if (auto c = cellAt(e->position())) emit cellPicked(c->first, c->second);
}

// ---- VolumeCanvas ---------------------------------------------------------------------------

VolumeCanvas::VolumeCanvas(VolumeView* view) : QWidget(view), view_(view) {
    setMinimumSize(160, 120);
    setObjectName(QStringLiteral("volumeCanvas"));
}

void VolumeCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::white);
    const auto [mn, mx] = view_->colorRange();
    render_volume(p, QRectF(rect()), view_->volume(), view_->mode(), view_->cursor(), view_->camera(), mn, mx);
}

void VolumeCanvas::mousePressEvent(QMouseEvent* e) { last_ = e->position(); }

void VolumeCanvas::mouseMoveEvent(QMouseEvent* e) {
    if (!(e->buttons() & Qt::LeftButton)) return;
    const QPointF d = e->position() - last_;
    last_ = e->position();
    emit cameraDragged(d.x() * 0.5, d.y() * 0.5);
}

// ---- VolumeView ------------------------------------------------------------------------------

VolumeView::VolumeView(Session* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("volumeView"));
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout();
    title_ = new QLabel(this);
    band_box_ = new QComboBox(this);
    band_box_->setObjectName(QStringLiteral("bandBox"));
    real_box_ = new QSpinBox(this);
    real_box_->setObjectName(QStringLiteral("realizationBox"));
    real_box_->setPrefix(tr("realization "));
    mode_box_ = new QComboBox(this);
    mode_box_->setObjectName(QStringLiteral("modeBox"));
    mode_box_->addItem(tr("Orthogonal slices"), static_cast<int>(Mode::Slices));
    mode_box_->addItem(tr("Voxel block"), static_cast<int>(Mode::Block));
    mode_box_->addItem(tr("Cutaway at cursor"), static_cast<int>(Mode::Cutaway));
    bar->addWidget(title_, 1);
    bar->addWidget(band_box_);
    bar->addWidget(real_box_);
    bar->addWidget(mode_box_);
    const char* axes[] = {"ix", "iy", "iz"};
    for (int i = 0; i < 3; ++i) {
        cur_box_[i] = new QSpinBox(this);
        cur_box_[i]->setObjectName(QStringLiteral("cursor%1").arg(QLatin1String(axes[i])));
        cur_box_[i]->setPrefix(QLatin1String(axes[i]) + QStringLiteral(" "));
        bar->addWidget(cur_box_[i]);
    }
    exag_box_ = new QDoubleSpinBox(this);
    exag_box_->setObjectName(QStringLiteral("exaggerationBox"));
    exag_box_->setPrefix(tr("z × "));
    exag_box_->setRange(0.01, 1000.0);
    exag_box_->setValue(1.0);
    bar->addWidget(exag_box_);
    layout->addLayout(bar);

    auto* grid = new QGridLayout();
    slices_[0] = new SliceCanvas(Plane::XY, this);
    slices_[1] = new SliceCanvas(Plane::XZ, this);
    slices_[2] = new SliceCanvas(Plane::YZ, this);
    canvas3d_ = new VolumeCanvas(this);
    grid->addWidget(slices_[0], 0, 0);
    grid->addWidget(canvas3d_, 0, 1);
    grid->addWidget(slices_[1], 1, 0);
    grid->addWidget(slices_[2], 1, 1);
    layout->addLayout(grid, 1);
    auto* foot = new QHBoxLayout();
    value_label_ = new QLabel(this);
    value_label_->setObjectName(QStringLiteral("valueLabel"));
    range_label_ = new QLabel(this);
    foot->addWidget(value_label_, 1);
    foot->addWidget(range_label_);
    layout->addLayout(foot);

    connect(band_box_, &QComboBox::currentIndexChanged, this, [this](int i) { if (!updating_) setBand(i); });
    connect(real_box_, &QSpinBox::valueChanged, this, [this](int v) { if (!updating_) setRealization(v - 1); });
    connect(mode_box_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (!updating_) setMode(static_cast<Mode>(mode_box_->itemData(i).toInt()));
    });
    for (int i = 0; i < 3; ++i)
        connect(cur_box_[i], &QSpinBox::valueChanged, this, [this](int) {
            if (!updating_) setCursor(cur_box_[0]->value() - 1, cur_box_[1]->value() - 1, cur_box_[2]->value() - 1);
        });
    connect(exag_box_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (updating_) return;
        Camera c = cam_;
        c.exaggeration = v;
        setCamera(c);
    });
    connect(slices_[0], &SliceCanvas::cellPicked, this, [this](std::int64_t u, std::int64_t v) { setCursor(u, v, cursor_[2]); });
    connect(slices_[1], &SliceCanvas::cellPicked, this, [this](std::int64_t u, std::int64_t v) { setCursor(u, cursor_[1], v); });
    connect(slices_[2], &SliceCanvas::cellPicked, this, [this](std::int64_t u, std::int64_t v) { setCursor(cursor_[0], u, v); });
    connect(canvas3d_, &VolumeCanvas::cameraDragged, this, [this](double da, double de) {
        Camera c = cam_;
        c.azimuth = std::fmod(c.azimuth + da + 360.0, 360.0);
        c.elevation = std::clamp(c.elevation + de, -89.0, 89.0);
        setCamera(c);
    });

    connect(session_->events(), &ProjectEvents::changed, this, &VolumeView::onProjectEvents);
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] {
        source_.reset();
        snapshot_.reset();
        vol_ = {};
        error_ = tr("The project was replaced");
        rebuildControls();
        updateViews();
    });
    rebuildControls();
}

VolumeView::~VolumeView() = default;

const GridDef* VolumeView::def() const {
    if (!snapshot_) return nullptr;
    if (const auto* g = std::get_if<Grid>(snapshot_.get())) return &g->def;
    if (const auto* s = std::get_if<GridStack>(snapshot_.get())) return &s->def();
    return nullptr;
}

bool VolumeView::setSource(ObjectId id) {
    source_ = id;
    snapshot_ = session_->project().snapshot(id);
    band_ = 0;
    real_ = 0;
    error_.clear();
    if (!def()) {
        snapshot_.reset();
        vol_ = {};
        error_ = tr("Not a grid or realization stack");
        rebuildControls();
        updateViews();
        return false;
    }
    const GridDef& d = *def();
    cursor_ = {d.nx / 2, d.ny / 2, d.nz / 2};
    reload();
    emit sourceChanged();
    return error_.isEmpty();
}

void VolumeView::refresh() {
    if (!source_) return;
    snapshot_ = session_->project().snapshot(*source_);
    if (!def()) {
        snapshot_.reset();
        vol_ = {};
        error_ = tr("The object was removed");
        rebuildControls();
        updateViews();
        return;
    }
    reload();
}

void VolumeView::onProjectEvents(const QList<ChangeEvent>& events) {
    if (!source_) return;
    for (const auto& e : events) {
        if (e.id != *source_) continue;
        if (e.change == ChangeKind::Modified || e.change == ChangeKind::Removed) {
            refresh();
            return;
        }
    }
}

void VolumeView::reload() {
    error_.clear();
    vol_ = {};
    if (const auto* g = std::get_if<Grid>(snapshot_.get())) {
        if (g->bands.empty()) {
            error_ = tr("The grid has no bands");
        } else {
            band_ = std::clamp(band_, 0, static_cast<int>(g->bands.size()) - 1);
            vol_ = make_volume(g->def, std::span<const double>(g->bands[static_cast<std::size_t>(band_)]));
        }
    } else if (const auto* s = std::get_if<GridStack>(snapshot_.get())) {
        real_ = std::clamp<std::int64_t>(real_, 0, std::max<std::int64_t>(0, s->realizations() - 1));
        auto v = s->read(real_);
        if (!v) error_ = qstr(v.error().message);
        else vol_ = make_volume(s->def(), std::span<const float>(*v));
    }
    if (const GridDef* d = def()) {
        cursor_[0] = std::clamp<std::int64_t>(cursor_[0], 0, d->nx - 1);
        cursor_[1] = std::clamp<std::int64_t>(cursor_[1], 0, d->ny - 1);
        cursor_[2] = std::clamp<std::int64_t>(cursor_[2], 0, d->nz - 1);
    }
    rebuildControls();
    updateViews();
}

void VolumeView::rebuildControls() {
    updating_ = true;
    const GridDef* d = def();
    band_box_->clear();
    if (const auto* g = snapshot_ ? std::get_if<Grid>(snapshot_.get()) : nullptr) {
        for (std::size_t i = 0; i < g->bands.size(); ++i)
            band_box_->addItem(i < g->band_names.size() ? qstr(g->band_names[i]) : QStringLiteral("band %1").arg(i + 1));
        band_box_->setCurrentIndex(band_);
    }
    band_box_->setVisible(band_box_->count() > 0);
    const auto nreal = realizationCount();
    real_box_->setVisible(nreal > 0);
    real_box_->setRange(1, static_cast<int>(std::max<std::int64_t>(1, nreal)));
    real_box_->setValue(static_cast<int>(real_ + 1));
    const std::int64_t n[3] = {d ? d->nx : 1, d ? d->ny : 1, d ? d->nz : 1};
    for (int i = 0; i < 3; ++i) {
        cur_box_[i]->setRange(1, static_cast<int>(n[i]));
        cur_box_[i]->setValue(static_cast<int>(cursor_[static_cast<std::size_t>(i)] + 1));
        cur_box_[i]->setEnabled(d != nullptr);
    }
    mode_box_->setCurrentIndex(mode_box_->findData(static_cast<int>(mode_)));
    exag_box_->setValue(cam_.exaggeration);
    if (!error_.isEmpty()) title_->setText(error_);
    else if (source_ && d)
        title_->setText(QStringLiteral("%1 — %2 × %3 × %4")
                            .arg(qstr(session_->project().name_of(*source_)))
                            .arg(d->nx)
                            .arg(d->ny)
                            .arg(d->nz));
    else title_->setText(tr("No grid"));
    updating_ = false;
}

std::pair<double, double> VolumeView::colorRange() const {
    if (range_) return *range_;
    return {vol_.vmin, vol_.vmax};
}

double VolumeView::valueAtCursor() const {
    if (static_cast<std::int64_t>(vol_.values.size()) != vol_.def.cell_count() || vol_.values.empty()) return kNaN;
    return vol_.values[static_cast<std::size_t>(vol_.def.index(cursor_[0], cursor_[1], cursor_[2]))];
}

int VolumeView::bandCount() const {
    if (const auto* g = snapshot_ ? std::get_if<Grid>(snapshot_.get()) : nullptr) return static_cast<int>(g->bands.size());
    return 0;
}

std::int64_t VolumeView::realizationCount() const {
    if (const auto* s = snapshot_ ? std::get_if<GridStack>(snapshot_.get()) : nullptr) return s->realizations();
    return 0;
}

QImage VolumeView::planeImage(Plane plane) const {
    const auto [mn, mx] = colorRange();
    const std::int64_t idx = plane == Plane::XY ? cursor_[2] : plane == Plane::XZ ? cursor_[1] : cursor_[0];
    return plane_image(vol_, plane, idx, mn, mx);
}

QImage VolumeView::renderImage(const QSize& size) const {
    QImage img(size, QImage::Format_ARGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    const auto [mn, mx] = colorRange();
    render_volume(p, QRectF(QPointF(0, 0), QSizeF(size)), vol_, mode_, cursor_, cam_, mn, mx);
    p.end();
    return img;
}

SliceCanvas* VolumeView::sliceCanvas(Plane plane) const {
    return slices_[plane == Plane::XY ? 0 : plane == Plane::XZ ? 1 : 2];
}

void VolumeView::setBand(int band) {
    if (band < 0 || band >= bandCount()) return;
    band_ = band;
    reload();
}

void VolumeView::setRealization(std::int64_t ireal) {
    if (ireal < 0 || ireal >= realizationCount()) return;
    real_ = ireal;
    reload();
}

void VolumeView::setMode(Mode mode) {
    mode_ = mode;
    rebuildControls();
    updateViews();
}

void VolumeView::setCursor(std::int64_t ix, std::int64_t iy, std::int64_t iz) {
    const GridDef* d = def();
    if (!d) return;
    cursor_ = {std::clamp<std::int64_t>(ix, 0, d->nx - 1), std::clamp<std::int64_t>(iy, 0, d->ny - 1),
               std::clamp<std::int64_t>(iz, 0, d->nz - 1)};
    rebuildControls();
    updateViews();
    emit cursorChanged();
}

void VolumeView::setCamera(const Camera& cam) {
    const bool exaggeration_changed = cam.exaggeration != cam_.exaggeration;
    cam_ = cam;
    rebuildControls();
    if (exaggeration_changed) updateViews();   // N-78: the XZ/YZ slices scale z too
    else canvas3d_->update();
}

void VolumeView::setColorRange(std::optional<std::pair<double, double>> range) {
    range_ = range;
    updateViews();
}

void VolumeView::updateViews() {
    const GridDef& d = vol_.def;
    const bool ok = !vol_.values.empty();
    if (ok) {
        slices_[0]->setImage(planeImage(Plane::XY), d.xsiz, d.ysiz, QPointF(static_cast<qreal>(cursor_[0]), static_cast<qreal>(cursor_[1])));
        slices_[1]->setImage(planeImage(Plane::XZ), d.xsiz, d.zsiz * cam_.exaggeration, QPointF(static_cast<qreal>(cursor_[0]), static_cast<qreal>(cursor_[2])));
        slices_[2]->setImage(planeImage(Plane::YZ), d.ysiz, d.zsiz * cam_.exaggeration, QPointF(static_cast<qreal>(cursor_[1]), static_cast<qreal>(cursor_[2])));
    } else {
        for (auto* s : slices_) s->setImage({}, 1, 1, {});
    }
    canvas3d_->update();
    if (ok) {
        const double x = d.xmn + static_cast<double>(cursor_[0]) * d.xsiz,
                     y = d.ymn + static_cast<double>(cursor_[1]) * d.ysiz,
                     z = d.zmn + static_cast<double>(cursor_[2]) * d.zsiz;
        const double v = valueAtCursor();
        value_label_->setText(QStringLiteral("cell (%1, %2, %3) at (%4, %5, %6): %7")
                                  .arg(cursor_[0] + 1)
                                  .arg(cursor_[1] + 1)
                                  .arg(cursor_[2] + 1)
                                  .arg(x, 0, 'g', 7)
                                  .arg(y, 0, 'g', 7)
                                  .arg(z, 0, 'g', 7)
                                  .arg(std::isfinite(v) ? QString::number(v, 'g', 6) : tr("no data")));
        const auto [mn, mx] = colorRange();
        range_label_->setText(tr("scale %1 … %2").arg(mn, 0, 'g', 5).arg(mx, 0, 'g', 5));
    } else {
        value_label_->setText(error_);
        range_label_->clear();
    }
}

}  // namespace gw::ui::view3d
