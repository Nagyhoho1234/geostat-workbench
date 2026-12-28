// Leftovers round: the Krige dialog's runner on gw_app's snapshot / compute /
// commit steps (review M7) and the universal-drift types (M10). QtTest, offscreen.
#include "krige/krige_dialog.hpp"
#include "krige/krige_runner.hpp"

#include "gw/app/rerun.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QComboBox>
#include <QLineEdit>
#include <QtTest>

#include <cmath>

using namespace gw;
using namespace gw::ui;

namespace {

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(std::fmod(i * 7.31, 50.0));
        y.values.push_back(std::fmod(i * 3.17, 50.0));
        v.values.push_back(0.1 * x.values.back() + std::sin(0.2 * y.values.back()));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph() {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 20.0;
    m.structures.push_back(s);
    return m;
}

GridDef grid2d(int n) {
    GridDef g;
    g.nx = n;
    g.ny = n;
    g.nz = 1;
    g.xmn = 0.0;
    g.ymn = 0.0;
    g.xsiz = 50.0 / n;
    g.ysiz = 50.0 / n;
    return g;
}

struct Inputs {
    ObjectId ds, model, small, big;
};

Inputs add_inputs(Session& s) {
    Inputs in;
    in.ds = *s.addObject(ObjectValue{points(300)}, QStringLiteral("pts"));
    in.model = *s.addObject(ObjectValue{sph()}, QStringLiteral("model"));
    in.small = *s.addObject(ObjectValue{grid2d(10)}, QStringLiteral("small"));
    in.big = *s.addObject(ObjectValue{grid2d(400)}, QStringLiteral("big"));
    return in;
}

krige::KrigeRequest request(const Inputs& in, ObjectId grid) {
    krige::KrigeRequest r;
    r.dataset = in.ds;
    r.variable = "v";
    r.model = in.model;
    r.grid = grid;
    r.params.search.radii = {25.0, 25.0, 25.0};
    r.params.search.max_data = 24;
    return r;
}

std::size_t running(const Project& p) {
    std::size_t n = 0;
    for (ObjectId r : p.runs())
        if (p.get(Ref<RunRecord>{r})->state == RunRecord::State::Running) ++n;
    return n;
}

}  // namespace

