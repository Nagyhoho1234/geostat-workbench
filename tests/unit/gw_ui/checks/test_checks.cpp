// WS12 GUI pieces (QtTest, offscreen): the reproduction panel (worker run,
// ReproductionCheck object and its dependencies, re-open, statistics,
// charts), the Krige dialog with the native runner (RunRecord with outputs
// and notes, cancel on project replacement) and the Analysis menu on the
// main window.
#include "checks/analysis_tools.hpp"
#include "checks/reproduction_panel.hpp"
#include "krige/krige_dialog.hpp"
#include "gw/app/native_ops.hpp"
#include "sim/simulate_dialog.hpp"
#include "krige/krige_runner.hpp"
#include "view3d/volume_view.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"

#include "gui/charts/VariogramChartView.h"

#include "toolbox/toolbox_page.hpp"

#include <set>
#include <QAction>
#include <QPushButton>
#include <QSpinBox>
#include <QComboBox>
#include <QMenu>
#include <QMenuBar>
#include <QTabWidget>
#include <QtCharts/QChart>
#include <QtCharts/QChartView>
#include <QtTest>

#include <cmath>
#include <filesystem>

using namespace gw;
using namespace gw::ui;

namespace {

GridDef grid2d(std::int64_t n) {
    GridDef g;
    g.nx = n;
    g.ny = n;
    g.nz = 1;
    g.xmn = g.ymn = g.zmn = 0.5;
    return g;
}

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

// nreal realizations of a 5×5 moving average of hashed noise (periodic).
std::filesystem::path make_stack(const GridDef& g, std::int64_t nreal, const char* name, GridStack* out) {
    const auto path = std::filesystem::path(GW_TEST_WORK_DIR) / name;
    std::filesystem::create_directories(path.parent_path());
    std::filesystem::remove(path);
    auto st = GridStack::create(g, nreal, path);
    if (!st) return {};
    const auto n = g.nx;
    for (std::int64_t r = 0; r < nreal; ++r) {
        std::vector<double> w(static_cast<std::size_t>(n * n));
        for (std::size_t i = 0; i < w.size(); ++i) w[i] = hash01(static_cast<std::uint64_t>(r) * 1000003u + i) - 0.5;
        std::vector<float> f(w.size());
        for (std::int64_t iy = 0; iy < n; ++iy)
            for (std::int64_t ix = 0; ix < n; ++ix) {
                double s = 0;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx)
                        s += w[static_cast<std::size_t>(((iy + dy + n) % n) * n + (ix + dx + n) % n)];
                f[static_cast<std::size_t>(iy * n + ix)] = static_cast<float>(10.0 + s);
            }
        if (!st->write(r, f)) return {};
    }
    *out = *st;
    return path;
}

// Samples of realization 0 at every 3rd node, as a point dataset.
Dataset samples(const GridStack& st) {
    auto v = st.read(0);
    Dataset ds;
    ds.name = "samples";
    Column x{"X", {}}, y{"Y", {}}, z{"value", {}};
    const GridDef& g = st.def();
    for (std::int64_t iy = 0; iy < g.ny; iy += 3)
        for (std::int64_t ix = 0; ix < g.nx; ix += 3) {
            x.values.push_back(g.xmn + ix);
            y.values.push_back(g.ymn + iy);
            z.values.push_back((*v)[static_cast<std::size_t>(g.index(ix, iy))]);
        }
    ds.columns = {x, y, z};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    WeightSet w;
    w.name = "declus";
    w.w.assign(z.values.size(), 1.0);
    ds.weights = {w};
    return ds;
}

VariogramModel sph(double sill, double range, double nugget = 0.0) {
    VariogramModel m;
    m.nugget_micro = nugget;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures = {s};
    return m;
}

}  // namespace

class TestChecks : public QObject {
    Q_OBJECT
private slots:
    void realizationList() {
        using checks::parse_realization_list;
        QCOMPARE(parse_realization_list(QStringLiteral("1-3, 5"), 10), (std::vector<std::int64_t>{0, 1, 2, 4}));
        QCOMPARE(parse_realization_list(QStringLiteral("2,2"), 10), (std::vector<std::int64_t>{1}));
        QVERIFY(parse_realization_list(QStringLiteral("0"), 10).empty());
        QVERIFY(parse_realization_list(QStringLiteral("9-12"), 10).empty());
        QVERIFY(parse_realization_list(QStringLiteral("a"), 10).empty());
    }

