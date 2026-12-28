// WS12 3D view (QtTest, offscreen): plane images (orientation, NaN), the
// QPainter renderer in its three modes, VolumeView on a Grid and a GridStack
// (bands, realizations, cursor picking, project events).
#include "view3d/volume_view.hpp"

#include "gw/ui/shell/session.hpp"

#include <QComboBox>
#include <QLabel>
#include <QPainter>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QtTest>

#include <cmath>
#include <filesystem>
#include <limits>

using namespace gw;
using namespace gw::ui;
using namespace gw::ui::view3d;

namespace {

GridDef def3(std::int64_t nx, std::int64_t ny, std::int64_t nz) {
    GridDef g;
    g.nx = nx;
    g.ny = ny;
    g.nz = nz;
    g.xmn = g.ymn = g.zmn = 0.5;
    return g;
}

Grid ramp_grid(const GridDef& g) {
    Grid out;
    out.def = g;
    out.band_names = {"estimate", "variance"};
    std::vector<double> a(static_cast<std::size_t>(g.cell_count())), b(a.size());
    for (std::int64_t iz = 0; iz < g.nz; ++iz)
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix) {
                const auto i = static_cast<std::size_t>(g.index(ix, iy, iz));
                a[i] = static_cast<double>(ix + 10 * iy + 100 * iz);
                b[i] = 1.0;
            }
    out.bands = {a, b};
    return out;
}

int coloured_pixels(const QImage& img) {
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const QRgb c = img.pixel(x, y);
            if (qAlpha(c) > 0 && !(qRed(c) > 240 && qGreen(c) > 240 && qBlue(c) > 240) &&
                !(qRed(c) == qGreen(c) && qGreen(c) == qBlue(c)))
                ++n;
        }
    return n;
}

}  // namespace

class TestView3d : public QObject {
    Q_OBJECT
private slots:
    void colourScale() {
        QVERIFY(scale_color(0.0) != scale_color(1.0));
        QCOMPARE(scale_color(-5.0), scale_color(0.0));
        QCOMPARE(scale_color(7.0), scale_color(1.0));
        QVERIFY(qGreen(scale_color(1.0)) > 200);   // yellow end
    }

    void planeImages() {
        const GridDef g = def3(4, 3, 2);
        Grid grid = ramp_grid(g);
        grid.bands[0][static_cast<std::size_t>(g.index(1, 2, 1))] = std::numeric_limits<double>::quiet_NaN();
        const Volume vol = make_volume(g, std::span<const double>(grid.bands[0]));
        QCOMPARE(vol.vmin, 0.0);
        QCOMPARE(vol.vmax, 123.0);
        QCOMPARE(vol.finite, g.cell_count() - 1);

        QImage xy = plane_image(vol, Plane::XY, 1, vol.vmin, vol.vmax);
        QCOMPARE(xy.size(), QSize(4, 3));
        // Row 0 = north (iy = 2); the NaN cell (1, 2, 1) is transparent.
        QCOMPARE(qAlpha(xy.pixel(1, 0)), 0);
        QCOMPARE(xy.pixel(0, 2), scale_color((100.0 - 0.0) / 123.0));   // (0, 0, 1)
        QImage xz = plane_image(vol, Plane::XZ, 0, vol.vmin, vol.vmax);
        QCOMPARE(xz.size(), QSize(4, 2));
        QCOMPARE(xz.pixel(3, 1), scale_color(3.0 / 123.0));   // (3, 0, 0): bottom row
        QImage yz = plane_image(vol, Plane::YZ, 2, vol.vmin, vol.vmax);
        QCOMPARE(yz.size(), QSize(3, 2));
        QCOMPARE(yz.pixel(2, 0), scale_color(122.0 / 123.0));   // (2, 2, 1): top right
        QVERIFY(plane_image(vol, Plane::XY, 5, 0, 1).isNull());
    }

