// The WinGslib chart views fed from session objects: converters, the nine
// chart kinds, grid slices of Grid / GridStack / VariogramMap, live updates.
#include "charts/grid_slice_view.hpp"
#include "charts/session_chart_view.hpp"
#include "charts/session_data.hpp"

#include "gui/charts/BivariatePlotChartView.h"
#include "gui/charts/HistogramChartView.h"
#include "gui/charts/LocationMapChartView.h"
#include "gui/charts/PixelMapChartView.h"
#include "gui/charts/ProbabilityChartView.h"
#include "gui/charts/QuantileChartView.h"
#include "gui/charts/ScatterChartView.h"
#include "gui/charts/VariogramChartView.h"

#include <QPointer>
#include <QtCharts/QAbstractSeries>
#include <QtCharts/QChartView>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

using namespace gw;
using namespace gw::ui::charts;

namespace {
const double kNaN = std::nan("");

Dataset make_dataset() {
    Dataset d;
    d.name = "pts";
    d.columns = {{"x", {0, 1, 2, 3, 4, 5}},
                 {"y", {5, 4, 3, 2, 1, 0}},
                 {"cu", {1.0, 2.0, kNaN, 4.0, 5.0, 6.0}},
                 {"au", {0.1, 0.4, 0.3, kNaN, 0.5, 0.2}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2, 3};
    return d;
}

// 3×2×2 grid, value = linear index; cell 5 = NaN.
Grid make_grid() {
    Grid g;
    g.def.nx = 3; g.def.ny = 2; g.def.nz = 2;
    g.def.zmn = 10; g.def.zsiz = 5;
    g.band_names = {"estimate", "variance"};
    g.bands.assign(2, std::vector<double>(12));
    for (std::size_t i = 0; i < 12; ++i) { g.bands[0][i] = static_cast<double>(i); g.bands[1][i] = 1.0; }
    g.bands[0][5] = kNaN;
    return g;
}

ObjectId add(Project& p, ObjectValue v, const std::string& name) {
    const ObjectId id = ObjectId::generate();
    if (!p.execute(add_object(p, id, std::move(v), name))) return {};
    return id;
}
}  // namespace

class TestSessionCharts : public QObject {
    Q_OBJECT
private slots:
    void datasetToGeoEasDropsMissingRows();
    void gridSlicesFollowGslibOrder();
    void datasetCharts();
    void gridCharts();
    void gridStackRealizations();
    void variogramMapSlice();
    void variogramWithModelOverlay();
    void crossValidationScatter();
    void viewFollowsProject();
    void modelCurvesFollowPrincipalAxes();
    void angleLabelsFollowProjectSetting();
};

void TestSessionCharts::datasetToGeoEasDropsMissingRows() {
    const Dataset d = make_dataset();
    const GeoEasData g = to_geoeas(d, {0, 2});
    QCOMPARE(g.variableNames, (QStringList{"x", "cu"}));
    QCOMPARE(g.rows.size(), 5);   // row 2 has cu = NaN
    QCOMPARE(g.rows[2][0], 3.0);
    const GeoEasData all = to_geoeas(d);
    QCOMPARE(all.variableNames.size(), 4);
    QCOMPARE(all.rows.size(), 4);   // rows 2 and 3 have a NaN
    QCOMPARE(to_geoeas(d, {0, 9}).variableNames.size(), 1);   // unknown index skipped
    QCOMPARE(role_column(d, ColumnRole::Y), std::optional<std::size_t>(1));
    QVERIFY(!role_column(d, ColumnRole::Z));
}

void TestSessionCharts::gridSlicesFollowGslibOrder() {
    const Grid g = make_grid();
    std::span<const double> band(g.bands[0]);
    QCOMPARE(slice_count(g.def, SliceAxis::XY), 2);
    QCOMPARE(slice_count(g.def, SliceAxis::XZ), 2);
    QCOMPARE(slice_count(g.def, SliceAxis::YZ), 3);

    auto xy = extract_slice(g.def, band, SliceAxis::XY, 1);   // level iz=1: indices 6..11
    QVERIFY(xy);
    QCOMPARE(xy->width, 3);
    QCOMPARE(xy->height, 2);
    QCOMPARE(xy->values.front(), 6.0);
    QCOMPARE(xy->values.back(), 11.0);
    QCOMPARE(xy->origin_v, 0.0);

    auto xz = extract_slice(g.def, band, SliceAxis::XZ, 1);   // iy=1: (ix, iz) → 3+ix + 6iz
    QVERIFY(xz);
    QCOMPARE(xz->width, 3);
    QCOMPARE(xz->height, 2);
    QCOMPARE(xz->values[0], 3.0);
    QCOMPARE(xz->values[3], 9.0);
    QVERIFY(std::isnan(xz->values[2]));   // index 5
    QCOMPARE(xz->origin_v, 10.0);
    QCOMPARE(xz->step_v, 5.0);

    auto yz = extract_slice(g.def, band, SliceAxis::YZ, 2);   // ix=2: (iy, iz) → 2+3iy+6iz
    QVERIFY(yz);
    QCOMPARE(yz->width, 2);
    QCOMPARE(yz->values[0], 2.0);
    QVERIFY(std::isnan(yz->values[1]));
    QCOMPARE(yz->values[2], 8.0);

    QVERIFY(!extract_slice(g.def, band, SliceAxis::XY, 2));
    QVERIFY(!extract_slice(g.def, band.first(5), SliceAxis::XY, 0));
    const GeoEasData geo = to_geoeas(*xy, "v");
    QCOMPARE(geo.rows.size(), 6);
}

void TestSessionCharts::datasetCharts() {
    Project p;
    const ObjectId id = add(p, make_dataset(), "pts");
    SessionChartView view(p);
    QVERIFY(view.showObject(id));
    QCOMPARE(view.kind(), std::optional<ChartKind>(ChartKind::Histogram));
    QCOMPARE(view.columns(), std::vector<std::size_t>{2});
    QVERIFY(view.chartAs<HistogramChartView>());
    QCOMPARE(view.chartAs<HistogramChartView>()->binCount(), 10);

    QVERIFY(view.showObject(id, ChartKind::Probability));
    QCOMPARE(view.chartAs<ProbabilityChartView>()->pointCount(), 5);

    QVERIFY(view.showObject(id, ChartKind::LocationMap));
    QCOMPARE(view.columns(), (std::vector<std::size_t>{0, 1, 2}));
    QCOMPARE(view.chartAs<LocationMapChartView>()->pointCount(), 5);
    QVERIFY(view.chartAs<LocationMapChartView>()->bucketCount() > 0);

    QVERIFY(view.showObject(id, ChartKind::Scatter));
    QCOMPARE(view.columns(), (std::vector<std::size_t>{2, 3}));
    QCOMPARE(view.chartAs<ScatterChartView>()->pointCount(), 4);   // rows with cu and au

    QVERIFY(view.showObject(id, ChartKind::Bivariate));
    QCOMPARE(view.chartAs<BivariatePlotChartView>()->pointCount(), 4);

    QVERIFY(view.showObject(id, ChartKind::QQ));
    QCOMPARE(view.chartAs<QuantileChartView>()->pointCount(), 4);
    QVERIFY(view.showObject(id, ChartKind::PP));
    QVERIFY(view.chartAs<QuantileChartView>()->pointCount() > 0);

    // Columns picked by the user.
    view.showObject(id, ChartKind::Histogram);
    view.setColumns({3});
    QCOMPARE(view.chartAs<HistogramChartView>()->binCount(), 10);
    QVERIFY(view.message().isEmpty());

    // A dataset has no grid slice.
    QVERIFY(!view.showObject(id, ChartKind::GridSlice));
}

void TestSessionCharts::gridCharts() {
    Project p;
    const ObjectId id = add(p, make_grid(), "kt3d");
    SessionChartView view(p);
    QVERIFY(view.showObject(id));
    auto* slice = view.chartAs<GridSliceView>();
    QVERIFY(slice);
    QCOMPARE(slice->bandCount(), 2);
    QCOMPARE(slice->sliceCount(), 2);
    QCOMPARE(slice->pixelMap()->pixmapSize(), QSize(3, 2));
    QVERIFY(slice->pixelMap()->hasData());
    slice->setAxis(SliceAxis::XZ);
    slice->setSliceIndex(1);
    QCOMPARE(slice->currentSlice().values[0], 3.0);
    QCOMPARE(slice->pixelMap()->pixelColorAt(2, 0), QColor(255, 200, 200));   // NaN cell
    QCOMPARE(slice->pixelMap()->pixelColorAt(0, 0), QColor(0, 0, 0));         // minimum
    slice->setBand(1);
    QCOMPARE(slice->currentSlice().values[0], 1.0);

    QVERIFY(view.showObject(id, ChartKind::Histogram));
    QCOMPARE(view.chartAs<HistogramChartView>()->binCount(), 10);
    QVERIFY(view.showObject(id, ChartKind::Probability));
    QCOMPARE(view.chartAs<ProbabilityChartView>()->pointCount(), 11);   // NaN dropped
}

void TestSessionCharts::gridStackRealizations() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GridDef def;
    def.nx = 4; def.ny = 3; def.nz = 1;
    auto stack = GridStack::create(def, 3, std::filesystem::path(dir.path().toStdWString()) / "stack.gwgrid");
    QVERIFY2(stack, stack ? "" : stack.error().message.c_str());
    for (int r = 0; r < 3; ++r) {
        std::vector<float> v(12);
        for (int i = 0; i < 12; ++i) v[static_cast<std::size_t>(i)] = static_cast<float>(100 * r + i);
        QVERIFY(stack->write(r, v));
    }
    Project p;
    const ObjectId id = add(p, std::move(stack).value(), "sgsim");
    QVERIFY(!id.is_null());
    GridSliceView view(p);
    QVERIFY(view.setSource(id));
    QCOMPARE(view.realizationCount(), 3);
    QCOMPARE(view.sliceCount(), 1);
    QCOMPARE(view.currentSlice().values[5], 5.0);
    view.setRealization(2);
    QCOMPARE(view.currentSlice().values[5], 205.0);
    QCOMPARE(view.pixelMap()->pixmapSize(), QSize(4, 3));
    QVERIFY(view.errorText().isEmpty());
}

