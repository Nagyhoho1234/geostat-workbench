#pragma once
// =============================================================================
//  gw/engines/reproduction.hpp — realization reproduction checks (link 2, WS12)
// =============================================================================
//  build_check(): picks realizations of a GridStack, computes their gridded
//  variograms along the directions of the data's experimental variogram and
//  the histogram quantiles, and returns a gw::ReproductionCheck:
//
//    data_variogram          the given experimental variogram of the data; or,
//                            without one, a template over the grid axes with
//                            the gridded lags (pairs 0, value NaN)
//    realization_variograms  one per realization: each data curve's direction
//                            mapped to the nearest grid step (gridded::
//                            nearest_step), lags k·|step| up to the data
//                            curve's last lag
//    p05 / p50 / p95         per data curve and data lag: the realization
//                            values interpolated linearly in distance at the
//                            data lag (mean_distance when it has pairs, else
//                            lag_center; γ(0) = 0 for semivariograms); NaN
//                            beyond the realization lags
//    quantile_levels         default_quantile_levels() unless given
//    data_quantiles          weighted quantiles of the data (declustering
//                            weights when a weight set is given), midpoint
//                            cdf (GSLIB convention), linear interpolation
//    realization_quantiles   unweighted node quantiles per realization
//
//  summarize() derives comparison statistics from a check (and the model), so
//  a re-opened check shows the same numbers without storing them.
// =============================================================================

#include "gw/engines/gridded.hpp"
#include "gw/model/dataset.hpp"
#include "gw/model/results.hpp"
#include "gw/model/variogram.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gw::engines::reproduction {

inline constexpr std::string_view kNoInput = "gw.reproduction.no_input";

struct CheckInputs {
    const GridStack* stack = nullptr;              // required
    std::vector<std::int64_t> realizations;        // 0-based; empty = all
    const Dataset* data = nullptr;                 // for the histogram (optional)
    std::string variable;                          // data column
    std::optional<std::string> weight_set;         // declustering weights (declustered histogram)
    const ExperimentalVariogram* data_variogram = nullptr;   // optional
    gridded::GriddedParams gridded;                // estimator, trimming; steps/nlags used without a data variogram
    std::vector<double> quantile_levels;           // empty = default_quantile_levels()
};

[[nodiscard]] std::vector<double> default_quantile_levels();
// Quantiles at `levels` of the finite values (weights: one per value, or empty
// for equal weights; non-positive weights drop the value).
[[nodiscard]] std::vector<double> weighted_quantiles(std::span<const double> values, std::span<const double> weights,
                                                     std::span<const double> levels);

[[nodiscard]] Result<ReproductionCheck> build_check(const CheckInputs&, JobContext&);

struct CurveStats {
    std::string label;                 // "az 0 dip 0"
    std::size_t lags = 0;              // data lags with an envelope value
    double inside_fraction = 0;        // data values inside [P05, P95] (lags with data pairs)
    double mean_abs_rel_dev = 0;       // mean |P50 − data| / data sill estimate
    double model_rms = std::numeric_limits<double>::quiet_NaN();  // RMS(P50 − γ_model) / model sill
};
struct ReproductionStats {
    std::size_t realizations = 0;
    std::vector<CurveStats> curves;
    // Histogram: per level the median realization quantile vs the data quantile.
    double hist_inside_fraction = 0;   // data quantiles inside the realization P05–P95 band
    double hist_max_abs_dev = 0;       // max |median − data| / (data q95 − q05) over levels 0.05…0.95 (tails excluded)
    double data_median = std::numeric_limits<double>::quiet_NaN();
    double realization_median = std::numeric_limits<double>::quiet_NaN();
};
[[nodiscard]] ReproductionStats summarize(const ReproductionCheck&, const VariogramModel* model = nullptr);

}  // namespace gw::engines::reproduction
