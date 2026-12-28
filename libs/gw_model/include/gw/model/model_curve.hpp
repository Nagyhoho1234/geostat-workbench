#pragma once
// =============================================================================
//  gw/model/model_curve.hpp — model curves for overlays and checks
//  (contracts-v3, additive)
// =============================================================================
//  A model curve is not a project object: it is recomputed from the
//  VariogramModel whenever it is shown (the model object is the single source;
//  docs/open-decisions.md "model curves not stored"). GSLIB vmodel output
//  (gw::gslib::importers::vmodel) has the same layout, so an imported vmodel
//  curve can be compared with model_curve() lag by lag.
// =============================================================================

#include "gw/model/experimental.hpp"
#include "gw/model/variogram.hpp"

#include <vector>

namespace gw {

// gamma of the model along a direction (azimuth CW from north, dip positive
// up, degrees) at the separations k·lag, k = 1..nlags (vmodel's lags; lag 0 is
// omitted because gamma(0) = 0 by definition). Each LagBin has lag_center =
// mean_distance = k·lag, value = gamma, pairs = 0. Tolerances of 'dir' are
// copied but not used. est = Semivariogram; head/tail empty.
[[nodiscard]] DirectionalCurve model_curve(const VariogramModel& model, const Direction3& dir, double lag,
                                           int nlags);

// One model curve per curve of an experimental variogram, along the same
// direction, lag spacing and lag count (head/tail copied).
[[nodiscard]] std::vector<DirectionalCurve> model_curves_like(const VariogramModel& model,
                                                              const ExperimentalVariogram& ev);

}  // namespace gw
