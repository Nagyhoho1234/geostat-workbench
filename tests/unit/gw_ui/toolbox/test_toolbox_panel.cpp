// ToolboxPanel with a fake orchestrator: run console, cancel, results appear
// as project objects (and stay undoable), parameter set + RunRecord links.
#include "toolbox/toolbox_panel.hpp"
#include "toolbox_fakes.hpp"

#include "charts/grid_slice_view.hpp"
#include "charts/session_chart_view.hpp"
#include "gui/ParameterFormWidget.h"

#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QtTest>

using namespace gw;
using namespace gw::ui;
using gw::test::FakeBinder;
using gw::test::FakeRunner;
using gw::test::Kt3dSession;

class TestToolboxPanel : public QObject {
    Q_OBJECT
private slots:
    void runCreatesResultObjects();
    void resultObjectsAreUndoable();
    void secondRunReusesParameterSet();
    void cancelStopsRun();
    void blockedRunDoesNotStart();
    void runnerRefusalIsReported();
    void openResultShowsGridSlice();
};

void TestToolboxPanel::runCreatesResultObjects() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    QVERIFY(schema);
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QVERIFY(panel.runButton()->isEnabled());
    // One override, to see it recorded.
    qobject_cast<QSpinBox*>(panel.boundForm()->form()->fieldWidget("nx"))->setValue(12);

    QSignalSpy results(&panel, &ToolboxPanel::resultsReady);
    QVERIFY2(panel.run(), qPrintable(panel.lastError()));
    QVERIFY(!panel.runButton()->isEnabled());
    QVERIFY(panel.console()->isRunning());
    QVERIFY(results.wait(5000));

    // The result is a project object, listed by the panel.
    const auto grids = s.project.list(ObjectKind::Grid);
    QCOMPARE(grids.size(), std::size_t{1});
    const Grid* g = s.project.get(Ref<Grid>{grids[0]});
    QCOMPARE(g->def.nx, 12);
    QCOMPARE(g->def.ny, 10);
    QCOMPARE(panel.lastResults(), QVector<ObjectId>{grids[0]});
    QCOMPARE(results.first().at(0).value<QVector<ObjectId>>(), QVector<ObjectId>{grids[0]});
    QCOMPARE(panel.resultsList()->count(), 1);
    QVERIFY(panel.resultsList()->item(0)->text().contains("kt3d estimate"));
    QVERIFY(panel.resultsList()->item(0)->text().contains("grid"));
    // It depends on the binding sources, so it goes stale when they change.
    const auto deps = s.project.dependencies_of(grids[0]);
    QVERIFY(std::any_of(deps.begin(), deps.end(), [&](const Dependency& d) { return d.id == s.model; }));

    // RunRecord: succeeded, outputs, parameter set, bindings with the override flag.
    QVERIFY(panel.currentRun());
    const RunRecord* rec = s.project.get(Ref<RunRecord>{*panel.currentRun()});
    QVERIFY(rec);
    QCOMPARE(rec->state, RunRecord::State::Succeeded);
    QCOMPARE(rec->outputs, std::vector<ObjectId>{grids[0]});
    QVERIFY(panel.parameterSet());
    QCOMPARE(rec->parameter_set, panel.parameterSet());
    QCOMPARE(rec->bindings.at("nx").at("overridden").get<bool>(), true);
    QCOMPARE(rec->bindings.at("ny").at("overridden").get<bool>(), false);
    QCOMPARE(rec->parameters.at("nx").get<int>(), 12);

    // ParameterSet: values, overrides and the last run.
    const ParameterSet* ps = s.project.get(Ref<ParameterSet>{*panel.parameterSet()});
    QVERIFY(ps);
    QCOMPARE(ps->operation, std::string("gslib.kt3d"));
    QCOMPARE(ps->values.at("nx").get<int>(), 12);
    QCOMPARE(ps->overrides.at("nx").get<int>(), 12);
    QCOMPARE(ps->last_run, panel.currentRun());
    QCOMPARE(s.project.name_of(*panel.parameterSet()), std::string("KT3D parameters"));

    // Console: stdout and stderr lines, final state.
    QVERIFY(!panel.console()->isRunning());
    QVERIFY(panel.console()->plainText().contains("KT3D Version"));
    QCOMPARE(panel.console()->stderrLineCount(), 1);
    QVERIFY(panel.console()->stateText().contains("succeeded"));
    QVERIFY(panel.console()->stateText().contains("1 result"));
    QVERIFY(panel.runButton()->isEnabled());
}

