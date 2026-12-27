#pragma once
// =============================================================================
//  gs_gridding/variogram_exp.hpp — Task T-035: Polar Variogram Grid
//  (default 180 angular x 100 radial cells), OLS linear / quadratic
//  detrending and the 4 experimental variogram estimators.
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §1 and §2.1
//  (Pannatier 1996 p. 39, Cressie 1991).
//
//  Pairs (z_head, z_tail) are oriented into the upper half-plane
//  [0 deg, 180 deg) (after the anisotropic working-space transform the head
//  point is the one with the larger transformed `v`, ties broken by larger
//  `u`), and each unordered sample pair is accumulated exactly once into the
//  polar cell (r_k, alpha_m) of its head-to-tail displacement:
//
//      r_k     = [k * dr, (k + 1) * dr),   dr = max_distance / radial_bins
//      alpha_m = [m * dalpha, (m + 1) * dalpha),  dalpha = pi / angular_bins
//
//  Per cell (N = count, head values z_i, tail values z'_i):
//    1. Classical (Matheron):   gamma(h)      = 1/(2N) * sum (z_i - z'_i)^2
//    2. Standardized:           gamma_std(h)  = gamma(h) / (sigma_head sigma_tail)
//    3. Covariance:             C(h)          = 1/N * sum z_i z'_i
//                                              - mean_head * mean_tail
//    4. Correlation:            rho(h)        = C(h) / (sigma_head sigma_tail)
//
//  Variances are population variances (divide by N); when either standard
//  deviation is zero (e.g. a single-pair cell) the standardized variogram and
//  the correlogram are reported as 0.0 (check `count`).
//
//  Determinism: cell accumulators are filled serially over the pair index
//  order (i < j), so results are bit-reproducible and match a brute-force
//  Matheron pair enumeration to < 1e-12.
// =============================================================================

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace gs::gridding {

// --- Estimators --------------------------------------------------------------
enum class VariogramEstimator : std::uint8_t {
    Classical = 0,     // Matheron semivariogram gamma(h)
    Standardized = 1,  // dimensionless gamma(h) / (sigma_head * sigma_tail)
    Covariance = 2,    // autocovariance / cross-covariance C(h)
    Correlation = 3,   // autocorrelation (correlogram) rho(h)
};

[[nodiscard]] inline constexpr std::string_view estimator_name(VariogramEstimator e) noexcept {
    switch (e) {
        case VariogramEstimator::Classical:    return "Classical";
        case VariogramEstimator::Standardized: return "Standardized";
        case VariogramEstimator::Covariance:   return "Covariance";
        case VariogramEstimator::Correlation:  return "Correlation";
    }
    return "Unknown";
}

// --- Anisotropic working-space transform (Doc 03 §1) -------------------------
//   u =  cos(theta) dx + sin(theta) dy
//   v = -rho sin(theta) dx + rho cos(theta) dy
// with rho = ratio >= 1 and theta = angle_degrees (CCW from +X).
struct Anisotropy {
    double ratio{1.0};          // rho >= 1
    double angle_degrees{0.0};  // theta, CCW from +X
};

// --- Polar grid configuration ------------------------------------------------
struct PolarGridConfig {
    int radial_bins{100};         // number of radial lag bins (>= 1)
    int angular_bins{180};        // number of directional bins over [0, 180) deg (>= 1)
    double max_distance{0.0};     // lag cutoff in working-space units; <= 0 => auto (max pair lag)
    Anisotropy anisotropy{};      // working-space transform applied before binning
    bool include_zero_lag{true};  // count distinct samples that share identical coordinates
};

// --- Detrending ---------------------------------------------------------------
enum class DetrendOrder : std::uint8_t {
    None = 0,
    Linear = 1,     // z ~ c0 + c1*x + c2*y
    Quadratic = 2,  // z ~ c0 + c1*x + c2*y + c3*x^2 + c4*x*y + c5*y^2
};

struct DetrendResult {
    DetrendOrder order{DetrendOrder::None};
    // Linear: {c0, c1, c2}; Quadratic: {c0, c1, c2, c3, c4, c5}; None: {0.0}
    std::vector<double> coefficients;
    // Input samples with the fitted trend subtracted from z (same order/size).
    std::vector<gs::core::Point3D> residuals;
    double rms{0.0};  // root-mean-square of the residual z values

    // Evaluate the fitted trend polynomial at (x, y).
    [[nodiscard]] double evaluate(double x, double y) const noexcept;
};

// Global OLS fit of z on 1 (linear) or the complete degree-2 basis
// {1, x, y, x^2, xy, y^2} (quadratic). All samples must be finite and
// non-NoData; fewer samples than coefficients or a rank-deficient design
// returns an error (InvalidArgument / SingularMatrix).
[[nodiscard]] gs::core::Result<DetrendResult>
detrend_ols(std::span<const gs::core::Point3D> samples, DetrendOrder order);

// --- Scalability / cancellation options for the pair enumeration ----------------
//  * job: cancellation is checked once per outer sample row (a cancelled run
//    returns ErrorCode::Cancelled); progress is reported with stage
//    "variogram".
//  * max_samples > 0 caps the number of samples entering the pair loop with a
//    deterministic pseudo-random subsample (seeded by subsample_seed, original
//    sample order preserved). 0 == use every valid sample.
//  * use_spatial_index: when max_distance > 0, only pairs within max_distance
//    are visited via a KD-tree (SpatialIndex2D) instead of all n^2 pairs. The
//    pairs are still accumulated in (i < j) order, so the result is
//    bit-identical to the brute-force enumeration.
//  * The automatic max lag (max_distance <= 0) is the diameter of the sample
//    set, found from its convex hull instead of an all-pairs pass.
struct PolarComputeOptions {
    gs::core::JobContext* job{nullptr};
    std::size_t max_samples{0};
    std::uint64_t subsample_seed{0x9E3779B97F4A7C15ULL};
    bool use_spatial_index{true};
};

// --- Polar cell statistics ------------------------------------------------------
struct PolarCellStats {
    std::uint64_t count{0};       // N(h) pairs in the cell
    double mean_radius{0.0};      // arithmetic mean lag radius of the pairs
    double mean_angle_deg{0.0};   // arithmetic mean orientation in [0, 180) deg
    double radius_lower{0.0};     // radial bin extent (working-space units)
    double radius_upper{0.0};
    double angle_lower_deg{0.0};  // angular bin extent (degrees)
    double angle_upper_deg{0.0};

    double mean_head{0.0};        // m_-h  (head values z_i)
    double mean_tail{0.0};        // m_+h  (tail values z'_i)
    double var_head{0.0};         // sigma_-h^2 (population variance)
    double var_tail{0.0};         // sigma_+h^2 (population variance)

    double semivariogram{0.0};    // Classical / Matheron gamma(h)
    double standardized{0.0};     // Standardized gamma_std(h)
    double covariance{0.0};       // Autocovariance / cross-covariance C(h)
    double correlation{0.0};      // Autocorrelation (correlogram) rho(h)

    [[nodiscard]] bool empty() const noexcept { return count == 0; }
    [[nodiscard]] double radius_center() const noexcept {
        return 0.5 * (radius_lower + radius_upper);
    }
    [[nodiscard]] double angle_center_deg() const noexcept {
        return 0.5 * (angle_lower_deg + angle_upper_deg);
    }
    // Selected estimator value for this cell (0.0 when the cell is empty).
    [[nodiscard]] double value(VariogramEstimator estimator) const noexcept;
};

// Accumulators keep running means and centred second moments (Welford
// updates; Chan et al. for merging). Unlike raw power sums, centred moments do
// not cancel catastrophically for nearly constant bins, so the variances and
// derived estimators stay close to brute-force two-pass values whether or not
// long double has more precision than double (it does not on ARM64 or MSVC).
struct PolarAccumulator {
    std::uint64_t count{0};
    // Value offset subtracted from every head/tail value before accumulation
    // (usually the global mean z); finalize() adds it back to the means.
    double value_shift{0.0};
    long double mean_head{0.0L};   // running mean of (head - value_shift)
    long double mean_tail{0.0L};   // running mean of (tail - value_shift)
    long double m2_head{0.0L};     // sum of squared deviations of head from its mean
    long double m2_tail{0.0L};     // sum of squared deviations of tail from its mean
    long double co_moment{0.0L};   // sum of (head - mean_head)(tail - mean_tail)
    long double sum_sq_diff{0.0L};
    long double sum_radius{0.0L};
    long double sum_angle_rad{0.0L};

    void add(double head, double tail, double radius, double theta_rad) noexcept;
    // Accumulate a cross-variable pair with an explicit cross-difference product
    // (e.g. (z1_h - z1_t) * (z2_h - z2_t) for collocated cross-semivariogram).
    void add_cross(double head, double tail, double cross_diff_prod, double radius,
                   double theta_rad) noexcept;
    // Merge another accumulator that shares the same value_shift.
    void merge(const PolarAccumulator& other) noexcept;

    [[nodiscard]] PolarCellStats finalize(double radius_lower, double radius_upper,
                                          double angle_lower_deg,
                                          double angle_upper_deg) const noexcept;
};

// --- Polar variogram grid --------------------------------------------------------
class PolarVariogramGrid {
public:
    PolarVariogramGrid() = default;

    // Enumerate all unordered valid sample pairs, orient them into the upper
    // half-plane and accumulate them into the polar grid.
    [[nodiscard]] static gs::core::Result<PolarVariogramGrid>
    compute(std::span<const gs::core::Point3D> samples, const PolarGridConfig& config = {});

    // Same as compute(samples, config) with cancellation / progress, pair
    // pruning by max_distance and an optional subsample cap (see
    // PolarComputeOptions).
    [[nodiscard]] static gs::core::Result<PolarVariogramGrid>
    compute(std::span<const gs::core::Point3D> samples, const PolarGridConfig& config,
            const PolarComputeOptions& options);

    // Compute experimental cross-variogram and cross-covariance C_12(h) /
    // cross-correlation rho_12(h) between primary Z_1 and secondary Z_2
    // (Doc 03 §2.1 #3). When `primary` and `secondary` are collocated (same
    // length and matching coordinates within 1e-12), computes classical
    // cross-semivariogram gamma_12(h) = 1/(2N) sum (z1_i - z1_j)(z2_i - z2_j)
    // alongside C_12(h) and rho_12(h); for non-collocated samples, pairs every
    // primary sample with every secondary sample to compute C_12(h), rho_12(h)
    // and the pseudo-cross-variogram.
    [[nodiscard]] static gs::core::Result<PolarVariogramGrid>
    compute_cross(std::span<const gs::core::Point3D> primary,
                  std::span<const gs::core::Point3D> secondary,
                  const PolarGridConfig& config = {});

    // compute_cross with cancellation / progress, pair pruning and subsample
    // caps (applied to each input separately; collocated inputs are subsampled
    // jointly so they stay collocated).
    [[nodiscard]] static gs::core::Result<PolarVariogramGrid>
    compute_cross(std::span<const gs::core::Point3D> primary,
                  std::span<const gs::core::Point3D> secondary,
                  const PolarGridConfig& config, const PolarComputeOptions& options);

    // --- Grid metadata -------------------------------------------------------
    [[nodiscard]] int radial_bins() const noexcept { return radial_bins_; }
    [[nodiscard]] int angular_bins() const noexcept { return angular_bins_; }
    [[nodiscard]] double radial_step() const noexcept { return radial_step_; }
    [[nodiscard]] double angular_step_rad() const noexcept { return angular_step_rad_; }
    [[nodiscard]] double max_distance() const noexcept { return max_distance_; }
    [[nodiscard]] double max_observed_radius() const noexcept { return max_observed_radius_; }
    [[nodiscard]] std::size_t valid_samples() const noexcept { return valid_samples_; }
    [[nodiscard]] std::uint64_t total_pairs() const noexcept { return total_pairs_; }
    [[nodiscard]] double global_variance() const noexcept { return global_variance_; }
    [[nodiscard]] const PolarGridConfig& config() const noexcept { return config_; }

    // --- Direct cell access ----------------------------------------------------
    // Throws std::out_of_range for an invalid (radial_bin, angular_bin) index.
    [[nodiscard]] const PolarCellStats& cell(int radial_bin, int angular_bin) const;
    [[nodiscard]] const PolarAccumulator& accumulator(int radial_bin, int angular_bin) const;

    // All populated cells (count > 0), ordered by angular bin then radial bin.
    [[nodiscard]] std::vector<PolarCellStats> populated_cells() const;

    // --- Instant directional slicing --------------------------------------------
    // Populated cells of one angular bin, ordered by increasing lag radius.
    // Throws std::out_of_range for an invalid angular bin index.
    [[nodiscard]] std::vector<PolarCellStats> slice(int angular_bin) const;

    // Directional variogram over a cone centred at `center_deg` (CCW from +X,
    // period 180 deg) with half-width `half_width_deg` (>= 0). Angular bins
    // whose centre lies within the cone are merged directly from their raw
    // accumulators, so the result is exactly the estimator over all pairs in
    // that cone (one entry per populated radial bin, ordered by radius).
    // Throws std::invalid_argument for a non-finite centre or negative width.
    [[nodiscard]] std::vector<PolarCellStats> slice_cone(double center_deg,
                                                         double half_width_deg) const;

    // Directional variogram over the angular sector sweeping counter-clockwise
    // from `from_deg` to `to_deg` (period 180 deg; when to_deg < from_deg the
    // sector wraps through 180/0). A span >= 180 deg selects every bin.
    // Throws std::invalid_argument for non-finite bounds.
    [[nodiscard]] std::vector<PolarCellStats> slice_angle_range(double from_deg,
                                                                double to_deg) const;

private:
    [[nodiscard]] std::size_t index(int radial_bin, int angular_bin) const noexcept;
    [[nodiscard]] std::vector<PolarCellStats>
    slice_selected(const std::vector<char>& selected) const;

    PolarGridConfig config_{};
    int radial_bins_{0};
    int angular_bins_{0};
    double radial_step_{0.0};
    double angular_step_rad_{0.0};
    double max_distance_{0.0};
    double max_observed_radius_{0.0};
    double global_variance_{0.0};
    std::size_t valid_samples_{0};
    std::uint64_t total_pairs_{0};
    std::vector<PolarAccumulator> accumulators_;
    std::vector<PolarCellStats> cells_;
};

// Convenience pipeline: optionally detrend the samples with global OLS
// (linear or quadratic), then build the polar experimental variogram grid from
// the residuals.
[[nodiscard]] gs::core::Result<PolarVariogramGrid>
compute_experimental_variogram(std::span<const gs::core::Point3D> samples,
                               const PolarGridConfig& config = {},
                               DetrendOrder detrend = DetrendOrder::None);

[[nodiscard]] gs::core::Result<PolarVariogramGrid>
compute_experimental_variogram(std::span<const gs::core::Point3D> samples,
                               const PolarGridConfig& config, DetrendOrder detrend,
                               const PolarComputeOptions& options);

}  // namespace gs::gridding
