// Leftovers round (Variogram Studio computation), QtTest offscreen, label "ui":
//   * E-WS9-2 / services M5: computations run on a worker; the UI thread keeps
//     processing events; Cancel stops a polling engine and discards the result of
//     one that does not poll; a project replacement cancels; results land in the
//     project as one undo entry;
//   * services M4 / data D-06: the map tab's engine combo (registry), a refused
//     weight set computed without it (noted), same-service replace;
//   * services L4: the engine of a loaded object comes from its run;
//   * services M10: Indicator measure + cutoff, standardize sill, bandwidths
//     (recorded, restored, re-run; vw.directional against gamv).
#include "gw/app/rerun.hpp"
#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/experimental_tab.hpp"
#include "gw/ui/vario/model_tab.hpp"
#include "gw/ui/vario/variogram_map_tab.hpp"
#include "gw/ui/vario/variogram_studio.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QtTest>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>

using namespace gw;
using namespace gw::ui;

namespace {

QString clusterPath() { return QStringLiteral(GW_REPO_ROOT "/third_party/gslib/data/cluster.dat"); }

template <class T>
T* child(QWidget* parent, const char* name) {
    T* w = parent->findChild<T*>(QLatin1String(name));
    if (!w) qWarning("missing child %s", name);
    return w;
}

// A test engine: runs `ms` milliseconds, polling the JobContext when `polls`;
// then returns one omnidirectional curve. Registered under ids "test.*".
class SlowEngine final : public engines::IExperimentalEngine {
public:
    SlowEngine(std::string id, int ms, bool polls) : id_(std::move(id)), ms_(ms), polls_(polls) {}
    std::string_view id() const override { return id_; }
    std::vector<std::string> run_notes() const override { return {id_ + ": test engine note"}; }
    Result<ExperimentalVariogram> compute(const Dataset&, const engines::ExpVarParams& p, JobContext& ctx) override {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms_) {
            if (polls_ && ctx.is_cancelled()) return make_error(ErrorCode::Cancelled, id_ + " cancelled");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ExperimentalVariogram ev;
        ev.lag_spacing = p.lag_spacing;
        ev.nlags = p.nlags;
        DirectionalCurve c;
        c.head = c.tail = p.variables.front().head;
        for (int k = 1; k <= p.nlags; ++k) {
            LagBin b;
            b.lag_center = b.mean_distance = k * p.lag_spacing;
            b.pairs = 10;
            b.weight_sum = 10.0;
            b.value = static_cast<double>(k);
            c.lags.push_back(b);
        }
        ev.curves = {c};
        return ev;
    }

private:
    std::string id_;
    int ms_;
    bool polls_;
};

void registerTestEngines(Session* s) {
    // The Session's registry object is not const; tests add services to it.
    auto& reg = const_cast<engines::ServiceRegistry&>(s->services());
    auto add = [&](const char* id, int ms, bool polls) {
        engines::ServiceInfo info;
        info.id = id;
        info.kind = engines::ServiceKind::ExperimentalEngine;
        info.title = id;
        (void)reg.add(info, [id, ms, polls]() -> std::unique_ptr<engines::IService> {
            return std::make_unique<SlowEngine>(id, ms, polls);
        });
    };
    add("test.polling", 30000, true);     // runs until cancelled
    add("test.stubborn", 400, false);     // ignores cancellation
    add("test.slow", 300, true);          // finishes on its own
}

// cluster.dat in a MainWindow, test engines registered, a second Studio on the
// session (its engine combo lists the test engines).
struct Rig {
    MainWindow w;
    std::unique_ptr<VariogramStudio> studio;
    ExperimentalTab* tab = nullptr;
    bool ok = false;
    Rig() {
        w.setInteractive(false);
        if (!w.importGeoEas(clusterPath())) return;
        registerTestEngines(w.session());
        studio = std::make_unique<VariogramStudio>(w.session());
        if (!studio->setVariable(QStringLiteral("Primary"))) return;
        tab = studio->experimentalTab();
        child<QDoubleSpinBox>(tab, "lagSpacingSpin")->setValue(5.0);
        child<QSpinBox>(tab, "numLagsSpin")->setValue(6);
        child<QDoubleSpinBox>(tab, "toleranceSpin")->setValue(90.0);
        ok = true;
    }
};

}  // namespace

