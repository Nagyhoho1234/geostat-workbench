#pragma once
// =============================================================================
//  gw/gslib/par_import.hpp — reading a GSLIB .par file into form values
//  (E-G-10 / E-D-3: "Load .par..." in the Toolbox, `gwb gslib run --par`)
// =============================================================================
//  read_par_file() reads the file with WinGslib's readParFile() (the same
//  sequence walk that writes .par files) and adds the checks a hand-written or
//  foreign file needs, each a clear error (detail gw.gslib.bad_par_file):
//    * the title names another GSLIB program ("Parameters for SGSIM" given to
//      kt3d). Family names are accepted: SGSIM for sgsim_fc, VARMAP for
//      newvarmap, SISIM for sisim_lm;
//    * the file ends before the schema's last line, or a line has fewer
//      tokens than the schema expects;
//    * a token of an Int / Float field is not a number (GSLIB's list-directed
//      read would stop on it; readParFile alone would read 0).
//  Lines after the last parameter are reported as a note, not an error:
//  GSLIB ignores them and real files carry them (gtsim's proportion-curve
//  block when iprop = 0).
//
//  File names: a relative input file name that exists next to the .par file
//  becomes that absolute path (the orchestrator copies it into the run
//  directory); other names are kept as written. Output file names are kept
//  (the binder reduces them to bare names in the run directory).
//
//  Which values the caller applies is its decision; par_project_inputs()
//  names the fields that describe a project input (data file and its
//  columns, a realizations file and its dimensions, an input transform
//  table): the Toolbox and gwb keep those linked to the project object when
//  the binder binds them, because the .par's columns describe the .par's own
//  data file, not the exported one.
// =============================================================================

#include "gw/gslib/operation.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace gw::gslib {

inline constexpr std::string_view kBadParFile = "gw.gslib.bad_par_file";

struct ParImport {
    nlohmann::json values = nlohmann::json::object();   // field / counted list / repeat group -> value
    std::vector<std::string> fields;                     // top-level names read, in sequence order
    std::string title;                                   // text before the START line
    std::vector<std::string> notes;                      // resolved file names, ignored trailing lines
};

[[nodiscard]] Result<ParImport> read_par_file(const Operation& op, const std::filesystem::path& file);

// Fields of op that describe a project input (see the header comment).
[[nodiscard]] std::set<std::string> par_project_inputs(const Operation& op);
// Output file fields of op (outputs[].field).
[[nodiscard]] std::set<std::string> par_output_fields(const Operation& op);

}  // namespace gw::gslib