void TestSessionCharts::variogramMapSlice() {
    VariogramMap m;
    m.lag_grid.nx = 5; m.lag_grid.ny = 5;
    m.lag_grid.xmn = -2; m.lag_grid.ymn = -2;
    m.values.assign(25, 1.0);
    m.values[12] = kNaN;
    m.pairs.assign(25, 3);
    Project p;
    const ObjectId id = add(p, m, "varmap");
    SessionChartView view(p);
    QVERIFY(view.showObject(id));
    auto* slice = view.chartAs<GridSliceView>();
    QVERIFY(slice);
    QCOMPARE(slice->pixelMap()->pixmapSize(), QSize(5, 5));
    QCOMPARE(slice->pixelMap()->pixelColorAt(2, 2), QColor(255, 200, 200));
}

void TestSessionCharts::variogramWithModelOverlay() {
    ExperimentalVariogram ev;
    for (double az : {0.0, 90.0}) {
        DirectionalCurve c;
        c.dir.azimuth = az;
        c.head = c.tail = "cu";
        for (int k = 1; k <= 5; ++k) {
            LagBin b;
            b.lag_center = k * 10.0;
            b.mean_distance = k * 10.0 - 0.5;
            b.pairs = k == 3 ? 0 : 20;   // an empty bin is skipped
            b.value = 0.1 * k;
            c.lags.push_back(b);
        }
        ev.curves.push_back(c);
    }
    const auto series = experimental_series(ev);
    QCOMPARE(series.size(), 2);
    QCOMPARE(series[0].points.size(), 4);
    QCOMPARE(series[0].points[0], QPointF(9.5, 0.1));
    QVERIFY(series[1].name.contains("az 90"));

    VariogramModel m;
    m.nugget_micro = 0.1;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 0.9;
    s.length = 30;
    s.aniso.anis1 = 0.5;
    m.structures.push_back(s);
    const auto major = model_series(m, 0, 0, 60, 61, "m");
    QVERIFY(major.model);
    QCOMPARE(major.points.size(), 61);
    QVERIFY(qFuzzyCompare(major.points.back().y(), 1.0));         // beyond the range: sill
    QVERIFY(std::abs(major.points[0].y() - 0.1) < 1e-6);         // nugget at the origin
    const auto minor = model_series(m, 90, 0, 60, 61, "m");
    QVERIFY(qFuzzyCompare(minor.points[30].y(), 1.0));            // minor range 15

    Project p;
    const ObjectId evid = add(p, ev, "gamv");
    const ObjectId mid = add(p, m, "sph");
    SessionChartView view(p);
    QVERIFY(view.showObject(evid));
    auto* vc = view.chartAs<VariogramChartView>();
    QVERIFY(vc);
    QCOMPARE(vc->seriesCount(), 2);
    QCOMPARE(vc->modelSeriesCount(), 0);
    // Making the model active overlays it along each curve direction.
    ActiveSelection a;
    a.model = Ref<VariogramModel>{mid};
    p.set_active(a);
    vc = view.chartAs<VariogramChartView>();
    QCOMPARE(vc->seriesCount(), 4);
    QCOMPARE(vc->modelSeriesCount(), 2);

    // A model on its own: major, minor, vertical.
    QVERIFY(view.showObject(mid));
    QCOMPARE(view.chartAs<VariogramChartView>()->seriesCount(), 3);
}

