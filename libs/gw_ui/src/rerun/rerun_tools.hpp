#pragma once
// =============================================================================
//  rerun/rerun_tools.hpp — "Re-run" of stale results (E-G-10, E-D-3)
// =============================================================================
//  install(window) adds
//    * project-tree context-menu entries on STALE objects:
//        Re-run              repeats the run that produced the object
//                            (gw::app::producing_run) with its recorded
//                            parameters on the current revisions of its
//                            inputs and updates the object in place; disabled,
//                            with a tooltip saying why, when the run cannot be
//                            repeated (gw::app::plan_rerun: no producing run,
//                            an input removed, drift kriging, …)
//        Re-run all stale    every stale object's producing run, upstream first
//    * "Re-run all stale" in the Analysis menu (after Postsim…), or in a menu
//      of its own when the Analysis menu is not installed.
//
//  How each kind runs (gw/app/rerun.hpp):
//    native data operations (declustering, normal score, back-transform,
//    cross-validation)   gw::app::rerun_native_operation on the UI thread,
//                        one undo entry (Session::execute)
//    native kriging      krige::NativeKrigeRunner with KrigeRequest::replace
//    native simulation   sim::NativeSimRunner with SimRequest::replace and the
//    / postsim           recorded seed (PostsimRequest::replace)
//    GSLIB               gslib::prepare_rerun (recorded ParameterSet values and
//                        binding sources) and GslibRunner::startPrepared; the
//                        dataset update of programs that write to the dataset
//                        and the import are two undo entries (as for any run)
//  Runs are queued and executed one after the other; a run whose plan is no
//  longer supported when its turn comes is skipped with a message. The queue
//  is dropped when the project is replaced.
// =============================================================================

#include "gw/app/rerun.hpp"
#include "gw/model/ids.hpp"

#include <QObject>
#include <QString>
#include <QStringList>

#include <deque>
#include <memory>
#include <optional>

class QAction;
class QMenu;

namespace gw::ui {
class MainWindow;
class GslibRunner;
}
namespace gw::ui::krige {
class NativeKrigeRunner;
}
namespace gw::ui::sim {
class NativeSimRunner;
}

namespace gw::ui::rerun {

class RerunTools : public QObject {
    Q_OBJECT
public:
    static RerunTools* install(MainWindow* window);
    [[nodiscard]] static RerunTools* of(MainWindow* window);
    ~RerunTools() override;

    [[nodiscard]] QAction* rerunAllAction() const noexcept { return all_act_; }
    // What a re-run of the object would do (or why it cannot).
    [[nodiscard]] app::RerunPlan planFor(ObjectId object) const;

    // Queues the re-run of the object's producing run; false (lastError()) when
    // it cannot be re-run.
    bool rerunObject(ObjectId object);
    // Queues every stale object's producing run that can be re-run, upstream
    // first; returns how many were queued.
    int rerunAllStale();

    [[nodiscard]] bool isBusy() const noexcept { return busy_ || !queue_.empty(); }
    // Processes events until the queue is empty; false on timeout.
    bool waitForIdle(int timeout_ms);
    [[nodiscard]] QString lastError() const { return last_error_; }
    // One line per finished re-run ("Re-run of <op>: …"), most recent last.
    [[nodiscard]] QStringList log() const { return log_; }
    // N-26: drops the queue and aborts a running GSLIB re-run without
    // reporting it. ~MainWindow calls it (by deleting this object) while the
    // Session and the Toolbox still exist; afterwards nothing runs.
    void shutdown();

signals:
    // A queued re-run finished: the run re-run, the new run (if one was
    // recorded) and whether it succeeded.
    void rerunFinished(gw::ObjectId run, std::optional<gw::ObjectId> new_run, bool succeeded);
    void idle();

private:
    explicit RerunTools(MainWindow* window);
    void addTreeEntries(QMenu& menu, ObjectId id, ObjectKind kind);
    void updateAllAction();
    void enqueue(ObjectId run);
    void next();
    bool startOne(ObjectId run);   // true: asynchronous, wait for done()
    void done(ObjectId run, std::optional<ObjectId> new_run, bool ok, const QString& message);
    void reset();

    MainWindow* window_;
    QAction* all_act_ = nullptr;
    QMenu* own_menu_ = nullptr;
    krige::NativeKrigeRunner* krige_ = nullptr;
    sim::NativeSimRunner* sim_ = nullptr;
    std::unique_ptr<GslibRunner> gslib_;
    std::deque<ObjectId> queue_;
    std::optional<ObjectId> current_;
    bool busy_ = false;
    QString last_error_;
    QStringList log_;
};

}  // namespace gw::ui::rerun
