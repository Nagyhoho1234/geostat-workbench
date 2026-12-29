#pragma once
// =============================================================================
//  krige/ik_runner.hpp — indicator kriging runs from the GUI (D46)
// =============================================================================
//  The three gw_app steps of gw/app/ik_ops.hpp, as NativeKrigeRunner:
//    start()   UI thread: app::snapshot_ik (inputs, engine, parameters,
//              bindings, dependencies)
//    compute   a QThread: app::compute_ik (cancellable)
//    commit    UI thread: begin_run + the Grid added (or replaced) through the
//              session's undo stack + finish_run (app::commit_native)
//  A cancelled compute writes no RunRecord; a failed one is recorded as a
//  Failed run with the engine's message. A project replacement while computing
//  abandons the job (nothing recorded).
// =============================================================================

#include "gw/app/ik_ops.hpp"

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

class QThread;

namespace gw::ui {
class Session;
}

namespace gw::ui::krige {

class IkRunner : public QObject {
    Q_OBJECT
public:
    explicit IkRunner(Session* session, QObject* parent = nullptr);
    ~IkRunner() override;

    // replace: a Grid of an earlier run to update in place (one undo entry).
    bool start(const app::IndicatorKrigeJob& job, std::optional<ObjectId> replace = std::nullopt);
    void cancel();
    [[nodiscard]] bool isRunning() const noexcept { return thread_ != nullptr; }
    bool waitForFinished(int timeout_ms);

    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString lastError() const { return last_error_; }
    [[nodiscard]] QStringList lastServiceNotes() const { return last_notes_; }

signals:
    void started();
    void progress(double fraction);
    // run is null when no record was written (cancelled, or the project was replaced).
    void finished(gw::ObjectId run, bool succeeded);

private:
    struct Job;
    void commit();
    void abandon();

    Session* session_;
    QThread* thread_ = nullptr;
    std::unique_ptr<Job> job_;
    std::optional<ObjectId> last_run_, last_output_;
    QString last_error_;
    QStringList last_notes_;
};

}  // namespace gw::ui::krige
