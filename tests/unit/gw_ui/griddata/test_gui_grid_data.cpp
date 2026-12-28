// Grid data… dialog (krige/grid_data_dialog.hpp; leftovers round, E-G-10 /
// E-D-3). QtTest, offscreen; label ui.
#include "checks/analysis_tools.hpp"
#include "krige/grid_data_dialog.hpp"
#include "rerun/rerun_tools.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/session.hpp"

#include <QAction>
#include <QComboBox>
#include <QLineEdit>
#include <QMenu>
#include <QSpinBox>
#include <QtTest>

using namespace gw;
using namespace gw::ui;

namespace {

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n, double shift = 0.0) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 20.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 1000)) * 20.0);
        v.values.push_back(1.0 + 0.1 * x.values.back() + hash01(static_cast<std::uint64_t>(i + 7)) + shift);
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

GridDef grid10(std::int64_t nz = 1) {
    GridDef g;
    g.nx = g.ny = 10;
    g.nz = nz;
    g.xmn = g.ymn = 1.0;
    g.xsiz = g.ysiz = 2.0;
    return g;
}

QAction* findText(QMenu& menu, const QString& text) {
    for (QAction* a : menu.actions())
        if (a->text() == text) return a;
    return nullptr;
}

}  // namespace

class TestGuiGridData : public QObject {
    Q_OBJECT
private slots:
    void methodsAndForm() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        QVERIFY(tools->gridDataAction());
        auto ds = w.session()->addObject(ObjectValue{points(30)}, QStringLiteral("pts"));
        QVERIFY(ds);
        QVERIFY(w.session()->addObject(ObjectValue{grid10()}, QStringLiteral("g")));
        {   // tree entry on datasets
            QMenu menu;
            w.projectTree()->populateContextMenu(menu, *ds);
            QVERIFY(findText(menu, QStringLiteral("Grid data…")));
        }
        krige::GridDataDialog* dlg = tools->openGridDataDialog(*ds);
        QVERIFY(dlg);
        QCOMPARE(dlg->dataset(), ds);
        const QStringList m = dlg->methods();
        QCOMPARE(m.size(), 10);
        QVERIFY(m.contains(QStringLiteral("gs.min_curvature")));
        QCOMPARE(dlg->method(), QStringLiteral("gs.idw"));   // the default interpolator
        auto* power = dlg->findChild<QLineEdit*>(QStringLiteral("param_power"));
        QVERIFY(power);
        QCOMPARE(power->text(), QStringLiteral("2"));
        QVERIFY(!power->toolTip().isEmpty());
        QVERIFY(dlg->setOption(QStringLiteral("power"), 3.5));
        QVERIFY(dlg->setMethod(QStringLiteral("gs.rbf")));
        QVERIFY(!dlg->findChild<QLineEdit*>(QStringLiteral("param_power")));
        auto* kernel = dlg->findChild<QComboBox*>(QStringLiteral("param_kernel"));
        QVERIFY(kernel);
        QCOMPARE(kernel->count(), 5);
        QVERIFY(dlg->setMethod(QStringLiteral("gs.idw")));   // typed values are kept per method
        QCOMPARE(dlg->options()["power"].get<double>(), 3.5);
        QVERIFY(!dlg->setOption(QStringLiteral("no_such_option"), 1));
        dlg->setOption(QStringLiteral("power"), QStringLiteral("abc"));
        QVERIFY(!dlg->run());
        QVERIFY(dlg->statusText().contains(QStringLiteral("Power")));
    }

    void runRecordsAndReruns() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        auto* rerun = rerun::RerunTools::install(&w);
        Session* s = w.session();
        const ObjectId ds = *s->addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        const ObjectId g = *s->addObject(ObjectValue{grid10()}, QStringLiteral("g"));
        krige::GridDataDialog* dlg = tools->openGridDataDialog(ds);
        QVERIFY(dlg->setGrid(g));
        QVERIFY(dlg->setVariable(QStringLiteral("v")));
        QVERIFY(dlg->setMethod(QStringLiteral("gs.idw")));
        QVERIFY(dlg->setOption(QStringLiteral("power"), 3.0));
        QVERIFY(dlg->setOption(QStringLiteral("max_data"), 8));
        QSignalSpy fin(dlg, &krige::GridDataDialog::runFinished);
        QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
        QCOMPARE(fin.count(), 1);
        Project& p = s->project();
        const ObjectId out = *dlg->lastOutput();
        const Grid* grid = p.get(Ref<Grid>{out});
        QVERIFY(grid);
        QCOMPARE(grid->band_names, std::vector<std::string>{"estimate"});
        const RunRecord* rec = p.get(Ref<RunRecord>{*dlg->lastRun()});
        QCOMPARE(QString::fromStdString(rec->operation), QStringLiteral("gs.idw"));
        QCOMPARE(rec->parameters["options"]["power"].get<double>(), 3.0);
        QCOMPARE(rec->parameters["options"]["max_data"].get<int>(), 8);
        QVERIFY(rec->parameters["options"].contains("smoothing"));   // resolved: every option recorded

        // Same values as the service called directly with the same options.
        auto svc = s->services().create<engines::IInterpolator>("gs.idw");
        engines::InterpParams ip;
        ip.variable = "v";
        ip.options = nlohmann::json{{"power", 3.0}, {"max_data", 8}};
        JobContext ctx;
        auto direct = svc->run(*p.get(Ref<Dataset>{ds}), ip, *p.get(Ref<GridDef>{g}), ctx);
        QVERIFY(direct);
        QVERIFY(direct->bands.front() == grid->bands.front());

        // Editing the data makes the grid stale; Re-run repeats the recorded options in place.
        const auto before = grid->bands.front();
        QVERIFY(s->execute(replace_object(p, ds, ObjectValue{points(40, 5.0)})));
        QVERIFY(p.is_stale(out));
        const auto runs = p.runs().size();
        QVERIFY2(rerun->rerunObject(out), qPrintable(rerun->lastError()));
        QVERIFY(rerun->waitForIdle(60000));
        QVERIFY(!p.is_stale(out));
        QCOMPARE(p.runs().size(), runs + 1);
        QCOMPARE(p.list(ObjectKind::Grid).size(), std::size_t{1});
        const RunRecord* again = p.get(Ref<RunRecord>{p.runs().back()});
        QVERIFY(again->parameters["options"] == rec->parameters["options"]);
        QCOMPARE(again->outputs, std::vector<ObjectId>{out});
        const auto& after = p.get(Ref<Grid>{out})->bands.front();
        QCOMPARE(after.size(), before.size());
        QVERIFY(std::abs(after[0] - before[0] - 5.0) < 1e-9);   // IDW is linear in the values
    }

    void minimumCurvatureNotesAndThreeDRefused() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        Session* s = w.session();
        const ObjectId ds = *s->addObject(ObjectValue{points(30)}, QStringLiteral("pts"));
        const ObjectId g = *s->addObject(ObjectValue{grid10()}, QStringLiteral("g"));
        const ObjectId g3 = *s->addObject(ObjectValue{grid10(3)}, QStringLiteral("g3"));
        krige::GridDataDialog* dlg = tools->openGridDataDialog(ds);
        QVERIFY(dlg->setMethod(QStringLiteral("gs.min_curvature")));
        QVERIFY(dlg->setGrid(g));
        QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
        QVERIFY(dlg->statusText().contains(QStringLiteral("minimum curvature")));
        QVERIFY(dlg->setGrid(g3));
        QVERIFY(dlg->statusText().contains(QStringLiteral("2D")));
        QVERIFY(!dlg->run());
        const RunRecord* rec = s->project().get(Ref<RunRecord>{s->project().runs().back()});
        QVERIFY(rec->state == RunRecord::State::Failed);
    }
};

QTEST_MAIN(TestGuiGridData)
#include "test_gui_grid_data.moc"
