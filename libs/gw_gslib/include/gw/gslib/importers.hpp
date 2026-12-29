#pragma once
// =============================================================================
//  gw/gslib/importers.hpp — GSLIB output files → session value types
// =============================================================================
//  Pure parsers (no Project): the RunOrchestrator calls them for each declared
//  output (schema outputs[].kind) and commits the results as project objects.
//  They are also usable on their own (tests, "open GSLIB file").
//
//    grid           GeoEAS grid → Grid (UNEST → NaN, GridDef = the unshifted grid)
//    realizations   GeoEAS grid × nreal → GridStack (float32 file at 'storage')
//    gamv           gamv output → ExperimentalVariogram (engine GslibGamv);
//                   omnidirectional pair counts are halved (LagBin.pairs =
//                   distinct pairs, contracts-v2 E36); lag il is centred on
//                   (il − 2)·xlag (BinLayout::CentredOnMultiples)
//    gam            gam output → ExperimentalVariogram (engine GslibGam): one
//                   curve per grid step (ixd, iyd, izd), lag k at k·|step|
//                   (BinLayout::GridSteps), pairs counted once
//    cross_validation  kt3d koption = 1 output → CrossValidation (H2)
//    varmap         varmap output → one VariogramMap per variogram
//    points         GeoEAS points → the columns a program appended to the data
//    trn            .trn (z, y) table → TransformTable
//    declus         declus summary → DeclusterResult (weights come via points)
//    vmodel         vmodel output → model curves (one per direction)
//    postsim        band names of postsim / postsim2 grids (native names, E-WS11-7)
//    headerless_grid  grid file without a GeoEAS header (dual3d) → Grid (E18)
//    stratigraphic_grid  GridDef of a stratigraphic Z axis (fluvsim, E18)
//    snapshot_counts / last_snapshots  anneal's snapshot file → final images (E18)
//  and the input side of postsim: a GridStack written as a GSLIB realizations file.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/results.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gw::gslib::importers {

inline constexpr std::string_view kBadOutput = "gw.gslib.bad_output";   // output file malformed

// ---- grids ------------------------------------------------------------------------------
[[nodiscard]] Result<Grid> grid(const std::filesystem::path&, const GridDef&, std::optional<double> unest);
[[nodiscard]] Result<GridStack> realizations(const std::filesystem::path&, const GridDef&, std::int64_t nreal,
                                             std::optional<double> unest, const std::filesystem::path& storage);

// ---- E18: layouts outside the GeoEAS readers ---------------------------------------------
// A grid file without any header (dual3d koption = 0, dual.f: 'write(lout,*) est'):
// exactly def.cell_count() whitespace-separated numbers in GSLIB order (x fastest),
// one band named 'band'. Values at 'unest' or >= 1e21 become NaN.
[[nodiscard]] Result<Grid> headerless_grid(const std::filesystem::path&, const GridDef&, const std::string& band,
                                           std::optional<double> unest = std::nullopt);
// x and y of 'xy'; Z = nz layers of the relative stratigraphic position in [0, 1):
// zsiz = 1/nz, zmn = zsiz/2 (fluvsim.f, readparm: 'zsiz = 1.0 / real(nz)', 'zmn = 0.5 * zsiz').
[[nodiscard]] GridDef stratigraphic_grid(const GridDef& xy, std::int64_t nz);
// Snapshots anneal writes per realization (anneal.f, subroutine sim): one every
// 'interval' iterations and one when it stops (tolerance reached or the last
// iteration), so a realization that ran K iterations has (K - 1) / interval + 1.
// K comes from the console, one line " Working on <iteration> objective function:"
// per iteration, a new realization starting again at iteration 1. When
// interval >= max_iterations every realization has exactly one snapshot and the
// console is not needed. nullopt when interval or max_iterations is < 1, or the
// console does not show exactly nreal realizations.
[[nodiscard]] std::optional<std::vector<std::int64_t>> snapshot_counts(const std::vector<std::string>& console,
                                                                       std::int64_t nreal, std::int64_t interval,
                                                                       std::int64_t max_iterations);
// GeoEAS file (first column read) holding counts[r] blocks of def.cell_count()
// values for realization r, in order; the last block of each realization is
// written into a new GridStack at 'storage'. The record count must be
// sum(counts) x cells. Empty 'counts': one realization, the last block of the file.
[[nodiscard]] Result<GridStack> last_snapshots(const std::filesystem::path&, const GridDef&,
                                               const std::vector<std::int64_t>& counts, std::optional<double> unest,
                                               const std::filesystem::path& storage);

// ---- experimental variograms ------------------------------------------------------------
struct VariogramSpec {
    int tail = 1, head = 1;      // 1-based variable numbers (order of the data columns line)
    int ivtype = 1;              // GSLIB variogram type
    double cutoff = 0.0;         // indicator types
};
struct GamvSetup {
    std::vector<Direction3> directions;
    double xlag = 1.0, xltol = 0.5;
    int nlag = 10;
    std::vector<VariogramSpec> variograms;
    std::vector<std::string> variable_names;   // per variable number (1-based → index 0), may be empty
    bool standardized = false;                 // isill = 1: sills divided by the data variance (M2)
};
// Reads ndir/directions/nlag/xlag/xltol/variograms/isill from gamv form values. The
// variogram items carry tailVar/headVar/variogramType (+ optional "cutoff").
[[nodiscard]] Result<GamvSetup> gamv_setup(const nlohmann::json& values);
[[nodiscard]] Result<Estimator> estimator_of(int ivtype);
[[nodiscard]] Result<ExperimentalVariogram> gamv(const std::filesystem::path&, const GamvSetup&);
[[nodiscard]] Result<ExperimentalVariogram> gamv_text(std::string_view text, const GamvSetup&);

