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

private:
    GslibEnvironment env_;
    std::filesystem::path schemas_dir_;
};

// Registers the GSLIB-backed services. schemas_dir "" = default_schemas_dir().
void register_gslib_services(engines::ServiceRegistry&, GslibEnvironment env = {},
                             std::filesystem::path schemas_dir = {});

}  // namespace gw::gslib