void TestToolboxPanel::resultObjectsAreUndoable() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QSignalSpy results(&panel, &ToolboxPanel::resultsReady);
    QVERIFY(panel.run());
    QVERIFY(results.wait(5000));
    const ObjectId grid = panel.lastResults().front();
    const ObjectId run = *panel.currentRun();
    QCOMPARE(s.project.undo_label().empty(), false);
    // Undo removes the result object, never the run record.
    QVERIFY(s.project.undo().has_value());
    QVERIFY(!s.project.contains(grid));
    QVERIFY(s.project.contains(run));
    QCOMPARE(s.project.get(Ref<RunRecord>{run})->state, RunRecord::State::Succeeded);
    QVERIFY(s.project.redo().has_value());
    QVERIFY(s.project.contains(grid));
}

void TestToolboxPanel::secondRunReusesParameterSet() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QSignalSpy results(&panel, &ToolboxPanel::resultsReady);
    QVERIFY(panel.run());
    QVERIFY(results.wait(5000));
    const auto ps = panel.parameterSet();
    const auto run1 = panel.currentRun();
    QVERIFY(panel.run());
    QVERIFY(results.wait(5000));
    QCOMPARE(panel.parameterSet(), ps);
    QVERIFY(panel.currentRun() != run1);
    QCOMPARE(s.project.list(ObjectKind::ParameterSet).size(), std::size_t{1});
    QCOMPARE(s.project.list(ObjectKind::Grid).size(), std::size_t{2});
    QCOMPARE(s.project.runs().size(), std::size_t{2});
    QCOMPARE(runner.last_parameter_set, ps);
}

void TestToolboxPanel::cancelStopsRun() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    runner.hold = true;
    auto schema = test::load_schema("kt3d");
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QSignalSpy results(&panel, &ToolboxPanel::resultsReady);
    QVERIFY(panel.run());
    QVERIFY(panel.console()->cancelButton()->isEnabled());
    QVERIFY(!panel.run());   // one run at a time
    QVERIFY(panel.lastError().contains("in progress"));

    panel.console()->cancelButton()->click();
    QCOMPARE(results.count(), 1);
    QVERIFY(panel.lastResults().isEmpty());
    const RunRecord* rec = s.project.get(Ref<RunRecord>{*panel.currentRun()});
    QCOMPARE(rec->state, RunRecord::State::Cancelled);
    QVERIFY(rec->outputs.empty());
    QVERIFY(s.project.list(ObjectKind::Grid).empty());
    QVERIFY(!panel.console()->isRunning());
    QVERIFY(!panel.console()->cancelButton()->isEnabled());
    QVERIFY(panel.console()->stateText().contains("cancelled"));
    QVERIFY(panel.runButton()->isEnabled());
}

void TestToolboxPanel::blockedRunDoesNotStart() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QVERIFY(s.project.execute(replace_object(s.project, s.model, Kt3dSession::make_model(0.1, 2, 0.05))).has_value());
    QVERIFY(!panel.runButton()->isEnabled());
    QVERIFY(panel.runButton()->toolTip().contains("error_nugget"));
    QVERIFY(!panel.run());
    QVERIFY(panel.lastError().contains("error_nugget"));
    QCOMPARE(runner.starts, 0);
    QVERIFY(s.project.list(ObjectKind::ParameterSet).empty());
}

void TestToolboxPanel::runnerRefusalIsReported() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    runner.fail_start = true;
    auto schema = test::load_schema("kt3d");
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QVERIFY(!panel.run());
    QVERIFY(panel.lastError().contains("kt3d not found"));
    QVERIFY(panel.console()->plainText().contains("kt3d not found"));
    QVERIFY(panel.console()->stateText().contains("failed"));
    QVERIFY(panel.runButton()->isEnabled());
}

void TestToolboxPanel::openResultShowsGridSlice() {
    Kt3dSession s;
    FakeBinder binder;
    FakeRunner runner;
    auto schema = test::load_schema("kt3d");
    ToolboxPanel panel(*schema, s.project, binder, runner);
    QSignalSpy results(&panel, &ToolboxPanel::resultsReady);
    QVERIFY(panel.run());
    QVERIFY(results.wait(5000));
    const ObjectId grid = panel.lastResults().front();

    QSignalSpy open(&panel, &ToolboxPanel::openRequested);
    emit panel.resultsList()->itemActivated(panel.resultsList()->item(0));
    QCOMPARE(open.count(), 1);
    QCOMPARE(open.first().at(0).value<ObjectId>(), grid);

    std::unique_ptr<QWidget> view(charts::create_view_for(s.project, grid));
    QVERIFY(view);
    auto* scv = qobject_cast<charts::SessionChartView*>(view.get());
    QVERIFY(scv);
    QCOMPARE(scv->kind(), std::optional<charts::ChartKind>(charts::ChartKind::GridSlice));
    auto* slice = scv->chartAs<charts::GridSliceView>();
    QVERIFY(slice);
    QCOMPARE(slice->bandCount(), 2);
    QCOMPARE(slice->currentSlice().width, 20);
    QCOMPARE(slice->currentSlice().height, 10);
}

QTEST_MAIN(TestToolboxPanel)
#include "test_toolbox_panel.moc"
