#pragma once
// =============================================================================
//  gw/app/vario_ops.hpp — Variogram Studio computations as recorded runs
// =============================================================================
//  Review services H4 / UI H4, M2: experimental variograms, variogram maps and
//  model fits computed in the Variogram Studio write a RunRecord like every
//  other native operation (commit_native) and can be re-run (rerun.hpp).
//
//    prepare_experimental   ExperimentalVariogram from an IExperimentalEngine
//                           (vw.directional, gs.polar_grid, gslib.gamv, ...)
//    prepare_variogram_map  VariogramMap from an IVariogramMapEngine
//    prepare_fit            VariogramModel from an IVariogramFitter
//                           (gs.powell, vw.lm); the FitSpec and the fitter's
//                           notes go into the RunRecord
//
//  Operation ids are the service ids. Parameters are the JSON images below;
//  bindings: "data" (dataset), "experimental" (fit), "start_model" (fit, when
//  a model object was the start). Experimental variograms and maps depend on
//  the dataset parts they read (coordinates, variables, weight set); fitted
//  models on the experimental variogram.
// =============================================================================

#include "gw/app/native_ops.hpp"

#include <nlohmann/json.hpp>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace gw::app {

[[nodiscard]] nlohmann::json exp_var_parameters_json(const engines::ExpVarParams&);
[[nodiscard]] Result<engines::ExpVarParams> exp_var_params_from_json(const nlohmann::json&);
[[nodiscard]] nlohmann::json fit_spec_json(const engines::FitSpec&);
[[nodiscard]] engines::FitSpec fit_spec_from_json(const nlohmann::json&);

// By the planned service ids (engines::ids).
[[nodiscard]] bool is_experimental_operation(std::string_view operation);
[[nodiscard]] bool is_variogram_map_operation(std::string_view operation);
[[nodiscard]] bool is_fit_operation(std::string_view operation);
// N-22: a Variogram Studio run record (experimental variogram or map) holds the
// ExpVarParams JSON ("variables" + "lag_spacing"), whatever its backend; a
// Toolbox gslib.gamv/varmap run holds the program's form values instead.
[[nodiscard]] bool is_studio_vario_record(const RunRecord&);

// The parameters of the run that produced `object` (an experimental variogram,
// map or model), when it has one.
[[nodiscard]] const RunRecord* producing_record(const Project&, ObjectId object);

// UI H4: true when `object` (ExperimentalVariogram or VariogramMap) was computed
// from `dataset` with the same variables (head/tail) and weight set as `params`,
// so a new computation may replace it. Objects without a producing run are
// compared by their curves' variables and their dataset dependency.
[[nodiscard]] bool same_experimental_inputs(const Project&, ObjectId object, ObjectId dataset,
                                            const engines::ExpVarParams& params);

// Leftovers round (services M4, data D-06): a Studio Compute with `service`
// replaces `object` only when same_experimental_inputs holds and the object was
// made by the same service in the Studio: its producing run is a Studio record
// (is_studio_vario_record) of `service`, or, without a run, an experimental
// variogram whose recorded Engine maps to `service`. Toolbox outputs (their run
// did not use ExpVarParams) and maps without a run are never replaced.
[[nodiscard]] bool replaceable_by_studio(const Project&, ObjectId object, ObjectId dataset,
                                         const engines::ExpVarParams& params, std::string_view service);
// The experimental engine id of a recorded ExperimentalVariogram::Engine; "" when
// no IExperimentalEngine computes that layout (GSLIB gam).
[[nodiscard]] std::string_view engine_service_id(ExperimentalVariogram::Engine) noexcept;
// The service that made `object` (ExperimentalVariogram or VariogramMap): its
// producing run's operation, else engine_service_id of the recorded engine; "" if unknown.
[[nodiscard]] std::string producing_service(const Project&, ObjectId object);