void TestSessionCharts::crossValidationScatter() {
    CrossValidation cv;
    cv.rows = {0, 1, 2};
    cv.true_value = {1, 2, 3};
    cv.estimate = {1.1, kNaN, 2.9};
    cv.variance = {0.1, 0.1, 0.1};
    Project p;
    const ObjectId id = add(p, cv, "xval");
    SessionChartView view(p);
    QVERIFY(view.showObject(id));
    QCOMPARE(view.chartAs<ScatterChartView>()->pointCount(), 2);
}

void TestSessionCharts::viewFollowsProject() {
    Project p;
    const ObjectId id = add(p, make_dataset(), "pts");
    SessionChartView view(p);
    QVERIFY(view.showObject(id, ChartKind::Probability));
    QCOMPARE(view.chartAs<ProbabilityChartView>()->pointCount(), 5);
    QPointer<QWidget> before = view.chartWidget();

    Dataset d = make_dataset();
    d.columns[2].values[2] = 3.0;   // fill the gap
    QVERIFY(p.execute(replace_object(p, id, d)).has_value());
    QVERIFY(before.isNull());       // redrawn with a new view
    QCOMPARE(view.chartAs<ProbabilityChartView>()->pointCount(), 6);

    QVERIFY(p.execute(remove_object(p, id)).has_value());
    QVERIFY(!view.chartWidget());
    QVERIFY(view.message().contains("removed"));
    QVERIFY(p.undo().has_value());
    QCOMPARE(view.chartAs<ProbabilityChartView>()->pointCount(), 6);

    // Unknown kinds show a message instead of a chart.
    ParameterSet ps;
    const ObjectId psid = add(p, ps, "ps");
    QVERIFY(!view.showObject(psid));
    QVERIFY(!view.chartWidget());
    QVERIFY(!create_view_for(p, psid));
}

