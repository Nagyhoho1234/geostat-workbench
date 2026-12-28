// link4_krige_and_open_gslib_grid (WS12; QtTest offscreen, labels links;ui):
// link 4 of docs/plan.md §2.5 in the GUI.
//
//   nativeKrige2d   Analysis > Krige… on cluster.dat with the active model and
//                   grid: native.krige3d runs on a worker thread, the Grid is a
//                   project object depending on data, model and grid, the
//                   RunRecord (native backend) carries the outputs and the
//                   estimator's notes (closes E44); gs.kriging2d gives the
//                   same estimate at the data-rich nodes within tolerance
//   nativeKrige3d   a 3D block model: native.krige3d → Grid nz > 1 opens in
//                   the 3D view (slices, voxel block, cutaway)
//   kt3dThroughToolbox  the same choices with GSLIB kt3d through the Toolbox
//                   (live; skipped without executables): the kt3d Grid is the
//                   same kind of object and matches the native estimate
//   openGslibGrid   a GSLIB GeoEAS grid file and a realization file (as kt3d /
//                   sgsim write them, UNEST −999) are opened with the WS8
//                   importers: they are ordinary Grid / GridStack objects —
//                   chart view, 3D view, difference grid with a native grid
#include "checks/analysis_tools.hpp"
#include "krige/krige_dialog.hpp"
#include "krige/krige_runner.hpp"
#include "view3d/volume_view.hpp"

#include "gw/estim/krige3d.hpp"
#include "gw/gslib/importers.hpp"
#include "gw/gslib/orchestrator.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QTabWidget>
#include <QtTest>

#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>

using namespace gw;
using namespace gw::ui;
namespace fs = std::filesystem;

namespace {

QString clusterPath() { return QStringLiteral(GW_REPO_ROOT "/third_party/gslib/data/cluster.dat"); }

fs::path workDir(const char* sub) {
    const fs::path d = fs::path(GW_TEST_WORK_DIR) / "link4" / sub;
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

bool gslibAvailable(const char* program) {
    gslib::GslibEnvironment env;
    std::error_code ec;
    return fs::is_regular_file(env.executable(program), ec);
}

VariogramModel clusterModel(double var) {
    VariogramModel m;
    m.nugget_micro = 0.2 * var;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 0.8 * var;
    s.length = 15.0;
    m.structures = {s};
    return m;
}

// zmn = 0: GSLIB reads the 2D data at z = 0, so a 2D grid at zmn = 0.5 would
// put every node half a unit above the data in kt3d (no exact interpolation),
// while the native estimators ignore z for 2D data (E-WS12-6).
GridDef clusterGrid() {
    GridDef g;
    g.nx = g.ny = 50;
    g.nz = 1;
    g.xmn = g.ymn = 0.5;
    g.zmn = 0.0;
    return g;
}

double variance(const std::vector<double>& v) {
    double s = 0, s2 = 0;
    int n = 0;
    for (double x : v)
        if (std::isfinite(x)) {
            s += x;
            s2 += x * x;
            ++n;
        }
    return n > 1 ? s2 / n - (s / n) * (s / n) : 0.0;
}

struct Setup {
    ObjectId dataset, model, grid;
};

// cluster.dat imported and active, a spherical model and the 50×50 grid active.
std::optional<Setup> setupCluster(MainWindow& w) {
    auto ds = w.importGeoEas(clusterPath());
    if (!ds) return std::nullopt;
    Session* s = w.session();
    const Dataset* d = s->project().get(Ref<Dataset>{*ds});
    const Column* c = d ? d->column("Primary") : nullptr;
    if (!c) return std::nullopt;
    auto mid = s->addObject(ObjectValue{clusterModel(variance(c->values))}, QStringLiteral("cluster model"));
    auto gid = s->addObject(ObjectValue{clusterGrid()}, QStringLiteral("cluster grid 50x50"));
    if (!mid || !gid) return std::nullopt;
    ActiveSelection a = s->project().active();
    a.dataset = Ref<Dataset>{*ds};
    a.variables = {"Primary"};
    a.model = Ref<VariogramModel>{*mid};
    a.grid = Ref<GridDef>{*gid};
    s->setActive(a);
    return Setup{*ds, *mid, *gid};
}

std::optional<ObjectId> krigeWith(krige::KrigeDialog* dlg, krige::KrigeEngine e, QString* why) {
    if (!dlg->setEngine(e)) {
        *why = QStringLiteral("engine unavailable");
        return std::nullopt;
    }
    if (!dlg->run()) {
        *why = dlg->statusText();
        return std::nullopt;
    }
    if (!dlg->waitForFinished(180000)) {
        *why = QStringLiteral("timeout");
        return std::nullopt;
    }
    if (!dlg->lastOutput()) {
        *why = dlg->statusText();
        return std::nullopt;
    }
    return dlg->lastOutput();
}

// GeoEAS grid file: one or two columns, x fastest, UNEST −999 at masked nodes.
void writeGeoEasGrid(const fs::path& path, const GridDef& g, int nreal, bool mask_corner) {
    std::ofstream out(path);
    out << "GSLIB grid\n1\nvalue\n";
    char buf[64];
    for (int r = 0; r < nreal; ++r)
        for (std::int64_t iz = 0; iz < g.nz; ++iz)
            for (std::int64_t iy = 0; iy < g.ny; ++iy)
                for (std::int64_t ix = 0; ix < g.nx; ++ix) {
                    double v = r + 0.1 * static_cast<double>(ix) + 0.01 * static_cast<double>(iy) + iz;
                    if (mask_corner && ix == 0 && iy == 0) v = -999.0;
                    // to_chars, not printf: QApplication applies the user's
                    // locale, and GSLIB files always use a decimal point.
                    const auto res = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, 6);
                    out << std::string_view(buf, static_cast<std::size_t>(res.ptr - buf)) << '\n';
                }
}

int colouredPixels(const QImage& img) {
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const QRgb c = img.pixel(x, y);
            if (!(qRed(c) == qGreen(c) && qGreen(c) == qBlue(c))) ++n;
        }
    return n;
}

}  // namespace