// ---- off-thread Studio runs (E-WS9-2, services M5) ---------------------------------------
// begin_* (UI thread) resolve the inputs, take snapshots, create the service and
// record the dependencies and bindings at the revisions read; compute() runs the
// service on any thread and touches no Project; finish() (UI thread) builds the
// one-command NativeResult for commit_native. Inputs deleted meanwhile fail
// finish(); a replace target deleted meanwhile is added as a new object; inputs
// edited meanwhile leave the result stale (it depends on the revisions read).
// prepare_* below are begin + compute + finish on the calling thread.
class VarioJob {
public:
    struct Impl;
    explicit VarioJob(std::unique_ptr<Impl>);
    ~VarioJob();
    VarioJob(const VarioJob&) = delete;
    VarioJob& operator=(const VarioJob&) = delete;

    [[nodiscard]] const std::string& service() const noexcept;
    // RunRecord parameters for a run that fails before finish() (commit_native fallback).
    [[nodiscard]] nlohmann::json fallback_parameters() const;
    // Services M4 / data D-06: a weighted request that the service refuses
    // (gw.not_implemented) is computed again without the weight set when this is
    // on; a note says so and the record holds no weight set. Off by default.
    void set_drop_refused_weights(bool on) noexcept;
    // True after compute() dropped the weight set.
    [[nodiscard]] bool dropped_weights() const noexcept;
    // Any thread. The service's notes are collected for the RunRecord.
    [[nodiscard]] Result<void> compute(JobContext&);
    // UI thread, after a successful compute().
    [[nodiscard]] Result<NativeResult> finish(Project&);

private:
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] Result<std::unique_ptr<VarioJob>> begin_experimental(const Project&, const engines::ServiceRegistry&,
                                                                   std::string_view service, ObjectId dataset,
                                                                   const engines::ExpVarParams&, std::string name,
                                                                   const ReplaceSpec& replace = {});
[[nodiscard]] Result<std::unique_ptr<VarioJob>> begin_variogram_map(const Project&, const engines::ServiceRegistry&,
                                                                    std::string_view service, ObjectId dataset,
                                                                    const engines::ExpVarParams&, std::string name,
                                                                    const ReplaceSpec& replace = {});
[[nodiscard]] Result<std::unique_ptr<VarioJob>> begin_fit(const Project&, const engines::ServiceRegistry&,
                                                          std::string_view fitter, ObjectId experimental,
                                                          const VariogramModel& start, const engines::FitSpec&,
                                                          std::string name, const ReplaceSpec& replace = {},
                                                          std::optional<ObjectId> start_model = std::nullopt);

// `name` is used when an object is added; replace.outputs names the object to
// update in place (same id and name).
[[nodiscard]] Result<NativeResult> prepare_experimental(Project&, const engines::ServiceRegistry&,
                                                        std::string_view service, ObjectId dataset,
                                                        const engines::ExpVarParams&, JobContext&,
                                                        std::string name, const ReplaceSpec& replace = {});
[[nodiscard]] Result<NativeResult> prepare_variogram_map(Project&, const engines::ServiceRegistry&,
                                                         std::string_view service, ObjectId dataset,
                                                         const engines::ExpVarParams&, JobContext&,
                                                         std::string name, const ReplaceSpec& replace = {});
// start: the start model. start_model: the model object it came from (binding
// "start_model"), if any. A fitter refusal (gw.not_implemented: an option it
// cannot honour) is returned unchanged.
[[nodiscard]] Result<NativeResult> prepare_fit(Project&, const engines::ServiceRegistry&, std::string_view fitter,
                                               ObjectId experimental, const VariogramModel& start,
                                               const engines::FitSpec&, JobContext&, std::string name,
                                               const ReplaceSpec& replace = {},
                                               std::optional<ObjectId> start_model = std::nullopt);

// E-D-3 (gwb fit; the Variogram Studio's first structure): one spherical
// structure, range = half the largest lag distance with pairs, sill = mean of
// the values from that distance on (1 / 100 when the curves give nothing).
[[nodiscard]] Structure default_start_structure(const ExperimentalVariogram&);
[[nodiscard]] VariogramModel default_start_model(const ExperimentalVariogram&);

}  // namespace gw::app
