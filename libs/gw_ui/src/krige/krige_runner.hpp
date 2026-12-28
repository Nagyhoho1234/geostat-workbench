#pragma once
// =============================================================================
//  krige/krige_runner.hpp — native estimator runs from the GUI (link 4, WS12)
// =============================================================================
//  Closes E44: an IEstimator (native.krige3d, gs.kriging2d and, fix round B,
//  gslib.kt3d) is run with a RunRecord; the parameters are app::
//  krige_parameters_json (the same as gwb krige), GSLIB services add the .par
//  text and program values (IEstimator::backend_run).
//
//  Review M7: the three steps of gw_app (gw/app/native_ops.hpp), as gwb krige:
//    start()   UI thread: app::snapshot_krige — resolves the dataset, model and
//              grid definition, takes snapshots, creates the estimator from the
//              session's registry, fixes parameters, bindings and dependencies
//    compute   a QThread: app::compute_krige (IEstimator::run, cancellable)
//    commit    UI thread: app::commit_krige — begin_run, the Grid added (or
//              replaced) through the session's undo stack, finish_run with the
//              output, the notes and a summary log tail
//  No RunRecord exists while computing: a failed or cancelled compute is
//  recorded at commit as a finished Failed / Cancelled run.
//
//  A project replacement (Session::projectAboutToBeReplaced) cancels a running
//  job; nothing is recorded (no run was begun on the old project).
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <memory>
#include <optional>
#include <string>

class QThread;

namespace gw::ui {
class Session;
}

namespace gw::ui::krige {

struct KrigeRequest {
    ObjectId dataset;            // Dataset
    std::string variable;        // column
    ObjectId model;              // VariogramModel
    ObjectId grid;               // GridDef
    std::string service = std::string(engines::ids::kKrige3D);   // IEstimator id
    engines::KrigeParams params; // variable is overwritten with `variable`
    QString output_name;         // "" = "<variable> kriged (<service>)"
    // External drift / locally varying mean (services M10): app::KrigeJob::drift / drift_band.
    std::optional<ObjectId> drift;
    std::string drift_band;
    // Re-run (rerun/rerun_tools.hpp): the Grid of an earlier run to update in
    // place (same id and name, new value and dependencies; one undo entry)
    // instead of adding a new one. Ignored when it is no longer a Grid.
    std::optional<ObjectId> replace;
};

class NativeKrigeRunner : public QObject {
    Q_OBJECT
public:
    explicit NativeKrigeRunner(Session* session, QObject* parent = nullptr);
    ~NativeKrigeRunner() override;

    // Starts a run; false (lastError()) when the inputs do not resolve or a run
    // is in progress. The RunRecord is written at the end (lastRun(), finished()).
    bool start(const KrigeRequest& request);
    void cancel();
    [[nodiscard]] bool isRunning() const noexcept { return thread_ != nullptr; }
    // Waits (processing events) until the run is committed; false on timeout.
    bool waitForFinished(int timeout_ms);

    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString lastError() const { return last_error_; }
    // Fix round B: the estimator's run notes of the last run (options it could
    // not honour, conventions); shown by the dialogs.
    [[nodiscard]] QStringList lastServiceNotes() const { return last_notes_; }

signals:
    void started();
    void progress(double fraction);
    // After the commit (output added, finish_run written). run is null when no
    // record was written (the project was replaced while computing).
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
