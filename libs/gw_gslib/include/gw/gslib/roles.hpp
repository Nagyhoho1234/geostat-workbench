#pragma once
// =============================================================================
//  gw/gslib/roles.hpp — contract C5: the role vocabulary of the "bindings"
//  block in operation schemas (GSLIB programs and native operations)
// =============================================================================
//  The role set is CLOSED: a new role, shape or output kind is a contract
//  change (docs/plan.md §8.4; additive changes are fast-tracked).
//  Grammar: docs/schema-grammar.md. JSON Schema: schemas/bindings.schema.json.
//
//  This header is Qt-free. The Binder and RunOrchestrator (Qt Core, WinGslib
//  QVariantMap values) build on it in gw_gslib.
// =============================================================================

#include "gw/model/ids.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::gslib {

// "backend" key of a schema. Absent = Gslib (all 48 imported schemas).
enum class Backend : std::uint8_t { Gslib, Native };

enum class RoleGroup : std::uint8_t { Data, Grid, Variogram, Search, Transform, Seed, Count, Cutoffs, Output,
                                      Realizations,     // m7: realizations input (postsim)
                                      GridInput };      // M5: gridded input files (kt3d extfl, sgsim lvmfl, ...)

// One field role. The JSON key that assigns it is given in the comment.
enum class Role : std::uint8_t {
    DataFile,             // data.file
    DataX, DataY, DataZ,  // data.x / data.y / data.z
    DataVariable,         // data.variables[]
    DataWeight,           // data.weight
    DataSecondary,        // data.secondary
    DataTrim,             // data.trim [min, max]
    GridX, GridY, GridZ,  // grid.x / grid.y / grid.z  [n, mn, siz]
    VariogramNst,         // variogram.nst
    VariogramNugget,      // variogram.nugget
    VariogramStructures,  // variogram.structures (repeat group)
    SearchRadii,          // search.radii [major, minor, vertical]
    SearchAngles,         // search.angles [sang1, sang2, sang3]
    TransformFlag,        // transform.flag
    TransformTableFile,   // transform.table_file
    TransformTails,       // transform.tails [zmin, zmax, ltail, ltpar, utail, utpar]
    Seed,                 // seed
    Count,                // count (nsim)
    CutoffThresholds,     // cutoffs.thresholds
    CutoffCdf,            // cutoffs.cdf
    OutputFile,           // outputs[].field
    RealizationsFile,     // realizations.file (m7, additive): a GridStack written as GSLIB realizations
    RealizationsDims,     // realizations.n [nx, ny, nz] of that GridStack
    GridInputFile,        // grid_inputs[].file (M5, additive): a Grid band / GridStack realization / Dataset column
    GridInputColumn,      // grid_inputs[].column: 1-based column of the selected values in that file
    RealizationsColumn,   // realizations.column: column of the values in the realizations file (1: one column staged)
    RealizationsCells,    // realizations.cells: nodes per realization (nx*ny*nz of the GridStack)
};
inline constexpr int kRoleCount = 30;

// Layout of the variogram section in a schema (verified in the 48 schemas).
enum class VariogramShape : std::uint8_t {
    Gslib3d2Line,     // "gslib3d-2line":   it cc ang1 ang2 ang3 / aa aa1 aa2
    Gslib2d1Line,     // "gslib2d-1line":   it cc ang aa a2            (kb2d)
    IndicatorNested,  // "indicator-nested": per cutoff nst c0 + structures (ik3d, sisim*)
    CoregFixed,       // "coreg-fixed":     secondaryStructures + residualStructures (cokb3d)
};

