#pragma once
// =============================================================================
//  gw/model/lmc_fit.hpp — fitting a linear model of coregionalization
//  (leftovers round, item 3)
// =============================================================================
//  Goulard & Voltz (1992): the basic structures (type, range, anisotropy) are
//  given; the coefficient matrices B_0 (nugget) and B_k minimise
//      Σ_(i,j) Σ_h w_ij(h) (γ̂_ij(h) − Σ_k b_k,ij g_k(h))²
//  over positive semi-definite B_k. Each iteration updates one B_k from the
//  residual of the others (weighted least squares per entry) and projects it
//  onto the PSD cone (nearest_psd: negative eigenvalues set to 0). With equal
//  weights for all pairs (i, j) at a lag this is the original algorithm; with
//  per-pair weights (pair counts differ between direct and cross curves) it is
//  the usual approximation (Emery 2010), which keeps every B_k PSD.
//  g_k is the unit-sill structure k at the separation of the bin (mean pair
//  distance along the curve's azimuth and dip); the zero-lag bin and empty bins
//  are skipped. The result is a CoregionalizationModel in the full layout.
// =============================================================================

#include "gw/model/experimental.hpp"
#include "gw/model/variogram.hpp"

#include <string>
#include <vector>

namespace gw {

struct LmcFitCurve {
    std::size_t i = 0, j = 0;   // variable indices (either order); i == j for a direct curve
    DirectionalCurve curve;     // semivariogram (direct) or cross semivariogram
};

struct LmcFitInput {
    std::vector<std::string> variables;
    std::vector<Structure> basic;    // the basic structures; sills are ignored
    bool fit_nugget = true;
    std::vector<LmcFitCurve> curves; // at least one per pair (i, j), i <= j
    enum class Weight { Pairs, PairsOverDistanceSquared, Equal } weight = Weight::Pairs;
    int max_iterations = 500;
    double tolerance = 1e-12;        // change of the weighted sum of squares per iteration, relative to Σ w γ̂²
};

struct LmcFitResult {
    CoregionalizationModel model;
    int iterations = 0;
    bool converged = false;
    double weighted_ss = 0.0;        // the minimised criterion
    std::vector<std::string> notes;
};

// gw.convert.invalid_model (no variables / structures, bad structure, missing
// pair, curve index out of range, no usable lag).
[[nodiscard]] Result<LmcFitResult> fit_lmc_goulard_voltz(const LmcFitInput&);

}  // namespace gw