// N-60: a model on its own is drawn along its principal axes (setrot), so a
// plunge tilts the minor axis and the labels say where each curve points.
void TestSessionCharts::modelCurvesFollowPrincipalAxes() {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 30;
    s.aniso.plunge = 30.0;
    s.aniso.anis1 = 0.5;
    s.aniso.anis2 = 0.25;
    m.structures.push_back(s);
    Project p;
    const ObjectId mid = add(p, m, "plunged");
    SessionChartView view(p);
    QVERIFY(view.showObject(mid));
    auto* vc = view.chartAs<VariogramChartView>();
    QVERIFY(vc);
    QCOMPARE(vc->seriesCount(), 3);
    auto* cv = vc->findChild<QChartView*>();
    QVERIFY(cv);
    QStringList names;
    for (auto* series : cv->chart()->series()) names << series->name();
    // Review UI L4: the default Project setting shows VarioWin angles (90 - azimuth).
    QVERIFY2(names.contains(QStringLiteral("major (angle 90 CCW from E, dip 0)")), qPrintable(names.join('|')));
    QVERIFY2(names.contains(QStringLiteral("minor (angle 180 CCW from E, dip 30)")), qPrintable(names.join('|')));
    QVERIFY2(names.contains(QStringLiteral("third axis (angle 0 CCW from E, dip 60)")), qPrintable(names.join('|')));
    // Switching the Project to azimuths redraws the open view.
    ModellingSettings st = p.settings();
    st.azimuth_angles = true;
    p.set_settings(st);
    vc = view.chartAs<VariogramChartView>();
    QVERIFY(vc);
    cv = vc->findChild<QChartView*>();
    QVERIFY(cv);
    names.clear();
    for (auto* series : cv->chart()->series()) names << series->name();
    QVERIFY2(names.contains(QStringLiteral("major (az 0, dip 0)")), qPrintable(names.join('|')));
    QVERIFY2(names.contains(QStringLiteral("minor (az 270, dip 30)")), qPrintable(names.join('|')));
    QVERIFY2(names.contains(QStringLiteral("third axis (az 90, dip 60)")), qPrintable(names.join('|')));
    // Along the minor axis the model reaches its sill at the minor range (15).
    const auto axes = principal_axes(s.aniso);
    const auto minor = model_series_along(m, axes[1], 30.0, 31, "minor");
    QVERIFY(std::abs(minor.points[15].y() - 1.0) < 1e-12);
    QVERIFY(minor.points[14].y() < 1.0);
}