// What an output file is imported as.
enum class OutputKind : std::uint8_t {
    Points,          // "points": columns added to the dataset (declus weights, nscore, xvalid)
    TransformTable,  // "transform_table": .trn → TransformTable
    Grid,            // "grid": GeoEAS grid → Grid
    Realizations,    // "realizations": GeoEAS grid × nsim → GridStack
    Experimental,    // "experimental": gamv output → ExperimentalVariogram (engine GslibGamv)
    Varmap,          // "varmap": varmap output → VariogramMap
    ModelCurve,      // "model_curve": vmodel output (tests, overlays)
    ExperimentalGridded,   // "experimental_gridded": gam output → ExperimentalVariogram (engine GslibGam, H1)
    CrossValidation,       // "cross_validation": kt3d koption=1 output → CrossValidation; the dataset is unchanged (H2)
};

// Where search radii/angles come from when bound.
enum class SearchSource : std::uint8_t {
    VariogramMajorStructure,   // "variogram-major-structure": longest structure's ranges and angles
    SessionEllipsoid,          // "session": the project's search ellipsoid
};

[[nodiscard]] RoleGroup role_group(Role) noexcept;
[[nodiscard]] std::string_view role_name(Role) noexcept;                 // "data.x", "grid.x", …
[[nodiscard]] std::optional<Role> role_from_name(std::string_view) noexcept;
[[nodiscard]] std::string_view backend_name(Backend) noexcept;           // "gslib", "native"
[[nodiscard]] std::optional<Backend> backend_from_name(std::string_view) noexcept;
[[nodiscard]] std::string_view shape_name(VariogramShape) noexcept;      // "gslib3d-2line", …
[[nodiscard]] std::optional<VariogramShape> shape_from_name(std::string_view) noexcept;
[[nodiscard]] std::string_view output_kind_name(OutputKind) noexcept;    // "realizations", …
[[nodiscard]] std::optional<OutputKind> output_kind_from_name(std::string_view) noexcept;
[[nodiscard]] std::string_view search_source_name(SearchSource) noexcept;
[[nodiscard]] std::optional<SearchSource> search_source_from_name(std::string_view) noexcept;

