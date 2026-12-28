#pragma once
// =============================================================================
//  gw/model/experimental.hpp — contract C2: one experimental-variogram result
//  type for every engine (decision D7)
// =============================================================================
//  Engines: Gridding Studio polar grid, VarioWin directional, GSLIB gamv/gam
//  (imported from output files), native gridded (realizations). All produce
//  ExperimentalVariogram, so fitting, display and reproduction checks work the
//  same whatever computed the curve — link 2 of docs/plan.md §2.5.
//
//  Direction convention (docs/conventions.md): GSLIB — azimuth clockwise from
//  north (+Y) in degrees, dip positive upward. The gamv dip sign is settled by
//  an oracle case (open item); adapters convert their own conventions.
// =============================================================================

#include "gw/model/grid.hpp"
#include "gw/model/ids.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace gw {

enum class Estimator : std::uint8_t {
    Semivariogram,              // GSLIB ivtype 1 / GS Classical
    CrossSemivariogram,         // ivtype 2
    Covariance,                 // ivtype 3
    Correlogram,                // ivtype 4
    GeneralRelative,            // ivtype 5
    PairwiseRelative,           // ivtype 6
    Logarithmic,                // ivtype 7
    Madogram,                   // ivtype 8
    Indicator,                  // ivtype 9/10 (continuous / categorical cutoff)
    StandardizedSemivariogram,  // GS Standardized
};

struct Direction3 {
    double azimuth = 0.0;   // degrees CW from north
    double az_tol = 90.0;   // half-angle tolerance
    double bandh = 1e21;    // horizontal bandwidth
    double dip = 0.0;       // degrees, positive up
    double dip_tol = 90.0;
    double bandv = 1e21;    // vertical bandwidth
    friend bool operator==(const Direction3&, const Direction3&) = default;
};

struct LagBin {
    double lag_center = 0.0;      // nominal lag
    double mean_distance = 0.0;   // average pair separation
    // Number of DISTINCT data pairs in the bin, for every engine (contracts-v2, E36):
    // an unordered pair {i, j} counts once, also for omnidirectional curves and
    // symmetric direction tolerances. For cross variograms a pair is one
    // (head sample, tail sample) combination counted once. GSLIB gamv counts an
    // omni pair twice (once per direction of the separation vector); the gamv
    // importer halves those counts. Fitter weights by pairs rely on this.
    std::int64_t pairs = 0;
    double weight_sum = 0.0;      // sum of pair weights (declustering), = pairs when unweighted
    double value = 0.0;           // estimator value
    double head_mean = 0.0, tail_mean = 0.0;
    double head_var = 0.0, tail_var = 0.0;   // NaN when the engine does not report them
};

struct DirectionalCurve {
    Direction3 dir;
    Estimator est = Estimator::Semivariogram;
    std::string head, tail;       // variable names (equal for direct variograms)
    double cutoff = 0.0;          // indicator cutoff (Indicator only)
    std::vector<LagBin> lags;
    // Indicator only: true for a categorical indicator (GSLIB ivtype 10, z == cutoff),
    // false for a continuous one (ivtype 9, the cdf indicator of indicator_code()).
    // Appended last so positional initialisers of C2 stay valid.
    bool categorical = false;
};

// How the lag bins of an ExperimentalVariogram are laid out (D-04). Every engine
// sets it; consumers must not guess it from lags.size() or the engine.
enum class BinLayout : std::uint8_t {
    // Bin k = 0 … nlags is centred on k·lag_spacing (± lag_tol); bin 0 holds the
    // pairs closer than lag_tol (GSLIB gamv lags 2 … nlag+2; vw.directional,
    // gslib.gamv). LagBin::lag_center = k·lag_spacing; empty bins may be dropped.
    CentredOnMultiples,
    // Bin k = 0 … nlags−1 is the half-open interval [k·lag, (k+1)·lag);
    // lag_center = (k + ½)·lag_spacing (gs.polar_grid).
    HalfOpenFromZero,
    // Lag k = 1 … nlags is exactly k grid steps of the curve's direction;
    // lag_center = mean_distance = k·|step| (native.gridded, GSLIB gam). There is
    // no zero lag; lag_spacing is the first curve's |step| (curves may differ).
    GridSteps,
};

