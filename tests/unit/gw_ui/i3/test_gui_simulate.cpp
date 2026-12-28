// I3 GUI pieces (QtTest, offscreen; label ui): the Simulate dialog with the
// native simulators (RunRecord with seed, parameters and run notes, GridStack
// with its dependencies; SISIM categorical through SimParams), the Postsim
// dialog, the project-tree context-menu hooks of the Analysis tools and,
// when the executables exist, GSLIB sgsim through the dialog and the Toolbox.
#include "../i2/i2_support.hpp"

#include "checks/analysis_tools.hpp"
#include "checks/reproduction_panel.hpp"
#include "krige/krige_dialog.hpp"
#include "sim/sim_runner.hpp"

#include "gw/app/native_ops.hpp"
#include "sim/simulate_dialog.hpp"
#include "view3d/volume_view.hpp"

#include <set>
#include <QAction>
#include <QMenu>
#include <QTabWidget>

#include <cmath>
#include <filesystem>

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

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}}, c{"code", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 20.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 1000)) * 20.0);
        v.values.push_back(1.0 + 0.1 * x.values.back() + hash01(static_cast<std::uint64_t>(i + 7)));
        c.values.push_back(v.values.back() < 2.0 ? 1.0 : 2.0);
    }
    ds.columns = {x, y, v, c};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2, 3};
    WeightSet w;
    w.name = "declus";
    w.w.assign(static_cast<std::size_t>(n), 1.0);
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

GridDef grid2d(std::int64_t n) {
    GridDef g;
    g.nx = g.ny = n;
    g.nz = 1;
    g.xmn = g.ymn = g.zmn = 0.5;
    return g;
}

QAction* findAction(QMenu& menu, const QString& text) {
    for (QAction* a : menu.actions())
        if (a->text() == text) return a;
    return nullptr;
}

}  // namespace