    void reproductionPanel() {
        Session s;
        GridStack st;
        QVERIFY(!make_stack(grid2d(40), 12, "panel_stack.gwgrid", &st).empty());
        auto sid = s.addObject(ObjectValue{st}, QStringLiteral("sim"));
        auto did = s.addObject(ObjectValue{samples(st)}, QStringLiteral("samples"));
        const double var = 25.0 / 12.0;   // variance of a 5×5 sum of U(-0.5, 0.5)
        auto mid = s.addObject(ObjectValue{sph(var, 5.0)}, QStringLiteral("model"));
        QVERIFY(sid && did && mid);

        checks::ReproductionPanel panel(&s);
        panel.resize(1200, 800);
        QVERIFY(panel.setStack(*sid));
        QVERIFY(panel.setDataset(*did));
        QVERIFY(panel.setVariable(QStringLiteral("value")));
        QVERIFY(panel.setWeightSet(QStringLiteral("declus")));
        QVERIFY(panel.setDataVariogram(std::nullopt));   // computed along the grid axes
        QVERIFY(panel.setModel(*mid));
        panel.setLags(6);
        panel.setRealizationCount(8);
        QCOMPARE(panel.chosenRealizations().size(), std::size_t{8});
        panel.setRealizationList(QStringLiteral("1-10"));
        QCOMPARE(panel.chosenRealizations().size(), std::size_t{10});

        QSignalSpy done(&panel, &checks::ReproductionPanel::checkFinished);
        QVERIFY2(panel.run(), qPrintable(panel.statusText()));
        QVERIFY(panel.isRunning() || done.count() == 1);
        QVERIFY(panel.waitForFinished(60000));
        QCOMPARE(done.count(), 1);
        QVERIFY2(done.at(0).at(1).toBool(), qPrintable(panel.statusText()));
        const auto cid = panel.currentCheck();
        QVERIFY(cid);
        const Project& p = s.project();
        const ReproductionCheck* chk = p.get(Ref<ReproductionCheck>{*cid});
        QVERIFY(chk);
        QCOMPARE(chk->realization_variograms.size(), std::size_t{10});
        QCOMPARE(chk->data_variogram.curves.size(), std::size_t{2});   // x and y
        QCOMPARE(chk->p50.size(), std::size_t{2});
        QVERIFY(!chk->data_quantiles.empty());
        QCOMPARE(chk->realization_quantiles.size(), std::size_t{10});
        // Dependencies: stack, dataset, model (the computed data variogram is not an object).
        std::size_t deps = 0;
        for (const auto& d : p.dependencies_of(*cid)) deps += (d.id == *sid || d.id == *did || d.id == *mid) ? 1 : 0;
        QCOMPARE(deps, std::size_t{3});
        // Envelopes near the model sill at the longest lags; P05 <= P50 <= P95.
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t l = 0; l < chk->p50[c].size(); ++l) {
                if (!std::isfinite(chk->p50[c][l])) continue;
                QVERIFY(chk->p05[c][l] <= chk->p50[c][l] + 1e-12);
                QVERIFY(chk->p50[c][l] <= chk->p95[c][l] + 1e-12);
            }
        const auto& stats = panel.stats();
        QCOMPARE(stats.realizations, std::size_t{10});
        QCOMPARE(stats.curves.size(), std::size_t{2});
        QVERIFY(stats.curves[0].model_rms < 0.5);
        QVERIFY(stats.hist_max_abs_dev < 0.5);   // the data are samples of realization 1
        QVERIFY(panel.statsText().contains(QStringLiteral("data in P05")));
        // Charts: data, P05, P50, P95, model.
        QCOMPARE(panel.variogramChart()->seriesCount(), 5);
        QCOMPARE(panel.variogramChart()->modelSeriesCount(), 4);
        QVERIFY(panel.histogramChart()->chart()->series().size() >= 4);
        panel.curveBox()->setCurrentIndex(1);
        QCOMPARE(panel.variogramChart()->seriesCount(), 5);

