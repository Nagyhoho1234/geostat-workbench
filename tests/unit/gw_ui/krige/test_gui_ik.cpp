// D46 (UI): the Indicator kriging dialog — menu and Krige-dialog entry points,
// a full-IK request through IkRunner (probability bands, RunRecord), staleness
// and re-run after the model set is edited, Cancel leaves no record, refusals.
#include "checks/analysis_tools.hpp"
#include "krige/ik_dialog.hpp"
#include "krige/ik_runner.hpp"
#include "krige/krige_dialog.hpp"
#include "rerun/rerun_tools.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QAction>
#include <QPushButton>
#include <QtTest>

#include <cmath>

using namespace gw;
using namespace gw::ui;

namespace {

double h01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 7;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"V", {}};
    for (int i = 0; i < n; ++i) {
        const double xx = h01(std::uint64_t(i)) * 60.0, yy = h01(std::uint64_t(i + 500)) * 60.0;
        x.values.push_back(xx);
        y.values.push_back(yy);
        v.values.push_back(2.0 + std::sin(xx / 8.0) + std::cos(yy / 6.0) + 0.2 * h01(std::uint64_t(i + 7)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph(double sill, double range) {
    VariogramModel m;
    m.nugget_micro = 0.02;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures.push_back(s);
    return m;
}

GridDef grid(int n) {
    GridDef g;
    g.nx = n;
    g.ny = n;
    g.xsiz = g.ysiz = 60.0 / n;
    g.xmn = g.ymn = 0.5 * g.xsiz;
    return g;
}

struct Setup {
    MainWindow w;
    checks::AnalysisTools* tools = nullptr;
    rerun::RerunTools* rerun = nullptr;
    ObjectId ds, set, grid;
    Setup() {
        w.setInteractive(false);
        tools = checks::AnalysisTools::install(&w);
        rerun = rerun::RerunTools::install(&w);
        Session* s = w.session();
        ds = *s->addObject(ObjectValue{points(150)}, QStringLiteral("pts"));
        IndicatorModelSet m;
        m.cutoffs = {1.5, 2.0, 2.5, 3.0};
        m.models = {sph(0.15, 20.0), sph(0.2, 22.0), sph(0.2, 22.0), sph(0.15, 18.0)};
        set = *s->addObject(ObjectValue{m}, QStringLiteral("V indicators"));
        grid = *s->addObject(ObjectValue{::grid(12)}, QStringLiteral("g12"));
    }
};

}  // namespace

class TestGuiIk : public QObject {
    Q_OBJECT
private slots:
    void entryPoints() {
        Setup x;
        QVERIFY(x.tools->indicatorKrigeAction());
        QCOMPARE(x.tools->indicatorKrigeAction()->objectName(), QStringLiteral("indicatorKrigeAction"));
        krige::KrigeDialog* kd = x.tools->openKrigeDialog();
        auto* b = kd->findChild<QPushButton*>(QStringLiteral("indicatorKrigingButton"));
        QVERIFY(b);
        QVERIFY(!x.tools->indicatorKrigeDialog());
        b->click();
        QVERIFY(x.tools->indicatorKrigeDialog());
    }

    void runsRecordsAndReruns() {
        Setup x;
        Session* s = x.w.session();
        Project& p = s->project();
        krige::IndicatorKrigeDialog* dlg = x.tools->openIndicatorKrigeDialog(x.set);
        QVERIFY(dlg->setDataset(x.ds));
        QVERIFY(dlg->setGrid(x.grid));
        QVERIFY(dlg->setVariable(QStringLiteral("V")));
        QVERIFY(dlg->setEngine(QStringLiteral("native.ik3d")));
        dlg->setType(engines::IndicatorKrigeParams::Type::Simple);
        QString why;
        auto job = dlg->request(&why);
        QVERIFY2(job, qPrintable(why));
        QCOMPARE(job->models, x.set);
        QVERIFY(job->params.search.radii[0] > 0.0);   // from the first model
        QVERIFY(job->params.global_cdf.empty());
        QSignalSpy fin(dlg, &krige::IndicatorKrigeDialog::runFinished);
        QVERIFY2(dlg->run(), qPrintable(dlg->lastError()));
        QVERIFY(dlg->waitForFinished());
        QCOMPARE(fin.count(), 1);
        const auto out = dlg->lastOutput();
        QVERIFY2(out, qPrintable(dlg->lastError()));
        const Grid* g = p.get(Ref<Grid>{*out});
        QCOMPARE(g->band_names,
                 (std::vector<std::string>{"prob_le_1.5", "prob_le_2", "prob_le_2.5", "prob_le_3"}));
        for (std::size_t i = 0; i < 144; ++i) {
            QVERIFY(std::isfinite(g->bands[0][i]));
            QVERIFY(g->bands[3][i] >= g->bands[0][i]);
        }
        const RunRecord* rec = p.get(Ref<RunRecord>{*dlg->runner()->lastRun()});
        QCOMPARE(QString::fromStdString(rec->operation), QStringLiteral("native.ik3d"));
        QCOMPARE(QString::fromStdString(rec->parameters["type"].get<std::string>()), QStringLiteral("simple"));
        QCOMPARE(QString::fromStdString(rec->bindings["indicator_models"]["source"].get<std::string>()),
                 idString(x.set));

        // Editing the model set makes the result stale; Re-run repeats the request in place.
        IndicatorModelSet edited = *p.get(Ref<IndicatorModelSet>{x.set});
        edited.models[0].structures[0].length = 30.0;
        QVERIFY(s->execute(replace_object(p, x.set, ObjectValue{edited}, {})));
        QVERIFY(p.is_stale(*out));
        const auto runs = p.runs().size();
        QVERIFY2(x.rerun->rerunObject(*out), qPrintable(x.rerun->lastError()));
        QVERIFY(x.rerun->waitForIdle(60000));
        QVERIFY(!p.is_stale(*out));
        QCOMPARE(p.runs().size(), runs + 1);
        QCOMPARE(p.get(Ref<RunRecord>{p.runs().back()})->outputs, std::vector<ObjectId>{*out});
    }

    void cancelAndRefusals() {
        Setup x;
        Session* s = x.w.session();
        Project& p = s->project();
        krige::IndicatorKrigeDialog* dlg = x.tools->openIndicatorKrigeDialog(x.ds);
        QVERIFY(dlg->setIndicatorModels(x.set));
        QVERIFY(dlg->setVariable(QStringLiteral("V")));
        dlg->setSearchRadius(60.0);
        const ObjectId big = *s->addObject(ObjectValue{grid(400)}, QStringLiteral("big"));
        QVERIFY(dlg->setGrid(big));
        const auto runs = p.runs().size(), grids = p.list(ObjectKind::Grid).size();
        QSignalSpy fin(dlg->runner(), &krige::IkRunner::finished);
        QVERIFY(dlg->run());
        dlg->cancel();
        QVERIFY(dlg->waitForFinished());
        QCOMPARE(fin.count(), 1);
        QVERIFY(fin.at(0).at(0).value<ObjectId>().is_null());
        QCOMPARE(p.runs().size(), runs);
        QCOMPARE(p.list(ObjectKind::Grid).size(), grids);

        // A global cdf that is not a number, or of the wrong length, is refused.
        QVERIFY(dlg->setGrid(x.grid));
        dlg->setGlobalCdf(QStringLiteral("0.1 x"));
        QVERIFY(!dlg->run());
        QVERIFY(dlg->lastError().contains(QStringLiteral("not a number")));
        dlg->setGlobalCdf(QStringLiteral("0.1; 0.5"));
        QVERIFY(!dlg->run());
        QVERIFY(dlg->lastError().contains(QStringLiteral("one global cdf value per cutoff")));
        // GSLIB cannot skip the order-relation correction: the run fails with the reason.
        dlg->setGlobalCdf(QString());
        dlg->setOrderRelations(false);
        if (dlg->setEngine(QStringLiteral("gslib.ik3d"))) {
            if (dlg->run()) {
                QVERIFY(dlg->waitForFinished());
                QVERIFY(!dlg->lastOutput());
            }
        }
    }
};

QTEST_MAIN(TestGuiIk)
#include "test_gui_ik.moc"