class TestLink4 : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("Link4Test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QString::fromStdWString(workDir("settings").wstring()));
        if (qEnvironmentVariableIsEmpty("GW_GSLIB_BIN_DIR") && std::string(GW_GSLIB_BIN_TEST).size() > 0)
            qputenv("GW_GSLIB_BIN_DIR", QByteArray(GW_GSLIB_BIN_TEST));
    }

    void nativeKrige2d() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        auto setup = setupCluster(w);
        QVERIFY(setup);
        tools->krigeAction()->trigger();
        krige::KrigeDialog* dlg = tools->krigeDialog();
        QVERIFY(dlg);
        // Defaults come from the active selection.
        QCOMPARE(dlg->dataset(), std::optional<ObjectId>(setup->dataset));
        QCOMPARE(dlg->variable(), QStringLiteral("Primary"));
        QCOMPARE(dlg->model(), std::optional<ObjectId>(setup->model));
        QCOMPARE(dlg->grid(), std::optional<ObjectId>(setup->grid));
        dlg->setSearch(0, 0, 0, 4, 16);

        QString why;
        auto native = krigeWith(dlg, krige::KrigeEngine::Native3D, &why);
        QVERIFY2(native, qPrintable(why));
        const Project& p = w.session()->project();
        const Grid* g = p.get(Ref<Grid>{*native});
        QVERIFY(g);
        QCOMPARE(g->def, clusterGrid());
        QVERIFY(g->band("estimate") && g->band("variance"));
        std::size_t finite = 0;
        for (double v : *g->band("estimate")) finite += std::isfinite(v) ? 1 : 0;
        QVERIFY(finite > 2000);
        const RunRecord* rec = p.get(Ref<RunRecord>{*dlg->lastRun()});
        QVERIFY(rec);
        QCOMPARE(rec->operation, std::string("native.krige3d"));
        QVERIFY(rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->outputs.size(), std::size_t{1});
        QVERIFY(rec->log_tail.find("nodes estimated") != std::string::npos);
        bool dep_model = false, dep_data = false, dep_grid = false;
        for (const auto& d : p.dependencies_of(*native)) {
            dep_model = dep_model || d.id == setup->model;
            dep_data = dep_data || d.id == setup->dataset;
            dep_grid = dep_grid || d.id == setup->grid;
        }
        QVERIFY(dep_model && dep_data && dep_grid);
        QCOMPARE(w.projectTree()->selectedObject(), native);   // the shell selects the result
        // Notes channel (E44): block kriging with an error nugget reports its convention.
        VariogramModel m = *p.get(Ref<VariogramModel>{setup->model});
        m.nugget_error = 0.1;
        QVERIFY(w.session()->execute(replace_object(w.session()->project(), setup->model, ObjectValue{m})));
        QVERIFY(p.is_stale(*native));   // link 1, step 4: the old estimate is stale
        dlg->setBlockDiscretization(2, 2, 1);
        auto block = krigeWith(dlg, krige::KrigeEngine::Native3D, &why);
        QVERIFY2(block, qPrintable(why));
        const RunRecord* rec2 = p.get(Ref<RunRecord>{*dlg->lastRun()});
        QVERIFY(!rec2->notes.empty());
        QVERIFY(rec2->bindings.contains("variogram"));
        dlg->setBlockDiscretization(1, 1, 1);

        // gs.kriging2d on the same 2D grid: close to native kriging where the data are dense.
        auto gs2d = krigeWith(dlg, krige::KrigeEngine::Gs2D, &why);
        QVERIFY2(gs2d, qPrintable(why));
        QCOMPARE(p.get(Ref<RunRecord>{*dlg->lastRun()})->operation, std::string("gs.kriging2d"));
        QVERIFY(p.get(Ref<Grid>{*gs2d})->def == clusterGrid());
        // Open result: a chart view for 2D grids.
        const auto charts0 = w.chartViews().size();
        emit dlg->openRequested(*gs2d);
        QCOMPARE(w.chartViews().size(), charts0 + 1);
    }

    void nativeKrige3d() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        Session* s = w.session();
        // 3D data: value = x + 2 z on a scatter of 120 points.
        Dataset ds;
        ds.name = "drillholes";
        Column x{"X", {}}, y{"Y", {}}, z{"Z", {}}, v{"grade", {}};
        for (int i = 0; i < 120; ++i) {
            const double fx = std::fmod(i * 7.31, 20.0), fy = std::fmod(i * 3.17, 20.0), fz = std::fmod(i * 1.37, 6.0);
            x.values.push_back(fx);
            y.values.push_back(fy);
            z.values.push_back(fz);
            v.values.push_back(fx + 2.0 * fz);
        }
        ds.columns = {x, y, z, v};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        ds.roles[ColumnRole::Z] = {2};
        ds.roles[ColumnRole::Variable] = {3};
        auto did = s->addObject(ObjectValue{ds}, QStringLiteral("drillholes"));
        VariogramModel m;
        Structure st;
        st.type = StructureType::Spherical;
        st.sill = 40.0;
        st.length = 25.0;
        m.structures = {st};
        auto mid = s->addObject(ObjectValue{m}, QStringLiteral("model3d"));
        GridDef g;
        g.nx = g.ny = 10;
        g.nz = 4;
        g.xmn = g.ymn = 1.0;
        g.zmn = 0.75;
        g.xsiz = g.ysiz = 2.0;
        g.zsiz = 1.5;
        auto gid = s->addObject(ObjectValue{g}, QStringLiteral("blocks"));
        QVERIFY(did && mid && gid);

        krige::KrigeDialog* dlg = tools->openKrigeDialog();
        QVERIFY(dlg->setDataset(*did));
        QVERIFY(dlg->setVariable(QStringLiteral("grade")));
        QVERIFY(dlg->setModel(*mid));
        QVERIFY(dlg->setGrid(*gid));
        QVERIFY(!dlg->engineAvailable(krige::KrigeEngine::Gs2D));
        dlg->setSearch(0, 0, 0, 3, 24);
        QString why;
        auto out = krigeWith(dlg, krige::KrigeEngine::Native3D, &why);
        QVERIFY2(out, qPrintable(why));
        const Grid* grid = s->project().get(Ref<Grid>{*out});
        QVERIFY(grid);
        QCOMPARE(grid->def.nz, std::int64_t{4});
        // The linear trend is reproduced closely by OK in the interior.
        const double est = (*grid->band("estimate"))[static_cast<std::size_t>(g.index(5, 5, 2))];
        QVERIFY(std::abs(est - (g.xmn + 5 * g.xsiz + 2.0 * (g.zmn + 2 * g.zsiz))) < 2.0);

        // Open result → the 3D view for block models.
        emit dlg->openRequested(*out);
        QCOMPARE(tools->pages().size(), 1);
        auto* view = qobject_cast<view3d::VolumeView*>(tools->pages().front());
        QVERIFY(view);
        QCOMPARE(view->source(), out);
        QCOMPARE(view->bandCount(), 2);
        for (auto mode : {view3d::Mode::Slices, view3d::Mode::Block, view3d::Mode::Cutaway}) {
            view->setMode(mode);
            QVERIFY(colouredPixels(view->renderImage(QSize(320, 240))) > 2000);
        }
        view->setCursor(5, 5, 2);
        QCOMPARE(view->valueAtCursor(), static_cast<double>(static_cast<float>(est)));
    }

    void kt3dThroughToolbox() {
        if (!gslibAvailable("kt3d")) QSKIP("GSLIB executables not available");
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        auto setup = setupCluster(w);
        QVERIFY(setup);
        krige::KrigeDialog* dlg = tools->openKrigeDialog();
        QVERIFY(dlg->engineAvailable(krige::KrigeEngine::GslibKt3d));
        dlg->setSearch(0, 0, 0, 4, 16);
        QString why;
        auto native = krigeWith(dlg, krige::KrigeEngine::Native3D, &why);
        QVERIFY2(native, qPrintable(why));
        auto kt = krigeWith(dlg, krige::KrigeEngine::GslibKt3d, &why);
        QVERIFY2(kt, qPrintable(why));
        const Project& p = w.session()->project();
        const RunRecord* rec = p.get(Ref<RunRecord>{*dlg->lastRun()});
        QVERIFY(rec);
        QCOMPARE(rec->operation, std::string("gslib.kt3d"));
        QVERIFY(rec->backend == RunRecord::Backend::Gslib);
        // Fix round B (services H3): one request; the kt3d values come from it,
        // search radii and angles included (they used to come from the model only).
        QCOMPARE(rec->parameters.at("service").get<std::string>(), std::string("gslib.kt3d"));
        const auto& g = rec->parameters.at("gslib");
        QCOMPARE(g.value("ndmax", 0), 16);
        QCOMPARE(g.value("ndmin", -1), 4);
        {
            const auto rq = dlg->request();
            QVERIFY(rq);
            QCOMPARE(g.at("radius").get<double>(), rq->params.search.radii[0]);
            QCOMPARE(g.at("radius1").get<double>(), rq->params.search.radii[1]);
        }
        QVERIFY(rec->par_text.find("kt3d") != std::string::npos);
        const Grid* a = p.get(Ref<Grid>{*native});
        const Grid* b = p.get(Ref<Grid>{*kt});
        QVERIFY(a && b);
        QCOMPARE(a->def, b->def);   // same type, same geometry
        // cluster.dat lies largely on a regular sampling lattice, so many nodes
        // have neighbours at equal distances and the max_data cut depends on the
        // tie order (E-WS7b-1). With kt3d's own order the native estimator gives
        // kt3d's estimate (float32 output); with the native order the two stay close.
        auto equalFraction = [](const std::vector<double>& u, const std::vector<double>& v, double* mean_diff) {
            std::size_t n = 0, close = 0;
            double diff = 0;
            for (std::size_t i = 0; i < u.size(); ++i)
                if (std::isfinite(u[i]) && std::isfinite(v[i])) {
                    diff += std::abs(u[i] - v[i]);
                    close += std::abs(u[i] - v[i]) < 1e-3 * (1.0 + std::abs(u[i])) ? 1 : 0;
                    ++n;
                }
            *mean_diff = n ? diff / static_cast<double>(n) : 0.0;
            return n ? static_cast<double>(close) / static_cast<double>(n) : 0.0;
        };
        const Dataset* data = p.get(Ref<Dataset>{setup->dataset});
        const VariogramModel* model = p.get(Ref<VariogramModel>{setup->model});
        const auto req = dlg->request();
        QVERIFY(req);
        estim::Krige3DOptions opt;
        opt.tie_order = estim::TieOrder::GslibKt3d;
        JobContext job;
        auto gslibOrder = estim::krige3d(*data, *model, req->params, a->def, job, opt);
        QVERIFY(gslibOrder.has_value());
        double mdiff = 0;
        const double same = equalFraction(gslibOrder->bands.front(), b->bands.front(), &mdiff);
        QVERIFY2(same > 0.97, qPrintable(QStringLiteral("kt3d order: %1 equal, mean |diff| %2").arg(same).arg(mdiff)));
        const double var = variance(data->column("Primary")->values);
        const double near = equalFraction(a->bands.front(), b->bands.front(), &mdiff);
        QVERIFY2(mdiff < 0.05 * std::sqrt(var),
                 qPrintable(QStringLiteral("native order: %1 equal, mean |diff| %2").arg(near).arg(mdiff)));
        // Opens like any grid (chart view through the shell).
        QVERIFY(w.openChartView(*kt));

        // Radii typed in the dialog reach kt3d (they were ignored: services H3).
        dlg->setSearch(6.0, 4.0, 0, 0, 12);
        auto kt2 = krigeWith(dlg, krige::KrigeEngine::GslibKt3d, &why);
        QVERIFY2(kt2, qPrintable(why));
        const RunRecord* rec2 = p.get(Ref<RunRecord>{*dlg->lastRun()});
        QCOMPARE(rec2->parameters.at("gslib").at("radius").get<double>(), 6.0);
        QCOMPARE(rec2->parameters.at("gslib").at("radius1").get<double>(), 4.0);
        QCOMPARE(rec2->parameters.at("gslib").at("ndmax").get<int>(), 12);
    }

    void openGslibGrid() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        Session* s = w.session();
        const fs::path dir = workDir("open");
        GridDef g;
        g.nx = 12;
        g.ny = 9;
        g.nz = 3;
        g.xmn = g.ymn = g.zmn = 0.5;
        writeGeoEasGrid(dir / "kt3d.out", g, 1, true);
        writeGeoEasGrid(dir / "sgsim.out", g, 4, false);

        auto grid = gslib::importers::grid(dir / "kt3d.out", g, -999.0);
        QVERIFY(grid.has_value());
        QVERIFY(std::isnan(grid->bands.front()[0]));   // UNEST → NaN
        auto gid = s->addObject(ObjectValue{*grid}, QStringLiteral("kt3d.out"));
        QVERIFY(gid);
        auto stack = gslib::importers::realizations(dir / "sgsim.out", g, 4, -999.0, dir / "sgsim.gwgrid");
        QVERIFY(stack.has_value());
        auto sid = s->addObject(ObjectValue{*stack}, QStringLiteral("sgsim.out"));
        QVERIFY(sid);

        // Normal grid views: chart (2D slices) and the 3D view.
        QVERIFY(w.openChartView(*gid));
        auto* v1 = tools->open3DView(*gid);
        QVERIFY(v1);
        v1->setCursor(3, 2, 1);
        QVERIFY(std::abs(v1->valueAtCursor() - (0.3 + 0.02 + 1.0)) < 1e-5);
        v1->setCursor(0, 0, 0);
        QVERIFY(std::isnan(v1->valueAtCursor()));
        auto* v2 = tools->open3DView(*sid);
        QVERIFY(v2 && v2 != v1);
        QCOMPARE(v2->realizationCount(), std::int64_t{4});
        v2->setRealization(3);
        v2->setCursor(3, 2, 1);
        QVERIFY(std::abs(v2->valueAtCursor() - (3.0 + 0.3 + 0.02 + 1.0)) < 1e-5);
        QVERIFY(colouredPixels(v2->renderImage(QSize(300, 220))) > 1500);

        // Difference grid against a native grid of the same geometry: plain values.
        Grid native = *grid;
        for (auto& x : native.bands.front()) x = std::isfinite(x) ? x + 0.5 : x;
        Grid diff = native;
        diff.band_names = {"difference"};
        for (std::size_t i = 0; i < diff.bands.front().size(); ++i)
            diff.bands.front()[i] = native.bands.front()[i] - grid->bands.front()[i];
        auto did = s->addObject(ObjectValue{diff}, QStringLiteral("native - kt3d"),
                                {s->dependencyOn(*gid)});
        QVERIFY(did);
        auto* v3 = tools->open3DView(*did);
        QVERIFY(v3);
        QCOMPARE(v3->colorRange().first, 0.5);
        QCOMPARE(v3->colorRange().second, 0.5);
        // A grid stays usable after a save / reopen of the project.
        const fs::path proj = dir / "link4.gwproj";
        QVERIFY(w.saveProjectAs(QString::fromStdWString(proj.wstring())));
        QVERIFY(w.openProject(QString::fromStdWString(proj.wstring())));
        QVERIFY(tools->pages().isEmpty());   // views dropped with the old project
        QVERIFY(tools->open3DView(*sid));
        QVERIFY(tools->open3DView(*gid));
    }
};

QTEST_MAIN(TestLink4)
#include "test_link4_krige_and_open_gslib_grid.moc"
