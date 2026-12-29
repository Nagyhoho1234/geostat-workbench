// Leftovers round (Studio computation follow-up): the reproduction panel computes
// its data variogram on the worker thread (not in run()), with Cancel; the
// engine is the Settings default (services L4). QtTest offscreen, label "ui".
#include "checks/reproduction_panel.hpp"

#include "gw/engines/services.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QtTest>

#include <chrono>
#include <filesystem>
#include <thread>

using namespace gw;
using namespace gw::ui;

namespace {

constexpr const char* kSlowId = "test.slow_repro";

// Polls the JobContext; would run 30 s.
class SlowEngine final : public engines::IExperimentalEngine {
public:
    std::string_view id() const override { return kSlowId; }
    Result<ExperimentalVariogram> compute(const Dataset&, const engines::ExpVarParams&, JobContext& ctx) override {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 30000) {
            if (ctx.is_cancelled()) return make_error(ErrorCode::Cancelled, "cancelled");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return make_error(ErrorCode::InvalidArgument, "not cancelled");
    }
};

GridDef grid2d(std::int64_t n) {
    GridDef g;
    g.nx = n;
    g.ny = n;
    g.nz = 1;
    g.xmn = g.ymn = g.zmn = 0.5;
    return g;
}

// nreal realizations of a smooth field; samples of realization 0 every 3rd node.
bool make_inputs(Session& s, ObjectId* stack, ObjectId* data) {
    const GridDef g = grid2d(30);
    const auto path = std::filesystem::path(GW_TEST_WORK_DIR) / "repro_cancel.gwgrid";
    std::filesystem::create_directories(path.parent_path());
    std::filesystem::remove(path);
    auto st = GridStack::create(g, 4, path);
    if (!st) return false;
    for (std::int64_t r = 0; r < 4; ++r) {
        std::vector<float> f(static_cast<std::size_t>(g.nx * g.ny));
        for (std::int64_t iy = 0; iy < g.ny; ++iy)
            for (std::int64_t ix = 0; ix < g.nx; ++ix)
                f[static_cast<std::size_t>(iy * g.nx + ix)] =
                    static_cast<float>(10.0 + std::sin(0.3 * ix + r) + std::cos(0.2 * iy));
        if (!st->write(r, f)) return false;
    }
    auto v = st->read(0);
    Dataset ds;
    ds.name = "samples";
    Column x{"X", {}}, y{"Y", {}}, z{"value", {}};
    for (std::int64_t iy = 0; iy < g.ny; iy += 3)
        for (std::int64_t ix = 0; ix < g.nx; ix += 3) {
            x.values.push_back(g.xmn + ix);
            y.values.push_back(g.ymn + iy);
            z.values.push_back((*v)[static_cast<std::size_t>(g.index(ix, iy))]);
        }
    ds.columns = {x, y, z};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    auto sid = s.addObject(ObjectValue{*st}, QStringLiteral("sim"));
    auto did = s.addObject(ObjectValue{ds}, QStringLiteral("samples"));
    if (!sid || !did) return false;
    *stack = *sid;
    *data = *did;
    return true;
}

}  // namespace

class TestReproCancel : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("GeostatWorkbenchTest"));
        QCoreApplication::setApplicationName(QStringLiteral("ReproCancelTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        const QString d = QStringLiteral(GW_TEST_WORK_DIR "/repro_cancel/settings");
        QDir(d).removeRecursively();
        QDir().mkpath(d);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, d);
    }

    // run() returns at once; the data variogram runs on the worker while the UI
    // thread processes events; Cancel stops it and nothing is added.
    void dataVariogramOnWorkerCancels() {
        Session s;
        auto& reg = const_cast<engines::ServiceRegistry&>(s.services());   // the registry object is not const
        engines::ServiceInfo info;
        info.id = kSlowId;
        info.kind = engines::ServiceKind::ExperimentalEngine;
        info.title = kSlowId;
        QVERIFY(reg.add(info, [] { return std::unique_ptr<engines::IService>(std::make_unique<SlowEngine>()); }));
        AppSettings::setDefaultEngine(QString::fromLatin1(kSlowId));
        ObjectId sid, did;
        QVERIFY(make_inputs(s, &sid, &did));
        checks::ReproductionPanel panel(&s);
        QVERIFY(panel.setStack(sid));
        QVERIFY(panel.setDataset(did));
        QVERIFY(panel.setVariable(QStringLiteral("value")));
        QVERIFY(panel.setDataVariogram(std::nullopt));   // computed along the grid axes
        panel.setLags(4);
        auto* cancel = panel.findChild<QPushButton*>(QStringLiteral("cancelButton"));
        QVERIFY(cancel && !cancel->isEnabled());

        QElapsedTimer t;
        t.start();
        QVERIFY2(panel.run(), qPrintable(panel.statusText()));
        QVERIFY(t.elapsed() < 2000);   // the 30 s engine did not run in run()
        QVERIFY(panel.isRunning());
        QVERIFY(cancel->isEnabled());
        QVERIFY(!panel.runButton()->isEnabled());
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
        QTRY_VERIFY2_WITH_TIMEOUT(ticks >= 10, qPrintable(QString::number(ticks)), 5000);
        QVERIFY(panel.isRunning());

        QSignalSpy done(&panel, &checks::ReproductionPanel::checkFinished);
        cancel->click();
        QVERIFY(panel.waitForFinished(10000));
        QVERIFY(t.elapsed() < 15000);
        QCOMPARE(done.count(), 1);
        QCOMPARE(done.at(0).at(1).toBool(), false);
        QVERIFY(panel.statusText().contains(QStringLiteral("Cancelled")));
        QVERIFY(s.project().list(ObjectKind::ReproductionCheck).empty());
        QVERIFY(panel.runButton()->isEnabled());
        QVERIFY(!cancel->isEnabled());

        // The default engine back to vw.directional: the check completes on the worker.
        AppSettings::setDefaultEngine(QString::fromLatin1(engines::ids::kDirectional.data()));
        QVERIFY(panel.run());
        QVERIFY(panel.waitForFinished(60000));
        QVERIFY2(panel.currentCheck(), qPrintable(panel.statusText()));
        QVERIFY(panel.statusText().contains(QStringLiteral("data variogram: vw.directional")));
        const auto* chk = s.project().get(Ref<ReproductionCheck>{*panel.currentCheck()});
        QVERIFY(chk && chk->data_variogram.curves.size() == 2);   // x and y steps
    }
};

QTEST_MAIN(TestReproCancel)
#include "test_repro_cancel.moc"