// Review UI L4: experimental curve names and the model overlay print angles in
// the Project's convention (named next to the number) and follow a change.
void TestSessionCharts::angleLabelsFollowProjectSetting() {
    ExperimentalVariogram ev;
    DirectionalCurve c;
    c.dir.azimuth = 30.0;
    c.dir.az_tol = 22.5;
    c.head = c.tail = "cu";
    for (int k = 1; k <= 3; ++k) {
        LagBin b;
        b.lag_center = b.mean_distance = k * 10.0;
        b.pairs = 5;
        b.value = 0.2 * k;
        c.lags.push_back(b);
    }
    ev.curves.push_back(c);
    QVERIFY(curve_name(c, true).contains(QStringLiteral("az 30 dip 0")));
    QVERIFY(curve_name(c, false).contains(QStringLiteral("angle 60 CCW from E dip 0")));

    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 30;
    m.structures.push_back(s);
    Project p;
    const ObjectId evid = add(p, ev, "gamv");
    const ObjectId mid = add(p, m, "sph");
    ActiveSelection a;
    a.model = Ref<VariogramModel>{mid};
    p.set_active(a);
    SessionChartView view(p);
    QVERIFY(view.showObject(evid));
    auto names = [&view] {
        QStringList out;
        if (auto* vc = view.chartAs<VariogramChartView>())
            if (auto* cv = vc->findChild<QChartView*>())
                for (auto* series : cv->chart()->series()) out << series->name();
        return out.join('|');
    };
    QVERIFY(!p.settings().azimuth_angles);   // default: VarioWin angles
    QVERIFY2(names().contains(QStringLiteral("semivariogram angle 60 CCW from E dip 0")), qPrintable(names()));
    QVERIFY2(names().contains(QStringLiteral("model 'sph' angle 60 CCW from E dip 0")), qPrintable(names()));
    QVERIFY2(!names().contains(QStringLiteral("az 30")), qPrintable(names()));

    ModellingSettings st = p.settings();
    st.azimuth_angles = true;
    p.set_settings(st);
    QVERIFY2(names().contains(QStringLiteral("semivariogram az 30 dip 0")), qPrintable(names()));
    QVERIFY2(names().contains(QStringLiteral("model 'sph' az 30 dip 0")), qPrintable(names()));
    QVERIFY2(!names().contains(QStringLiteral("CCW")), qPrintable(names()));
}

QTEST_MAIN(TestSessionCharts)
#include "test_session_charts.moc"
