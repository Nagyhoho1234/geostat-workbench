#pragma once
// =============================================================================
//  vario/vario_runner.hpp — Variogram Studio jobs off the UI thread (E-WS9-2)
// =============================================================================
//  Review services M5: Studio computations (experimental engines, map engines,
//  fitters, incl. gslib.gamv / gslib.varmap whose process loop now runs on the
//  worker) run on a QThread with a cancellable JobContext, one job at a time per
//  Studio. The UI thread keeps processing events; the tabs disable their
//  Compute / Auto-fit buttons and the Studio shows a busy bar and Cancel.
//
//    start()    UI thread: `work` runs on the worker (it must not touch the
//               Project; gw::app::VarioJob::compute), `done` runs afterwards on
//               the UI thread (commit through Session commands).
//    cancel()   JobContext::request_cancel. Services poll it; one that does not
//               finishes and `done(cancelled = true)` discards its result.
//    Session::projectAboutToBeReplaced cancels a running job, waits for the
//    worker and calls `done(cancelled = true)` while the old project is current.
//    The runner's destructor (Studio closed) cancels and waits; `done` is not
//    called then, nor when its context object is gone.
// =============================================================================

#include "gw/app/vario_ops.hpp"

#include "gs/core/job.hpp"

#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QThread;

namespace gw::ui {
class Session;
}

namespace gw::ui::vario {

class StudioRunner : public QObject {
    Q_OBJECT
public:
    using Work = std::function<void(gs::core::JobContext&)>;
    using Done = std::function<void(bool cancelled)>;

    explicit StudioRunner(Session* session, QObject* parent = nullptr);
    ~StudioRunner() override;

    // False when a job is running. `context`: `done` is skipped once it is deleted.
    bool start(const QString& what, QObject* context, Work work, Done done);
    void cancel();
    [[nodiscard]] bool isRunning() const noexcept { return thread_ != nullptr; }
    [[nodiscard]] QString what() const;
    // Processes events until the running job is committed; false on timeout.
    bool waitForFinished(int timeout_ms);

signals:
    void busyChanged(bool busy);
    void progress(double fraction);   // 0..1 from JobContext::report_progress
    void finished();                  // after `done`

private:
    struct Job;
    void finish(quint64 serial);

    Session* session_;
    QThread* thread_ = nullptr;
    std::unique_ptr<Job> job_;
    quint64 serial_ = 0;
};

// What a Studio job ended with (UI thread).
struct VarioOutcome {
    bool cancelled = false;
    std::optional<Error> error;            // compute() or finish() failed (not set when cancelled)
    app::NativeRun run;                    // commit_native: RunRecord + one undo entry (on success)
    std::vector<std::string> notes;        // the run notes (service notes, dropped weights)
};

// Runs job->compute on the runner's worker; then, on the UI thread, job->finish
// and app::commit_native through Session::execute. Cancelled and failed
// computations are not recorded (as Studio failures were not before E-WS9-2).
bool startVarioJob(StudioRunner* runner, Session* session, const QString& what, QObject* context,
                   std::unique_ptr<app::VarioJob> job, std::function<void(const VarioOutcome&)> done);

}  // namespace gw::ui::vario
