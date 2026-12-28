#pragma once
// =============================================================================
//  gw/app/native_ops.hpp — native data operations as undoable commands (wave 4)
// =============================================================================
//  Shared by the GUI dialogs (gw_ui src/data/) and `gwb`. Each prepare_*
//  function runs a registered service on the calling thread and returns ONE
//  command (a single undo entry) plus what the run record needs; nothing is
//  written until the caller executes it. commit_native() wraps the execution
//  in a RunRecord (backend native, operation = the service id).
//
//    prepare_grid_def        GridDef object                     ("native.griddef")
//    prepare_declustering    WeightSet on the dataset + DeclusterResult
//                            (vw.declus.cell / vw.declus.polygon)
//    prepare_normal_score    score column on the dataset + TransformTable
//                            referenced by the dataset (vw.nscore)
//    prepare_back_transform  Grid band(s) back-transformed with a TransformTable
//                            (vw.nscore back-transform, GSLIB backtr semantics)
//    prepare_krige           Grid from an IEstimator (native.krige3d, gs.kriging2d);
//                            the std-dev convention is written to the notes (E-D-2)
//    prepare_cross_validation CrossValidation from IEstimator::cross_validate
//    prepare_interpolation   Grid from an IInterpolator (gs.idw, gs.rbf, …; E-G-10)
//
//  Objects added after a dataset update depend on the dataset's NEW revision
//  (the command builds them after the update executes; redo reuses it), so
//  they are not stale right away.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include "gs/core/command.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gw::app {

struct NativeResult {
    std::unique_ptr<gs::core::ICommand> command;   // one undo entry
    std::vector<ObjectId> outputs;                  // objects added or updated by the command
    nlohmann::json parameters = nlohmann::json::object();
    nlohmann::json bindings = nlohmann::json::object();
    std::vector<std::string> notes;                 // run notes (conventions, service notes)
    std::string summary;                            // RunRecord::log_tail
    // Fix round B: the external program run behind a GSLIB service (par text, values).
    std::optional<engines::BackendRun> backend;
};

// Re-run (gw/app/rerun.hpp): objects of an earlier run that a prepare_*
// function updates in place (replace_object: same id and name, new value and
// dependencies) instead of adding new objects; matched by kind. Declustering
// overwrites the weight set the replaced DeclusterResult names; normal score
// overwrites `column` (when the dataset has it) and keeps the replaced table's
// place in Dataset::transforms. Empty = add new objects.
struct ReplaceSpec {
    std::vector<ObjectId> outputs;
    std::string column;   // normal score: the score column to overwrite
    [[nodiscard]] std::optional<ObjectId> find(const Project&, ObjectKind) const;
};

// Executes a command on the caller's undo stack (Project::execute or gw::ui::Session::execute).
using Executor = std::function<Result<void>(std::unique_ptr<gs::core::ICommand>)>;

// Runs `first`, then the commands `then` builds (once, after the first execution;
// redo re-executes the same commands). One undo entry.
[[nodiscard]] std::unique_ptr<gs::core::ICommand> make_sequence_command(
    std::string label, std::unique_ptr<gs::core::ICommand> first,
    std::function<std::vector<std::unique_ptr<gs::core::ICommand>>()> then);

[[nodiscard]] Result<NativeResult> prepare_grid_def(Project&, const GridDef&, std::string name,
                                                    std::vector<Dependency> dependencies = {},
                                                    const ReplaceSpec& replace = {});

[[nodiscard]] Result<NativeResult> prepare_declustering(Project&, const engines::ServiceRegistry&,
                                                        std::string_view service, ObjectId dataset,
                                                        const engines::DeclusParams&, JobContext&,
                                                        const ReplaceSpec& replace = {});

[[nodiscard]] Result<NativeResult> prepare_normal_score(Project&, const engines::ServiceRegistry&,
                                                        std::string_view service, ObjectId dataset,
                                                        const engines::NscoreParams&, JobContext&,
                                                        const ReplaceSpec& replace = {});

// bands: names of the grid's bands to back-transform; empty = the first band.
[[nodiscard]] Result<NativeResult> prepare_back_transform(Project&, const engines::ServiceRegistry&,
                                                          std::string_view service, ObjectId table, ObjectId grid,
                                                          const std::vector<std::string>& bands, JobContext&,
                                                          std::string output_name = {},
                                                          const ReplaceSpec& replace = {});

