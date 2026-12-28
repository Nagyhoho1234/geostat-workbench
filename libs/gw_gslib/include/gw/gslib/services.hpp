#pragma once
// =============================================================================
//  gw/gslib/services.hpp — GSLIB-backed services for the engine registry
// =============================================================================
//  "gslib.gamv" (engines::ids::kGslibGamv): IExperimentalEngine that runs GSLIB
//  gamv on a dataset snapshot in a temporary directory (no project, no
//  RunRecord — callers that want provenance run the gamv schema through the
//  RunOrchestrator instead). Limits of the gamv schema/program: one variable
//  (direct variograms only), no declustering weights, no indicator types
//  (the cutoff has no schema field); those requests return gw.not_implemented.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/gslib/orchestrator.hpp"

#include <filesystem>

namespace gw::gslib {

class GslibGamvEngine final : public engines::IExperimentalEngine {
public:
    GslibGamvEngine(GslibEnvironment env, std::filesystem::path schemas_dir);
    [[nodiscard]] std::string_view id() const override { return engines::ids::kGslibGamv; }
    [[nodiscard]] Result<ExperimentalVariogram> compute(const Dataset&, const engines::ExpVarParams&,
                                                        JobContext&) override;

private:
    GslibEnvironment env_;
    std::filesystem::path schemas_dir_;
};

// "gslib.varmap" (engines::ids::kGslibVarmap, contracts-v3): IVariogramMapEngine
// running GSLIB varmap on point data (igrid = 0) in a temporary directory:
// nxlag = nylag = nlags, dxlag = dylag = lag_spacing, nzlag = 0 (2D map); one
// variable, no weights (varmap has none), semivariogram only.
class GslibVarmapEngine final : public engines::IVariogramMapEngine {
public:
    GslibVarmapEngine(GslibEnvironment env, std::filesystem::path schemas_dir);
    [[nodiscard]] std::string_view id() const override { return engines::ids::kGslibVarmap; }
    [[nodiscard]] Result<VariogramMap> compute(const Dataset&, const engines::ExpVarParams&, JobContext&) override;
    // Leftovers round (services L1, D-06): the layout and pairs meaning of the map.
    [[nodiscard]] std::vector<std::string> run_notes() const override {
        return {"gslib.varmap: cells of one lag; a cell's pairs are those whose separation falls in the cell"};
    }

private:
    GslibEnvironment env_;
    std::filesystem::path schemas_dir_;
};

// ---- fix round B: GSLIB programs behind the native request types ---------------------------
// "gslib.kt3d" (IEstimator), "gslib.sgsim" / "gslib.sisim" (ISimulator) take the
// same KrigeParams / SimParams as native.krige3d / native.sgsim / native.sisim,
// so the Krige and Simulate dialogs, gwb and re-run build ONE request and only
// the service id differs. Each call binds the program's schema on a private
// scratch project (copies of the inputs) with the request's search ellipsoid
// as BindingContext::session_search, then stages, runs and imports through the
// RunOrchestrator. Mapping (every other request field is noted or refused):
//   search      radii/angles → radius*/sang*; min_data → ndmin (kt3d, sgsim;
//               sisim has none: noted); max_data → ndmax; max_per_octant → noct
//   kt3d        Simple/Ordinary → ktype 0/1 (+ skmean); UniversalDrift → ktype 1
//               + idrif1..9; NonStationarySimple / ExternalDrift → not_implemented;
//               block_discretization → nxdis..nzdis; bands renamed to
//               "estimate" / "variance", sqrt → "stddev" when report_stddev,
//               variance dropped when !output_variance. kt3d's variance is
//               noise-free; with fold_error_nugget the error nugget is in c0
//               (noted against the requested convention); without it a model
//               with an error nugget is refused (gw.convert.error_nugget).
//   sgsim       Simple/Ordinary → ktype 0/1; back_transform → itrans; zmin/zmax/
//               tails (data range when unset); nodmax, sstrat, mults/nmult, seed,
//               nsim, weight_set → iwt; sill_policy + fold_error_nugget as the
//               native engine (gw/engines/search.hpp)
//   sisim       categorical → ivtype; zmin/zmax/ltail/middle/utail (tabulated
//               tails refused); global_distribution → cdf; median IK → mik
// Failures: refusals and missing executables are errors; a failed program run is
// gw.gslib.run_failed with the console's last line; cancellation is
// ErrorCode::Cancelled. backend_run() gives the .par text and final values.
class GslibKt3dEstimator final : public engines::IEstimator {
public:
    GslibKt3dEstimator(GslibEnvironment env, std::filesystem::path schemas_dir);
    [[nodiscard]] std::string_view id() const override { return engines::ids::kGslibKt3d; }
    [[nodiscard]] Result<Grid> run(const Dataset&, const VariogramModel&, const engines::KrigeParams&, const GridDef&,
                                   JobContext&) override;
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }
    [[nodiscard]] std::optional<engines::BackendRun> backend_run() const override { return backend_; }

private:
    GslibEnvironment env_;
    std::filesystem::path schemas_dir_;
    std::vector<std::string> notes_;
    std::optional<engines::BackendRun> backend_;
};

class GslibSgsimSimulator final : public engines::ISimulator {
public:
    GslibSgsimSimulator(GslibEnvironment env, std::filesystem::path schemas_dir);
    [[nodiscard]] std::string_view id() const override { return engines::ids::kGslibSgsim; }
    [[nodiscard]] Result<GridStack> run(const engines::SimInputs&, const engines::SimParams&, const GridDef&,
                                        const std::filesystem::path& storage, JobContext&) override;
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }
    [[nodiscard]] std::optional<engines::BackendRun> backend_run() const override { return backend_; }

private:
    GslibEnvironment env_;
    std::filesystem::path schemas_dir_;
    std::vector<std::string> notes_;
    std::optional<engines::BackendRun> backend_;
};

class GslibSisimSimulator final : public engines::ISimulator {
public:
    GslibSisimSimulator(GslibEnvironment env, std::filesystem::path schemas_dir);
    [[nodiscard]] std::string_view id() const override { return engines::ids::kGslibSisim; }
    [[nodiscard]] Result<GridStack> run(const engines::SimInputs&, const engines::SimParams&, const GridDef&,
                                        const std::filesystem::path& storage, JobContext&) override;
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }
    [[nodiscard]] std::optional<engines::BackendRun> backend_run() const override { return backend_; }

private:
    GslibEnvironment env_;
    std::filesystem::path schemas_dir_;
    std::vector<std::string> notes_;
    std::optional<engines::BackendRun> backend_;
};

// Registers the GSLIB-backed services. schemas_dir "" = default_schemas_dir().
void register_gslib_services(engines::ServiceRegistry&, GslibEnvironment env = {},
                             std::filesystem::path schemas_dir = {});

}  // namespace gw::gslib
