#pragma once
// =============================================================================
//  gw/app/cokrige_ops.hpp — the cokriging request (leftovers round, item 3)
// =============================================================================
//  One request for every engines::ICokriger (native.cokrige3d, gslib.cokb3d),
//  shared by the Krige dialog's cokriging page and `gwb cokrige`, in the three
//  steps of the kriging request (gw/app/native_ops.hpp, review M7):
//    snapshot_cokrige  UI thread: resolves and snapshots the inputs, fixes the
//                      RunRecord parameters, bindings and dependencies;
//    compute_cokrige   any thread: ICokriger::run on the snapshots;
//    finish_cokrige    UI thread: the add (or replace) command of the Grid.
//  commit_native(project, job.service, ...) records the run (backend gslib for
//  gslib.*). The output Grid depends on the dataset's coordinates and the
//  primary/secondary columns, the coregionalization model (or the primary model
//  of Markov model 1), the grid definition and, for collocated cokriging, the
//  secondary Grid — so editing any of them makes the result stale.
// =============================================================================

#include "gw/app/native_ops.hpp"
#include "gw/model/lmc_fit.hpp"

#include <optional>
#include <string>

namespace gw::app {

struct CokrigeJob {
    ObjectId dataset, grid;                     // grid: the target GridDef
    std::optional<ObjectId> lmc;                // CokrigeParams::Model::Lmc: CoregionalizationModel
    std::optional<ObjectId> primary_model;      // Model::MarkovModel1: VariogramModel of the primary
    std::optional<ObjectId> secondary_grid;     // Mode::Collocated: a Grid on the target GridDef
    std::string secondary_band;                 // "" = band "secondary", else the first band
    std::string service = std::string(engines::ids::kCokrige3D);
    engines::CokrigeParams params;
    std::string output_name;                    // "" = "<primary> cokriged (<service>)"
};

// RunRecord parameters (every request field; gwb and the dialog write the same keys).
[[nodiscard]] nlohmann::json cokrige_parameters_json(const CokrigeJob&);
// Inverse of cokrige_parameters_json for the request fields (ids are not in the parameters).
[[nodiscard]] Result<engines::CokrigeParams> cokrige_params_from_json(const nlohmann::json&);

struct CokrigeSnapshot {
    CokrigeJob job;
    std::shared_ptr<const Dataset> data;
    std::shared_ptr<const CoregionalizationModel> lmc;
    std::shared_ptr<const VariogramModel> primary_model;
    std::shared_ptr<const GridDef> grid;
    std::shared_ptr<const Grid> secondary;      // the chosen band only, renamed "secondary"
    std::shared_ptr<engines::ICokriger> engine;
    nlohmann::json parameters = nlohmann::json::object();
    nlohmann::json bindings = nlohmann::json::object();
    std::vector<Dependency> dependencies;
};
struct CokrigeOutput {
    Result<Grid> value = gs::core::make_error(ErrorCode::InvalidArgument, "not computed");
    std::vector<std::string> service_notes;
    std::optional<engines::BackendRun> backend;
};

[[nodiscard]] Result<CokrigeSnapshot> snapshot_cokrige(const Project&, const engines::ServiceRegistry&,
                                                       const CokrigeJob&);
[[nodiscard]] CokrigeOutput compute_cokrige(const CokrigeSnapshot&, JobContext&);
[[nodiscard]] Result<NativeResult> finish_cokrige(Project&, const CokrigeSnapshot&, CokrigeOutput,
                                                  const ReplaceSpec& replace = {});
// snapshot + compute + finish on the calling thread (gwb, tests).
[[nodiscard]] Result<NativeResult> prepare_cokrige(Project&, const engines::ServiceRegistry&, const CokrigeJob&,
                                                   JobContext&, const ReplaceSpec& replace = {});

// ---- LMC fit (Goulard–Voltz, gw/model/lmc_fit.hpp) ---------------------------------------------
// The curves of the given experimental variograms (direct and cross) whose head
// and tail are both in `variables` are fitted with the given basic structures.
// The CoregionalizationModel depends on the experimental variograms; the run
// (operation "native.lmc_fit") records the variables, structures and fit summary.
struct LmcFitJob {
    std::vector<ObjectId> experimentals;
    std::vector<std::string> variables;
    std::vector<Structure> basic;
    bool fit_nugget = true;
    LmcFitInput::Weight weight = LmcFitInput::Weight::Pairs;
    std::string output_name;   // "" = "LMC <v1>/<v2>…"
};
inline constexpr const char* kLmcFitOperation = "native.lmc_fit";
[[nodiscard]] nlohmann::json lmc_fit_parameters_json(const LmcFitJob&);
[[nodiscard]] Result<NativeResult> prepare_lmc_fit(Project&, const LmcFitJob&, const ReplaceSpec& replace = {});

}  // namespace gw::app