    void renderModes() {
        const GridDef g = def3(12, 10, 6);
        Grid grid = ramp_grid(g);
        const Volume vol = make_volume(g, std::span<const double>(grid.bands[0]));
        for (Mode m : {Mode::Slices, Mode::Block, Mode::Cutaway}) {
            QImage img(320, 240, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            Camera cam;
            cam.exaggeration = 2.0;
            render_volume(p, QRectF(0, 0, 320, 240), vol, m, {6, 5, 3}, cam, vol.vmin, vol.vmax);
            p.end();
            QVERIFY2(coloured_pixels(img) > 3000, qPrintable(QStringLiteral("mode %1").arg(static_cast<int>(m))));
        }
        // From above (elevation 89) the block shows its top level: the top-left
        // of the projected box is the north-west corner of level nz-1.
        QImage top(200, 200, QImage::Format_ARGB32);
        top.fill(Qt::white);
        QPainter p(&top);
        Camera above;
        above.azimuth = 0.0;
        above.elevation = 89.9;
        render_volume(p, QRectF(0, 0, 200, 200), vol, Mode::Block, {0, 0, 0}, above, vol.vmin, vol.vmax);
        p.end();
        const QRgb centre = top.pixel(100, 100);
        // Centre of the top face: cell (6, 5, 5) or a neighbour → value ≈ 6 + 50 + 500.
        bool near = false;
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                near = near || centre == scale_color((6.0 + dx + 10.0 * (5 + dy) + 500.0) / vol.vmax);
        QVERIFY(near);
    }

    // N-78: the exaggeration box rescales the XZ and YZ slice views, not only the 3D view.
    void exaggerationRescalesSlices() {
        Session s;
        const GridDef g = def3(8, 6, 4);
        auto gid = s.addObject(ObjectValue{ramp_grid(g)}, QStringLiteral("ramp"));
        QVERIFY(gid);
        VolumeView view(&s);
        view.resize(900, 700);
        QVERIFY(view.setSource(*gid));
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view) || true);
        auto aspect = [&](Plane pl) {
            const QRectF r = view.sliceCanvas(pl)->imageRect();
            return r.height() / r.width();
        };
        const double xz1 = aspect(Plane::XZ), yz1 = aspect(Plane::YZ), xy1 = aspect(Plane::XY);
        auto* box = view.findChild<QDoubleSpinBox*>(QStringLiteral("exaggerationBox"));
        QVERIFY(box);
        box->setValue(view.camera().exaggeration * 3.0);
        QCOMPARE(view.camera().exaggeration, box->value());
        QVERIFY(std::abs(aspect(Plane::XZ) / xz1 - 3.0) < 1e-6);
        QVERIFY(std::abs(aspect(Plane::YZ) / yz1 - 3.0) < 1e-6);
        QVERIFY(std::abs(aspect(Plane::XY) - xy1) < 1e-9);
    }

    void viewOnGridAndStack() {
        Session s;
        const GridDef g = def3(8, 6, 4);
        auto gid = s.addObject(ObjectValue{ramp_grid(g)}, QStringLiteral("ramp"));
        QVERIFY(gid);
        VolumeView view(&s);
        view.resize(900, 700);
        QVERIFY(view.setSource(*gid));
        QCOMPARE(view.bandCount(), 2);
        QCOMPARE(view.realizationCount(), std::int64_t{0});
        QCOMPARE(view.cursor()[0], std::int64_t{4});
        view.setCursor(2, 3, 1);
        QCOMPARE(view.valueAtCursor(), 2.0 + 30.0 + 100.0);
        QVERIFY(view.findChild<QLabel*>(QStringLiteral("valueLabel"))->text().contains(QStringLiteral("132")));
        view.setBand(1);
        QCOMPARE(view.valueAtCursor(), 1.0);
        view.setBand(0);
        view.setColorRange(std::pair{0.0, 50.0});
        QCOMPARE(view.colorRange().second, 50.0);
        view.setColorRange(std::nullopt);
        QCOMPARE(view.colorRange().second, 7.0 + 50.0 + 300.0);
        for (Mode m : {Mode::Slices, Mode::Block, Mode::Cutaway}) {
            view.setMode(m);
            QVERIFY(coloured_pixels(view.renderImage(QSize(300, 220))) > 2000);
        }
        // Clicking a cell of the XY slice moves the cursor (x, y), keeps z.
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view) || true);
        SliceCanvas* xy = view.sliceCanvas(Plane::XY);
        QVERIFY(!xy->image().isNull());
        const QRectF r = xy->imageRect();
        QVERIFY(!r.isEmpty());
        const QPoint click(static_cast<int>(r.left() + r.width() * (5.5 / 8.0)),
                           static_cast<int>(r.bottom() - r.height() * (0.5 / 6.0)));
        QTest::mouseClick(xy, Qt::LeftButton, {}, click);
        QCOMPARE(view.cursor()[0], std::int64_t{5});
        QCOMPARE(view.cursor()[1], std::int64_t{0});
        QCOMPARE(view.cursor()[2], std::int64_t{1});
        // Cursor spin boxes are 1-based.
        view.findChild<QSpinBox*>(QStringLiteral("cursoriz"))->setValue(4);
        QCOMPARE(view.cursor()[2], std::int64_t{3});

        // A replaced value reloads; removal shows a message.
        Grid g2 = ramp_grid(g);
        for (auto& v : g2.bands[0]) v *= 2.0;
        QVERIFY(s.execute(replace_object(s.project(), *gid, ObjectValue{g2})));
        QCOMPARE(view.colorRange().second, 2.0 * (7.0 + 50.0 + 300.0));
        QVERIFY(s.execute(remove_object(s.project(), *gid)));
        QVERIFY(!view.errorText().isEmpty());
        QVERIFY(std::isnan(view.valueAtCursor()));

        // GridStack: realizations.
        const auto path = std::filesystem::path(GW_TEST_WORK_DIR) / "view3d_stack.gwgrid";
        std::filesystem::create_directories(path.parent_path());
        std::filesystem::remove(path);
        auto st = GridStack::create(g, 3, path);
        QVERIFY(st.has_value());
        for (std::int64_t r2 = 0; r2 < 3; ++r2) {
            std::vector<float> f(static_cast<std::size_t>(g.cell_count()), static_cast<float>(r2 + 1));
            f[0] = std::numeric_limits<float>::quiet_NaN();
            QVERIFY(st->write(r2, f).has_value());
        }
        auto sid = s.addObject(ObjectValue{*st}, QStringLiteral("stack"));
        QVERIFY(sid);
        QVERIFY(view.setSource(*sid));
        QCOMPARE(view.realizationCount(), std::int64_t{3});
        view.setRealization(2);
        view.setCursor(1, 1, 1);
        QCOMPARE(view.valueAtCursor(), 3.0);
        view.setCursor(0, 0, 0);
        QVERIFY(std::isnan(view.valueAtCursor()));
        QVERIFY(view.findChild<QSpinBox*>(QStringLiteral("realizationBox"))->isVisibleTo(&view));

        // Not a grid.
        auto mid = s.addObject(ObjectValue{VariogramModel{}}, QStringLiteral("m"));
        QVERIFY(!view.setSource(*mid));
        QVERIFY(!view.errorText().isEmpty());
        // A new project clears the view.
        QVERIFY(view.setSource(*sid));
        s.newProject();
        QVERIFY(!view.source());
    }
};

QTEST_MAIN(TestView3d)
#include "test_view3d.moc"