class TestGuiKrigeSteps : public QObject {
    Q_OBJECT
private slots:
    // M7: no RunRecord exists while the worker computes; the commit writes one finished record.
    void runIsRecordedAfterTheCompute() {
        Session s;
        const Inputs in = add_inputs(s);
        krige::NativeKrigeRunner runner(&s);
        QSignalSpy fin(&runner, &krige::NativeKrigeRunner::finished);
        QVERIFY2(runner.start(request(in, in.small)), qPrintable(runner.lastError()));
        QVERIFY(s.project().runs().empty());   // the commit is queued on this (UI) thread
        QVERIFY(!runner.lastRun());
        QVERIFY(runner.waitForFinished(60000));
        QCOMPARE(fin.count(), 1);
        QVERIFY(fin.at(0).at(1).toBool());
        QVERIFY(runner.lastRun() && runner.lastOutput());
        QCOMPARE(s.project().runs().size(), std::size_t{1});
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*runner.lastRun()});
        QVERIFY(rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->outputs, std::vector<ObjectId>{*runner.lastOutput()});
        QCOMPARE(fin.at(0).at(0).value<ObjectId>(), *runner.lastRun());
        QVERIFY(s.canUndo());   // the Grid went through the session's undo stack
    }

    // M7: a cancelled compute is one finished Cancelled record and adds nothing.
    void cancelLeavesOneFinishedRecord() {
        Session s;
        const Inputs in = add_inputs(s);
        const auto grids = s.project().list(ObjectKind::Grid).size();
        krige::NativeKrigeRunner runner(&s);
        QVERIFY(runner.start(request(in, in.big)));
        runner.cancel();
        QVERIFY(runner.waitForFinished(120000));
        QVERIFY(running(s.project()) == 0);
        QCOMPARE(s.project().runs().size(), std::size_t{1});
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*runner.lastRun()});
        if (rec->state == RunRecord::State::Succeeded) QSKIP("the compute finished before the cancel");
        QVERIFY(rec->state == RunRecord::State::Cancelled);
        QVERIFY(rec->log_tail.find("gw.cancelled") != std::string::npos);
        QVERIFY(!runner.lastOutput());
        QCOMPARE(s.project().list(ObjectKind::Grid).size(), grids);
    }

    // M7: a project replacement while computing records nothing (no run was begun).
    void projectReplacementRecordsNothing() {
        Session s;
        const Inputs in = add_inputs(s);
        krige::NativeKrigeRunner runner(&s);
        QSignalSpy fin(&runner, &krige::NativeKrigeRunner::finished);
        QVERIFY(runner.start(request(in, in.big)));
        QVERIFY(runner.isRunning());
        s.newProject();
        QVERIFY(!runner.isRunning());
        QCOMPARE(fin.count(), 1);
        QVERIFY(fin.at(0).at(0).value<ObjectId>().is_null());
        QCOMPARE(fin.at(0).at(1).toBool(), false);
        QVERIFY(s.project().runs().empty());
        QCoreApplication::processEvents();   // a stale queued commit is a no-op
        QVERIFY(s.project().runs().empty());
    }

    // M10: universal kriging from the dialog, recorded and re-runnable.
    void dialogUniversalDrift() {
        Session s;
        const Inputs in = add_inputs(s);
        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(in.ds));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(in.model));
        QVERIFY(dlg.setGrid(in.small));
        dlg.setKrigingType(engines::KrigeParams::Type::UniversalDrift);
        auto req = dlg.request();
        QVERIFY(req);
        QVERIFY(req->params.type == engines::KrigeParams::Type::UniversalDrift);
        QVERIFY(req->params.drift_terms[0] && req->params.drift_terms[1] && !req->params.drift_terms[3]);
        auto* box = dlg.findChild<QComboBox*>(QStringLiteral("typeBox"));
        QVERIFY(box);
        box->setCurrentIndex(box->count() - 1);   // quadratic
        req = dlg.request();
        QVERIFY(req->params.drift_terms[3] && req->params.drift_terms[4] && req->params.drift_terms[6]);
        QVERIFY(!req->params.drift_terms[2]);
        QSignalSpy fin(&dlg, &krige::KrigeDialog::runFinished);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(!dlg.lastRun());   // written at the end of the run (M7)
        QVERIFY(dlg.waitForFinished(60000));
        QCOMPARE(fin.count(), 1);
        QVERIFY2(fin.at(0).at(1).toBool(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.lastRun());
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QCOMPARE(rec->parameters.at("type").get<std::string>(), std::string("universal"));
        QVERIFY(rec->parameters.at("drift_terms")[6].get<bool>());
        auto job = app::krige_job_from_run(*rec);
        QVERIFY(job);
        QVERIFY(job->params.drift_terms == req->params.drift_terms);
    }

    // M10: trimming limits from the dialog reach the request and the RunRecord (as gwb krige --tmin/--tmax).
    void dialogTrimmingLimits() {
        Session s;
        const Inputs in = add_inputs(s);
        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(in.ds));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(in.model));
        QVERIFY(dlg.setGrid(in.small));
        auto req = dlg.request();
        QVERIFY(req);
        QCOMPARE(req->params.tmin, -1e21);   // empty = no limit
        QCOMPARE(req->params.tmax, 1e21);
        auto* tmax = dlg.findChild<QLineEdit*>(QStringLiteral("tmaxEdit"));
        QVERIFY(tmax);
        tmax->setText(QStringLiteral("abc"));
        QVERIFY(!dlg.trimmingLimits());
        QVERIFY(!dlg.run());
        QVERIFY(dlg.statusText().contains(QStringLiteral("Trimming")));
        dlg.setTrimmingLimits(2.0, 1.0);   // tmin >= tmax
        QVERIFY(!dlg.request());
        dlg.setTrimmingLimits(-0.5, 2.0);
        req = dlg.request();
        QVERIFY(req);
        QCOMPARE(req->params.tmin, -0.5);
        QCOMPARE(req->params.tmax, 2.0);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        QVERIFY(dlg.lastRun());
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QVERIFY(rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->parameters.at("tmin").get<double>(), -0.5);
        QCOMPARE(rec->parameters.at("tmax").get<double>(), 2.0);
        auto job = app::krige_job_from_run(*rec);
        QVERIFY(job);
        QCOMPARE(job->params.tmax, 2.0);
    }

    // Services M10: external drift and locally varying mean from the dialog; the drift
    // source is recorded (binding "drift") and the record re-parses to the same request.
    void dialogExternalDriftAndLvm() {
        Session s;
        const Inputs in = add_inputs(s);
        Grid drift;
        drift.def = grid2d(10);
        drift.band_names = {"drift"};
        drift.bands = {std::vector<double>(100)};
        for (int k = 0; k < 100; ++k) drift.bands[0][static_cast<std::size_t>(k)] = 0.1 * (k % 10) * 5.0 + 1.0;
        const ObjectId did = *s.addObject(ObjectValue{drift}, QStringLiteral("drift grid"));
        krige::KrigeDialog dlg(&s, nullptr);
        QVERIFY(dlg.setDataset(in.ds));
        QVERIFY(dlg.setVariable(QStringLiteral("v")));
        QVERIFY(dlg.setModel(in.model));
        QVERIFY(dlg.setGrid(in.small));
        auto* source = dlg.findChild<QComboBox*>(QStringLiteral("driftSourceBox"));
        QVERIFY(source);
        QVERIFY(!source->isEnabled());   // ordinary kriging: no drift
        dlg.setKrigingType(engines::KrigeParams::Type::ExternalDrift);
        QVERIFY(source->isEnabled());
        QVERIFY(dlg.setDriftSource(did));
        QVERIFY(dlg.setDriftBand(QStringLiteral("drift")));
        QVERIFY(dlg.setDriftDataColumn(QString()));   // sample the drift grid at the data
        dlg.setDriftLinearTrend(true);
        auto req = dlg.request();
        QVERIFY(req);
        QVERIFY(req->params.type == engines::KrigeParams::Type::ExternalDrift);
        QVERIFY(req->drift == std::optional(did));
        QCOMPARE(req->drift_band, std::string("drift"));
        QVERIFY(!req->params.external_drift_variable);
        QVERIFY(req->params.drift_terms[0] && req->params.drift_terms[1]);
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        QVERIFY2(dlg.lastRun() && dlg.lastOutput(), qPrintable(dlg.statusText()));
        const RunRecord* rec = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QVERIFY(rec->state == RunRecord::State::Succeeded);
        QCOMPARE(rec->parameters.at("type").get<std::string>(), std::string("external drift"));
        QCOMPARE(rec->bindings.at("drift").at("role").get<std::string>(), std::string("drift_grid"));
        auto job = app::krige_job_from_run(*rec);
        QVERIFY(job);
        QVERIFY(job->drift == std::optional(did));
        bool on_drift = false;
        for (const auto& d : s.project().dependencies_of(*dlg.lastOutput())) on_drift = on_drift || d.id == did;
        QVERIFY(on_drift);

        // LVM with the data column as the mean at the data.
        dlg.setKrigingType(engines::KrigeParams::Type::NonStationarySimple);
        QVERIFY(dlg.setDriftDataColumn(QStringLiteral("v")));
        req = dlg.request();
        QVERIFY(req);
        QVERIFY(req->params.type == engines::KrigeParams::Type::NonStationarySimple);
        QVERIFY(req->params.external_drift_variable == std::optional<std::string>("v"));
        QVERIFY2(dlg.run(), qPrintable(dlg.statusText()));
        QVERIFY(dlg.waitForFinished(60000));
        rec = s.project().get(Ref<RunRecord>{*dlg.lastRun()});
        QVERIFY2(rec->state == RunRecord::State::Succeeded, qPrintable(dlg.statusText()));
        QCOMPARE(rec->parameters.at("type").get<std::string>(), std::string("non-stationary simple"));
        QCOMPARE(rec->parameters.at("external_drift_variable").get<std::string>(), std::string("v"));
    }
};

QTEST_MAIN(TestGuiKrigeSteps)
#include "test_gui_krige_steps.moc"