// gam (regular grid): directions are grid steps in cells; the cell sizes turn them
// into azimuth/dip and lag distances (engines::gridded::step_direction).
struct GamStep {
    int dx = 1, dy = 0, dz = 0;
};
struct GamSetup {
    std::vector<GamStep> steps;
    double xsiz = 1.0, ysiz = 1.0, zsiz = 1.0;
    int nlag = 10;
    std::vector<VariogramSpec> variograms;
    std::vector<std::string> variable_names;
    bool standardized = false;
};
// Reads ndir/directions (ixd, iyd, izd)/nlag/xsiz/ysiz/zsiz/isill/variograms from gam form values.
[[nodiscard]] Result<GamSetup> gam_setup(const nlohmann::json& values);
[[nodiscard]] Result<ExperimentalVariogram> gam(const std::filesystem::path&, const GamSetup&);
[[nodiscard]] Result<ExperimentalVariogram> gam_text(std::string_view text, const GamSetup&);

struct VarmapSetup {
    int nxlag = 1, nylag = 1, nzlag = 0;
    double dxlag = 1.0, dylag = 1.0, dzlag = 1.0;
    std::vector<VariogramSpec> variograms;
    std::vector<std::string> variable_names;
    bool standardized = false;   // isill = 1
};
[[nodiscard]] Result<VarmapSetup> varmap_setup(const nlohmann::json& values);
[[nodiscard]] Result<std::vector<VariogramMap>> varmap(const std::filesystem::path&, const VarmapSetup&);

// ---- points --------------------------------------------------------------------------------
// Columns of a GSLIB points output that are new relative to the exported input:
// when the output starts with the exported column names, the columns after
// them; otherwise every column. rows must equal 'expected_rows'. Values at
// 'unest' or >= 1e21 become NaN.
struct AppendedColumns {
    std::vector<Column> columns;
    bool prefix_matched = false;
};
[[nodiscard]] Result<AppendedColumns> points(const std::filesystem::path&, const std::vector<std::string>& exported_names,
                                             std::size_t expected_rows, std::optional<double> unest);

// ---- cross-validation (kt3d koption = 1) ------------------------------------------------------
// kt3d writes one line per row of the data file, in file order: X, Y, Z, True,
// Estimate, EstimationVariance, Error (f12.3; -999 = not estimated; '****' for
// values that do not fit, e.g. a missing true value). 'truth' is the dataset
// variable per row (exact values, NaN = no datum): rows with NaN truth are not
// validated points and are skipped. The output must have truth.size() lines.
// The summary is computed with gw::summarize (results.hpp).
[[nodiscard]] Result<CrossValidation> cross_validation(const std::filesystem::path&, const std::vector<double>& truth);
[[nodiscard]] Result<CrossValidation> cross_validation_text(std::string_view text, const std::vector<double>& truth);

// ---- transform tables ------------------------------------------------------------------------
// (z, y) pairs, one per line (GSLIB .trn); the tails/zmin/zmax are filled by the caller.
[[nodiscard]] Result<TransformTable> trn(const std::filesystem::path&);
// Writes a .trn file (z y per line, shortest exact round-trip text).
[[nodiscard]] Result<void> write_trn(const std::filesystem::path&, const TransformTable&);

// ---- realizations as GSLIB input (postsim) --------------------------------------------------
// GeoEAS file with one column, nreal blocks of def.cell_count() values
// (realization-major, x fastest); NaN is written as 'unest' (default
// exchange::kMissingLow = -1e30, below every tmin: postsim trims only below tmin, D-01).
[[nodiscard]] Result<void> write_realizations(const std::filesystem::path&, const GridStack&, double unest = -1.0e30,
                                              const std::string& title = "realizations");

// ---- postsim ----------------------------------------------------------------------------------
// Band names of a postsim ("postsim": every option appends the variance) or
// postsim2 ("postsim2": only the requested statistic) output for 'iout', named
// like the native postsim (E-WS11-7): 1 {etype, variance}; 2 {prob_above,
// mean_above, mean_below, variance}; 3 {quantile, variance}; 4 {lower, upper,
// variance}; 5 (conditional variance) {etype, variance} for postsim, {variance}
// for postsim2. Empty for another program or an unknown option.
[[nodiscard]] std::vector<std::string> postsim_band_names(std::string_view program, int iout);

// ---- declus summary -----------------------------------------------------------------------------
[[nodiscard]] Result<DeclusterResult> declus_summary(const std::filesystem::path&);
// declus.f's optimum (N-69): start at (cell size 0, naive mean), take a size only
// when its mean is strictly better (lower, or higher with maximize); with
// ncell == 1 every size is taken, so the last one wins. Sets chosen_cell_size
// and declustered_mean.
void declus_choose_optimum(DeclusterResult&, bool maximize, int ncell);

// ---- vmodel ---------------------------------------------------------------------------------------
// One curve per direction: LagBin.mean_distance = lag distance, value = γ, pairs = 0.
[[nodiscard]] Result<std::vector<DirectionalCurve>> vmodel(const std::filesystem::path&);

}  // namespace gw::gslib::importers
