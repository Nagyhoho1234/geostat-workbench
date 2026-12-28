#pragma once
// =============================================================================
//  sim/sim_runner.hpp — native simulation and postsim runs from the GUI (I3)
// =============================================================================
//  Like krige::NativeKrigeRunner (E-WS12-7), off the UI thread:
//
//    start(SimRequest)      UI thread: resolves dataset, model (SGSIM) or
//                           indicator model set (SISIM), optional transform
//                           table and grid definition; takes snapshots;
//                           draws the seed from Project::next_seed() unless
//                           given; creates the ISimulator from the session's
//                           registry; Project::begin_run (operation = service
//                           id, backend native, parameters / bindings JSON,
//                           seeds, workdir runs/<id>)
//      compute              a QThread: ISimulator::run writing the stack to
//                           <runs_root>/<run id>/realizations.gwgrid
//      commit               UI thread: adds the GridStack ("<variable>
//                           <service> ×N") depending on its inputs, and
//                           finish_run(RunCompletion) with the simulator's
//                           run_notes() (contracts-v4)
//    startPostsim(request)  the same for estim::postsim on a GridStack → Grid
//                           (operation "native.postsim")
//
//  One job at a time. A project replacement cancels a running job and records
//  it as Cancelled on the old project.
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

    // Starts a run; the RunRecord id, or nullopt (lastError()).
    std::optional<ObjectId> start(const SimRequest& request);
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
    void started(gw::ObjectId run);
    void progress(double fraction);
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
