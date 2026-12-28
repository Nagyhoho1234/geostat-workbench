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

}  // namespace gw::app
