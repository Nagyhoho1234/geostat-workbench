// I2 GUI link tests (QtTest, offscreen; labels links, ui, gslib_live), plan §2.5 / §8.3:
//   link1Kt3d        a model fitted in the Variogram Studio binds to the kt3d
//                    form (links follow model edits), Run with the real kt3d
//                    executable through the Toolbox page → the Grid appears in
//                    the project and the tree, depends on the model, opens as a
//                    chart view; the RunRecord carries exit code and notes
//   link3SgsimForm   GSLIB declus and nscore run from the Toolbox; the weight
//                    set and the transform table flow into the sgsim form
//   link2GamvVarmap  GSLIB gamv and varmap outputs are imported; the gamv
//                    variogram opens in the Variogram tab and is overlaid with
//                    the model in the Model tab; the varmap map opens in the
//                    map tab; gslib.varmap through the registry
// Skipped (QSKIP) when the GSLIB executables are absent.
#include "i2_support.hpp"

#include "gw/engines/services.hpp"
#include "gw/ui/vario/variogram_map_tab.hpp"

#include "LineChartWidget.hpp"

#include <QListWidget>
#include <QTabWidget>

#include <cmath>

using namespace gw;
using namespace gw::ui;
using namespace i2;

class TestGuiLinks : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { i2::initTestCase("GuiLinksTest"); }

    void toolboxPageIsWired() {
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(w.toolbox());
        QVERIFY(w.pages()->indexOf(w.toolbox()) >= 0);
        const QStringList programs = w.toolbox()->programs();
        for (const char* p : {"kt3d", "sgsim", "gamv", "varmap", "declus", "nscore"})
            QVERIFY2(programs.contains(QLatin1String(p)), p);
        // Panels follow the project: New drops them (they are rebuilt on demand).
        QVERIFY(w.toolbox()->openProgram(QStringLiteral("kt3d")));
        QVERIFY(w.newProject());
        QVERIFY(!w.toolbox()->panel(QStringLiteral("kt3d")));
        QVERIFY(w.toolbox()->openProgram(QStringLiteral("kt3d")));
    }

    void link1Kt3d() {
        if (!gslibAvailable("kt3d")) QSKIP("GSLIB executables not available");
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(importCluster(w));
        auto ev = computeVariogram(w);
        QVERIFY(ev);
        auto model = fitModel(w, *ev);
        QVERIFY2(model, qPrintable(w.variogramStudio()->modelTab()->statusText()));
        QVERIFY(addClusterGrid(w));
        Session* s = w.session();
        const Project& p = s->project();
        QVERIFY(p.active().model && p.active().model->id == *model);

        ToolboxPanel* kt = w.toolbox()->openProgram(QStringLiteral("kt3d"));
        QVERIFY(kt);
        BoundFormWidget* form = kt->boundForm();
        QCOMPARE(form->fieldState(QStringLiteral("c0")), FieldState::Linked);
        QCOMPARE(form->fieldState(QStringLiteral("nx")), FieldState::Linked);
        const VariogramModel& m = *p.get(Ref<VariogramModel>{*model});
        QCOMPARE(form->values().value(QStringLiteral("nst")).toInt(), static_cast<int>(m.structures.size()));
        QVERIFY(std::abs(form->values().value(QStringLiteral("c0")).toDouble() - (m.nugget_error + m.nugget_micro)) < 1e-4);
        QVERIFY(form->fieldToolTip(QStringLiteral("c0")).contains(QString::fromStdString(p.name_of(*model))));
        QVERIFY2(form->canRun(), qPrintable(form->blockingRefusals().join(QStringLiteral("; "))));

        // Link 1: a model edit in the session re-binds the open form. (Primary on
        // cluster.dat fits to an almost pure nugget; give the structure a usable
        // range so the kt3d search finds data.)
        VariogramModel edited = m;
        edited.nugget_micro += 0.5;
        edited.structures.front().length = 15.0;
        QVERIFY(s->execute(replace_object(s->project(), *model, ObjectValue{edited})));
        QVERIFY(std::abs(form->values().value(QStringLiteral("c0")).toDouble() -
                         (edited.nugget_error + edited.nugget_micro)) < 1e-4);
        QVERIFY(form->values().value(QStringLiteral("radius")).toDouble() > 10.0);   // search follows the model

        // Run with the real kt3d (process on a worker thread, import on the UI thread).
        QString why;
        auto run = runProgram(w, QStringLiteral("kt3d"), &why);
        QVERIFY2(run, qPrintable(why));
        const RunRecord* rec = record(w, *run);
        QVERIFY(rec);
        QVERIFY2(rec->state == RunRecord::State::Succeeded, qPrintable(describe(w, *run)));
        QVERIFY(rec->parameter_set.has_value());
        QVERIFY(rec->log_tail.find("[exit code") != std::string::npos);
        auto grid = outputOf<Grid>(w, *run);
        QVERIFY(grid);
        const Grid* g = p.get(Ref<Grid>{*grid});
        QCOMPARE(g->def.nx, std::int64_t{50});
        QCOMPARE(g->def.ny, std::int64_t{50});
        std::size_t finite = 0;
        for (double v : g->bands.front()) finite += std::isfinite(v) ? 1 : 0;
        QVERIFY2(finite > 1000, qPrintable(QStringLiteral("%1 finite nodes; par:\n%2\nlog:\n%3")
                                               .arg(finite)
                                               .arg(QString::fromStdString(rec->par_text))
                                               .arg(QString::fromStdString(rec->log_tail))));
        bool dep = false;
        for (const auto& d : p.dependencies_of(*grid)) dep = dep || (d.id == *model && d.rev == p.revision_of(*model));
        QVERIFY(dep);
        // The panel lists it, the tree shows it, a chart view opens from both.
        QCOMPARE(kt->lastResults().value(0), *grid);
        QVERIFY(w.projectTree()->model()->indexOf(*grid).isValid());
        const auto charts0 = w.chartViews().size();
        kt->openResult(*grid);
        QCOMPARE(w.chartViews().size(), charts0 + 1);
        QCOMPARE(w.pages()->currentWidget(), w.chartViews().last());
        w.showObject(*grid);   // tree activation: the same view is raised, not duplicated
        QCOMPARE(w.chartViews().size(), charts0 + 1);
        // Editing the model afterwards makes the grid stale (link 1, step 4).
        edited.nugget_micro += 0.1;
        QVERIFY(s->execute(replace_object(s->project(), *model, ObjectValue{edited})));
        QVERIFY(p.is_stale(*grid));
    }

    void link3SgsimForm() {
        if (!gslibAvailable("declus") || !gslibAvailable("nscore")) QSKIP("GSLIB executables not available");
        MainWindow w;
        w.setInteractive(false);
        auto ds = importCluster(w);
        QVERIFY(ds);
        Session* s = w.session();
        const Project& p = s->project();

        QString why;
        auto dr = runProgram(w, QStringLiteral("declus"), &why,
                             {{QStringLiteral("ncell"), 24}, {QStringLiteral("cellmin"), 1.0},
                              {QStringLiteral("cellmax"), 25.0}, {QStringLiteral("noff"), 5}});
        QVERIFY2(dr, qPrintable(why));
        QVERIFY2(record(w, *dr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *dr)));
        const WeightSet* ws = p.get(Ref<Dataset>{*ds})->weight_set("declus");
        QVERIFY(ws);
        QCOMPARE(ws->w.size(), std::size_t{140});
        QVERIFY(w.variogramStudio()->setWeightSet(QStringLiteral("declus")));
        QCOMPARE(p.active().weight_set, std::optional<std::string>("declus"));

        // nscore binds the active weight set and imports a transform table.
        ToolboxPanel* ns = w.toolbox()->openProgram(QStringLiteral("nscore"));
        QVERIFY(ns);
        QVERIFY(ns->boundForm()->values().value(QStringLiteral("weightColumn")).toInt() > 0);
        auto nr = runProgram(w, QStringLiteral("nscore"), &why);
        QVERIFY2(nr, qPrintable(why));
        QVERIFY2(record(w, *nr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *nr)));
        auto table = outputOf<TransformTable>(w, *nr);
        QVERIFY(table);
        QVERIFY(w.projectTree()->setActiveObject(*table));
        QVERIFY(p.active().transform && p.active().transform->id == *table);

        // sgsim: the weight column and the transform table are linked.
        ToolboxPanel* sg = w.toolbox()->openProgram(QStringLiteral("sgsim"));
        QVERIFY(sg);
        BoundFormWidget* form = sg->boundForm();
        QCOMPARE(form->fieldState(QStringLiteral("iwt")), FieldState::Linked);
        QVERIFY(form->values().value(QStringLiteral("iwt")).toInt() > 0);
        QVERIFY(!form->fieldToolTip(QStringLiteral("iwt")).isEmpty());
        QCOMPARE(form->fieldState(QStringLiteral("transfl")), FieldState::Linked);
        QCOMPARE(form->values().value(QStringLiteral("itrans")).toInt(), 1);
        const auto* b = form->freshBinding().binding("transfl");
        QVERIFY(b);
        QCOMPARE(b->source, *table);
    }

    void link2GamvVarmap() {
        if (!gslibAvailable("gamv") || !gslibAvailable("varmap")) QSKIP("GSLIB executables not available");
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(importCluster(w));
        Session* s = w.session();
        const Project& p = s->project();

        QString why;
        auto gr = runProgram(w, QStringLiteral("gamv"), &why,
                             {{QStringLiteral("nlag"), 8}, {QStringLiteral("xlag"), 5.0}, {QStringLiteral("xltol"), 2.5}});
        QVERIFY2(gr, qPrintable(why));
        QVERIFY2(record(w, *gr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *gr)));
        auto gev = outputOf<ExperimentalVariogram>(w, *gr);
        QVERIFY(gev);
        QCOMPARE(p.get(Ref<ExperimentalVariogram>{*gev})->engine, ExperimentalVariogram::Engine::GslibGamv);

        // The gamv result opens in the Studio's Variogram tab ...
        w.showObject(*gev);
        QCOMPARE(w.pages()->currentWidget(), static_cast<QWidget*>(w.variogramStudio()));
        QCOMPARE(w.variogramStudio()->experimentalTab()->currentObject(), gev);
        // ... and is overlaid with a model fitted to it in the Model tab.
        auto model = fitModel(w, *gev);
        QVERIFY2(model, qPrintable(w.variogramStudio()->modelTab()->statusText()));
        ModelTab* mt = w.variogramStudio()->modelTab();
        QCOMPARE(mt->fitTarget(), gev);
        auto* chart = mt->findChild<LineChartWidget*>();
        QVERIFY(chart);
        QVERIFY(chart->series().size() >= 2);   // experimental (gamv) + model
        // Native curve next to it: the same tab lists both.
        auto native = computeVariogram(w, 5.0, 8);
        QVERIFY(native);
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{2});

        // varmap: the map object opens in the map tab.
        auto vr = runProgram(w, QStringLiteral("varmap"), &why,
                             {{QStringLiteral("nxlag"), 10}, {QStringLiteral("nylag"), 10}, {QStringLiteral("nzlag"), 0},
                              {QStringLiteral("dxlag"), 2.5}, {QStringLiteral("dylag"), 2.5}, {QStringLiteral("minnp"), 1},
                              {QStringLiteral("isill"), 0}});
        QVERIFY2(vr, qPrintable(why));
        QVERIFY2(record(w, *vr)->state == RunRecord::State::Succeeded, qPrintable(describe(w, *vr)));
        auto map = outputOf<VariogramMap>(w, *vr);
        QVERIFY(map);
        const VariogramMap* vm = p.get(Ref<VariogramMap>{*map});
        QCOMPARE(vm->lag_grid.nx, std::int64_t{21});
        QCOMPARE(vm->lag_grid.ny, std::int64_t{21});
        w.showObject(*map);
        QCOMPARE(w.variogramStudio()->mapTab()->currentObject(), map);
        QCOMPARE(w.variogramStudio()->tabs()->currentWidget(),
                 static_cast<QWidget*>(w.variogramStudio()->mapTab()));

        // contracts-v3: the same program as a registry service (gslib.varmap).
        auto engine = s->services().create<engines::IVariogramMapEngine>(engines::ids::kGslibVarmap);
        QVERIFY(engine);
        engines::ExpVarParams params;
        params.variables = {engines::VariablePair{"Primary", "Primary", Estimator::Semivariogram, 0.0}};
        params.lag_spacing = 2.5;
        params.nlags = 10;
        JobContext ctx;
        const Dataset* ds = p.get(Ref<Dataset>{p.active().dataset->id});
        auto direct = engine->compute(*ds, params, ctx);
        QVERIFY2(direct.has_value(), direct ? "" : direct.error().message.c_str());
        QCOMPARE(direct->values.size(), vm->values.size());
        for (std::size_t i = 0; i < vm->values.size(); ++i) {
            if (std::isnan(vm->values[i])) continue;
            if (vm->pairs[i] < 1) continue;
            QVERIFY(std::abs(direct->values[i] - vm->values[i]) <= 1e-4 * std::max(1.0, std::abs(vm->values[i])));
        }
    }
};

QTEST_MAIN(TestGuiLinks)
#include "test_gui_links.moc"
