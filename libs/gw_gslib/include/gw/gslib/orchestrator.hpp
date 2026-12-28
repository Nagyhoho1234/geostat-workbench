#pragma once
// =============================================================================
//  gw/gslib/orchestrator.hpp — runs a bound GSLIB program and imports its
//  outputs into the project (docs/plan.md §2.4, FUSION_PLAN §3.3 run rules)
// =============================================================================
//  stage   a short temporary run directory (<temp>/gwr/<8 hex>); the GeoEAS
//          data export (origin shift applied), the .trn export, copies of
//          other input files under bare names, and the .par file. Every file
//          name in the .par is a bare name of at most 40 characters (GSLIB
//          reads character*40), resolved against the run directory.
//  run     WinGslib ProcessRunner: argv or stdin per schema.invocation,
//          OMP_NUM_THREADS set explicitly, cancellation through JobContext
//          (process-tree kill), optional timeout. Console lines go to a sink.
//  check   a run SUCCEEDS when every declared output whose "when" holds exists
//          and parses — never by exit code (GSLIB stops with exit code 0 on
//          errors). Programs without declared outputs succeed when the
//          console shows no "ERROR".
//  import  importers.hpp per output kind; results are added to the project
//          with dependencies on the bound sources (at the revisions bound),
//          and the stage is copied to the run's work directory runs/<id>/.
//  record  a RunRecord: Running before the process starts, then Succeeded /
//          Failed / Cancelled with outputs and the console tail.
// =============================================================================

#include "gw/gslib/binder.hpp"
#include "gw/gslib/operation.hpp"
#include "gw/model/project.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::gslib {

// Detail codes.
inline constexpr std::string_view kNoExecutable = "gw.gslib.no_executable";   // executable not found
inline constexpr std::string_view kStageFailed = "gw.gslib.stage";            // run directory / file writing
inline constexpr std::string_view kPathTooLong = "gw.gslib.path_too_long";    // a .par path > 40 characters
inline constexpr std::string_view kNativeOperation = "gw.gslib.native_operation";

struct GslibEnvironment {
    std::filesystem::path bin_dir;              // GSLIB executables ("" = default_gslib_bin_dir())
    std::filesystem::path stage_root;           // short temp root ("" = <temp>/gwr)
    int omp_threads = 1;                        // OMP_NUM_THREADS for the child
    std::chrono::milliseconds timeout{0};       // 0 = none; a timed-out run is Failed
    bool keep_stage = false;                    // keep the temp directory (debugging)
    std::string backend_version;                // "" = from <bin_dir>/gslib_build.json

    [[nodiscard]] std::filesystem::path resolved_bin_dir() const;
    [[nodiscard]] std::filesystem::path executable(std::string_view name) const;   // "<bin>/<name>[.exe]"
    [[nodiscard]] std::string version_string() const;
};

// ---- process layer (no project) ----------------------------------------------------------
struct ProcessOutcome {
    int exit_code = 0;
    bool started = false;
    bool cancelled = false;
    bool timed_out = false;
    std::string start_error;
    std::vector<std::string> console;
};
using LineSink = std::function<void(std::string_view)>;

// QEventLoop/QProcess need a QCoreApplication; creates one (process lifetime)
// when none exists. Call from the main thread.
void ensure_qt_application();

// Creates <stage_root>/<8 hex> (short path).
[[nodiscard]] Result<std::filesystem::path> make_stage_dir(const GslibEnvironment&);

// Runs 'exe' in 'cwd' with the .par named 'par_name' (bare name), by argv or stdin.
[[nodiscard]] Result<ProcessOutcome> run_process(const std::filesystem::path& exe, InvocationMode mode,
                                                 const std::string& par_name, const std::filesystem::path& cwd,
                                                 const GslibEnvironment&, JobContext&, const LineSink& = {});

// Stages and runs a bound operation without a project (GslibGamv engine,
// tools): returns the stage directory holding the outputs; the caller parses
// and removes it. Input files are written from 'files' (bare name → content
// writer) before the .par.
struct StagedFile {
    std::string name;
    std::function<Result<void>(const std::filesystem::path&)> write;
};
struct StandaloneRun {
    std::filesystem::path dir;
    ProcessOutcome outcome;
    nlohmann::json values;    // final values (seed drawn, names shortened)
    std::string par_text;
};
[[nodiscard]] Result<StandaloneRun> run_standalone(const Operation&, nlohmann::json values,
                                                   const std::vector<StagedFile>& files, const GslibEnvironment&,
                                                   JobContext&, const LineSink& = {});

