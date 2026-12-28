#pragma once
// =============================================================================
//  sim/sim_runner.hpp — native simulation and postsim runs from the GUI (I3)
// =============================================================================
//  Like krige::NativeKrigeRunner (E-WS12-7), off the UI thread, with the
//  three gw_app simulation steps (gw/app/native_ops.hpp; fix/leftovers item 4):
//
//    start(SimRequest)      UI thread: draws the seed from the Project unless
//                           given; app::snapshot_simulation (inputs, snapshots,
//                           the ISimulator from the session's registry,
//                           parameters / bindings JSON, a staging directory
//                           inside the runs root). No RunRecord yet.
//      compute              a QThread: app::compute_simulation (ISimulator::run
//                           writing <staging>/realizations.gwgrid)
//      commit               UI thread: app::commit_simulation. Success: the
//                           staging directory becomes runs/<id>/, the record is
//                           begun, the GridStack ("<variable> <service> xN")
//                           added through the session's undo stack and the run
//                           finished, in one go. Failure or cancel: the staging
//                           directory is removed and nothing is recorded
//                           (finished() with a null run).
//    startPostsim(request)  estim::postsim on a GridStack → Grid (operation
//                           "native.postsim"); begun at start, as before.
//
//  One job at a time. A project replacement cancels a running job: a
//  simulation leaves nothing behind, a postsim is recorded as Cancelled on the
//  old project.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <string>

class QThread;

namespace gw::ui {
class Session;
}

namespace gw::ui::sim {

inline constexpr const char* kPostsimOperation = "native.postsim";

struct SimRequest {
    ObjectId dataset;                       // Dataset
    std::string variable;                   // column (SimParams::kriging.variable is overwritten)
    std::optional<ObjectId> model;          // VariogramModel (SequentialGaussian)
    std::optional<ObjectId> indicator_models;   // IndicatorModelSet (SequentialIndicator)
    std::optional<ObjectId> transform;      // TransformTable (SGSIM normal scores), optional
    ObjectId grid;                          // GridDef
    std::string service = std::string(engines::ids::kSgsim);   // ISimulator id
    engines::SimParams params;
    bool project_seed = true;               // true: params.seed = Project::next_seed()
    QString output_name;                    // "" = "<variable> <service> ×N"
    // Re-run: the GridStack of an earlier run to update in place (same id and
    // name; one undo entry) instead of adding a new one.
    std::optional<ObjectId> replace;
};

// Postsim outputs (estim::PostsimParams::Output order).
enum class PostsimOutput { EtypeVariance, Probability, Quantile, Interval };

struct PostsimRequest {
    ObjectId stack;                         // GridStack
    PostsimOutput output = PostsimOutput::EtypeVariance;
    double param = 0.0;                     // cutoff / cdf value / probability
    double tmin = -1e21, tmax = 1e21;
    QString output_name;                    // "" = "<stack> E-type" etc.
    std::optional<ObjectId> replace;        // re-run: the Grid to update in place
};

class NativeSimRunner : public QObject {
    Q_OBJECT
public:
    explicit NativeSimRunner(Session* session, QObject* parent = nullptr);
    ~NativeSimRunner() override;

    // Starts a simulation; false (lastError()) when the inputs do not resolve or
    // a run is in progress. The RunRecord is written only when it succeeds.
    bool start(const SimRequest& request);
    // Starts a postsim run; the RunRecord id, or nullopt (lastError()).
    std::optional<ObjectId> startPostsim(const PostsimRequest& request);
    [[nodiscard]] static bool postsimAvailable() noexcept;   // gw_estim built
    void cancel();
    [[nodiscard]] bool isRunning() const noexcept { return thread_ != nullptr; }
    bool waitForFinished(int timeout_ms);

    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString lastError() const { return last_error_; }
    // Fix round B: the simulator's run notes of the last run (shown by the dialog).
    [[nodiscard]] QStringList lastServiceNotes() const { return last_notes_; }

signals:
    void started(gw::ObjectId run);   // null for a simulation (no record yet)
    void progress(double fraction);
    // After the commit. run is null when nothing was recorded (a failed or
    // cancelled simulation, or a project replacement).
    void finished(gw::ObjectId run, bool succeeded);

private:
    struct Job;
    std::optional<ObjectId> launch(std::unique_ptr<Job> job);
    void commit();
    void abandon();

    Session* session_;
    QThread* thread_ = nullptr;
    std::unique_ptr<Job> job_;
    std::optional<ObjectId> last_run_, last_output_;
    QString last_error_;
    QStringList last_notes_;
};

}  // namespace gw::ui::sim
