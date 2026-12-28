// I3 GUI workflow on cluster.dat (QtTest, offscreen; labels links, ui),
// plan §8.3 (M4 + M5), everything in one main window with the Analysis tools
// installed as the application does:
//   import GeoEAS → cell declustering (native vw.declus.cell through the
//   session) → weighted normal scores (native vw.nscore) → experimental
//   variogram of the scores (Variogram Studio) → fit (gs.powell) → native
//   SGSIM, 20 realizations (Simulate dialog, worker thread, RunRecord with
//   seed and notes) → reproduction check (tree menu → ReproductionPanel;
//   contracts-v4 realizations recorded) → postsim E-type (tree menu →
//   Postsim dialog) → 3D view of the stack opens (tree menu) → save → reopen
//   in a new window: objects, run records, the check and the stack survive
//   and the 3D view opens again.
// Declustering and normal scores are native (no GSLIB executables needed,
// E49); the GSLIB versions of those steps are the I2 workflow.
#include "../i2/i2_support.hpp"

#include "checks/analysis_tools.hpp"
#include "checks/reproduction_panel.hpp"
#include "sim/sim_runner.hpp"
#include "sim/simulate_dialog.hpp"
#include "view3d/volume_view.hpp"

#include <QAction>
#include <QMenu>
#include <QTabWidget>

#include <cmath>

using namespace gw;
using namespace gw::ui;
using namespace i2;

namespace {

QAction* findAction(QMenu& menu, const QString& text) {
    for (QAction* a : menu.actions())
        if (a->text() == text) return a;
    return nullptr;
}

bool triggerTreeAction(MainWindow& w, ObjectId id, const QString& text) {
    QMenu menu;
    w.projectTree()->populateContextMenu(menu, id);
    QAction* a = findAction(menu, text);
    if (!a) return false;
    a->trigger();
    return true;
}

}  // namespace