// ---- project layer ---------------------------------------------------------------------------
struct RunResult {
    ObjectId run;                              // the RunRecord
    RunRecord::State state = RunRecord::State::Failed;
    std::vector<ObjectId> outputs;             // created / modified objects
    std::string message;                       // failure reason ("" on success)
    int exit_code = 0;
    std::filesystem::path workdir;             // absolute runs/<id>/
    std::vector<std::string> console;          // full console output
};

// contracts-v3: a run staged and recorded (Running) by RunOrchestrator::prepare,
// waiting for execute() and complete(). Move-only; the destructor removes the
// stage directory unless GslibEnvironment::keep_stage.
struct PreparedRun {
    ObjectId run;                              // the RunRecord (state Running)
    Operation op;
    BoundParameters bound;
    nlohmann::json values;                     // final values as written to the .par
    std::filesystem::path exe;
    std::filesystem::path stage;               // short temp directory (cwd of the process)
    std::filesystem::path workdir;             // absolute runs/<id>/
    std::string par_name;
    std::vector<std::string> exported_names;   // column names of the data export
    std::optional<ObjectId> dataset;           // bound dataset (points outputs)
    bool keep_stage = false;
    // Re-run (gw/gslib/rerun.hpp): outputs of an earlier run that complete()
    // updates in place instead of adding new objects, matched by kind in order
    // (they keep id and name, so their dependents see a revision bump). Dataset
    // outputs: the weight set named by the replaced DeclusterResult and columns
    // of the same name are overwritten, a replaced transform table keeps its
    // place in Dataset::transforms. Empty = add new objects (the default).
    std::vector<ObjectId> replace_outputs;

    PreparedRun() = default;
    PreparedRun(const PreparedRun&) = delete;
    PreparedRun& operator=(const PreparedRun&) = delete;
    PreparedRun(PreparedRun&&) noexcept;
    PreparedRun& operator=(PreparedRun&&) noexcept;
    ~PreparedRun();
};

class RunOrchestrator {
public:
    explicit RunOrchestrator(GslibEnvironment env = {});

    void set_output_sink(LineSink sink) { sink_ = std::move(sink); }
    [[nodiscard]] const GslibEnvironment& environment() const noexcept { return env_; }

    // Synchronous: stage, run, check, import, record. Errors (no RunRecord written):
    // a refusal in 'bound' (detail = the refusal's code), a native operation, a
    // missing executable, staging failures. Process-level failures are not errors:
    // they return a RunResult with state Failed / Cancelled and a RunRecord.
    // = prepare + execute (with the output sink) + complete.
    [[nodiscard]] Result<RunResult> run(Project&, const Operation&, const BoundParameters&, JobContext&,
                                        std::optional<ObjectId> parameter_set = std::nullopt);

    // ---- contracts-v3: the same in three phases (UI keeps responsive) ----
    // UI thread: preconditions, seed, stage (data/.trn export, .par), begin_run.
    // Errors as for run(); no RunRecord is written on error.
    [[nodiscard]] Result<PreparedRun> prepare(Project&, const Operation&, const BoundParameters&,
                                              std::optional<ObjectId> parameter_set = std::nullopt) const;
    // Any thread (a QThread: the process runs in a local event loop). Never
    // touches the project. Console lines go to 'sink' (stdout and stderr are
    // merged by ProcessRunner).
    [[nodiscard]] ProcessOutcome execute(const PreparedRun&, JobContext&, const LineSink& sink = {}) const;
    // UI thread: check outputs, import, copy the stage to runs/<id>/ and
    // finish_run (state, outputs, console tail, exit code, run notes).
    [[nodiscard]] Result<RunResult> complete(Project&, PreparedRun&&, ProcessOutcome) const;

private:
    GslibEnvironment env_;
    LineSink sink_;
};

}  // namespace gw::gslib