struct ExperimentalVariogram {
    enum class Engine : std::uint8_t { PolarGrid, Directional, GslibGamv, GslibGam, Gridded };
    Engine engine = Engine::Directional;
    std::vector<DirectionalCurve> curves;
    double lag_spacing = 0.0, lag_tol = 0.0;
    int nlags = 0;
    BinLayout bin_layout = BinLayout::CentredOnMultiples;
    // True when the (indicator) semivariogram values were divided by the data
    // variance (GSLIB isill = 1, ExpVarParams::standardize_sill). A fitted model
    // then has a total sill near 1, not the data variance (M2).
    bool standardized = false;
};

// The stored name of a layout (.gwproj "bin_layout", run records).
[[nodiscard]] constexpr const char* bin_layout_name(BinLayout b) noexcept {
    switch (b) {
        case BinLayout::HalfOpenFromZero: return "half_open_from_zero";
        case BinLayout::GridSteps: return "grid_steps";
        default: return "centred_on_multiples";
    }
}

// The layout each engine writes (also the default for objects saved before
// bin_layout was stored).
[[nodiscard]] constexpr BinLayout default_bin_layout(ExperimentalVariogram::Engine e) noexcept {
    switch (e) {
        case ExperimentalVariogram::Engine::PolarGrid: return BinLayout::HalfOpenFromZero;
        case ExperimentalVariogram::Engine::GslibGam:
        case ExperimentalVariogram::Engine::Gridded: return BinLayout::GridSteps;
        default: return BinLayout::CentredOnMultiples;
    }
}

// The bin of separations around h = 0 (bin 0 of BinLayout::CentredOnMultiples).
// Reproduction checks and fits drop it; it does not exist in the other layouts.
[[nodiscard]] constexpr bool is_zero_lag(const LagBin& b) noexcept {
    return b.lag_center <= 1e-12 && b.lag_center >= -1e-12;
}

// Continuous indicator coding at a cutoff (D-05): the GSLIB cdf convention of
// ik3d, sisim and postik, i(z; c) = 1 if z <= c, else 0. A value equal to the
// cutoff counts as "below". Used by vw.directional, native.gridded, sisim and
// the reproduction check. (GSLIB gamv/gam code ivtype 9 as 0 if z < c, else 1:
// the complement, with ties above; the Workbench schemas do not run those types.)
[[nodiscard]] constexpr double indicator_code(double z, double cutoff) noexcept {
    return z <= cutoff ? 1.0 : 0.0;
}

// Variogram map / volume (GSLIB varmap; native 2D/3D lag-grid map).
struct VariogramMap {
    GridDef lag_grid;                 // centred on lag (0,0,0)
    Estimator est = Estimator::Semivariogram;
    std::string head, tail;
    std::vector<double> values;       // lag_grid.cell_count(); NaN = no pairs
    std::vector<std::int64_t> pairs;  // the pairs behind the cell's value; each unordered pair
                                      // appears in the cells of h and −h. GSLIB varmap: the pairs
                                      // whose separation falls in the cell. Sector rasters
                                      // (gs.polar_grid.map): the pairs of the cell's sector/lag
                                      // bin, repeated over the bin's cells (not additive). The
                                      // producing run's notes say which (leftovers, D-06).
    bool standardized = false;        // values divided by the data variance (GSLIB isill = 1), M2
    // Nominal request the map was computed for (M4/D-06), so viewers need not
    // guess the layout from lag_grid: the lag spacing and the lag count per half
    // axis (x). gs.polar_grid.map rasterises with cells of lag/2 (4·nlags + 1 per
    // axis); GSLIB varmap has cells of one lag (2·nlags + 1). 0 = not recorded
    // (objects saved before these fields).
    double lag_spacing = 0.0;
    int nlags = 0;
};

}  // namespace gw
