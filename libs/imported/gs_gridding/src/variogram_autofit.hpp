#pragma once
// =============================================================================
//  gs_gridding/variogram_autofit.hpp — Task T-037: Powell AutoFit engine for
//  variogram models (Cressie WLS, L1, Default objectives, parameter bounds /
//  freeze, live cancellation).
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §2.3 (Cressie 1991 Sec.
//  2.6.2, Press et al. Sec. 10.1) and Doc 02 §3.10 (`autofit_variogram`).
//
//  The objective is evaluated over every populated polar cell j of the
//  experimental variogram grid with mean lag radius d_j > 0, d_j <= D_max
//  (all cells when D_max <= 0), pair count N_j, experimental value gamma_hat_j
//  (selected estimator, Classical semivariogram by default) and model value
//  gamma_j(theta) = model.evaluate(d_j cos alpha_j, d_j sin alpha_j):
//
//    Default (unweighted LSQ)  Phi = sum_j (gamma_hat_j - gamma_j)^2
//    CressieWLS                Phi = sum_j N_j * ((gamma_hat_j - gamma_j) / gamma_j)^2
//    L1                        Phi = sum_j sqrt(N_j) * |gamma_hat_j - gamma_j|
//
//  Optimizer: derivative-free Powell (coordinate direction-set + net-step
//  line search) where every 1D line minimization is a bounded Brent search
//  clamped to the parameter limits [Min, Max]. A parameter with Min == Max
//  (or `frozen == true`) is held fixed. Termination: relative objective change
//  |dPhi| / Phi < TargetPrecision, MaxIterations, or JobContext cancellation.
//
//  Parameter ordering (the vector returned by default_autofit_parameters):
//    [0]                   "nugget"                     -> model.nugget_micro
//    then, for each component i in model.components:
//      "component[i].scale"                            -> scale
//      "component[i].range"   (omitted for Nugget)     -> range
//      "component[i].power"   (Power components only)  -> power
//      "component[i].ratio"   (omitted for Nugget)     -> anisotropy.ratio
//      "component[i].angle"   (omitted for Nugget)     -> anisotropy.angle_degrees
//  Component types come from initial_model and are never changed by the fit;
//  model.nugget_error is preserved from initial_model.
//
//  `Default` objective is the plain unweighted least-squares sum; the default
//  choice in AutoFitConfig is CressieWLS.
// =============================================================================

#include "variogram_models.hpp"

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

// --- Objective functions (Doc 03 §2.3) ---------------------------------------
enum class AutoFitObjective : std::uint8_t {
    Default = 0,     // unweighted least squares: sum (gamma_hat - gamma)^2
    CressieWLS = 1,  // sum N_j * ((gamma_hat - gamma) / gamma)^2
    L1 = 2,          // sum sqrt(N_j) * |gamma_hat - gamma|
};

[[nodiscard]] inline constexpr std::string_view
autofit_objective_name(AutoFitObjective o) noexcept {
    switch (o) {
        case AutoFitObjective::Default:    return "Default";
        case AutoFitObjective::CressieWLS: return "CressieWLS";
        case AutoFitObjective::L1:         return "L1";
    }
    return "Unknown";
}

// --- Parameter description -----------------------------------------------------
// `min == max` (or `frozen == true`) freezes the parameter: it is excluded
// from the optimizer and keeps `value` (clamped into [min, max]).
struct AutoFitParameter {
    std::string name;
    double value{0.0};
    double min{0.0};
    double max{1.0};
    bool frozen{false};

    [[nodiscard]] bool is_frozen() const noexcept { return frozen || min == max; }
};

// --- AutoFit configuration -----------------------------------------------------
struct AutoFitConfig {
    AutoFitObjective objective{AutoFitObjective::CressieWLS};
    VariogramEstimator estimator{VariogramEstimator::Classical};
    // Cells with mean radius > max_distance are ignored; <= 0 uses all cells.
    double max_distance{0.0};
    // Convergence: |dPhi| / Phi < target_precision.
    double target_precision{1e-5};
    // Maximum number of Powell iterations (direction-set sweeps).
    int max_iterations{200};
    // Bounded Brent 1D line-search settings.
    int brent_max_iterations{100};
    double brent_tolerance{1e-6};  // relative to (1 + |a| + |b|) of the 1D bracket
    // Template model: component types, preserved nugget_error, and initial
    // values when `parameters` is empty.
    VariogramModel initial_model{};
    // Optional explicit bounds/values in the canonical parameter order
    // (see file header). Empty => default bounds derived from the grid data
    // and the initial model values. Size must match the canonical layout.
    std::vector<AutoFitParameter> parameters{};
    // When true, expose `model.nugget_error` as an optimizable parameter
    // ("nugget_error", placed immediately after "nugget") in the canonical layout.
    bool optimize_nugget_error{false};
};

// --- AutoFit result -------------------------------------------------------------
struct AutoFitResult {
    VariogramModel model;                  // fitted model (validated)
    std::vector<AutoFitParameter> parameters;  // final parameter vector
    double objective{0.0};                 // objective at `model`
    double initial_objective{0.0};         // objective at the starting point
    double relative_change{0.0};           // final |dPhi| / Phi
    int iterations{0};                     // Powell iterations performed
    int evaluations{0};                    // objective evaluations
    int cells_used{0};                     // polar cells included in the fit
    bool converged{false};                 // target precision / all frozen
};

// Default bounds for the canonical parameter layout of `model`, derived from
// the experimental cells (bounded by max_distance when > 0):
//   nugget / scale : [0, 4 * max experimental value]
//   range          : [1e-4 * D_max, 2 * D_max]
//   power          : [0.01, 1.99]
//   ratio          : [1, 10]
//   angle          : [0, 180] degrees
// Values are clamped into their bounds. `model` supplies the initial values.
[[nodiscard]] std::vector<AutoFitParameter>
default_autofit_parameters(const PolarVariogramGrid& grid, const VariogramModel& model,
                           double max_distance = 0.0,
                           VariogramEstimator estimator = VariogramEstimator::Classical,
                           bool include_nugget_error = false);

// Objective value of `model` over the experimental polar cells (Doc 03 §2.3).
// Returns InvalidArgument when no usable cell remains.
[[nodiscard]] gs::core::Result<double>
evaluate_autofit_objective(const PolarVariogramGrid& grid, const VariogramModel& model,
                           AutoFitObjective objective, double max_distance = 0.0,
                           VariogramEstimator estimator = VariogramEstimator::Classical);

// Rebuild a model from a canonical parameter vector (component layout taken
// from `base`). Validates bounds domain and returns the resulting model after
// checking VariogramModel::validate().
[[nodiscard]] gs::core::Result<VariogramModel>
model_from_parameters(const VariogramModel& base,
                      std::span<const AutoFitParameter> parameters);

// Full AutoFit run returning diagnostics.
// Returns InvalidArgument for an empty/unusable grid, malformed parameters or
// invalid configuration, and Cancelled when `ctx` is cancelled (checked during
// every Powell iteration and inside every 1D line search).
[[nodiscard]] gs::core::Result<AutoFitResult>
autofit_variogram_ex(const PolarVariogramGrid& grid, const AutoFitConfig& config,
                     gs::core::JobContext& ctx);
[[nodiscard]] gs::core::Result<AutoFitResult>
autofit_variogram_ex(const PolarVariogramGrid& grid, const AutoFitConfig& config);

// Doc 02 contract: `Result<VariogramModel> autofit_variogram(grid, config, ctx)`.
[[nodiscard]] gs::core::Result<VariogramModel>
autofit_variogram(const PolarVariogramGrid& grid, const AutoFitConfig& config,
                  gs::core::JobContext& ctx);
[[nodiscard]] gs::core::Result<VariogramModel>
autofit_variogram(const PolarVariogramGrid& grid, const AutoFitConfig& config);

}  // namespace gs::gridding