struct KrigeJob {
    ObjectId dataset, model, grid;
    std::string variable;
    std::string service = std::string(engines::ids::kKrige3D);
    engines::KrigeParams params;   // variable is overwritten with `variable`
    std::string output_name;       // "" = "<variable> kriged (<service>)"
    // External drift / locally varying mean (params.type ExternalDrift / NonStationarySimple,
    // services M10): the values at the target nodes come from `drift`, a Grid (band
    // `drift_band`; "" = band "drift", else the first) or a Dataset whose rows are the
    // grid nodes in GSLIB order (column `drift_band`, required). The snapshot copies it
    // into params.drift_grid. The values at the data: params.external_drift_variable (a
    // column of `dataset`), else the drift grid sampled at the data (containing cell).
    // Recorded as binding "drift" (a dependency of the result, re-read on re-run).
    std::optional<ObjectId> drift;
    std::string drift_band;
};
// True for the kriging types that read an external drift / local mean (KED, LVM).
[[nodiscard]] bool needs_drift_input(engines::KrigeParams::Type) noexcept;
// "ok", "sk", "kt", "ked", "lvm" (CLI spelling) <-> KrigeParams::Type.
[[nodiscard]] const char* krige_type_cli_name(engines::KrigeParams::Type) noexcept;
[[nodiscard]] std::optional<engines::KrigeParams::Type> parse_krige_type(std::string_view);
// The run note describing KrigeParams::variance_includes_error_nugget (E-D-2).
[[nodiscard]] std::string stddev_convention_note(const engines::KrigeParams&, const VariogramModel&);
// KrigeParams::block_rule (findings V-F8): "gauss-legendre" / "surfer" (CLI and RunRecord spelling).
[[nodiscard]] const char* block_rule_name(engines::KrigeParams::BlockRule);
[[nodiscard]] std::optional<engines::KrigeParams::BlockRule> parse_block_rule(std::string_view);
// True when gs.kriging2d would krige blocks (x or y discretisation above 1).
[[nodiscard]] bool is_block_kriging(const engines::KrigeParams&);
// The run note naming the block rule; "" for point kriging. Services other than
// gs.kriging2d ignore the rule: a Surfer choice there is reported as ignored.
[[nodiscard]] std::string block_rule_note(const engines::KrigeParams&, std::string_view service);
// Search radii not given (<= 0) → practical ranges of the model's longest bounded
// structure; angles from it unless keep_angles. One rule for every caller:
// forwards to engines::fill_search_from_model (gw/engines/search.hpp). Returns a
// note when the model has no bounded structure.
std::string fill_search_from_model(engines::SearchParams&, const VariogramModel&, bool keep_angles = false);
// Fix round B: the Project is the single source of the modelling settings
// (gw/model/settings.hpp). These copy them into a request: std-dev convention
// and fold error nugget (kriging), plus the sill policy (simulation).
void apply_project_settings(const Project&, engines::KrigeParams&);
void apply_project_settings(const Project&, engines::SimParams&);
// True for services whose runs are GSLIB program runs (RunRecord backend gslib).
[[nodiscard]] bool is_gslib_service(std::string_view service) noexcept;
// True when 'service' can run here: registered, and for gslib.* services the
// program's executable exists in the default GSLIB bin dir (fix round B: the
// dialogs disable an engine that cannot run instead of failing at Run).
[[nodiscard]] bool service_runnable(const engines::ServiceRegistry& reg, std::string_view service);
// Notes on request options the service does not use: "fold error nugget" with a
// native estimator (it models the error nugget exactly). "" when none.
[[nodiscard]] std::string request_option_note(const engines::KrigeParams&, const VariogramModel&,
                                              std::string_view service);
// Review UI H1: the dataset parts an estimation / simulation reads (coordinates,
// the variable, the external-drift column, the simulation weight set), as part
// dependencies (gw::dataset_dependencies).
[[nodiscard]] std::vector<Dependency> krige_dataset_dependencies(const Project&, ObjectId dataset,
                                                                 const std::string& variable,
                                                                 const engines::KrigeParams&);
[[nodiscard]] std::vector<Dependency> simulation_dataset_dependencies(const Project&, ObjectId dataset,
                                                                      const std::string& variable,
                                                                      const engines::SimParams&);
[[nodiscard]] nlohmann::json krige_parameters_json(const KrigeJob&);

