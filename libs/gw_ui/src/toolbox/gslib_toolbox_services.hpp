#pragma once
// =============================================================================
//  toolbox/gslib_toolbox_services.hpp — the toolbox interfaces (IBinder /
//  IRunner, toolbox_services.hpp) over WS8's gw::gslib::Binder and
//  RunOrchestrator (integration I2)
// =============================================================================
//  GslibBinder
//    * the BindingContext comes from project.active() (BindingContext::
//      from_active), then an optional context hook (sill policy, seed, …);
//    * the schema's Operation (bindings block) is loaded once per program
//      from the schemas directory;
//    * gw::gslib::BoundParameters is copied field by field; each refusal
//      becomes { "<detail code>: <message>", fields }. bind() errors (bad
//      values, unknown program) stay errors.
//  GslibRunner
//    * start(): re-binds the form values with the overridden fields pinned
//      (so the run uses the binder's export plan for exactly what the form
//      shows), RunOrchestrator::prepare (stage + begin_run, UI thread) and
//      returns the RunRecord id; refusals and preparation errors are
//      returned as errors (no RunRecord);
//    * the process runs on a QThread (RunOrchestrator::execute; stdout and
//      stderr are merged by ProcessRunner, so isStderr is always false);
//      console lines are queued to the UI thread as they arrive;
//    * when the process is over, RunOrchestrator::complete runs on the UI
//      thread (check, import, finish_run with exit code and notes) and only
//      then finished(run, state) is emitted. No line follows finished().
//    * cancel() requests cancellation (process-tree kill);
//      abortAndWait() cancels, waits for the thread and completes the run
//      (used before the project is replaced).
// =============================================================================

#include "toolbox/toolbox_services.hpp"

#include "gw/gslib/binder.hpp"
#include "gw/gslib/orchestrator.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

class QThread;

namespace gw::ui {

// E41 / WS8-4: per-program binding options set on the toolbox form
// (ToolboxPanel "Binding options"); applied after BindingContext::from_active
// and before the context hook.
struct BindingOptions {
    gslib::SillPolicy sill_policy = gslib::SillPolicy::Require;
    bool fold_error_nugget = false;
    std::optional<std::int64_t> seed;   // nullopt = the project seed sequence (drawn at run time)
    friend bool operator==(const BindingOptions&, const BindingOptions&) = default;
};

class GslibBinder final : public IBinder {
public:
    using ContextHook = std::function<void(gslib::BindingContext&, const Project&)>;

    // schemas_dir "" = gslib::default_schemas_dir().
    explicit GslibBinder(std::filesystem::path schemas_dir = {});

    [[nodiscard]] Result<BoundParameters> bind(const ProgramSchema& schema, const Project& project,
                                               const QVariantMap& user_values,
                                               const std::set<std::string>& overrides) override;

    // The WS8 bind result for the same arguments (used by GslibRunner).
    [[nodiscard]] Result<gslib::BoundParameters> bindGslib(const ProgramSchema& schema, const Project& project,
                                                           const QVariantMap& user_values,
                                                           const std::set<std::string>& overrides);
    // The operation (schema + bindings) of a program schema; cached.
    [[nodiscard]] Result<gslib::Operation> operation(const ProgramSchema& schema);
    [[nodiscard]] gslib::BindingContext context(const Project& project) const;
    // The context for one program: from_active, then its BindingOptions, then the hook.
    [[nodiscard]] gslib::BindingContext context(const Project& project, const ProgramSchema& schema) const;

    void setBindingOptions(const QString& program, const BindingOptions& options);
    [[nodiscard]] BindingOptions bindingOptions(const QString& program) const;

    void setContextHook(ContextHook hook) { hook_ = std::move(hook); }
    [[nodiscard]] const std::filesystem::path& schemasDir() const noexcept { return schemas_dir_; }

    // Copies a WS8 bind result into the toolbox value type.
    [[nodiscard]] static BoundParameters convert(const gslib::BoundParameters&);

private:
    std::filesystem::path schemas_dir_;
    std::map<std::string, gslib::Operation> ops_;
    std::map<QString, BindingOptions> options_;
    gslib::Binder binder_;
    ContextHook hook_;
};

class GslibRunner final : public IRunner {
    Q_OBJECT
public:
    GslibRunner(GslibBinder& binder, gslib::GslibEnvironment env = {}, QObject* parent = nullptr);
    ~GslibRunner() override;

    [[nodiscard]] Result<ObjectId> start(Project& project, const ProgramSchema& schema, const BoundParameters& bound,
                                         std::optional<ObjectId> parameter_set) override;
    // Re-run (rerun/rerun_tools.hpp): runs an already prepared run (e.g. from
    // gslib::prepare_rerun) like start() does after preparing: process on a
    // QThread, complete() on the UI thread, then finished(run, state).
    [[nodiscard]] Result<ObjectId> startPrepared(Project& project, gslib::PreparedRun prepared);
    void cancel() override;
    [[nodiscard]] bool isRunning() const override { return running_; }

    // Cancels a running process, waits for it and completes the run on the
    // current project (Cancelled). No-op when idle.
    void abortAndWait();
    // Blocks (processing events) until the current run has finished; false on timeout.
    bool waitForFinished(int timeout_ms = 120000);

    [[nodiscard]] const gslib::RunOrchestrator& orchestrator() const noexcept { return orch_; }
    // Result of the last completed run (RunOrchestrator::complete).
    [[nodiscard]] const std::optional<gslib::RunResult>& lastResult() const noexcept { return last_result_; }
    [[nodiscard]] QString lastError() const { return last_error_; }

private:
    void onProcessDone();

    GslibBinder& binder_;
    gslib::RunOrchestrator orch_;
    Project* project_ = nullptr;
    std::unique_ptr<gslib::PreparedRun> prepared_;
    std::shared_ptr<JobContext> job_;
    std::shared_ptr<gslib::ProcessOutcome> outcome_;
    QThread* thread_ = nullptr;
    bool running_ = false;
    std::optional<gslib::RunResult> last_result_;
    QString last_error_;
};

}  // namespace gw::ui
