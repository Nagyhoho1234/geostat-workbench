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
};

struct ExperimentalVariogram {
    enum class Engine : std::uint8_t { PolarGrid, Directional, GslibGamv, GslibGam, Gridded };
    Engine engine = Engine::Directional;
    std::vector<DirectionalCurve> curves;
    double lag_spacing = 0.0, lag_tol = 0.0;
    int nlags = 0;
};

// Variogram map / volume (GSLIB varmap; native 2D/3D lag-grid map).
struct VariogramMap {
    GridDef lag_grid;                 // centred on lag (0,0,0)
    Estimator est = Estimator::Semivariogram;
    std::string head, tail;
    std::vector<double> values;       // lag_grid.cell_count(); NaN = no pairs
    std::vector<std::int64_t> pairs;  // distinct pairs whose separation falls in the cell; each
                                      // unordered pair appears in the cells of h and −h
};

}  // namespace gw