class TestGuiSimulate : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { i2::initTestCase("GuiSimulateTest"); }

    void simulateAndPostsimNative() {
        Session s;
        auto did = s.addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        auto mid = s.addObject(ObjectValue{sph(0.9, 8.0, 0.1)}, QStringLiteral("model"));
        auto gid = s.addObject(ObjectValue{grid2d(20)}, QStringLiteral("grid"));
        IndicatorModelSet ims;
        ims.cutoffs = {1.0, 2.0};
        ims.models = {sph(0.2, 6.0), sph(0.2, 6.0)};
        auto iid = s.addObject(ObjectValue{ims}, QStringLiteral("codes"));
        QVERIFY(did && mid && gid && iid);

        sim::SimulateDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(*did));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(*mid));
        QVERIFY(dlg.setGrid(*gid));
        QVERIFY(dlg.setTransform(std::nullopt));
        QVERIFY(dlg.setWeightSet(QStringLiteral("declus")));
        QVERIFY(dlg.engineAvailable(sim::SimEngine::NativeSgsim));
        // Fix round B: the GSLIB simulator is a registry service, available
        // without a Toolbox whenever its program exists.
        QCOMPARE(dlg.engineAvailable(sim::SimEngine::GslibSgsim),
                 app::service_runnable(s.services(), engines::ids::kGslibSgsim));
        QVERIFY(dlg.setEngine(sim::SimEngine::NativeSgsim));
        dlg.setRealizations(5);
        dlg.setSearch(0, 0, 0, 0, 12);
        dlg.setMaxPreviousNodes(8);
        const auto req = dlg.request();
        QVERIFY(req);
        QCOMPARE(req->params.kriging.search.radii[0], 8.0);   // from the model
        QCOMPARE(req->params.max_previous_nodes, 8);
        QCOMPARE(req->params.weight_set, std::optional<std::string>("declus"));
        QVERIFY(req->project_seed);

        QSignalSpy fin(&dlg, &sim::SimulateDialog::runFinished);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(120000));
        QCOMPARE(fin.count(), 1);
        QVERIFY2(fin.at(0).at(1).toBool(), qPrintable(dlg.statusText()));
        const Project& p = s.project();
        const auto run = dlg.lastRun();
        const auto out = dlg.lastOutput();
        QVERIFY(run && out);
        const RunRecord* rec = p.get(Ref<RunRecord>{*run});
        QVERIFY(rec);
        QCOMPARE(rec->operation, std::string("native.sgsim"));
        QVERIFY(rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->outputs, std::vector<ObjectId>{*out});
        QCOMPARE(rec->seeds.size(), std::size_t{1});
        QVERIFY(rec->seeds.front() % 2 != 0);   // Project::next_seed is odd
        QCOMPARE(rec->parameters["seed"].get<std::int64_t>(), rec->seeds.front());
        QCOMPARE(rec->parameters["max_previous_nodes"].get<int>(), 8);
        QCOMPARE(rec->parameters["weight_set"].get<std::string>(), std::string("declus"));
        // contracts-v4 notes channel: sgsim built its own (weighted) normal-score table.
        bool table_note = false;
        for (const auto& n : rec->notes) table_note = table_note || n.find("normal-score table built") != std::string::npos;
        QVERIFY2(table_note, "ISimulator::run_notes reach the RunRecord");
        const GridStack* st = p.get(Ref<GridStack>{*out});
        QVERIFY(st);
        QCOMPARE(st->realizations(), std::int64_t{5});
        QCOMPARE(st->def(), grid2d(20));
        // Review UI H1: the dataset appears once per part read (coordinates, variable).
        std::set<ObjectId> dep_ids;
        for (const auto& d : p.dependencies_of(*out))
            if (d.id == *did || d.id == *mid || d.id == *gid) dep_ids.insert(d.id);
        QCOMPARE(dep_ids.size(), std::size_t{3});
        // Same seed → same realizations (seed given explicitly).
        dlg.setSeed(rec->seeds.front());
        QVERIFY(dlg.run());
        QVERIFY(dlg.waitForFinished(120000));
        const GridStack* st2 = p.get(Ref<GridStack>{*dlg.lastOutput()});
        QVERIFY(st2);
        QVERIFY(*st2->read(0) == *st->read(0));

        // SISIM, categorical (SimParams::categorical, contracts-v4).
        QVERIFY(dlg.setEngine(sim::SimEngine::NativeSisim));
        QVERIFY(dlg.setVariable(QStringLiteral("code")));
        QVERIFY(dlg.setIndicatorModels(*iid));
        dlg.setCategorical(true);
        dlg.setSeed(0);
        dlg.setRealizations(2);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(120000));
        QVERIFY2(p.get(Ref<RunRecord>{*dlg.lastRun()})->state == RunRecord::State::Succeeded, qPrintable(dlg.statusText()));
        const GridStack* cs = p.get(Ref<GridStack>{*dlg.lastOutput()});
        QVERIFY(cs);
        bool codes = true;
        // Keep the Result alive: a range-for over *cs->read(1) iterates a destroyed
        // temporary before C++23's P2718 (garbage values with GCC 13).
        const auto real1 = cs->read(1);
        QVERIFY(real1);
        for (float v : *real1) codes = codes && (v == 1.0f || v == 2.0f);
        QVERIFY(codes);
        QCOMPARE(p.get(Ref<RunRecord>{*dlg.lastRun()})->operation, std::string("native.sisim"));

        // Postsim E-type of the first stack.
        sim::PostsimDialog post(&s);
        QVERIFY(post.setStack(*out));
        post.setOutput(sim::PostsimOutput::EtypeVariance);
        QVERIFY2(post.run(), qPrintable(post.statusText()));
        QVERIFY(post.waitForFinished(60000));
        const auto et = post.lastOutput();
        QVERIFY2(et, qPrintable(post.statusText()));
        const Grid* g = p.get(Ref<Grid>{*et});
        QVERIFY(g);
        QVERIFY(g->band("etype"));
        QVERIFY(g->band("variance"));
        const RunRecord* prec = p.get(Ref<RunRecord>{*post.lastRun()});
        QCOMPARE(prec->operation, std::string(sim::kPostsimOperation));
        QCOMPARE(p.dependencies_of(*et).front().id, *out);
        // Probability above a cutoff.
        post.setOutput(sim::PostsimOutput::Probability, 2.0);
        QVERIFY(post.run());
        QVERIFY(post.waitForFinished(60000));
        QVERIFY(p.get(Ref<Grid>{*post.lastOutput()})->band("prob_above"));

        // Missing inputs.
        sim::NativeSimRunner runner(&s);
        sim::SimRequest bad;
        bad.dataset = *did;
        bad.variable = "nope";
        bad.model = *mid;
        bad.grid = *gid;
        QVERIFY(!runner.start(bad));
        QVERIFY(!runner.lastError().isEmpty());
    }

    // fix/leftovers item 4: a cancelled (or failed) simulation leaves no
    // RunRecord, no GridStack and no run or staging directory.
    void cancelledSimulationLeavesNoRecord() {
        Session s;
        auto did = s.addObject(ObjectValue{points(60)}, QStringLiteral("pts"));
        auto mid = s.addObject(ObjectValue{sph(0.9, 8.0, 0.1)}, QStringLiteral("model"));
        auto gid = s.addObject(ObjectValue{grid2d(150)}, QStringLiteral("grid"));
        QVERIFY(did && mid && gid);
        const Project& p = s.project();
        sim::NativeSimRunner runner(&s);
        sim::SimRequest req;
        req.dataset = *did;
        req.variable = "v";
        req.model = *mid;
        req.grid = *gid;
        req.params.realizations = 200;
        req.params.kriging.search.radii = {8.0, 8.0, 8.0};
        req.params.kriging.search.max_data = 12;
        QSignalSpy fin(&runner, &sim::NativeSimRunner::finished);
        QVERIFY2(runner.start(req), qPrintable(runner.lastError()));
        QVERIFY(p.runs().empty());   // nothing recorded while computing
        runner.cancel();
        QVERIFY(runner.waitForFinished(120000));
        QCOMPARE(fin.count(), 1);
        QVERIFY(!fin.at(0).at(1).toBool());
        QVERIFY(!runner.lastRun());
        QVERIFY(p.runs().empty());
        QVERIFY(p.list(ObjectKind::GridStack).empty());
        std::error_code ec;
        if (std::filesystem::exists(p.runs_root() / ".staging", ec))
            QVERIFY(std::filesystem::is_empty(p.runs_root() / ".staging", ec));
        if (std::filesystem::exists(p.runs_root(), ec))
            for (const auto& d : std::filesystem::directory_iterator(p.runs_root(), ec))
                QCOMPARE(d.path().filename().string(), std::string(".staging"));
    }

    void treeContextMenuHooks() {
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        QVERIFY(tools);
        QVERIFY(tools->simulateAction());
        QVERIFY(tools->postsimAction());
        Session* s = w.session();
        auto did = s->addObject(ObjectValue{points(30)}, QStringLiteral("pts"));
        auto mid = s->addObject(ObjectValue{sph(1.0, 8.0)}, QStringLiteral("model"));
        auto gid = s->addObject(ObjectValue{grid2d(12)}, QStringLiteral("grid"));
        QVERIFY(did && mid && gid);

        {   // Dataset: Krige… and Simulate… preselect it.
            QMenu menu;
            w.projectTree()->populateContextMenu(menu, *did);
            QVERIFY(findAction(menu, QStringLiteral("Set active")));
            QVERIFY(findAction(menu, QStringLiteral("Delete")));
            QAction* simAct = findAction(menu, QStringLiteral("Simulate…"));
            QAction* krAct = findAction(menu, QStringLiteral("Krige…"));
            QVERIFY(simAct && krAct);
            QVERIFY(!findAction(menu, QStringLiteral("3D view")));
            simAct->trigger();
            QVERIFY(tools->simulateDialog());
            QCOMPARE(tools->simulateDialog()->dataset(), did);
            krAct->trigger();
            QVERIFY(tools->krigeDialog());
            QCOMPARE(tools->krigeDialog()->dataset(), did);
        }
        {   // Grid definition preselected in Simulate….
            QMenu menu;
            w.projectTree()->populateContextMenu(menu, *gid);
            findAction(menu, QStringLiteral("Simulate…"))->trigger();
            QCOMPARE(tools->simulateDialog()->grid(), gid);
        }
        // Simulate from the dialog the menu opened, then the stack's menu.
        sim::SimulateDialog* dlg = tools->simulateDialog();
        QVERIFY(dlg->setModel(*mid));
        QVERIFY(dlg->setVariable(QStringLiteral("v")));
        QVERIFY(dlg->setEngine(sim::SimEngine::NativeSgsim));
        dlg->setRealizations(3);
        QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
        QVERIFY(dlg->waitForFinished(120000));
        const auto stack = dlg->lastOutput();
        QVERIFY2(stack, qPrintable(dlg->statusText()));
        QCOMPARE(w.projectTree()->selectedObject(), stack);   // the result is selected in the tree
        {
            QMenu menu;
            w.projectTree()->populateContextMenu(menu, *stack);
            QAction* repro = findAction(menu, QStringLiteral("Check reproduction…"));
            QAction* post = findAction(menu, QStringLiteral("Postsim…"));
            QAction* v3d = findAction(menu, QStringLiteral("3D view"));
            QVERIFY(repro && post && v3d);
            QVERIFY(!findAction(menu, QStringLiteral("Simulate…")));
            v3d->trigger();
            auto* view = qobject_cast<view3d::VolumeView*>(w.pages()->currentWidget());
            QVERIFY(view);
            QCOMPARE(view->source(), stack);
            repro->trigger();
            QVERIFY(qobject_cast<checks::ReproductionPanel*>(w.pages()->currentWidget()));
            post->trigger();
            QVERIFY(tools->postsimDialog());
            QCOMPARE(tools->postsimDialog()->stack(), stack);
        }
        // Run records have no Analysis entries (and no Delete).
        QMenu rmenu;
        w.projectTree()->populateContextMenu(rmenu, *dlg->lastRun());
        QVERIFY(!findAction(rmenu, QStringLiteral("Delete")));
        QVERIFY(!findAction(rmenu, QStringLiteral("Krige…")));
        // A replaced project cancels nothing pending and reloads the dialog.
        QVERIFY(w.newProject());
        QVERIFY(!dlg->dataset());
    }

    void gslibSgsimThroughDialog() {
        if (!i2::gslibAvailable("sgsim")) QSKIP("GSLIB executables not available");
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        auto ds = i2::importCluster(w);
        QVERIFY(ds);
        Session* s = w.session();
        // A unit-sill model (sgsim refuses other sills by default, WS8-4).
        auto mid = s->addObject(ObjectValue{sph(0.8, 15.0, 0.2)}, QStringLiteral("unit model"));
        auto gid = i2::addClusterGrid(w);
        QVERIFY(mid && gid);
        sim::SimulateDialog* dlg = tools->openSimulateDialog(*ds);
        QVERIFY(dlg->setVariable(QStringLiteral("Primary")));
        QVERIFY(dlg->setModel(*mid));
        QVERIFY(dlg->setGrid(*gid));
        QVERIFY(dlg->setEngine(sim::SimEngine::GslibSgsim));
        dlg->setRealizations(3);
        QSignalSpy fin(dlg, &sim::SimulateDialog::runFinished);
        QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
        QVERIFY(dlg->waitForFinished(120000));
        QCOMPARE(fin.count(), 1);
        QVERIFY2(fin.at(0).at(1).toBool(), qPrintable(dlg->statusText()));
        const GridStack* st = s->project().get(Ref<GridStack>{*dlg->lastOutput()});
        QVERIFY(st);
        QCOMPARE(st->realizations(), std::int64_t{3});
        const RunRecord* rec = s->project().get(Ref<RunRecord>{*dlg->lastRun()});
        QCOMPARE(rec->operation, std::string("gslib.sgsim"));
        // Fix round B: the same request as native.sgsim, plus the program values.
        QCOMPARE(rec->parameters.at("service").get<std::string>(), std::string("gslib.sgsim"));
        QCOMPARE(rec->parameters.at("realizations").get<int>(), 3);
        QCOMPARE(rec->parameters.at("gslib").at("nsim").get<int>(), 3);
        QVERIFY(!rec->par_text.empty());
        QCOMPARE(rec->backend, RunRecord::Backend::Gslib);
    }

    // Fix round B (services H3): the search radii of the dialog reach sgsim, and
    // both engines apply the project sill policy (UI H5).
    void gslibSgsimHonoursRadiiAndSillPolicy() {
        if (!i2::gslibAvailable("sgsim")) QSKIP("GSLIB executables not available");
        MainWindow w;
        w.setInteractive(false);
        auto* tools = checks::AnalysisTools::install(&w);
        auto ds = i2::importCluster(w);
        QVERIFY(ds);
        Session* s = w.session();
        auto mid = s->addObject(ObjectValue{sph(1.6, 15.0, 0.4)}, QStringLiteral("sill 2"));
        auto gid = i2::addClusterGrid(w);
        QVERIFY(mid && gid);
        sim::SimulateDialog* dlg = tools->openSimulateDialog(*ds);
        QVERIFY(dlg->setVariable(QStringLiteral("Primary")));
        QVERIFY(dlg->setModel(*mid));
        QVERIFY(dlg->setGrid(*gid));
        dlg->setRealizations(1);
        dlg->setSearch(7.0, 5.0, 0, 0, 12);
        for (auto e : {sim::SimEngine::NativeSgsim, sim::SimEngine::GslibSgsim}) {
            QVERIFY(dlg->setEngine(e));
            QSignalSpy fin(dlg, &sim::SimulateDialog::runFinished);
            QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
            QVERIFY(dlg->waitForFinished(120000));
            QCOMPARE(fin.count(), 1);
            QVERIFY(!fin.at(0).at(1).toBool());   // Require (default) refuses a sill of 2
            QVERIFY2(dlg->statusText().contains(QStringLiteral("sill")), qPrintable(dlg->statusText()));
        }
        dlg->setSillPolicy(SillPolicy::Rescale);
        QCOMPARE(s->project().settings().sill_policy, SillPolicy::Rescale);
        for (auto e : {sim::SimEngine::NativeSgsim, sim::SimEngine::GslibSgsim}) {
            QVERIFY(dlg->setEngine(e));
            QSignalSpy fin(dlg, &sim::SimulateDialog::runFinished);
            QVERIFY2(dlg->run(), qPrintable(dlg->statusText()));
            QVERIFY(dlg->waitForFinished(120000));
            QVERIFY2(fin.count() == 1 && fin.at(0).at(1).toBool(), qPrintable(dlg->statusText()));
            const RunRecord* rec = s->project().get(Ref<RunRecord>{*dlg->lastRun()});
            QCOMPARE(rec->parameters.at("sill_policy").get<std::string>(), std::string("rescale"));
            bool approx = false;
            for (const auto& n : rec->notes) approx = approx || n.find("approximation") != std::string::npos;
            QVERIFY(approx);
            if (e == sim::SimEngine::GslibSgsim) {
                const auto& g = rec->parameters.at("gslib");
                QCOMPARE(g.at("radius").get<double>(), 7.0);
                QCOMPARE(g.at("radius1").get<double>(), 5.0);
            }
        }
    }
};

QTEST_MAIN(TestGuiSimulate)
#include "test_gui_simulate.moc"
