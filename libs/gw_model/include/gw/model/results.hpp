#pragma once
// =============================================================================
//  gw/model/results.hpp — contract C2: derived result objects that are not
//  grids or variograms (declustering summary, cross-validation, reproduction
//  check)
// =============================================================================
//  Each is stored as its own project object, so it can be re-opened, compared
//  and marked stale. What it was computed from is recorded by the Project
//  (Project::dependencies_of), not in the value.
// =============================================================================

#include "gw/model/experimental.hpp"
#include "gw/model/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gw {

// Summary of one declustering run. The weights themselves are a WeightSet on
// the dataset (Dataset::weights, named weight_set); this object keeps the
// diagnostic curve (declustered mean vs cell size) shown by the UI.
struct DeclusterResult {
    enum class Method : std::uint8_t { Cell, Polygon, GslibDeclus };
    Method method = Method::Cell;
    std::string variable;                 // declustered column
    std::string weight_set;               // name of the WeightSet written to the dataset
    std::vector<double> cell_sizes;       // tried cell sizes (Cell / GslibDeclus)
    std::vector<double> declustered_means;// one per cell size
    double chosen_cell_size = 0.0;        // 0 for Polygon
    double naive_mean = 0.0;
    double declustered_mean = 0.0;
};

// Leave-one-out (or jackknife) cross-validation of an estimator at data points.
struct CrossValidation {
    std::vector<std::size_t> rows;        // dataset row of each validated point
    std::vector<double> true_value;
    std::vector<double> estimate;         // NaN where the point could not be estimated
    std::vector<double> variance;         // kriging variance, same convention as the estimator
    // Summary statistics over the estimated points.
    double mean_error = 0.0;
    double mean_squared_error = 0.0;
    double mean_standardized_squared_error = 0.0;   // ≈ 1 for a consistent model
    double correlation = 0.0;
};

// Fills the summary statistics of a CrossValidation from its true_value,
// estimate and variance vectors: over the points with a finite estimate, ME =
// mean(est − true), MSE = mean((est − true)²), MSSE = mean((est − true)² / var)
// (points with var <= 0 add 0) and the Pearson correlation of true and estimate.
// The one definition for native.krige3d, gs.kriging2d and imported GSLIB kt3d
// cross-validation (H2).
void summarize(CrossValidation& cv);

// Realization reproduction check (link 2): variogram and histogram envelopes
// of a GridStack against the data and the model.
struct ReproductionCheck {
    ExperimentalVariogram data_variogram;              // from the conditioning data
    std::vector<ExperimentalVariogram> realization_variograms;  // one per realization (gridded engine)
    // Per-curve, per-lag envelopes over realizations (same shape as data_variogram.curves).
    std::vector<std::vector<double>> p05, p50, p95;
    // Histogram reproduction: quantiles of data (declustered) vs realizations.
    std::vector<double> quantile_levels;              // e.g. 0.01 … 0.99
    std::vector<double> data_quantiles;
    std::vector<std::vector<double>> realization_quantiles;   // [realization][level]
    // contracts-v4: the stack realizations used (0-based), in the order of
    // realization_variograms / realization_quantiles. Checks saved before
    // schema version 2 read as 0 … n-1.
    std::vector<std::int64_t> realizations;
};

}  // namespace gw
