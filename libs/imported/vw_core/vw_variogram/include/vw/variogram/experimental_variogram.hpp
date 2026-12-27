// VarioWinReborn/src/core/vw_variogram/include/vw/variogram/experimental_variogram.hpp
#pragma once

#include <functional>
#include <optional>
#include <stdexcept>
#include <vector>

#include "vw/types/dataset.hpp"
#include "vw/types/experimental_variogram.hpp"

namespace vw::variogram {

struct DirectionalParams {
    // Math convention: 0 = East (+X), increasing counterclockwise.
    double directionDeg = 0.0;
    double angleToleranceDeg = 22.5;
    // Unset (default) means this is a 2D direction (existing behavior,
    // existing math, byte-identical). When set, the dataset queried with
    // this direction must be 3D (Dataset::is3D()); a 3D dataset queried
    // with a direction that leaves this unset is also rejected (see
    // computeExperimentalVariogram's doc comment below) -- "which vertical
    // slice" would otherwise be ambiguous rather than defaulting to
    // something implicit.
    std::optional<double> dipDeg = std::nullopt;

    // GW-ADAPT: GSLIB gamv bandwidths. bandwidthH is the maximum horizontal
    // deviation of a pair from the direction line, bandwidthV the maximum
    // deviation perpendicular to the dip direction in the vertical plane
    // (gamv's bandh / bandv). The default (1e21) means unlimited, so the
    // original 2D/3D paths are unchanged unless a bandwidth is set.
    double bandwidthH = 1e21;
    double bandwidthV = 1e21;
    // GW-ADAPT: gamv dip tolerance (degrees). Used only by
    // computeExperimentalVariogramGslib below; the original 3D path keeps
    // its single tolerance cone (angleToleranceDeg).
    double dipToleranceDeg = 90.0;
};

// GW-ADAPT: thrown by the compute functions when ComputeParams::isCancelled
// returns true.
class ComputationCancelled : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct ComputeParams {
    double lagSpacing = 0.0;
    // <= 0 means "default to lagSpacing / 2", matching gamv.f's xltol default.
    double lagTolerance = -1.0;
    int numLags = 10;
    std::vector<DirectionalParams> directions;

    // GW-ADAPT: cancellation and progress hooks (Workbench JobContext).
    // isCancelled is polled once per tail point; when it returns true the
    // computation stops and throws ComputationCancelled. progress receives
    // the completed fraction in [0, 1] (about 100 calls per run). Both are
    // optional; empty functions leave the computation unchanged.
    std::function<bool()> isCancelled;
    std::function<void(double)> progress;
};

// Pairs with h == 0 (coincident locations) are assigned to lag bin 0 for every
// requested direction, since direction is undefined at zero distance.
//
// Dimensionality: dataset.is3D() selects between two completely separate
// code paths -- 2D (existing, unchanged) or 3D (new). Throws
// std::invalid_argument if any direction's dipDeg presence disagrees with
// dataset.is3D(): a 3D dataset requires EVERY direction to have dipDeg set,
// and a 2D dataset requires NONE of them to. Mixing is not allowed --
// "which vertical slice" would be ambiguous for a 2D-only direction against
// 3D data, and a dip angle is meaningless against 2D data.
vw::ExperimentalVariogram computeExperimentalVariogram(const Dataset& dataset,
                                                         int variableIndex,
                                                         const ComputeParams& params);

// GW-ADAPT: the same experimental variogram with GSLIB gamv's pair-selection
// semantics, used by the Workbench adapter (gw_engines vw.directional) so the
// native result matches GSLIB gamv lag for lag:
//   * lag bins: a pair is added to EVERY bin k with |h - k*lagSpacing| <=
//     lagTolerance (bins may overlap when lagTolerance > lagSpacing/2), and
//     pairs beyond (numLags - 0.5)*lagSpacing are ignored. Bin k corresponds
//     to gamv lag k+2; pairs at zero separation (gamv lag 1) are not counted;
//   * direction: azimuth tolerance on the horizontal projection, horizontal
//     bandwidth, dip tolerance and vertical bandwidth tested separately
//     (gamv), angleToleranceDeg >= 90 means omnidirectional, a tolerance <= 0
//     means 45 degrees (gamv). dipDeg may be unset (taken as 0) and is honoured
//     for 2D data too (dz = 0), as in gamv with no Z column;
//   * omnidirectional curves count each pair in both orders for the
//     head/tail statistics (gamv), but pairCount, meanDistance and
//     pairWeightSum count each pair once;
//   * meanHead/meanTail/varHead/varTail follow gamv's head/tail assignment
//     (the value at the start of the pair along +direction is the "head").
// Pair weights (DataPoint::weight, w_i*w_j) are applied exactly as in
// computeExperimentalVariogram. Works for 2D and 3D datasets.
vw::ExperimentalVariogram computeExperimentalVariogramGslib(const Dataset& dataset,
                                                             int variableIndex,
                                                             const ComputeParams& params);

} // namespace vw::variogram
