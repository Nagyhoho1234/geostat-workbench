// I2 GUI workflow on cluster.dat (QtTest, offscreen; labels links, ui,
// gslib_live), plan §8.3 (M2 + M3): everything through the main window —
//   import GeoEAS → GSLIB declus (Toolbox) → weighted GSLIB nscore (Toolbox)
//   → experimental variogram of the normal scores (Variogram Studio) → fit
//   (gs.powell) → krige the normal scores with kt3d (Toolbox, real exe)
//   → save the project → reopen it in a new window: every object, the run
//   records, the parameter sets and the links survive; the kt3d form binds
//   again to the reopened model.
#include "i2_support.hpp"

#include <cmath>

using namespace gw;
using namespace gw::ui;
using namespace i2;

class TestGuiWorkflow : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { i2::initTestCase("GuiWorkflowTest"); }

    void clusterWorkflow() {
        for (const char* exe : {"declus", "nscore", "kt3d"})
            if (!gslibAvailable(exe)) QSKIP("GSLIB executables not available");
        const QString dir = workDir(QStringLiteral("workflow")) + QStringLiteral("/cluster.gwproj");
        ObjectId ds, table, ev, model, grid, kt3d_run;
        std::string ns_column;
        {
            MainWindow w;
            w.setInteractive(false);
            Session* s = w.session();
            const Project& p = s->project();

            // 1. import
            auto imported = importCluster(w);
            QVERIFY(imported);
            ds = *imported;

            // 2. declustering weights (GSLIB declus)
            QString why;
            auto dr = runProgram(w, QStringLiteral("declus"), &why,
                                 {{QStringLiteral("ncell"), 24}, {QStringLiteral("cellmin"), 1.0},
                                  {QStringLiteral("cellmax"), 25.0}, {QStringLiteral("noff"), 5}});
            QVERIFY2(dr, qPrintable(why));
            QVERIFY2(record(w, *dr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *dr)));
            QVERIFY(p.get(Ref<Dataset>{ds})->weight_set("declus"));
            QVERIFY(w.variogramStudio()->setWeightSet(QStringLiteral("declus")));

            // 3. weighted normal scores (GSLIB nscore): column + transform table
            const std::size_t cols_before = p.get(Ref<Dataset>{ds})->columns.size();
            auto nr = runProgram(w, QStringLiteral("nscore"), &why);
            QVERIFY2(nr, qPrintable(why));
            QVERIFY2(record(w, *nr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *nr)));
            auto t = outputOf<TransformTable>(w, *nr);
            QVERIFY(t);
            table = *t;
            const Dataset* after = p.get(Ref<Dataset>{ds});
            QVERIFY(after->columns.size() > cols_before);
            ns_column = after->columns.back().name;
            double mean = 0.0, n = 0.0;
            for (double v : after->columns.back().values)
                if (std::isfinite(v)) {
                    mean += v;
                    n += 1.0;
                }
            QCOMPARE(n, 140.0);
            QVERIFY(std::abs(mean / n) < 0.5);   // normal scores (weighted: not exactly 0)

            // 4. variogram of the normal scores (Studio, no weights)
            QVERIFY(w.variogramStudio()->setWeightSet(QString()));
            QVERIFY(w.variogramStudio()->setVariable(QString::fromStdString(ns_column)));
            auto e = computeVariogram(w, 5.0, 8);
            QVERIFY2(e, qPrintable(w.variogramStudio()->experimentalTab()->statusText()));
            ev = *e;

            // 5. fit
            auto m = fitModel(w, ev);
            QVERIFY2(m, qPrintable(w.variogramStudio()->modelTab()->statusText()));
            model = *m;
            const VariogramModel& vm = *p.get(Ref<VariogramModel>{model});
            QVERIFY(vm.total_sill() > 0.3 && vm.total_sill() < 3.0);   // normal scores: sill near 1

            // 6. krige the normal scores with kt3d on the fitted model
            QVERIFY(addClusterGrid(w));
            QCOMPARE(p.active().variables, std::vector<std::string>{ns_column});
            auto kr = runProgram(w, QStringLiteral("kt3d"), &why);
            QVERIFY2(kr, qPrintable(why));
            QVERIFY2(record(w, *kr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *kr)));
            kt3d_run = *kr;
            auto g = outputOf<Grid>(w, kt3d_run);
            QVERIFY(g);
            grid = *g;
            const Grid* kg = p.get(Ref<Grid>{grid});
            double gmin = 1e300, gmax = -1e300;
            for (double v : kg->bands.front())
                if (std::isfinite(v)) {
                    gmin = std::min(gmin, v);
                    gmax = std::max(gmax, v);
                }
            QVERIFY(gmin > -4.0 && gmax < 4.0);   // kriged normal scores

            // 7. save
            QVERIFY2(w.saveProjectAs(dir), qPrintable(s->lastError()));
            QVERIFY(!s->isDirty());
        }

        // 8. reopen in a fresh window
        MainWindow w;
        w.setInteractive(false);
        QVERIFY2(w.openProject(dir), qPrintable(w.session()->lastError()));
        const Project& p = w.session()->project();
        const Dataset* d = p.get(Ref<Dataset>{ds});
        QVERIFY(d);
        QVERIFY(d->weight_set("declus"));
        QVERIFY(d->column(ns_column));
        QVERIFY(p.get(Ref<TransformTable>{table}));
        QVERIFY(p.get(Ref<ExperimentalVariogram>{ev}));
        QVERIFY(p.get(Ref<VariogramModel>{model}));
        QVERIFY(p.get(Ref<Grid>{grid}));
        QVERIFY(!p.is_stale(grid));
        const RunRecord* rec = p.get(Ref<RunRecord>{kt3d_run});
        QVERIFY(rec);
        QCOMPARE(rec->state, RunRecord::State::Succeeded);
        QCOMPARE(rec->outputs.front(), grid);
        QVERIFY(rec->parameter_set.has_value());
        QVERIFY(p.get(Ref<ParameterSet>{*rec->parameter_set}));
        // Review services H4: the Studio's variogram and auto-fit are recorded runs too.
        QCOMPARE(p.list(ObjectKind::RunRecord).size(), std::size_t{5});
        QVERIFY(w.projectTree()->model()->indexOf(grid).isValid());
        QVERIFY(p.active().model && p.active().model->id == model);

        // The kt3d panel picks up its parameter set and binds the reopened model.
        ToolboxPanel* kt = w.toolbox()->openProgram(QStringLiteral("kt3d"));
        QVERIFY(kt);
        QCOMPARE(kt->parameterSet(), rec->parameter_set);
        QCOMPARE(kt->boundForm()->fieldState(QStringLiteral("c0")), FieldState::Linked);
        const auto* b = kt->boundForm()->freshBinding().binding("c0");
        QVERIFY(b);
        QCOMPARE(b->source, model);
        // Chart views of the reopened objects.
        QVERIFY(w.openChartView(grid));
        QVERIFY(w.openChartView(ds));
    }
};

QTEST_MAIN(TestGuiWorkflow)
#include "test_gui_workflow.moc"
