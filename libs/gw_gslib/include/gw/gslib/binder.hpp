#pragma once
// =============================================================================
//  gw/gslib/binder.hpp — session objects → operation form values, per the
//  schema's "bindings" roles (docs/plan.md §2.4, links 1 and 3 of §2.5)
// =============================================================================
//  The binder is a pure function of (operation, context, project, current
//  form values, pinned fields). It never mutates the project; anything that
//  needs a project write (drawing a seed, exporting files) is planned here and
//  carried out by the RunOrchestrator:
//
//    data        → GeoEAS export plan (all dataset columns in order, then the
//                  selected weight set); column fields get 1-based indices
//                  into THAT file; coordinates shifted by origin_shift;
//                  missing values written as 1e21 and trimmed by tmax = 1e21
//    grid        → GridDef triples, shifted by origin_shift
//    variogram   → unified model converted to GSLIB units (convert.hpp) and
//                  written in the schema's shape (par_variogram.hpp).
//                  Conversion REFUSALS are returned in BoundParameters::
//                  refusals, never as an error of bind(): the other fields
//                  are still bound, and the run is blocked until resolved
//    search      → longest structure's ranges/angles, or the session ellipsoid
//    transform   → TransformTable written as .trn (input fields) or named as
//                  an output; flag = 1; tails from the table
//    seed/count  → explicit context values, else the seed is drawn by the
//                  orchestrator from Project::next_seed() at run time
//    cutoffs     → indicator set cutoffs, else declustered quantiles
//    outputs     → short bare file names in the run directory
//
//  A field in 'overrides' (pinned by the user) keeps its user value. Pinning
//  any field of a variogram block keeps the whole block.
// =============================================================================

#include "gw/gslib/operation.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/project.hpp"

#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gw::gslib {

// Detail codes.
inline constexpr std::string_view kMissingSource = "gw.gslib.missing_source";   // role needs an object that is absent
inline constexpr std::string_view kRefused = "gw.gslib.refused";               // run blocked by a refusal
inline constexpr std::string_view kGridInputGeometry = "gw.gslib.grid_input_geometry";   // M5: grid input != program grid
inline constexpr std::string_view kGridInputMissing = "gw.gslib.grid_input_missing";     // M5: NaN node, no 'missing' value

// What a normal-score program (variogram.normalize_sill) does with a model whose
// total sill is not 1. Fix round B: the enum moved to gw_model (Project
// settings, gw/model/settings.hpp) so native and GSLIB engines share it.
using SillPolicy = gw::SillPolicy;
using gw::sill_policy_from_name;
using gw::sill_policy_name;

// Non-default binding options (E41/WS8-4) are written to BoundParameters::
// warnings — and so to RunRecord::notes — as "binding option: sill policy
// rescale" / "binding option: sill policy as-is" (normal-score programs) and
// "binding option: fold error nugget" (programs with a variogram), so a re-run
// can repeat them (gw/gslib/rerun.hpp).
inline constexpr std::string_view kBindingOptionNote = "binding option: ";

// The switch that resolves a refusal: the sill policy for
// gw.convert.sill_not_normalized, "fold error nugget" for gw.convert.error_nugget;
// "" for other codes. command_line: name the gwb options instead of the form controls.
[[nodiscard]] std::string refusal_hint(std::string_view detail_code, bool command_line);

// The search ellipsoid of a request (fix round B: set by the GSLIB estimator and
// simulator services from KrigeParams::search). When set it is bound whatever
// the schema's search.from says; nullopt = the schema's rule.
struct SessionSearch {
    std::array<double, 3> radii{1e21, 1e21, 1e21};
    std::array<double, 3> angles{0.0, 0.0, 0.0};
};

// M5: the project object of a grid_inputs slot (docs/schema-grammar.md §5.3):
// a Grid (band = band name, "" = the first band), a GridStack (realization,
// 0-based) or a Dataset whose rows are the grid nodes (band = column name).
struct GridInputSource {
    ObjectId object;
    std::string band;
    std::int64_t realization = 0;
};

// What the user has "active" — set by the UI or the CLI (docs/plan.md §2.4).
struct BindingContext {
    std::optional<Ref<Dataset>> data;
    std::vector<std::string> variables;          // column names; empty = the dataset's Variable roles
    std::optional<std::string> weight_set;
    std::optional<std::string> secondary;        // column name; empty = the Secondary role
    std::optional<Ref<VariogramModel>> model;
    std::optional<Ref<IndicatorModelSet>> indicator_models;
    std::optional<Ref<CoregionalizationModel>> coregionalization;
    std::optional<Ref<GridDef>> grid;
    std::optional<Ref<TransformTable>> transform;
    std::optional<std::int64_t> seed;            // explicit seed; else drawn at run time
    std::optional<std::int64_t> realizations;    // count role
    // m7: GridStack for a "realizations" binding (postsim input). from_active
    // takes the newest GridStack of the project.
    std::optional<Ref<GridStack>> realizations_input;
    // M5: true when realizations_input is from_active's newest GridStack, not a choice;
    // a binding with "explicit": true (trans) then ignores it.
    bool realizations_input_is_default = false;
    // M5: grid_inputs slot -> source. No default: an unset slot keeps its form value.
    std::map<std::string, GridInputSource> grid_inputs;
    std::optional<SessionSearch> session_search; // wins over search.from when set (fix round B)
    SillPolicy sill_policy = SillPolicy::Require;
    bool fold_error_nugget = false;              // accept the documented approximation
    // Origin shift for the export; nullopt = Dataset::origin_shift, else automatic
    // (multiples of 1000 below the data minimum when |coordinates| > 1e5).
    std::optional<std::array<double, 3>> origin_shift;