// ---- kriging in three steps (review M7) -----------------------------------------------
//   snapshot_krige  UI thread: resolves the inputs, takes snapshots, creates the
//                   estimator and fixes parameters, bindings and dependencies at
//                   the inputs' current revisions. Writes nothing.
//   compute_krige   any thread: IEstimator::run / cross_validate on the snapshots,
//                   cancellable through the JobContext; never touches the Project.
//   commit_krige    UI thread: begin_run + the add/replace command + finish_run in
//                   one go (commit_native). A failed or cancelled compute is
//                   recorded as a finished Failed / Cancelled run with the
//                   service's notes and backend run; no run is begun before the
//                   compute is over, so none is left half-begun.
// The GUI runner (krige::NativeKrigeRunner) and gwb krige call these steps;
// prepare_krige / prepare_cross_validation run snapshot + compute + finish_krige
// on the calling thread (re-run).
struct KrigeSnapshot {
    KrigeJob job;                       // params.variable = job.variable
    bool cross_validation = false;
    std::shared_ptr<const Dataset> data;
    std::shared_ptr<const VariogramModel> model;
    std::shared_ptr<const GridDef> grid;   // null only for a cross-validation without a grid
    std::shared_ptr<const Grid> drift;     // KED / LVM: one band "drift" (also in job.params.drift_grid)
    std::shared_ptr<engines::IEstimator> estimator;
    nlohmann::json parameters = nlohmann::json::object();   // RunRecord parameters / bindings
    nlohmann::json bindings = nlohmann::json::object();
    std::vector<Dependency> dependencies;                   // of the output
};
struct KrigeOutput {
    // Grid or CrossValidation, or the service's error.
    Result<ObjectValue> value = gs::core::make_error(ErrorCode::InvalidArgument, "not computed");
    std::vector<std::string> service_notes;   // IEstimator::run_notes()
    std::optional<engines::BackendRun> backend;
    double seconds = 0.0;
};
[[nodiscard]] Result<KrigeSnapshot> snapshot_krige(const Project&, const engines::ServiceRegistry&, const KrigeJob&,
                                                   bool cross_validation = false);
[[nodiscard]] KrigeOutput compute_krige(const KrigeSnapshot&, JobContext&);
// The NativeResult of a successful compute (the compute's error otherwise).
[[nodiscard]] Result<NativeResult> finish_krige(Project&, const KrigeSnapshot&, KrigeOutput,
                                                const ReplaceSpec& replace = {});
[[nodiscard]] Result<NativeResult> prepare_krige(Project&, const engines::ServiceRegistry&, const KrigeJob&,
                                                 JobContext&, const ReplaceSpec& replace = {});
// grid: optional, passed to IEstimator::cross_validate (search order of kt3d / native.krige3d).
[[nodiscard]] Result<NativeResult> prepare_cross_validation(Project&, const engines::ServiceRegistry&,
                                                            const KrigeJob&, JobContext&,
                                                            const ReplaceSpec& replace = {});

// ---- deterministic gridding (leftovers round, E-G-10: IInterpolator) ---------------------
struct InterpolateJob {
    ObjectId dataset, grid;
    std::string variable;
    std::string service = std::string(engines::ids::kGsIdw);
    engines::InterpParams params;  // variable is overwritten with `variable`
    std::string output_name;       // "" = "<variable> gridded (<service>)"
};
// True for the registered-or-not interpolator ids (engines::ids::kGs*: gs.idw, gs.rbf, …).
[[nodiscard]] bool is_interpolation_service(std::string_view service) noexcept;
// RunRecord parameters: service, variable, tmin, tmax, options (resolved: every key).
[[nodiscard]] nlohmann::json interpolation_parameters_json(const InterpolateJob&);
// A Grid (band "estimate") from IInterpolator::run, depending on the dataset's
// coordinates + variable and on the grid definition; the run notes are the service's.
[[nodiscard]] Result<NativeResult> prepare_interpolation(Project&, const engines::ServiceRegistry&,
                                                         const InterpolateJob&, JobContext&,
                                                         const ReplaceSpec& replace = {});

// ---- simulation (fix round B: one request for native.* and gslib.*) ---------------------
struct SimJob {
    ObjectId dataset, grid;
    std::optional<ObjectId> model, indicator_models, transform;
    std::string variable;
    std::string service = std::string(engines::ids::kSgsim);
    engines::SimParams params;   // kriging.variable is overwritten with `variable`
    std::string output_name;     // "" = "<variable> <service> xN"
};
// RunRecord parameters of a simulation (the GUI's NativeSimRunner, gwb simulate and
// re-run write and read the same keys; app::sim_job_from_run parses them).
[[nodiscard]] nlohmann::json sim_parameters_json(const SimJob&);
// RunRecord bindings of a simulation.
[[nodiscard]] nlohmann::json sim_bindings_json(const Project&, const SimJob&);
[[nodiscard]] std::vector<Dependency> sim_dependencies(const Project&, const SimJob&);

