#pragma once
// =============================================================================
//  gw/app/rerun.hpp — re-running the run that produced a stale result
// =============================================================================
//  A result is stale when an input's revision moved on (Project staleness).
//  Its producing run is the most recent Succeeded RunRecord that lists it as
//  an output (datasets are never "produced": several runs update them). A
//  re-run repeats that run with its recorded parameters on the CURRENT
//  revisions of the same input objects (the binding sources of the record)
//  and updates the earlier outputs in place (same ids and names), so the
//  objects downstream of them see a revision bump and turn stale in turn.
//
//    kind               operations                          how (GUI / gwb)
//    NativeOperation    vw.declus.cell|polygon, vw.nscore,  prepare_* with a ReplaceSpec,
//                       vw.nscore.back, cross-validation    commit_native: one undo entry
//                       (native.krige3d / gs.kriging2d,
//                       parameters.mode = cross-validation)
//                       Variogram Studio (review services H4):
//                       vw.directional, gs.polar_grid, gslib.gamv,
//                       native.gridded, gs.polar_grid.map, gslib.varmap,
//                       gs.powell, vw.lm (vario_ops.hpp; a fit restarts
//                       from the current model)
//                       deterministic gridding (E-G-10): gs.idw, gs.shepard,
//                       gs.min_curvature, gs.rbf, gs.natural_neighbour,
//                       gs.nearest_neighbour, gs.moving_average,
//                       gs.polynomial, gs.local_polynomial, gs.triangulation
//                       (prepare_interpolation, recorded resolved options)
//    NativeKrige        native.krige3d, gs.kriging2d        GUI: NativeKrigeRunner (thread);
//                                                           gwb: prepare_krige
//    NativeSimulation   native.sgsim, native.sisim          GUI: NativeSimRunner; gwb: here
//    NativePostsim      native.postsim                      GUI: NativeSimRunner; gwb: here
//    Gslib              gslib.*                             gslib::prepare_rerun (rerun.hpp of
//                                                           gw_gslib): GUI GslibRunner, gwb here
//
//  The recorded seed is reused (a re-run reproduces the run on the new inputs).
//  Not re-runnable (plan.supported = false, plan.reason says why): runs whose
//  input objects were removed, runs whose outputs are all gone, kriging with
//  external or universal drift (the record does not keep the drift settings),
//  services missing from this build, and operations without a re-run path.
//  Objects without a producing run (reproduction checks, imports, Studio
//  results of older projects) cannot be re-run: recompute them in their tool.
// =============================================================================

#include "gw/app/native_ops.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::app {

enum class RerunKind : std::uint8_t { NativeOperation, NativeKrige, NativeSimulation, NativePostsim, Gslib, None };

struct RerunPlan {
    std::optional<ObjectId> run;      // the producing run (nullopt: none)
    std::string operation;            // RunRecord::operation
    RerunKind kind = RerunKind::None;
    bool supported = false;
    std::string reason;               // why not, when !supported
    std::vector<ObjectId> outputs;    // the run's outputs still in the project (updated in place)
};

// Most recent Succeeded run listing `object` as an output; nullopt for datasets
// and objects no run produced.
[[nodiscard]] std::optional<ObjectId> producing_run(const Project&, ObjectId object);
[[nodiscard]] RerunPlan plan_rerun(const Project&, const engines::ServiceRegistry&, ObjectId run);
// The plan of the object's producing run (reason "not produced by a recorded run" when none).
[[nodiscard]] RerunPlan plan_rerun_for(const Project&, const engines::ServiceRegistry&, ObjectId object);
// Distinct producing runs of the stale objects, upstream runs first (by the
// dependency depth of their outputs). Runs that cannot be re-run are included;
// check plan_rerun.
[[nodiscard]] std::vector<ObjectId> stale_runs(const Project&);

// ---- recorded parameters → jobs ---------------------------------------------------------------
[[nodiscard]] bool is_cross_validation(const RunRecord&);
// Kriging / cross-validation (parameters of gw_app and of the GUI's NativeKrigeRunner).
[[nodiscard]] Result<KrigeJob> krige_job_from_run(const RunRecord&);

// Deterministic gridding (gs.idw, gs.rbf, …; leftovers round E-G-10): the recorded
// resolved options, dataset and grid bindings.
[[nodiscard]] Result<InterpolateJob> interpolate_job_from_run(const RunRecord&);

// SimJob: gw/app/native_ops.hpp (seed = the recorded seed).
[[nodiscard]] Result<SimJob> sim_job_from_run(const RunRecord&);

struct PostsimJob {
    ObjectId stack;
    int output = 0;              // estim::PostsimParams::Output (etype, probability, quantile, interval)
    double param = 0.0, tmin = -1e21, tmax = 1e21;
};
[[nodiscard]] Result<PostsimJob> postsim_job_from_run(const RunRecord&);

// ---- synchronous re-run (gwb; the GUI uses it for NativeOperation) ----------------------------
struct RerunOptions {
    std::filesystem::path gslib_bin_dir;                   // "" = default GSLIB directory
    std::filesystem::path schemas_dir;                     // "" = default schemas directory
    std::function<void(std::string_view)> console;         // GSLIB console lines
};
// Re-runs on the calling thread (GSLIB through RunOrchestrator, which needs a
// QCoreApplication). Records a new RunRecord; ok = Succeeded.
NativeRun rerun(Project&, const engines::ServiceRegistry&, ObjectId run, const Executor&, JobContext&,
                const RerunOptions& = {});
// The NativeOperation kinds only (declustering, normal score, back-transform,
// kriging, cross-validation); other kinds fail with a message.
NativeRun rerun_native_operation(Project&, const engines::ServiceRegistry&, ObjectId run, const Executor&,
                                 JobContext&);

}  // namespace gw::app