    // From Project::active() and Project::settings() (sill policy, fold error
    // nugget, fixed seed: fix round B, one source for every form).
    [[nodiscard]] static BindingContext from_active(const Project&);
};

struct FieldBinding {
    std::string field;
    Role role = Role::DataFile;
    ObjectId source;                  // null for run-directory names (outputs)
    Revision rev = 0;
    bool overridden = false;
    std::vector<std::string> notes;   // conversions, approximations
};

// A conversion refusal (or missing source) that blocks the run.
struct Refusal {
    RoleGroup group = RoleGroup::Variogram;
    std::vector<std::string> fields;  // affected fields
    Error error;                      // detail code: gw.convert.* or gw.gslib.missing_source
};

// The data file the orchestrator must write.
struct DataExport {
    ObjectId dataset;
    std::string field;                // FilePath field (data.file)
    std::string file_name;            // bare name in the run directory
    std::vector<std::size_t> columns;     // dataset columns, in file order
    std::vector<std::string> weight_sets; // appended after the columns
    std::array<double, 3> origin_shift{0.0, 0.0, 0.0};
    // I3 (conventions.md §4): data without Z for a program with a grid Z axis
    // get a constant column "z (grid zmn)" appended after the weight sets,
    // holding the exported grid zmn (already origin-shifted). nullopt = none.
    std::optional<double> constant_z;
};
// A transform table the orchestrator must write as .trn.
struct TransformExport {
    ObjectId table;
    std::string field;
    std::string file_name;
};

// m7: a GridStack the orchestrator must write as a GSLIB realizations file.
struct RealizationsExport {
    ObjectId stack;
    std::string field;
    std::string file_name;
};

// M5: a gridded input file the orchestrator must write (GeoEAS, GSLIB grid order).
struct GridInputExport {
    std::string slot;
    std::string field;
    std::string file_name;
    GridInputSource source;
    ObjectKind kind = ObjectKind::Grid;   // Grid, GridStack or Dataset
    bool all_bands = false;               // Grid: every band, in order
    std::optional<double> missing;        // written for NaN; nullopt = NaN refuses the run
};

struct BoundParameters {
    QVariantMap values;                     // completed form values (WinGslib QVariantMap image)
    nlohmann::json values_json;             // the same, as JSON
    std::vector<FieldBinding> bindings;
    std::vector<std::string> warnings;
    std::vector<Refusal> refusals;          // non-empty: Run is blocked
    std::optional<DataExport> data_export;
    std::optional<TransformExport> transform_export;
    std::optional<RealizationsExport> realizations_export;   // m7
    std::vector<GridInputExport> grid_input_exports;          // M5
    std::optional<GridDef> grid;            // unshifted grid (importers)
    std::array<double, 3> origin_shift{0.0, 0.0, 0.0};
    bool seed_deferred = false;             // seed field bound; orchestrator draws it
    std::vector<std::string> output_files;  // bare names chosen for outputs[] fields

    [[nodiscard]] bool runnable() const noexcept { return refusals.empty(); }
    [[nodiscard]] const FieldBinding* binding(std::string_view field) const noexcept;
    // RunRecord::bindings image: field -> {"role","source","rev","overridden","notes"}.
    [[nodiscard]] nlohmann::json bindings_json() const;
    // Every note of every binding plus the warnings (RunRecord::notes).
    [[nodiscard]] std::vector<std::string> all_notes() const;
};

class Binder {
public:
    // user_values: current form content (JSON image of the QVariantMap); missing
    // fields take schema defaults. overrides: fields pinned by the user.
    [[nodiscard]] Result<BoundParameters> bind(const Operation&, const BindingContext&, const Project&,
                                               const nlohmann::json& user_values,
                                               const std::set<std::string>& overrides = {}) const;
    // QVariantMap form of the same call (plan §2.4 signature).
    [[nodiscard]] Result<BoundParameters> bind(const Operation&, const BindingContext&, const Project&,
                                               const QVariantMap& user_values,
                                               const std::set<std::string>& overrides) const;
};

// GSLIB name limit for file names in .par files (character*40 reads).
inline constexpr std::size_t kMaxParPath = 40;

}  // namespace gw::gslib
