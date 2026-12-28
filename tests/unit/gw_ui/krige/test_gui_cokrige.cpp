// Leftovers round, item 3 (UI): the Variogram Studio's Coregionalization tab
// (cross variogram, Goulard–Voltz LMC fit, sill editing with the PSD verdict,
// undoable save) and the Cokriging dialog (full and collocated requests through
// CokrigeRunner, Cancel leaves no record, re-run of a stale result).
#include "checks/analysis_tools.hpp"
#include "krige/cokrige_dialog.hpp"
#include "krige/cokrige_runner.hpp"
#include "krige/krige_dialog.hpp"
#include "rerun/rerun_tools.hpp"
#include "vario/lmc_tab.hpp"

#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/variogram_studio.hpp"

#include <QAction>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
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
    Column x{"X", {}}, y{"Y", {}}, p{"P", {}}, s{"S", {}};
    for (int i = 0; i < n; ++i) {
        const double xx = h01(std::uint64_t(i)) * 60.0, yy = h01(std::uint64_t(i + 500)) * 60.0;
        x.values.push_back(xx);
        y.values.push_back(yy);
        const double v = std::sin(xx / 8.0) + std::cos(yy / 6.0);
        p.values.push_back(v + 0.2 * h01(std::uint64_t(i + 7)));
        s.values.push_back(0.7 * v + 0.3 * h01(std::uint64_t(i + 9)));
    }
    ds.columns = {x, y, p, s};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    ds.roles[ColumnRole::Secondary] = {3};
    return ds;
}

VariogramModel sph(double range) {
    VariogramModel m;
    m.nugget_micro = 0.05;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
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
    ObjectId ds, model, grid;
    Setup() {
        w.setInteractive(false);
        tools = checks::AnalysisTools::install(&w);
        rerun = rerun::RerunTools::install(&w);
        Session* s = w.session();
        ds = *s->addObject(ObjectValue{points(160)}, QStringLiteral("pts"));
        model = *s->addObject(ObjectValue{sph(20.0)}, QStringLiteral("P model"));
        grid = *s->addObject(ObjectValue{::grid(12)}, QStringLiteral("g12"));
    }
    // Direct P, direct S and cross P-S curves, and the fitted LMC (through the tab).
    std::optional<ObjectId> fitLmc() {
        VariogramStudio* st = w.variogramStudio();
        if (!st->setDataset(ds)) return std::nullopt;
        LmcTab* tab = st->lmcTab();
        tab->setCrossLags(4.0, 10);
        std::vector<ObjectId> evs;
        for (auto [h, t] : {std::pair{"P", "P"}, {"S", "S"}, {"P", "S"}}) {
            if (!tab->setCrossVariables(QString::fromLatin1(h), QString::fromLatin1(t))) return std::nullopt;
            auto id = tab->computeCross();
            if (!id) return std::nullopt;
            evs.push_back(*id);
        }
        tab->setLmcVariables({QStringLiteral("P"), QStringLiteral("S")});
        tab->setExperimentals(evs);
        if (!tab->useStructuresFrom(model)) return std::nullopt;
        return tab->fit();
    }
};

}  // namespace

class TestGuiCokrige : public QObject {
    Q_OBJECT
private slots:
    void lmcTabFitsEditsAndSaves() {
        Setup x;
        Session* s = x.w.session();
        const Project& p = s->project();
        LmcTab* tab = x.w.variogramStudio()->lmcTab();
        QVERIFY(tab);
        const auto lmc = x.fitLmc();
        QVERIFY2(lmc, qPrintable(tab->lastError()));
        // Three experimental variograms (the cross one a cross semivariogram) and the model.
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{3});
        const auto* cross = p.get(Ref<ExperimentalVariogram>{p.list(ObjectKind::ExperimentalVariogram).back()});
        QCOMPARE(cross->curves.front().est, Estimator::CrossSemivariogram);
        const auto* c = p.get(Ref<CoregionalizationModel>{*lmc});
        QVERIFY(c);
        QVERIFY(c->validate().has_value());
        QCOMPARE(p.active().coregionalization->id, *lmc);
        QCOMPARE(tab->currentLmc(), lmc);
        const RunRecord* rec = p.get(Ref<RunRecord>{p.runs().back()});
        QCOMPARE(QString::fromStdString(rec->operation), QStringLiteral("native.lmc_fit"));
        // The fitted model depends on the experimental variograms.
        QCOMPARE(p.dependencies_of(*lmc).size(), std::size_t{3});