// ---- parsed "bindings" block ---------------------------------------------------------------
// Every string below is a field name of the schema ("" / nullopt = not bound).
struct DataBinding {
    std::string file;
    std::string x, y, z;
    std::vector<std::string> variables;
    std::string weight;
    std::string secondary;
    std::optional<std::array<std::string, 2>> trim;   // tmin, tmax
};
struct GridBinding {
    std::optional<std::array<std::string, 3>> x, y, z;   // n, mn, siz
};
struct VariogramBinding {
    VariogramShape shape = VariogramShape::Gslib3d2Line;
    // gslib3d-2line / gslib2d-1line: nst and nugget are top-level fields,
    //   structures is the repeat group.
    // indicator-nested: per_cutoff is the outer repeat group (one item per
    //   cutoff); nst and nugget are ITEM fields of it; structures is the inner
    //   repeat group inside each item.
    // coreg-fixed: the secondary_* / residual_* names below are used instead.
    std::string nst, nugget, structures;
    std::string per_cutoff;
    bool normalize_sill = false;             // SGSIM/SISIM on normal scores: offer rescale to 1
    // Canonical item name -> schema item field, for schemas whose item fields
    // differ from it/cc/ang1/ang2/ang3/aa/aa1/aa2 (e.g. bigaus "ahmax").
    std::map<std::string, std::string> item_fields;
    std::string secondary_structures, secondary_nst, secondary_nugget;
    std::string residual_structures, residual_nst, residual_nugget;
};
struct SearchBinding {
    std::optional<std::array<std::string, 3>> radii;
    std::optional<std::array<std::string, 3>> angles;
    SearchSource from = SearchSource::VariogramMajorStructure;
};
struct TransformBinding {
    std::string flag, table_file;
    std::optional<std::array<std::string, 6>> tails;   // zmin zmax ltail ltpar utail utpar
};
struct CutoffBinding {
    std::string count;                        // ncut field
    std::string thresholds;                   // counted list name
    std::string cdf;                          // counted list name (optional)
    // Optional Int field (GSLIB ivtype) whose value 0 marks categorical data: the
    // thresholds are category codes and 'cdf' receives class proportions (a pdf).
    std::string categorical;
};
// m7 (additive): a GridStack as the input realizations file of a post-processor
// (postsim): file = FilePath field, n = [nx, ny, nz] fields; the top-level
// 'count' field is set to the stack's realization count.
struct RealizationsBinding {
    std::string file;
    std::optional<std::array<std::string, 3>> n;
    std::string column;                       // M5: Int field set to 1 (the staged file has one column); "" = none
    std::string cells;                        // M5: Int field set to the node count per realization (trans nxyz)
    bool explicit_only = false;               // M5 "explicit": only a chosen GridStack, not the newest by default
};
// M5 (additive): a gridded input file staged from a project object
// (docs/schema-grammar.md section 5.3).
struct GridInputBinding {
    std::string slot;                         // identifier: context key, picker, gwb --grid-input
    std::string file;                         // FilePath field
    std::string column;                       // Int field: 1-based column of the selected values ("" = none)
    std::string when;                         // condition (section 4); "" = always
    bool all_bands = false;                   // Grid: write every band (postik); column unused
    std::optional<double> missing;            // written for NaN; nullopt = NaN refuses the run
    std::string label;                        // picker label
    // Condition (section 4): when true the program reads one 2-D layer (nz = 1) that
    // matches the grid in x and y (sasim with vertical averaging); "" = never.
    std::string surface;
};
struct OutputBinding {
    std::string field;                        // FilePath field
    OutputKind kind = OutputKind::Grid;
    std::string grid;                         // "grid" = the grid binding (Grid/Realizations)
    std::string count;                        // field holding the realization count
    std::optional<double> unest;              // UNEST value mapped to NaN on import
    bool back_transformed = false;            // realizations are already in data units
    std::vector<std::string> bands;           // grid: band names given to the file's columns (M9), if counts match
    std::string when;                         // condition, docs/schema-grammar.md §4 ("" = always)
    // E18 (additive): file layouts the GeoEAS importers do not cover.
    bool headerless = false;                  // grid: no GeoEAS header, one value per node, x fastest (dual3d)
    // realizations: Int field with the layer count; Z is relative stratigraphic
    // position, zsiz = 1/nz and zmn = zsiz/2 (fluvsim); x and y from the grid binding.
    std::string stratigraphic_z;
    // realizations: the file holds snapshots of each realization, one every 'interval'
    // iterations and one at the end (anneal); only the last of each is imported.
    struct Snapshots {
        std::string interval;                 // Int field: reporting interval
        std::string iterations;               // Int field: maximum number of iterations
    };
    std::optional<Snapshots> snapshots;
};
// E18 (additive): an output file the importers cannot read honestly. The binder
// shows 'note' as a warning and the run records it while 'when' holds (always when "").
struct UnimportedOutput {
    std::string field;                        // FilePath field
    std::string when;                         // condition, docs/schema-grammar.md §4 ("" = always)
    std::string note;                         // why the file stays in the run directory
};
struct OperationBindings {
    std::optional<DataBinding> data;
    std::optional<GridBinding> grid;
    std::optional<VariogramBinding> variogram;
    std::optional<SearchBinding> search;
    std::optional<TransformBinding> transform;
    std::string seed;
    std::string count;
    std::optional<CutoffBinding> cutoffs;
    std::optional<RealizationsBinding> realizations;
    std::vector<GridInputBinding> grid_inputs;   // M5
    std::vector<OutputBinding> outputs;
    std::vector<UnimportedOutput> unimported;    // E18
};

// Parses and validates a "bindings" object (unknown keys rejected: InvalidArgument,
// detail "gw.gslib.bad_binding"). Field existence is checked separately against
// the schema by the binder.
[[nodiscard]] Result<OperationBindings> parse_bindings(const nlohmann::json&);
[[nodiscard]] nlohmann::json encode_bindings(const OperationBindings&);

// Evaluates a "when" condition against current values (field -> number).
[[nodiscard]] Result<bool> evaluate_condition(std::string_view when, const nlohmann::json& values);

}  // namespace gw::gslib
