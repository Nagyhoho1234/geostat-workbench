// Re-run of stale results (rerun/rerun_tools.hpp) and the Binding options of
// the GSLIB Toolbox forms (E41, WS8-4). QtTest, offscreen; label ui.
#include "../i2/i2_support.hpp"

#include "checks/analysis_tools.hpp"
#include "krige/krige_runner.hpp"
#include "rerun/rerun_tools.hpp"
#include "sim/sim_runner.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/gslib/operation.hpp"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QMenu>
#include <QMenuBar>
#include <QSpinBox>
#include <QTemporaryDir>

#include <cmath>
#include <filesystem>
#include <memory>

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
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 20.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 1000)) * 20.0);
        v.values.push_back(1.0 + 0.1 * x.values.back() + hash01(static_cast<std::uint64_t>(i + 7)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph(double sill, double range) {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures = {s};
    return m;
}

GridDef grid10() {
    GridDef g;
    g.nx = g.ny = 10;
    g.xmn = g.ymn = 1.0;
    g.xsiz = g.ysiz = 2.0;
    return g;
}

QAction* findAction(QMenu& menu, const char* name) {
    for (QAction* a : menu.actions())
        if (a->objectName() == QLatin1String(name)) return a;
    return nullptr;
}

struct Win {
    MainWindow w;
    rerun::RerunTools* tools = nullptr;
    ObjectId ds, model, grid;
    Win() {
        w.setInteractive(false);
        checks::AnalysisTools::install(&w);
        tools = rerun::RerunTools::install(&w);
        Session* s = w.session();
        ds = *s->addObject(ObjectValue{points(40)}, QStringLiteral("pts"));
        model = *s->addObject(ObjectValue{sph(1.0, 8.0)}, QStringLiteral("m"));
        grid = *s->addObject(ObjectValue{grid10()}, QStringLiteral("g"));
    }
    Project& p() { return w.session()->project(); }
    void setModel(VariogramModel m) { QVERIFY(w.session()->execute(replace_object(p(), model, ObjectValue{std::move(m)}))); }
};

}  // namespace

class TestGuiRerun : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { i2::initTestCase("GuiRerunTest"); }

    // Native kriging (NativeKrigeRunner): tree entry, in-place update, one undo entry.
    void krigeFromTree() {
        Win x;
        QCOMPARE(rerun::RerunTools::install(&x.w), x.tools);
        // Analysis > Re-run all stale.
        auto* analysis = checks::AnalysisTools::of(&x.w);
        QVERIFY(analysis->menu()->actions().contains(x.tools->rerunAllAction()));

        krige::NativeKrigeRunner runner(x.w.session());
        krige::KrigeRequest req;
        req.dataset = x.ds;
        req.variable = "v";
        req.model = x.model;
        req.grid = x.grid;
        req.params.search.radii = {12, 12, 12};
        QVERIFY(runner.start(req));
        QVERIFY(runner.waitForFinished(60000));
        const ObjectId out = *runner.lastOutput();
        const auto before = x.p().get(Ref<Grid>{out})->bands.front();

        {   // fresh: no Re-run entry
            QMenu menu;
            x.w.projectTree()->populateContextMenu(menu, out);
            QVERIFY(!findAction(menu, "rerunAction"));
        }
        x.setModel(sph(1.0, 16.0));
        QVERIFY(x.p().is_stale(out));
        QMenu menu;
        x.w.projectTree()->populateContextMenu(menu, out);
        QAction* a = findAction(menu, "rerunAction");
        QVERIFY(a);
        QVERIFY2(a->isEnabled(), qPrintable(a->toolTip()));
        QVERIFY(a->toolTip().contains(QStringLiteral("native.krige3d")));
        QVERIFY(findAction(menu, "rerunAllAction"));
        const int runs = static_cast<int>(x.p().runs().size());
        a->trigger();
        QVERIFY(x.tools->waitForIdle(60000));
        QVERIFY2(!x.p().is_stale(out), qPrintable(x.tools->log().join('\n')));
        QCOMPARE(static_cast<int>(x.p().runs().size()), runs + 1);
        QCOMPARE(x.p().list(ObjectKind::Grid).size(), std::size_t{1});
        QVERIFY(x.p().get(Ref<Grid>{out})->bands.front() != before);
        const RunRecord* rec = x.p().get(Ref<RunRecord>{x.p().runs().back()});
        QCOMPARE(rec->outputs, std::vector<ObjectId>{out});
        QVERIFY(x.w.session()->undo());
        QVERIFY(x.p().get(Ref<Grid>{out})->bands.front() == before);
        QVERIFY(x.p().is_stale(out));
    }

    // Disabled entry with the reason: no producing run, removed input.
    void disabledWithReason() {
        Win x;
        Session* s = x.w.session();
        auto manual = s->addObject(ObjectValue{sph(1.0, 3.0)}, QStringLiteral("hand-made"), {s->dependencyOn(x.model)});
        QVERIFY(manual);
        x.setModel(sph(1.0, 9.0));
        QMenu menu;
        x.w.projectTree()->populateContextMenu(menu, *manual);
        QAction* a = findAction(menu, "rerunAction");
        QVERIFY(a);
        QVERIFY(!a->isEnabled());
        QVERIFY(a->toolTip().contains(QStringLiteral("not produced by a recorded run")));
        QVERIFY(menu.toolTipsVisible());
        QVERIFY(!x.tools->rerunObject(*manual));
        QVERIFY(!x.tools->lastError().isEmpty());
    }

    // Native SGSIM (recorded seed) and postsim, chained through Re-run all stale.
    void simulationAndPostsim() {
        if (!sim::NativeSimRunner::postsimAvailable()) QSKIP("gw_estim not built");
        Win x;
        sim::NativeSimRunner runner(x.w.session());
        sim::SimRequest req;
        req.dataset = x.ds;
        req.variable = "v";
        req.model = x.model;
        req.grid = x.grid;
        req.params.realizations = 2;
        req.params.kriging.search.radii = {12, 12, 12};
        req.params.kriging.search.max_data = 8;
        QVERIFY2(runner.start(req), qPrintable(runner.lastError()));
        QVERIFY(runner.waitForFinished(120000));
        const ObjectId stack = *runner.lastOutput();
        const auto seeds = x.p().get(Ref<RunRecord>{*runner.lastRun()})->seeds;
        sim::PostsimRequest post;
        post.stack = stack;
        QVERIFY(runner.startPostsim(post));
        QVERIFY(runner.waitForFinished(60000));
        const ObjectId etype = *runner.lastOutput();

        x.setModel(sph(1.0, 5.0));
        QVERIFY(x.p().is_stale(stack));
        QVERIFY(!x.p().is_stale(etype));
        QCOMPARE(x.tools->rerunAllStale(), 1);
        QVERIFY(x.tools->waitForIdle(120000));
        QVERIFY2(!x.p().is_stale(stack), qPrintable(x.tools->log().join('\n')));
        QCOMPARE(x.p().get(Ref<RunRecord>{x.p().runs().back()})->seeds, seeds);   // the recorded seed
        QCOMPARE(x.p().list(ObjectKind::GridStack).size(), std::size_t{1});
        // The stack moved on: the postsim grid is stale now, and re-runs too.
        QVERIFY(x.p().is_stale(etype));
        QCOMPARE(x.tools->rerunAllStale(), 1);
        QVERIFY(x.tools->waitForIdle(60000));
        QVERIFY(!x.p().is_stale(etype));
        QCOMPARE(x.p().get(Ref<RunRecord>{x.p().runs().back()})->operation, std::string(sim::kPostsimOperation));
        QVERIFY(app::stale_runs(x.p()).empty());
    }

    // Native data operation (normal score) on the UI thread.
    void nativeOperation() {
        Win x;
        Session* s = x.w.session();
        JobContext ctx;
        engines::NscoreParams np;
        np.variable = "v";
        auto exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
            if (s->execute(std::move(c))) return {};
            return make_error(ErrorCode::InvalidArgument, "failed");
        };
        auto r = app::commit_native(x.p(), "vw.nscore",
                                    app::prepare_normal_score(x.p(), s->services(), "vw.nscore", x.ds, np, ctx), exec);
        QVERIFY(r.ok);
        ObjectId table;
        for (auto id : r.outputs)
            if (x.p().get(Ref<TransformTable>{id})) table = id;
        Dataset d = *x.p().get(Ref<Dataset>{x.ds});
        d.columns[2].values[0] += 5.0;
        QVERIFY(s->execute(replace_object(x.p(), x.ds, ObjectValue{d})));
        QVERIFY(x.p().is_stale(table));
        QVERIFY(x.tools->rerunObject(table));
        QVERIFY(x.tools->waitForIdle(30000));
        QVERIFY(!x.p().is_stale(table));
        QCOMPARE(x.p().get(Ref<Dataset>{x.ds})->columns.size(), std::size_t{4});
        QVERIFY(s->undoText().contains(QStringLiteral("Re-run normal score")));
    }

    // GSLIB nscore through the toolbox orchestrator (needs the executables).
    void gslibNscore() {
        if (!i2::gslibAvailable("nscore")) QSKIP("GSLIB executables not available");
        Win x;
        QVERIFY(x.w.projectTree()->setActiveObject(x.ds));
        ActiveSelection a = x.p().active();
        a.variables = {"v"};
        x.w.session()->setActive(a);
        QString why;
        auto run = i2::runProgram(x.w, QStringLiteral("nscore"), &why);
        QVERIFY2(run, qPrintable(why));
        auto table = i2::outputOf<TransformTable>(x.w, *run);
        QVERIFY(table);
        const std::size_t cols = x.p().get(Ref<Dataset>{x.ds})->columns.size();
        Dataset d = *x.p().get(Ref<Dataset>{x.ds});
        d.columns[2].values[0] += 5.0;
        QVERIFY(x.w.session()->execute(replace_object(x.p(), x.ds, ObjectValue{d})));
        QVERIFY(x.p().is_stale(*table));
        QVERIFY(x.tools->rerunObject(*table));
        QVERIFY(x.tools->waitForIdle(120000));
        QVERIFY2(!x.p().is_stale(*table), qPrintable(x.tools->log().join('\n')));
        QCOMPARE(x.p().get(Ref<Dataset>{x.ds})->columns.size(), cols);
        QCOMPARE(x.p().list(ObjectKind::TransformTable).size(), std::size_t{1});
        QCOMPARE(x.p().get(Ref<RunRecord>{x.p().runs().back()})->operation, std::string("gslib.nscore"));
    }

    // N-26: closing the window during a GSLIB re-run aborts it while the
    // project still exists (its record ends on the live project), not from
    // ~RerunTools after the Session is gone.
    void closeDuringGslibRerun() {
        if (!i2::gslibAvailable("nscore")) QSKIP("GSLIB executables not available");
        auto x = std::make_unique<Win>();
        QVERIFY(x->w.projectTree()->setActiveObject(x->ds));
        ActiveSelection a = x->p().active();
        a.variables = {"v"};
        x->w.session()->setActive(a);
        QString why;
        auto run = i2::runProgram(x->w, QStringLiteral("nscore"), &why);
        QVERIFY2(run, qPrintable(why));
        auto table = i2::outputOf<TransformTable>(x->w, *run);
        QVERIFY(table);
        Dataset d = *x->p().get(Ref<Dataset>{x->ds});
        d.columns[2].values[0] += 5.0;
        QVERIFY(x->w.session()->execute(replace_object(x->p(), x->ds, ObjectValue{d})));
        bool session_alive = true;
        int terminal_after_death = 0, terminal_events = 0, reports_after_death = 0;
        connect(x->w.session(), &QObject::destroyed, this, [&] { session_alive = false; });
        connect(x->w.session()->events(), &ProjectEvents::changed, this, [&](const QList<ChangeEvent>& ev) {
            for (const auto& e : ev)
                if (e.change == ChangeKind::RunStateChanged) (session_alive ? terminal_events : terminal_after_death)++;
        });
        connect(x->tools, &rerun::RerunTools::rerunFinished, this, [&] {
            if (!session_alive) ++reports_after_death;
        });
        QVERIFY(x->tools->rerunObject(*table));
        QVERIFY(x->tools->isBusy());
        const int before = terminal_events;
        x.reset();   // ~MainWindow with the re-run still in progress
        QCOMPARE(terminal_after_death, 0);
        QCOMPARE(reports_after_death, 0);
        QVERIFY(terminal_events > before);   // the aborted record was finished on the live project
    }

    // E41 / WS8-4: Binding options on the Toolbox forms.
    void bindingOptions() {
        Win x;
        x.setModel(sph(2.0, 8.0));   // total sill 2: normal-score programs refuse it by default
        ActiveSelection a;
        a.dataset = Ref<Dataset>{x.ds};
        a.variables = {"v"};
        a.model = Ref<VariogramModel>{x.model};
        a.grid = Ref<GridDef>{x.grid};
        x.w.session()->setActive(a);

        ToolboxPanel* sg = x.w.toolbox()->openProgram(QStringLiteral("sgsim"));
        QVERIFY(sg);
        QVERIFY(sg->bindingOptionsBox());
        QVERIFY(sg->sillPolicyBox());
        QVERIFY(sg->foldNuggetCheck());
        QVERIFY(sg->seedModeBox());
        sg->boundForm()->rebind();
        const QString blocked = sg->boundForm()->blockingRefusals().join(QStringLiteral("; "));
        QVERIFY2(blocked.contains(QStringLiteral("sill_not_normalized")), qPrintable(blocked));
        QVERIFY2(blocked.contains(QStringLiteral("Sill policy")), qPrintable(blocked));   // points to the switch

        sg->sillPolicyBox()->setCurrentIndex(sg->sillPolicyBox()->findData(static_cast<int>(gslib::SillPolicy::Rescale)));
        // Fix round B (UI H5): the options are Project settings.
        QCOMPARE(x.p().settings().sill_policy, gslib::SillPolicy::Rescale);
        QVERIFY(!sg->boundForm()->blockingRefusals().join(';').contains(QStringLiteral("sill_not_normalized")));

        auto op = gslib::find_operation(gslib::default_schemas_dir(), "sgsim");
        QVERIFY(op);
        const QString seedField = QString::fromStdString(op->bindings.seed);
        QVERIFY(!seedField.isEmpty());
        sg->seedModeBox()->setCurrentIndex(1);
        QVERIFY(sg->seedSpin()->isEnabled());
        sg->seedSpin()->setValue(12345);
        QCOMPARE(sg->boundForm()->values().value(seedField).toLongLong(), 12345LL);
        QCOMPARE(*x.p().settings().fixed_seed, std::int64_t{12345});
        sg->seedModeBox()->setCurrentIndex(0);
        QVERIFY(!x.p().settings().fixed_seed);

        // kt3d: no normal scores → no sill policy; the error nugget switch applies.
        ToolboxPanel* kt = x.w.toolbox()->openProgram(QStringLiteral("kt3d"));
        QVERIFY(kt);
        QVERIFY(kt->bindingOptionsBox());
        QVERIFY(!kt->sillPolicyBox());
        QVERIFY(kt->foldNuggetCheck());
        VariogramModel m = sph(1.0, 8.0);
        m.nugget_error = 0.1;
        x.setModel(m);
        kt->boundForm()->rebind();
        QVERIFY(kt->boundForm()->blockingRefusals().join(';').contains(QStringLiteral("Fold error nugget")));
        kt->foldNuggetCheck()->setChecked(true);
        QVERIFY(!kt->boundForm()->blockingRefusals().join(';').contains(QStringLiteral("error_nugget")));
        // Fix round B: one value for every form (project-wide, not per program).
        QVERIFY(x.p().settings().fold_error_nugget);
        QVERIFY(sg->foldNuggetCheck()->isChecked());
    }

    // Fix round B (UI H5): the options are saved with the project and a new
    // project starts from the defaults (they used to leak across projects).
    void bindingOptionsArePerProject() {
        Win x;
        ToolboxPanel* sg = x.w.toolbox()->openProgram(QStringLiteral("sgsim"));
        QVERIFY(sg && sg->sillPolicyBox());
        sg->sillPolicyBox()->setCurrentIndex(sg->sillPolicyBox()->findData(static_cast<int>(gslib::SillPolicy::Rescale)));
        sg->foldNuggetCheck()->setChecked(true);
        QCOMPARE(x.p().settings().sill_policy, gslib::SillPolicy::Rescale);
        QTemporaryDir dir;
        const auto path = std::filesystem::path(dir.path().toStdWString()) / "opts.gwproj";
        QVERIFY(x.p().save_as(path).has_value());
        QVERIFY(x.w.newProject());
        QCOMPARE(x.p().settings().sill_policy, gslib::SillPolicy::Require);
        QVERIFY(!x.p().settings().fold_error_nugget);
        ToolboxPanel* again = x.w.toolbox()->openProgram(QStringLiteral("sgsim"));
        QVERIFY(again && again->sillPolicyBox());
        QCOMPARE(again->sillPolicyBox()->currentData().toInt(), static_cast<int>(gslib::SillPolicy::Require));
        QVERIFY(!again->foldNuggetCheck()->isChecked());
        auto reopened = Project::open(path);
        QVERIFY(reopened.has_value());
        QCOMPARE(reopened->settings().sill_policy, gslib::SillPolicy::Rescale);
        QVERIFY(reopened->settings().fold_error_nugget);
    }
};

QTEST_MAIN(TestGuiRerun)
#include "test_gui_rerun.moc"