        // Sill table: nugget + one structure, three pairs each.
        auto* table = tab->findChild<QTableWidget*>(QStringLiteral("coefficientTable"));
        auto* verdict = tab->findChild<QLabel*>(QStringLiteral("psdLabel"));
        auto* save = tab->findChild<QPushButton*>(QStringLiteral("saveSillsButton"));
        QCOMPARE(table->rowCount(), 6);
        QVERIFY(verdict->text().startsWith(QStringLiteral("Valid")));
        // A cross sill above the Cauchy-Schwarz bound: refused, nothing saved.
        auto m = c->matrices();
        const double cs = std::sqrt(m->sills[0][0][0] * m->sills[0][1][1]);
        QVERIFY(tab->setSill(1, 0, 1, 2.0 * cs + 1.0));
        QVERIFY(verdict->text().startsWith(QStringLiteral("Not a valid LMC")));
        QVERIFY(!save->isEnabled());
        const Revision rev = p.revision_of(*lmc);
        QVERIFY(!tab->saveSills());
        QCOMPARE(p.revision_of(*lmc), rev);
        // A valid edit is saved as one undo entry.
        QVERIFY(tab->setSill(1, 0, 1, 0.5 * cs));
        QVERIFY(save->isEnabled());
        QVERIFY2(tab->saveSills(), qPrintable(tab->lastError()));
        QCOMPARE(s->undoText(), QStringLiteral("Edit LMC sills"));
        QVERIFY(std::abs(p.get(Ref<CoregionalizationModel>{*lmc})->matrices()->sills[0][0][1] - 0.5 * cs) < 1e-9);
        QVERIFY(s->undo());
        QVERIFY(std::abs(p.get(Ref<CoregionalizationModel>{*lmc})->matrices()->sills[0][0][1] - m->sills[0][0][1]) < 1e-12);
        // The studio shows a coregionalization model in this tab.
        QVERIFY(x.w.variogramStudio()->showObject(*lmc));
        QCOMPARE(x.w.variogramStudio()->tabs()->currentWidget(), static_cast<QWidget*>(tab));
    }

    void cokrigingDialogRunsAndReruns() {
        Setup x;
        Session* s = x.w.session();
        Project& p = s->project();
        const auto lmc = x.fitLmc();
        QVERIFY(lmc);
        // The Krige dialog's "Cokriging…" button and the menu open the same dialog.
        krige::KrigeDialog* kd = x.tools->openKrigeDialog();
        auto* button = kd->findChild<QPushButton*>(QStringLiteral("cokrigingButton"));
        QVERIFY(button);
        button->click();
        krige::CokrigeDialog* dlg = x.tools->cokrigeDialog();
        QVERIFY(dlg);
        QCOMPARE(x.tools->openCokrigeDialog(*lmc), dlg);
        QVERIFY(dlg->setDataset(x.ds));
        QVERIFY(dlg->setGrid(x.grid));
        QVERIFY(dlg->setPrimary(QStringLiteral("P")));
        QVERIFY(dlg->setSecondaries({QStringLiteral("S")}));
        QVERIFY(dlg->setEngine(QStringLiteral("native.cokrige3d")));
        dlg->setType(engines::CokrigeParams::Type::OrdinaryTraditional);
        QSignalSpy fin(dlg, &krige::CokrigeDialog::runFinished);
        QVERIFY2(dlg->run(), qPrintable(dlg->lastError()));
        QVERIFY(dlg->waitForFinished());
        QCOMPARE(fin.count(), 1);
        const auto out = dlg->lastOutput();
        QVERIFY2(out, qPrintable(dlg->lastError()));
        const Grid* g = p.get(Ref<Grid>{*out});
        QCOMPARE(g->band_names, (std::vector<std::string>{"estimate", "variance"}));
        int finite = 0;
        for (double v : g->bands[0]) finite += std::isfinite(v) ? 1 : 0;
        QCOMPARE(finite, 144);
        const RunRecord* rec = p.get(Ref<RunRecord>{*dlg->runner()->lastRun()});
        QCOMPARE(QString::fromStdString(rec->operation), QStringLiteral("native.cokrige3d"));
        QCOMPARE(QString::fromStdString(rec->parameters["type"].get<std::string>()), QStringLiteral("ordinary-traditional"));
        QCOMPARE(QString::fromStdString(rec->bindings["coregionalization"]["source"].get<std::string>()),
                 idString(*lmc));

        // Editing the LMC makes the result stale; Re-run repeats the request in place.
        LmcTab* tab = x.w.variogramStudio()->lmcTab();
        QVERIFY(tab->setCurrentLmc(*lmc));
        const auto m = p.get(Ref<CoregionalizationModel>{*lmc})->matrices();
        QVERIFY(tab->setSill(1, 0, 1, 0.5 * m->sills[0][0][1]));
        QVERIFY(tab->saveSills());
        QVERIFY(p.is_stale(*out));
        const auto runs = p.runs().size();
        QVERIFY2(x.rerun->rerunObject(*out), qPrintable(x.rerun->lastError()));
        QVERIFY(x.rerun->waitForIdle(60000));
        QVERIFY(!p.is_stale(*out));
        QCOMPARE(p.runs().size(), runs + 1);
        QCOMPARE(p.get(Ref<RunRecord>{p.runs().back()})->outputs, std::vector<ObjectId>{*out});
    }

    void collocatedMarkovAndCancel() {
        Setup x;
        Session* s = x.w.session();
        Project& p = s->project();
        Grid sec;
        sec.def = grid(12);
        sec.band_names = {"elev"};
        sec.bands = {std::vector<double>(144)};
        for (std::size_t i = 0; i < 144; ++i) sec.bands[0][i] = std::sin(double(i % 12) / 3.0);
        const ObjectId sid = *s->addObject(ObjectValue{sec}, QStringLiteral("secondary"));
        krige::CokrigeDialog* dlg = x.tools->openCokrigeDialog(x.ds);
        QVERIFY(dlg->setGrid(x.grid));
        QVERIFY(dlg->setPrimary(QStringLiteral("P")));
        dlg->setMarkovModel1(true);
        QVERIFY(dlg->setSecondaryGrid(sid));
        QVERIFY(dlg->setPrimaryModel(x.model));
        dlg->setCorrelation(0.6);
        dlg->setType(engines::CokrigeParams::Type::Simple);
        QString why;
        auto job = dlg->request(&why);
        QVERIFY2(job, qPrintable(why));
        QCOMPARE(job->secondary_band, std::string("elev"));
        QVERIFY(job->params.search.radii[0] > 0.0);   // from the primary model
        QVERIFY2(dlg->run(), qPrintable(dlg->lastError()));
        QVERIFY(dlg->waitForFinished());
        QVERIFY2(dlg->lastOutput(), qPrintable(dlg->lastError()));
        const RunRecord* rec = p.get(Ref<RunRecord>{*dlg->runner()->lastRun()});
        QCOMPARE(QString::fromStdString(rec->parameters["model"].get<std::string>()), QStringLiteral("mm1"));
        QVERIFY(rec->bindings.contains("secondary"));

        // Cancel: no RunRecord, no grid.
        const ObjectId big = *s->addObject(ObjectValue{grid(300)}, QStringLiteral("big"));
        Grid bigsec;
        bigsec.def = grid(300);
        bigsec.band_names = {"secondary"};
        bigsec.bands = {std::vector<double>(90000, 1.0)};
        const ObjectId bsid = *s->addObject(ObjectValue{bigsec}, QStringLiteral("big secondary"));
        QVERIFY(dlg->setGrid(big));
        QVERIFY(dlg->setSecondaryGrid(bsid));
        const auto runs = p.runs().size(), grids = p.list(ObjectKind::Grid).size();
        QSignalSpy fin(dlg->runner(), &krige::CokrigeRunner::finished);
        QVERIFY(dlg->run());
        dlg->cancel();
        QVERIFY(dlg->waitForFinished());
        QCOMPARE(fin.count(), 1);
        QVERIFY(fin.at(0).at(0).value<ObjectId>().is_null());
        QCOMPARE(p.runs().size(), runs);
        QCOMPARE(p.list(ObjectKind::Grid).size(), grids);

        // An incomplete request is refused with the reason.
        dlg->setMarkovModel1(false);
        dlg->setCollocated(false);
        QVERIFY(dlg->setSecondaries({}));
        QVERIFY(!dlg->run());
        QVERIFY(dlg->lastError().contains(QStringLiteral("secondary")));
    }
};

QTEST_MAIN(TestGuiCokrige)
#include "test_gui_cokrige.moc"