class TestGuiI3Workflow : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { i2::initTestCase("GuiI3WorkflowTest"); }

    void clusterNativeSimulationWorkflow() {
        const QString dir = workDir(QStringLiteral("i3_workflow")) + QStringLiteral("/cluster_i3.gwproj");
        ObjectId ds, table, ev, model, grid, stack, check, etype, sim_run, post_run;
        std::size_t runs = 0;
        double hist_dev = 0.0;
        {
            MainWindow w;
            w.setInteractive(false);
            auto* tools = checks::AnalysisTools::install(&w);
            Session* s = w.session();
            const Project& p = s->project();

            // 1. import
            auto imported = importCluster(w);
            QVERIFY(imported);
            ds = *imported;

            // 2. cell declustering (native)
            auto declus = s->services().create<engines::IDeclusterer>(engines::ids::kCellDeclus);
            QVERIFY(declus);
            engines::DeclusParams dp;
            dp.variable = "Primary";
            dp.ncell = 24;
            dp.cmin = 1.0;
            dp.cmax = 25.0;
            dp.noff = 5;
            JobContext ctx;
            auto dout = declus->run(*p.get(Ref<Dataset>{ds}), dp, ctx);
            QVERIFY(dout);
            // 3. weighted normal scores (native): scores column + table
            Dataset updated = *p.get(Ref<Dataset>{ds});
            updated.weights.push_back(dout->weights);
            auto ns = s->services().create<engines::ITransform>(engines::ids::kNormalScore);
            QVERIFY(ns);
            engines::NscoreParams np;
            np.variable = "Primary";
            np.weight_set = dout->weights.name;
            auto nout = ns->forward(updated, np, ctx);
            QVERIFY(nout);
            Column scores = nout->scores;
            scores.name = "Primary_ns";
            updated.columns.push_back(scores);
            updated.roles[ColumnRole::Variable].push_back(updated.columns.size() - 1);
            QVERIFY(s->execute(replace_object(s->project(), ds, ObjectValue{updated})));
            auto t = s->addObject(ObjectValue{nout->table}, QStringLiteral("nscore Primary"), {s->dependencyOn(ds)});
            QVERIFY(t);
            table = *t;
            QVERIFY(w.projectTree()->setActiveObject(table));

            // 4. variogram of the normal scores (Studio, no weights)
            QVERIFY(w.variogramStudio()->setWeightSet(QString()));
            QVERIFY(w.variogramStudio()->setVariable(QStringLiteral("Primary_ns")));
            auto e = computeVariogram(w, 5.0, 8);
            QVERIFY2(e, qPrintable(w.variogramStudio()->experimentalTab()->statusText()));
            ev = *e;

            // 5. fit
            auto m = fitModel(w, ev);
            QVERIFY2(m, qPrintable(w.variogramStudio()->modelTab()->statusText()));
            model = *m;
            QVERIFY(p.get(Ref<VariogramModel>{model})->total_sill() > 0.3);

            // 6. native SGSIM, 20 realizations, from the tree menu of the model
            auto gid = addClusterGrid(w);
            QVERIFY(gid);
            grid = *gid;
            QVERIFY(triggerTreeAction(w, model, QStringLiteral("Simulate…")));
            sim::SimulateDialog* dlg = tools->simulateDialog();
            QVERIFY(dlg);
            QCOMPARE(dlg->model(), std::optional<ObjectId>(model));
            QVERIFY(dlg->setDataset(ds));
            QVERIFY(dlg->setVariable(QStringLiteral("Primary")));
            QVERIFY(dlg->setTransform(table));
            QVERIFY(dlg->setGrid(grid));
            QVERIFY(dlg->setEngine(sim::SimEngine::NativeSgsim));
            dlg->setKrigingType(engines::KrigeParams::Type::Simple);
            dlg->setRealizations(20);
            dlg->setSearch(0, 0, 0, 0, 16);
            dlg->setMaxPreviousNodes(12);
            {   // Fix round B (UI H5): the default policy refuses a total sill != 1, visibly.
                QSignalSpy refused(dlg, &sim::SimulateDialog::runFinished);
                QVERIFY(dlg->run());
                QVERIFY(dlg->waitForFinished(300000));
                QCOMPARE(refused.count(), 1);
                QVERIFY(!refused.at(0).at(1).toBool());
                QVERIFY2(dlg->statusText().contains(QStringLiteral("sill_not_normalized")), qPrintable(dlg->statusText()));
            }
            dlg->setSillPolicy(SillPolicy::AsIs);   // the fitted normal-score model, as given
            QSignalSpy fin(dlg, &sim::SimulateDialog::runFinished);
            QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
            QVERIFY(dlg->isRunning() || fin.count() == 1);   // off the UI thread
            QVERIFY(dlg->waitForFinished(300000));
            QCOMPARE(fin.count(), 1);
            QVERIFY2(fin.at(0).at(1).toBool(), qPrintable(dlg->statusText()));
            sim_run = *dlg->lastRun();
            stack = *dlg->lastOutput();
            const GridStack* st = p.get(Ref<GridStack>{stack});
            QVERIFY(st);
            QCOMPARE(st->realizations(), std::int64_t{20});
            const RunRecord* rec = p.get(Ref<RunRecord>{sim_run});
            QCOMPARE(rec->operation, std::string("native.sgsim"));
            QCOMPARE(rec->seeds.size(), std::size_t{1});
            QCOMPARE(rec->bindings["transform"]["source"].get<std::string>(), table.to_string());
            // Back-transformed realizations: the range of the data.
            auto r0 = st->read(0);
            QVERIFY(r0);
            float lo = 1e30f, hi = -1e30f;
            for (float v : *r0) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
            QVERIFY(lo >= 0.0f && hi > 5.0f && hi < 100.0f);

            // 7. reproduction check from the stack's tree menu
            QVERIFY(triggerTreeAction(w, stack, QStringLiteral("Check reproduction…")));
            auto* panel = qobject_cast<checks::ReproductionPanel*>(w.pages()->currentWidget());
            QVERIFY(panel);
            QVERIFY(panel->setDataset(ds));
            QVERIFY(panel->setVariable(QStringLiteral("Primary")));
            QVERIFY(panel->setWeightSet(QString::fromStdString(dout->weights.name)));
            QVERIFY(panel->setDataVariogram(std::nullopt));
            QVERIFY(panel->setModel(std::nullopt));
            panel->setLags(10);
            panel->setRealizationCount(20);
            QVERIFY2(panel->run(), qPrintable(panel->statusText()));
            QVERIFY(panel->waitForFinished(120000));
            QVERIFY(panel->currentCheck());
            check = *panel->currentCheck();
            const ReproductionCheck* chk = p.get(Ref<ReproductionCheck>{check});
            QVERIFY(chk);
            QCOMPARE(chk->realizations.size(), std::size_t{20});
            QCOMPARE(chk->realizations.back(), std::int64_t{19});
            hist_dev = panel->stats().hist_max_abs_dev;
            // SGSIM back-transforms with the declustered table: the declustered histogram is reproduced.
            QVERIFY2(hist_dev < 0.25, qPrintable(panel->statsText()));

            // 8. postsim E-type from the stack's tree menu
            QVERIFY(triggerTreeAction(w, stack, QStringLiteral("Postsim…")));
            sim::PostsimDialog* post = tools->postsimDialog();
            QVERIFY(post);
            QCOMPARE(post->stack(), std::optional<ObjectId>(stack));
            post->setOutput(sim::PostsimOutput::EtypeVariance);
            QVERIFY2(post->run(), qPrintable(post->statusText()));
            QVERIFY(post->waitForFinished(120000));
            QVERIFY2(post->lastOutput(), qPrintable(post->statusText()));
            etype = *post->lastOutput();
            post_run = *post->lastRun();
            const Grid* eg = p.get(Ref<Grid>{etype});
            QVERIFY(eg && eg->band("etype"));

            // 9. 3D view of the stack
            QVERIFY(triggerTreeAction(w, stack, QStringLiteral("3D view")));
            auto* view = qobject_cast<view3d::VolumeView*>(w.pages()->currentWidget());
            QVERIFY(view);
            QCOMPARE(view->source(), std::optional<ObjectId>(stack));
            view->resize(600, 400);
            QVERIFY(!view->grab().isNull());

            // 10. save
            runs = p.list(ObjectKind::RunRecord).size();
            QCOMPARE(runs, std::size_t{4});   // Studio variogram + auto-fit (review services H4), native.sgsim, native.postsim (fix/leftovers item 4: the refused native.sgsim is not recorded)
            QVERIFY2(w.saveProjectAs(dir), qPrintable(s->lastError()));
            QVERIFY(!s->isDirty());
        }

        // 11. reopen in a fresh window
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        QVERIFY2(w.openProject(dir), qPrintable(w.session()->lastError()));
        const Project& p = w.session()->project();
        QVERIFY(p.get(Ref<Dataset>{ds}));
        QVERIFY(p.get(Ref<TransformTable>{table}));
        QVERIFY(p.get(Ref<ExperimentalVariogram>{ev}));
        QVERIFY(p.get(Ref<VariogramModel>{model}));
        QVERIFY(p.get(Ref<GridDef>{grid}));
        const GridStack* st = p.get(Ref<GridStack>{stack});
        QVERIFY(st);
        QCOMPARE(st->realizations(), std::int64_t{20});
        QVERIFY(st->read(19));
        QVERIFY(!p.is_stale(stack));
        const ReproductionCheck* chk = p.get(Ref<ReproductionCheck>{check});
        QVERIFY(chk);
        QCOMPARE(chk->realizations.size(), std::size_t{20});
        QCOMPARE(engines::reproduction::summarize(*chk).hist_max_abs_dev, hist_dev);
        QVERIFY(p.get(Ref<Grid>{etype}));
        QCOMPARE(p.list(ObjectKind::RunRecord).size(), runs);
        const RunRecord* rec = p.get(Ref<RunRecord>{sim_run});
        QVERIFY(rec);
        QCOMPARE(rec->state, RunRecord::State::Succeeded);
        QCOMPARE(rec->outputs.front(), stack);
        QCOMPARE(p.get(Ref<RunRecord>{post_run})->outputs.front(), etype);
        // The stored check re-opens from the tree; the 3D view opens again.
        emit w.projectTree()->objectActivated(check);
        auto* panel = qobject_cast<checks::ReproductionPanel*>(w.pages()->currentWidget());
        QVERIFY(panel);
        QCOMPARE(panel->currentCheck(), std::optional<ObjectId>(check));
        QVERIFY(tools->open3DView(stack));
        QVERIFY(tools->open3DView(etype));
    }
};

QTEST_MAIN(TestGuiI3Workflow)
#include "test_gui_i3_workflow.moc"