class TestVarioJobs : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("VarioJobsTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        const QString d = QStringLiteral(GW_TEST_WORK_DIR "/vario_jobs/settings");
        QDir(d).removeRecursively();
        QDir().mkpath(d);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, d);
        // gslib.varmap runs when the build's GSLIB executables are known.
        if (qEnvironmentVariableIsEmpty("GW_GSLIB_BIN_DIR") && std::string(GW_GSLIB_BIN_TEST).size() > 0)
            qputenv("GW_GSLIB_BIN_DIR", QByteArray(GW_GSLIB_BIN_TEST));
    }

    // The UI thread processes events while a computation runs; Cancel stops it.
    void cancelLongComputationKeepsUiResponsive() {
        Rig r;
        QVERIFY(r.ok);
        Project& p = r.w.session()->project();
        const std::size_t runsBefore = p.list(ObjectKind::RunRecord).size();
        QVERIFY(r.tab->setEngineId(QStringLiteral("test.polling")));
        auto* compute = child<QPushButton>(r.tab, "computeButton");
        auto* cancel = child<QPushButton>(r.studio.get(), "studioCancelButton");
        auto* busyBar = child<QProgressBar>(r.studio.get(), "studioBusyBar");
        QVERIFY(cancel->isHidden());

        compute->click();   // returns at once
        QVERIFY(r.studio->isBusy());
        QVERIFY(!compute->isEnabled());
        QVERIFY(!r.studio->modelTab()->findChild<QPushButton*>(QStringLiteral("autoFitButton"))->isEnabled());
        QVERIFY(!cancel->isHidden());
        QVERIFY(!busyBar->isHidden());
        // A second computation is refused while one runs.
        QVERIFY(!r.studio->mapTab()->startCompute());

        // The engine runs for 30 s, so the ticks can only come from the UI event loop
        // running beside it. Wait for them instead of counting over a fixed 150-200 ms:
        // on a loaded hosted macOS runner the 5 ms timer fired only 3 times in 200 ms
        // (timer coalescing), although the loop was not blocked. PreciseTimer opts out
        // of the coarse-timer slack.
        int ticks = 0;
        QTimer timer;
        timer.setTimerType(Qt::PreciseTimer);
        timer.setInterval(5);
        connect(&timer, &QTimer::timeout, [&ticks] { ++ticks; });
        timer.start();
        QTRY_VERIFY2_WITH_TIMEOUT(ticks >= 10, qPrintable(QString::number(ticks)), 5000);   // the event loop ran
        QVERIFY(r.studio->isBusy());

        QElapsedTimer t;
        t.start();
        cancel->click();
        QVERIFY(r.studio->waitForIdle(10000));
        QVERIFY(t.elapsed() < 10000);
        QVERIFY(r.tab->statusText().contains(QStringLiteral("Cancelled")));
        QVERIFY(compute->isEnabled());
        QVERIFY(cancel->isHidden());
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{0});
        QCOMPARE(p.list(ObjectKind::RunRecord).size(), runsBefore);   // nothing recorded
    }

    // A service that ignores the JobContext: its result is discarded after Cancel.
    void uncancellableResultIsDiscarded() {
        Rig r;
        QVERIFY(r.ok);
        QVERIFY(r.tab->setEngineId(QStringLiteral("test.stubborn")));
        QVERIFY(r.tab->startCompute());
        r.studio->cancelComputation();
        QVERIFY(r.studio->waitForIdle(10000));
        QVERIFY(r.tab->statusText().contains(QStringLiteral("Cancelled")));
        QCOMPARE(r.w.session()->project().list(ObjectKind::ExperimentalVariogram).size(), std::size_t{0});
    }

    // The result lands in the project on the UI thread: one undo entry, notes recorded.
    void resultCommittedWithUndo() {
        Rig r;
        QVERIFY(r.ok);
        Session* s = r.w.session();
        Project& p = s->project();
        QVERIFY(r.tab->setEngineId(QStringLiteral("test.slow")));
        int ticks = 0;
        QTimer timer;
        timer.setInterval(5);
        connect(&timer, &QTimer::timeout, [&ticks] { ++ticks; });
        timer.start();
        QVERIFY(r.tab->startCompute());
        QVERIFY(r.studio->isBusy());
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{0});   // not yet
        QVERIFY(r.studio->waitForIdle(10000));
        QVERIFY(ticks >= 5);   // events were processed while the engine ran
        const auto evs = p.list(ObjectKind::ExperimentalVariogram);
        QCOMPARE(evs.size(), std::size_t{1});
        QCOMPARE(r.tab->currentObject(), std::optional<ObjectId>(evs.front()));
        QCOMPARE(s->undoText(), QStringLiteral("Compute variogram"));
        const RunRecord* rec = app::producing_record(p, evs.front());
        QVERIFY(rec);
        QCOMPARE(rec->operation, std::string("test.slow"));
        QCOMPARE(rec->state, RunRecord::State::Succeeded);
        QVERIFY(!rec->notes.empty() && rec->notes.front().find("test engine note") != std::string::npos);
        QVERIFY(r.tab->statusText().contains(QStringLiteral("test engine note")));
        // Undo removes the object, redo restores it.
        QVERIFY(s->undo());
        QVERIFY(!p.contains(evs.front()));
        QVERIFY(s->redo());
        QVERIFY(p.contains(evs.front()));
        // Auto-fit on the worker: the model lands with one undo entry.
        ModelTab* mt = r.studio->modelTab();
        mt->setFitTarget(evs.front());
        QVERIFY(mt->startAutoFit());
        QVERIFY(r.studio->waitForIdle(30000));
        QVERIFY2(mt->currentModel(), qPrintable(mt->statusText()));
        QCOMPARE(s->undoText(), QStringLiteral("Auto-fit variogram model"));
        QVERIFY(s->undo());
        QVERIFY(p.list(ObjectKind::VariogramModel).empty());
    }

    // Session::projectAboutToBeReplaced cancels a running job; nothing reaches either project.
    void projectReplacedWhileRunning() {
        Rig r;
        QVERIFY(r.ok);
        QVERIFY(r.tab->setEngineId(QStringLiteral("test.polling")));
        QVERIFY(r.tab->startCompute());
        QTest::qWait(30);
        QVERIFY(r.studio->isBusy());
        QVERIFY(r.w.newProject());
        QVERIFY(!r.studio->isBusy());
        QVERIFY(r.tab->statusText().contains(QStringLiteral("Cancelled")));
        QCOMPARE(r.w.session()->project().list(ObjectKind::ExperimentalVariogram).size(), std::size_t{0});
        QVERIFY(r.studio->waitForIdle(1000));
    }

    // A Studio closed while a job runs waits for the worker; nothing is committed.
    void studioDeletedWhileRunning() {
        Rig r;
        QVERIFY(r.ok);
        QVERIFY(r.tab->setEngineId(QStringLiteral("test.polling")));
        QVERIFY(r.tab->startCompute());
        r.studio.reset();
        QTest::qWait(20);
        QCOMPARE(r.w.session()->project().list(ObjectKind::ExperimentalVariogram).size(), std::size_t{0});
    }

    // Services L4 / D-06: the loaded object's engine comes from its run; Compute
    // with another engine adds a new object instead of replacing it.
    void engineFollowsObjectAndSameServiceReplace() {
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(w.importGeoEas(clusterPath()));
        VariogramStudio* studio = w.variogramStudio();
        QVERIFY(studio->setVariable(QStringLiteral("Primary")));
        ExperimentalTab* tab = studio->experimentalTab();
        child<QDoubleSpinBox>(tab, "lagSpacingSpin")->setValue(5.0);
        child<QSpinBox>(tab, "numLagsSpin")->setValue(6);
        child<QDoubleSpinBox>(tab, "toleranceSpin")->setValue(90.0);
        QVERIFY(tab->setEngineId(QString::fromLatin1(engines::ids::kPolarGrid.data())));
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));
        const auto polar = tab->currentObject();
        QVERIFY(polar);
        QVERIFY(tab->statusText().contains(QStringLiteral("fixed lag bins")));   // engine note
        QVERIFY(tab->setEngineId(QString::fromLatin1(engines::ids::kDirectional.data())));
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));
        const Project& p = w.session()->project();
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{2});   // not replaced
        tab->setCurrentObject(*polar);
        QCOMPARE(tab->engineId(), QString::fromLatin1(engines::ids::kPolarGrid.data()));
        QVERIFY(tab->compute());   // same engine: replaces
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{2});
    }

    // Services M4 / D-06: map engines from the registry, weights the engine refuses.
    void mapEngineChoiceAndRefusedWeights() {
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(w.importGeoEas(clusterPath()));
        Session* s = w.session();
        Project& p = s->project();
        VariogramStudio* studio = w.variogramStudio();
        const ObjectId ds = *studio->datasetId();
        Dataset d = *p.get(Ref<Dataset>{ds});
        d.weights.push_back(WeightSet{"declus", std::vector<double>(d.row_count(), 1.0), std::nullopt});
        QVERIFY(s->execute(replace_object(p, ds, ObjectValue{d})));
        QVERIFY(studio->setVariable(QStringLiteral("Primary")));
        QVERIFY(studio->setWeightSet(QStringLiteral("declus")));
        VariogramMapTab* tab = studio->mapTab();
        auto* engineBox = child<QComboBox>(tab, "mapEngineCombo");
        QVERIFY(engineBox->findData(QString::fromLatin1(engines::ids::kPolarGridMap.data())) >= 0);
        QVERIFY(engineBox->findData(QString::fromLatin1(engines::ids::kGslibVarmap.data())) >= 0);
        child<QDoubleSpinBox>(tab, "mapLagSpacingSpin")->setValue(4.0);
        child<QSpinBox>(tab, "mapNumLagsSpin")->setValue(5);
        QVERIFY(tab->setEngineId(QString::fromLatin1(engines::ids::kPolarGridMap.data())));
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));   // weights dropped, not a failure
        QVERIFY(tab->statusText().contains(QStringLiteral("does not use declustering weights")));
        const auto polar = tab->currentObject();
        QVERIFY(polar);
        const RunRecord* rec = app::producing_record(p, *polar);
        QVERIFY(rec);
        QVERIFY(rec->parameters["weight_set"].is_null());
        QCOMPARE(rec->parameters["requested_weight_set"].get<std::string>(), std::string("declus"));
        QVERIFY(tab->compute());   // the same request replaces the same map
        QCOMPARE(p.list(ObjectKind::VariogramMap).size(), std::size_t{1});

        if (!tab->setEngineId(QString::fromLatin1(engines::ids::kGslibVarmap.data())))
            QSKIP("gslib.varmap cannot run here (GSLIB varmap not installed)");
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));
        QCOMPARE(p.list(ObjectKind::VariogramMap).size(), std::size_t{2});   // another engine: a new map
        const auto vm = tab->currentObject();
        QVERIFY(vm && *vm != *polar);
        QCOMPARE(p.get(Ref<VariogramMap>{*vm})->lag_grid.nx, std::int64_t{11});   // 2 * nlags + 1, cells of one lag
        QCOMPARE(app::producing_record(p, *vm)->operation, std::string(engines::ids::kGslibVarmap));
        QVERIFY(tab->statusText().contains(QStringLiteral("cells of one lag")));
        tab->setCurrentObject(*polar);
        QCOMPARE(tab->engineId(), QString::fromLatin1(engines::ids::kPolarGridMap.data()));
    }

    // Services M10: the Studio's indicator cutoff, standardize-sill and bandwidth
    // controls reach the engines, the run record and a re-run; the indicator
    // curve equals the standardized semivariogram of the hand-coded indicator
    // (vw.directional) and gamv's ivtype 9; engines that cannot honour an option refuse.
    void indicatorStandardizedAndBandwidths() {
        MainWindow w;
        w.setInteractive(false);
        QVERIFY(w.importGeoEas(clusterPath()));
        Session* s = w.session();
        Project& p = s->project();
        VariogramStudio* studio = w.variogramStudio();
        QVERIFY(studio->setVariable(QStringLiteral("Primary")));
        ExperimentalTab* tab = studio->experimentalTab();
        child<QDoubleSpinBox>(tab, "lagSpacingSpin")->setValue(5.0);
        child<QSpinBox>(tab, "numLagsSpin")->setValue(6);
        child<QDoubleSpinBox>(tab, "toleranceSpin")->setValue(22.5);
        auto* measure = child<QComboBox>(tab, "measureCombo");
        auto* cutoff = child<QDoubleSpinBox>(tab, "cutoffSpin");
        auto* standardize = child<QCheckBox>(tab, "standardizeSillCheck");
        auto* bandh = child<QDoubleSpinBox>(tab, "bandhSpin");
        QVERIFY(!cutoff->isEnabled());
        const int indicator = measure->findText(QStringLiteral("Indicator"));
        QVERIFY(indicator >= 0);
        measure->setCurrentIndex(indicator);
        QVERIFY(cutoff->isEnabled());
        constexpr double kCut = 2.237;   // cluster.dat has two decimals: no ties at the cutoff
        cutoff->setValue(kCut);
        standardize->setChecked(true);
        bandh->setValue(7.5);   // pairs at |dy| = 8 exist: no ties at the limit (double vs gamv's single precision)

        // gs.polar_grid cannot apply a bandwidth or isill: refused, nothing added.
        QVERIFY(tab->setEngineId(QString::fromLatin1(engines::ids::kPolarGrid.data())));
        QVERIFY(!tab->compute());
        QVERIFY2(tab->statusText().contains(QStringLiteral("not implemented"), Qt::CaseInsensitive) ||
                     tab->statusText().contains(QStringLiteral("standardize")),
                 qPrintable(tab->statusText()));
        QCOMPARE(p.list(ObjectKind::ExperimentalVariogram).size(), std::size_t{0});

        QVERIFY(tab->setEngineId(QString::fromLatin1(engines::ids::kDirectional.data())));
        QVERIFY2(tab->compute(), qPrintable(tab->statusText()));
        const auto vwId = tab->currentObject();
        QVERIFY(vwId);
        const ExperimentalVariogram vwEv = *p.get(Ref<ExperimentalVariogram>{*vwId});
        QCOMPARE(vwEv.curves.size(), std::size_t{1});
        QCOMPARE(vwEv.curves.front().est, Estimator::Indicator);
        QCOMPARE(vwEv.curves.front().cutoff, kCut);
        QVERIFY(vwEv.standardized);
        const RunRecord* rec = app::producing_record(p, *vwId);
        QVERIFY(rec);
        QCOMPARE(rec->parameters["variables"][0]["estimator"].get<int>(), static_cast<int>(Estimator::Indicator));
        QCOMPARE(rec->parameters["variables"][0]["cutoff"].get<double>(), kCut);
        QVERIFY(rec->parameters["standardize_sill"].get<bool>());
        QCOMPARE(rec->parameters["directions"][0]["bandh"].get<double>(), 7.5);

        // Same values as the standardized semivariogram of the hand-coded indicator.
        Dataset coded = *p.get(Ref<Dataset>{*studio->datasetId()});
        Column ind = coded.columns[*coded.column_index("Primary")];
        ind.name = "ind";
        for (double& v : ind.values) v = v <= kCut ? 1.0 : 0.0;
        coded.columns.push_back(ind);
        engines::ExpVarParams ep = *app::exp_var_params_from_json(rec->parameters);
        ep.variables = {engines::VariablePair{"ind", "ind", Estimator::Semivariogram, 0.0}};
        auto direct = s->services().create<engines::IExperimentalEngine>(engines::ids::kDirectional);
        QVERIFY(direct);
        JobContext ctx0;
        auto ref = direct->compute(coded, ep, ctx0);
        QVERIFY2(ref.has_value(), ref ? "" : ref.error().message.c_str());
        const auto& got = vwEv.curves.front().lags;
        QCOMPARE(got.size(), ref->curves.front().lags.size());
        int nonEmpty = 0;
        for (std::size_t k = 0; k < got.size(); ++k) {
            QCOMPARE(got[k].pairs, ref->curves.front().lags[k].pairs);
            if (got[k].pairs == 0) continue;
            ++nonEmpty;
            QVERIFY(std::abs(got[k].value - ref->curves.front().lags[k].value) < 1e-12);
        }
        QVERIFY(nonEmpty >= 4);
        // Without the bandwidth there are more pairs: the control reached the engine.
        ep.directions.front().bandh = 1e21;
        auto wide = direct->compute(coded, ep, ctx0);
        QVERIFY(wide.has_value());
        std::int64_t narrowPairs = 0, widePairs = 0;
        for (std::size_t k = 0; k < got.size(); ++k) {
            narrowPairs += got[k].pairs;
            widePairs += wide->curves.front().lags[k].pairs;
        }
        QVERIFY(widePairs > narrowPairs);

        // Loading the object restores the controls.
        tab->setCurrentObject(std::nullopt);
        measure->setCurrentIndex(0);
        cutoff->setValue(0.0);
        standardize->setChecked(false);
        bandh->setValue(0.0);
        tab->setCurrentObject(*vwId);
        QCOMPARE(measure->currentIndex(), indicator);
        QVERIFY(cutoff->isEnabled());
        QCOMPARE(cutoff->value(), kCut);
        QVERIFY(standardize->isChecked());
        QCOMPARE(bandh->value(), 7.5);

        // A re-run after a data change keeps cutoff, isill and bandwidth.
        const ObjectId ds = *studio->datasetId();
        Dataset edited = *p.get(Ref<Dataset>{ds});
        edited.columns[*edited.column_index("Primary")].values[0] += 10.0;
        QVERIFY(s->execute(replace_object(p, ds, ObjectValue{edited})));
        QVERIFY(p.is_stale(*vwId));
        const app::Executor exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
            if (s->execute(std::move(c))) return {};
            return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
        };
        JobContext ctx1;
        const auto run = app::producing_run(p, *vwId);
        QVERIFY(run);
        const auto r = app::rerun(p, s->services(), *run, exec, ctx1);
        QVERIFY2(r.ok, r.message.c_str());
        QVERIFY(!p.is_stale(*vwId));
        const RunRecord* rec2 = app::producing_record(p, *vwId);
        QCOMPARE(rec2->parameters["variables"][0]["cutoff"].get<double>(), kCut);
        QVERIFY(rec2->parameters["standardize_sill"].get<bool>());
        QCOMPARE(rec2->parameters["directions"][0]["bandh"].get<double>(), 7.5);
        QVERIFY(p.get(Ref<ExperimentalVariogram>{*vwId})->standardized);

        // gamv (ivtype 9, isill 1, bandwh) gives the same curves, also for the
        // standardized semivariogram of Primary.
        if (!tab->setEngineId(QString::fromLatin1(engines::ids::kGslibGamv.data())))
            QSKIP("gslib.gamv cannot run here (GSLIB gamv not installed)");
        auto compare = [&](Estimator est) {
            measure->setCurrentIndex(measure->findText(est == Estimator::Indicator ? QStringLiteral("Indicator")
                                                                                   : QStringLiteral("Variogram")));
            std::vector<ExperimentalVariogram> evs;
            for (const auto engine : {engines::ids::kDirectional, engines::ids::kGslibGamv}) {
                tab->setCurrentObject(std::nullopt);
                if (!tab->setEngineId(QString::fromLatin1(engine.data()))) return false;
                if (!tab->compute()) {
                    qWarning("%s", qPrintable(tab->statusText()));
                    return false;
                }
                evs.push_back(*p.get(Ref<ExperimentalVariogram>{*tab->currentObject()}));
            }
            const auto& a = evs[0].curves.front();
            const auto& b = evs[1].curves.front();
            if (a.est != est || b.est != est || !evs[0].standardized || !evs[1].standardized) return false;
            if (a.head != "Primary" || b.head != "Primary") return false;
            int compared = 0;
            for (const LagBin& lb : b.lags) {
                if (lb.pairs == 0) continue;
                const auto it = std::find_if(a.lags.begin(), a.lags.end(), [&](const LagBin& x) {
                    return std::abs(x.mean_distance - lb.mean_distance) < 1e-3 && x.pairs == lb.pairs;
                });
                if (it == a.lags.end()) {
                    qWarning("gamv lag at %g (%lld pairs) has no vw.directional match", lb.mean_distance,
                             static_cast<long long>(lb.pairs));
                    return false;
                }
                if (std::abs(it->value - lb.value) > 1e-4 * std::max(1.0, std::abs(lb.value))) {
                    qWarning("value %g vs gamv %g at %g", it->value, lb.value, lb.mean_distance);
                    return false;
                }
                ++compared;
            }
            return compared >= 4;
        };
        QVERIFY(compare(Estimator::Indicator));
        QVERIFY(compare(Estimator::Semivariogram));
    }
};

QTEST_MAIN(TestVarioJobs)
#include "test_vario_jobs.moc"
