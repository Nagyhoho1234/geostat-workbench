#pragma once
// =============================================================================
//  gw/app/ik_ops.hpp — the indicator-kriging request (D46)
// =============================================================================
//  One request for every engines::IIndicatorKriger (native.ik3d, gslib.ik3d),
//  shared by the Indicator kriging dialog and `gwb ik`, in the three steps of
//  the kriging request (gw/app/native_ops.hpp, review M7):
//    snapshot_ik  UI thread: resolves and snapshots the inputs, fixes the
//                 RunRecord parameters, bindings and dependencies;
//    compute_ik   any thread: IIndicatorKriger::run on the snapshots;
//    finish_ik    UI thread: the add (or replace) command of the Grid.
//  commit_native(project, job.service, ...) records the run (backend gslib for
//  gslib.*). The output Grid (one probability band per cutoff) depends on the
//  dataset's coordinates, the variable and the weight set used for the global
//  cdf, the IndicatorModelSet and the grid definition — editing any of them
//  makes the result stale, and re-run repeats the recorded request.
// =============================================================================

#include "gw/app/native_ops.hpp"

#include <optional>
#include <string>

namespace gw::app {

struct IndicatorKrigeJob {
    ObjectId dataset, models, grid;             // models: IndicatorModelSet; grid: the target GridDef
    std::string service = std::string(engines::ids::kIk3D);
    engines::IndicatorKrigeParams params;
    std::string output_name;                    // "" = "<variable> IK probabilities (<service>)"
};

// RunRecord parameters (every request field; gwb and the dialog write the same keys).
[[nodiscard]] nlohmann::json ik_parameters_json(const IndicatorKrigeJob&);
// Inverse of ik_parameters_json for the request fields (ids are not in the parameters).
[[nodiscard]] Result<engines::IndicatorKrigeParams> ik_params_from_json(const nlohmann::json&);
// True for native.ik3d / gslib.ik3d.
[[nodiscard]] bool is_ik_service(std::string_view service) noexcept;

struct IkSnapshot {
    IndicatorKrigeJob job;
    std::shared_ptr<const Dataset> data;
    std::shared_ptr<const IndicatorModelSet> models;
    std::shared_ptr<const GridDef> grid;
    std::shared_ptr<engines::IIndicatorKriger> engine;
    nlohmann::json parameters = nlohmann::json::object();
    nlohmann::json bindings = nlohmann::json::object();
    std::vector<Dependency> dependencies;
};
struct IkOutput {
    Result<Grid> value = gs::core::make_error(ErrorCode::InvalidArgument, "not computed");
    std::vector<std::string> service_notes;
    std::optional<engines::BackendRun> backend;
};

[[nodiscard]] Result<IkSnapshot> snapshot_ik(const Project&, const engines::ServiceRegistry&, const IndicatorKrigeJob&);
[[nodiscard]] IkOutput compute_ik(const IkSnapshot&, JobContext&);
[[nodiscard]] Result<NativeResult> finish_ik(Project&, const IkSnapshot&, IkOutput, const ReplaceSpec& replace = {});
// snapshot + compute + finish on the calling thread (gwb, re-run, tests).
[[nodiscard]] Result<NativeResult> prepare_ik(Project&, const engines::ServiceRegistry&, const IndicatorKrigeJob&,
                                              JobContext&, const ReplaceSpec& replace = {});

}  // namespace gw::app