        // Re-open in a new panel: same statistics; the model comes from the dependencies.
        checks::ReproductionPanel again(&s);
        QVERIFY(again.showCheck(*cid));
        QCOMPARE(again.stats().curves[0].model_rms, stats.curves[0].model_rms);
        // Editing the model makes the check stale.
        QVERIFY(s.execute(replace_object(s.project(), *mid, ObjectValue{sph(2 * var, 5.0)})));
        QVERIFY(p.is_stale(*cid));

        // A data variogram from the project (any engine) is followed curve by curve.
        ExperimentalVariogram ev = chk->data_variogram;
        ev.curves.resize(1);
        auto eid = s.addObject(ObjectValue{ev}, QStringLiteral("data ev"));
        QVERIFY(panel.setDataVariogram(*eid));
        panel.setRealizationList(QString());
        panel.setRealizationCount(3);
        QVERIFY(panel.run());
        QVERIFY(panel.waitForFinished(60000));
        const ReproductionCheck* chk2 = p.get(Ref<ReproductionCheck>{*panel.currentCheck()});
        QCOMPARE(chk2->data_variogram.curves.size(), std::size_t{1});
        QCOMPARE(chk2->realization_variograms.size(), std::size_t{3});

        // Incomplete input.
        panel.setRealizationList(QStringLiteral("99"));
        QVERIFY(!panel.run());
    }

    // N-62: replacing the project while a check runs leaves the run button usable.
    void reproductionRunButtonAfterProjectReplace() {
        Session s;
        GridStack st;
        QVERIFY(!make_stack(grid2d(40), 6, "panel_stack_n62.gwgrid", &st).empty());
        auto sid = s.addObject(ObjectValue{st}, QStringLiteral("sim"));
        auto did = s.addObject(ObjectValue{samples(st)}, QStringLiteral("samples"));
        auto mid = s.addObject(ObjectValue{sph(2.0, 5.0)}, QStringLiteral("model"));
        QVERIFY(sid && did && mid);
        checks::ReproductionPanel panel(&s);
        QVERIFY(panel.setStack(*sid));
        QVERIFY(panel.setDataset(*did));
        QVERIFY(panel.setVariable(QStringLiteral("value")));
        QVERIFY(panel.setDataVariogram(std::nullopt));
        QVERIFY(panel.setModel(*mid));
        panel.setLags(4);
        panel.setRealizationCount(4);
        QSignalSpy done(&panel, &checks::ReproductionPanel::checkFinished);
        QVERIFY2(panel.run(), qPrintable(panel.statusText()));
        QVERIFY(panel.isRunning());
        QVERIFY(!panel.runButton()->isEnabled());
        s.newProject();   // kills the job before its queued commit
        QVERIFY(!panel.isRunning());
        QVERIFY(panel.runButton()->isEnabled());
        QCOMPARE(done.count(), 1);
        QCOMPARE(done.at(0).at(1).toBool(), false);
        QCoreApplication::processEvents();   // the stale queued commit is a no-op
        QVERIFY(panel.runButton()->isEnabled());
    }

    // Review UI M1: a model added while the dialog is open can be chosen; the
    // current choices are kept.
    void krigeDialogListsNewObjects() {
        Session s;
        Dataset ds;
        ds.name = "pts";
        ds.columns = {Column{"X", {0, 1, 2}}, Column{"Y", {0, 1, 0}}, Column{"v", {1, 2, 3}}};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        ds.roles[ColumnRole::Variable] = {2};
        auto did = s.addObject(ObjectValue{ds}, QStringLiteral("pts"));
        auto ma = s.addObject(ObjectValue{sph(1.0, 10.0, 0.0)}, QStringLiteral("A"));
        auto gid = s.addObject(ObjectValue{grid2d(5)}, QStringLiteral("grid"));
        QVERIFY(did && ma && gid);
        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setModel(*ma));
        auto mb = s.addObject(ObjectValue{sph(2.0, 20.0, 0.0)}, QStringLiteral("B"));
        QVERIFY(mb);
        QVERIFY(dlg.setModel(*mb));
        QVERIFY(dlg.setModel(*ma));
        auto mc = s.addObject(ObjectValue{sph(3.0, 30.0, 0.0)}, QStringLiteral("C"));
        QVERIFY(mc);
        QVERIFY(dlg.setModel(*mc));   // listed ...
        sim::SimulateDialog sdlg(&s, nullptr);
        auto md = s.addObject(ObjectValue{sph(4.0, 40.0, 0.0)}, QStringLiteral("D"));
        QVERIFY(md);
        QVERIFY(sdlg.setModel(*md));
    }

    void krigeDialogNative() {
        Session s;
        Dataset ds;
        ds.name = "pts";
        Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
        for (int i = 0; i < 40; ++i) {
            x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 20.0);
            y.values.push_back(hash01(static_cast<std::uint64_t>(i + 100)) * 20.0);
            v.values.push_back(x.values.back() + 0.5 * y.values.back());
        }
        ds.columns = {x, y, v};
        ds.roles[ColumnRole::X] = {0};
        ds.roles[ColumnRole::Y] = {1};
        ds.roles[ColumnRole::Variable] = {2};
        auto did = s.addObject(ObjectValue{ds}, QStringLiteral("pts"));
        VariogramModel m = sph(30.0, 15.0, 1.0);
        m.nugget_error = 0.5;
        auto mid = s.addObject(ObjectValue{m}, QStringLiteral("model"));
        auto gid = s.addObject(ObjectValue{grid2d(20)}, QStringLiteral("grid"));
        QVERIFY(did && mid && gid);

        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(*did));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(*mid));
        QVERIFY(dlg.setGrid(*gid));
        QVERIFY(dlg.engineAvailable(krige::KrigeEngine::Native3D));
        // Fix round B: gslib.kt3d is a registry estimator (no Toolbox needed),
        // available when its program exists.
        const bool kt3d = app::service_runnable(s.services(), engines::ids::kGslibKt3d);
        QCOMPARE(dlg.engineAvailable(krige::KrigeEngine::GslibKt3d), kt3d);
        QCOMPARE(dlg.setEngine(krige::KrigeEngine::GslibKt3d), kt3d);
        QCOMPARE(dlg.service(), kt3d ? QStringLiteral("gslib.kt3d") : QStringLiteral("native.krige3d"));
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Native3D));
        {   // Fix round B (UI M3): the std-dev convention is one Project setting.
            dlg.setVarianceIncludesErrorNugget(false);
            QVERIFY(!s.project().settings().variance_includes_error_nugget);
            krige::KrigeDialog other(&s, nullptr);
            QVERIFY(!other.varianceIncludesErrorNugget());
            auto st = s.project().settings();
            st.variance_includes_error_nugget = true;
            s.project().set_settings(st);
            QVERIFY(dlg.varianceIncludesErrorNugget() && other.varianceIncludesErrorNugget());
            QVERIFY(!dlg.findChild<QSpinBox*>(QStringLiteral("maxPerOctantSpin"))->toolTip().isEmpty());   // D-08
        }
        dlg.setBlockDiscretization(2, 2, 1);   // block kriging: run note about the error nugget
        dlg.setSearch(0, 0, 0, 2, 12);
        const auto req = dlg.request();
        QVERIFY(req);
        QCOMPARE(req->params.search.radii[0], 15.0);   // spherical A = practical range
        QCOMPARE(req->params.search.max_data, 12);

        QSignalSpy fin(&dlg, &krige::KrigeDialog::runFinished);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        QCOMPARE(fin.count(), 1);
        QVERIFY2(fin.at(0).at(1).toBool(), qPrintable(dlg.statusText()));
        const Project& p = s.project();
        const auto run = dlg.lastRun();
        const auto out = dlg.lastOutput();
        QVERIFY(run && out);
        const RunRecord* rec = p.get(Ref<RunRecord>{*run});
        QVERIFY(rec);
        QCOMPARE(rec->operation, std::string("native.krige3d"));
        QVERIFY(rec->backend == RunRecord::Backend::Native);
        QVERIFY(rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->outputs, std::vector<ObjectId>{*out});
        QVERIFY2(!rec->notes.empty(), "native.krige3d run notes reach the RunRecord (E44)");
        QCOMPARE(rec->parameters["variable"].get<std::string>(), std::string("v"));
        QCOMPARE(rec->bindings["variogram"]["source"].get<std::string>(), mid->to_string());
        const Grid* g = p.get(Ref<Grid>{*out});
        QVERIFY(g);
        QCOMPARE(g->def, grid2d(20));
        QVERIFY(g->band("estimate"));
        // Review UI H1: the dataset appears once per part read (coordinates, variable).
        std::set<ObjectId> dep_ids;
        for (const auto& d : p.dependencies_of(*out))
            if (d.id == *did || d.id == *mid || d.id == *gid) dep_ids.insert(d.id);
        QCOMPARE(dep_ids.size(), std::size_t{3});

        // gs.kriging2d on the same 2D grid.
        QVERIFY(dlg.engineAvailable(krige::KrigeEngine::Gs2D));
        QVERIFY(dlg.setEngine(krige::KrigeEngine::Gs2D));
        dlg.setBlockDiscretization(1, 1, 1);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        QCOMPARE(p.get(Ref<RunRecord>{*dlg.lastRun()})->operation, std::string("gs.kriging2d"));
        QVERIFY(p.get(Ref<Grid>{*dlg.lastOutput()}));

        // A 3D grid disables gs.kriging2d.
        GridDef g3 = grid2d(10);
        g3.nz = 3;
        auto g3id = s.addObject(ObjectValue{g3}, QStringLiteral("blocks"));
        dlg.reloadChoices();
        QVERIFY(dlg.setGrid(*g3id));
        QVERIFY(!dlg.engineAvailable(krige::KrigeEngine::Gs2D));

        // Missing inputs.
        krige::NativeKrigeRunner runner(&s);
        krige::KrigeRequest bad;
        bad.dataset = *did;
        bad.variable = "nope";
        bad.model = *mid;
        bad.grid = *gid;
        QVERIFY(!runner.start(bad));
        QVERIFY(!runner.lastError().isEmpty());
    }

    void analysisMenuOnMainWindow() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        QVERIFY(tools);
        QCOMPARE(checks::AnalysisTools::install(&w), tools);   // idempotent
        QVERIFY(w.menuBar()->actions().contains(tools->menu()->menuAction()));
        QCOMPARE(tools->menu()->actions().size(), 9);   // I3: + Simulate…, Postsim…, separator; + Grid data… (E-G-10); + Cokriging… (item 3); + Indicator kriging… (D46)

        Session* s = w.session();
        GridStack st;
        QVERIFY(!make_stack(grid2d(20), 4, "menu_stack.gwgrid", &st).empty());
        auto sid = s->addObject(ObjectValue{st}, QStringLiteral("sim"));
        QVERIFY(sid);
        w.projectTree()->selectObject(*sid);
        tools->view3dAction()->trigger();
        QCOMPARE(tools->pages().size(), 1);
        auto* view = qobject_cast<view3d::VolumeView*>(tools->pages().front());
        QVERIFY(view);
        QCOMPARE(view->source(), sid);
        QCOMPARE(w.pages()->currentWidget(), static_cast<QWidget*>(view));
        QCOMPARE(tools->open3DView(*sid), view);   // raised, not duplicated
        tools->reproductionAction()->trigger();
        QCOMPARE(tools->pages().size(), 2);
        auto* krigeDlg = tools->openKrigeDialog();
        QVERIFY(krigeDlg);
        // Fix round B: the GSLIB estimator is a registry service (the Toolbox is not needed).
        QCOMPARE(krigeDlg->engineAvailable(krige::KrigeEngine::GslibKt3d),
                 app::service_runnable(w.session()->services(), engines::ids::kGslibKt3d));
        // Closing a tab drops the page; a new project drops the rest.
        const int idx = w.pages()->indexOf(view);
        emit w.pages()->tabCloseRequested(idx);
        QCOMPARE(tools->pages().size(), 1);
        QVERIFY(w.newProject());
        QVERIFY(tools->pages().isEmpty());
    }
};

QTEST_MAIN(TestChecks)
#include "test_checks.moc"