struct NativeRun {
    std::optional<ObjectId> run;
    bool ok = false;
    std::vector<ObjectId> outputs;
    std::string message;
};
// begin_run (operation, backend native, parameters, bindings) → executes the
// prepared command with `exec` → finish_run with outputs and notes. A failed
// preparation is recorded as a Failed run (parameters/bindings as given).
NativeRun commit_native(Project&, std::string operation, Result<NativeResult> prepared, const Executor& exec,
                        nlohmann::json fallback_parameters = nlohmann::json::object());
// Review M7: the commit step of the three kriging steps above (UI thread).
NativeRun commit_krige(Project&, const KrigeSnapshot&, KrigeOutput, const Executor& exec,
                       const ReplaceSpec& replace = {});

// ---- simulation in three steps (fix/leftovers item 4: recorded only on success) ----------
// One path for native.* and gslib.* simulators and every caller (the GUI's
// NativeSimRunner, gwb simulate, re-run). No RunRecord and no runs/<id>/ exist
// while computing: the realizations go to a staging directory inside the
// project's runs root (Project::create_staging_dir).
//   snapshot_simulation  UI thread: resolves the inputs, takes snapshots, creates
//                        the simulator, fixes parameters, bindings, dependencies
//                        and the output name; creates the staging directory.
//   compute_simulation   any thread: ISimulator::run writing
//                        <staging>/realizations.gwgrid; never touches the Project.
//   commit_simulation    UI thread. Success: Project::begin_staged_run (staging
//                        renamed to runs/<id>/, record begun) + add (or replace)
//                        the GridStack + finish_run, in one go. Failure or
//                        cancel: the staging directory is removed and nothing is
//                        recorded (NativeRun::run empty, message = the error).
//   discard_simulation   UI thread: removes the staging directory of a job that
//                        will not be committed (project replaced, runner gone).
// Undo of the commit removes the GridStack (its file stays, E30); the RunRecord
// stays in the append-only run log (plan §2.3).
struct SimSnapshot {
    SimJob job;                          // params.kriging.variable = job.variable
    std::optional<ObjectId> replace;     // re-run: the GridStack updated in place
    std::string output_name;             // resolved
    std::shared_ptr<const Dataset> data;
    std::shared_ptr<const GridDef> grid;
    std::shared_ptr<const VariogramModel> model;
    std::shared_ptr<const IndicatorModelSet> indicator_models;
    std::shared_ptr<const TransformTable> transform;
    std::shared_ptr<engines::ISimulator> simulator;
    nlohmann::json parameters = nlohmann::json::object();   // RunRecord parameters / bindings
    nlohmann::json bindings = nlohmann::json::object();
    std::vector<Dependency> dependencies;                   // of the GridStack
    std::filesystem::path staging;                          // absolute staging directory
    [[nodiscard]] std::filesystem::path storage() const { return staging / "realizations.gwgrid"; }
};
struct SimOutput {
    Result<GridStack> value = gs::core::make_error(ErrorCode::InvalidArgument, "not computed");
    std::vector<std::string> service_notes;   // ISimulator::run_notes()
    std::optional<engines::BackendRun> backend;
    double seconds = 0.0;
};
[[nodiscard]] Result<SimSnapshot> snapshot_simulation(Project&, const engines::ServiceRegistry&, const SimJob&,
                                                      std::optional<ObjectId> replace = std::nullopt);
[[nodiscard]] SimOutput compute_simulation(const SimSnapshot&, JobContext&);
NativeRun commit_simulation(Project&, const SimSnapshot&, SimOutput, const Executor& exec);
void discard_simulation(Project&, const SimSnapshot&);

// Synchronous simulation (gwb simulate, re-run): snapshot_simulation +
// compute_simulation + commit_simulation on the calling thread.
NativeRun run_simulation(Project&, const engines::ServiceRegistry&, const SimJob&, const Executor& exec,
                         JobContext&, std::optional<ObjectId> replace = std::nullopt);

// "name", "name (2)", … not in `taken`.
[[nodiscard]] std::string unique_name(const std::vector<std::string>& taken, const std::string& want);

}  // namespace gw::app
