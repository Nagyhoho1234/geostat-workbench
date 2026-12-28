#pragma once
// =============================================================================
//  gw/gslib/rerun.hpp — repeating a recorded GSLIB run on the current inputs
// =============================================================================
//  A RunRecord of a GSLIB program keeps the final form values, the binding of
//  every field (role, source object, revision, overridden) and the run notes.
//  rerun_binding() turns it back into binder input:
//    context   the recorded sources, by kind (dataset, variogram model,
//              indicator model set, coregionalization model, grid definition,
//              transform table); variables from the data.variables bindings
//              (column names, in schema order), the weight set and secondary
//              column likewise; the recorded seed (RunRecord::seeds) as an
//              explicit seed; sill policy / fold error nugget from the
//              "binding option:" notes (binder.hpp)
//    values    RunRecord::parameters; file fields that were copied into the run
//              directory under bare names get the path from the run's
//              ParameterSet back when it still names the same file
//    pins      the fields that were overridden in the recorded run
//  so binding again picks up the current revisions of the same objects with
//  the recorded parameters. prepare_rerun() binds, prepares the run and sets
//  PreparedRun::replace_outputs to the recorded outputs, so complete() updates
//  them in place.
// =============================================================================

#include "gw/gslib/binder.hpp"
#include "gw/gslib/orchestrator.hpp"

#include <set>
#include <string>
#include <vector>

namespace gw::gslib {

inline constexpr std::string_view kRerunInputRemoved = "gw.gslib.rerun_input_removed";

struct RerunBinding {
    BindingContext context;
    nlohmann::json values = nlohmann::json::object();
    std::set<std::string> pins;
    std::vector<ObjectId> missing;   // recorded sources that are no longer in the project
};

[[nodiscard]] RerunBinding rerun_binding(const Project&, const RunRecord&, const Operation&);

// Errors: the run is unknown or not a GSLIB run, a recorded source was removed
// (kRerunInputRemoved), a binding refusal or preparation error (as
// RunOrchestrator::prepare). No RunRecord is written on error.
[[nodiscard]] Result<PreparedRun> prepare_rerun(Project&, ObjectId run, const Operation&, const RunOrchestrator&);

}  // namespace gw::gslib
