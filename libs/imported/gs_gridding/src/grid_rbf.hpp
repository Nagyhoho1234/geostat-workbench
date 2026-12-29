#pragma once
// =============================================================================
//  gs_gridding/grid_rbf.hpp — Task T-042: Radial Basis Function (RBF)
//  interpolation with the 5 exact kernels (Doc 03 §3.4).
//
//    Solve  sum_j w_j * phi(h_ij) = z_i   (exact interpolation)
//
//    with shaping parameter R^2 (default automatic: L_diag^2 / (25 n), where
//    L_diag is the diagonal of the sample bounding box and n the sample count).
//
//    Kernels (h^2 = squared distance between evaluation point and center):
//      1. Multiquadric (MQ)        phi(h) = sqrt(h^2 + R^2)
//      2. Inverse Multiquadric     phi(h) = 1 / sqrt(h^2 + R^2)
//      3. Multilog                 phi(h) = ln(h^2 + R^2)
//      4. Natural Cubic Spline     phi(h) = (h^2 + R^2)^(3/2)
//      5. Thin Plate Spline (TPS)  phi(h) = (h^2 + R^2) * ln(h^2 + R^2)
//                                        (phi(0) = 0 when R^2 == 0)
//
//  Grid convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
// =============================================================================

#include "pipeline_core.hpp"
#include "variogram_exp.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace gs::gridding {

using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Kernels
// -----------------------------------------------------------------------------
enum class RbfKernel : uint8_t {
    Multiquadric = 0,         // sqrt(h^2 + R^2)
    InverseMultiquadric = 1,  // 1 / sqrt(h^2 + R^2)
    Multilog = 2,             // ln(h^2 + R^2)
    NaturalCubic = 3,         // (h^2 + R^2)^(3/2)
    ThinPlateSpline = 4,      // (h^2 + R^2) * ln(h^2 + R^2), phi(0) = 0 at R^2 = 0
};

[[nodiscard]] constexpr std::string_view rbf_kernel_name(RbfKernel kernel) noexcept {
    switch (kernel) {
        case RbfKernel::Multiquadric:        return "MQ";
        case RbfKernel::InverseMultiquadric: return "IMQ";
        case RbfKernel::Multilog:            return "Multilog";
        case RbfKernel::NaturalCubic:        return "NatCubic";
        case RbfKernel::ThinPlateSpline:     return "TPS";
    }
    return "Unknown";
}

// Case-insensitive lookup accepting "MQ", "MQ-RBF", "IMQ", "Multilog",
// "NatCubic" / "NaturalCubic", "TPS" / "ThinPlateSpline".
[[nodiscard]] constexpr bool rbf_kernel_from_name(std::string_view name,
                                                  RbfKernel& out) noexcept {
    auto ieq = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            char ca = a[i];
            char cb = b[i];
            if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
            if (ca != cb) return false;
        }
        return true;
    };
    if (ieq(name, "MQ") || ieq(name, "MQRBF") || ieq(name, "Multiquadric")) {
        out = RbfKernel::Multiquadric;
        return true;
    }
    if (ieq(name, "IMQ") || ieq(name, "IMQRBF") || ieq(name, "InverseMultiquadric")) {
        out = RbfKernel::InverseMultiquadric;
        return true;
    }
    if (ieq(name, "Multilog")) {
        out = RbfKernel::Multilog;
        return true;
    }
    if (ieq(name, "NatCubic") || ieq(name, "NaturalCubic") || ieq(name, "NaturalCubicSpline")) {
        out = RbfKernel::NaturalCubic;
        return true;
    }
    if (ieq(name, "TPS") || ieq(name, "ThinPlateSpline")) {
        out = RbfKernel::ThinPlateSpline;
        return true;
    }
    return false;
}

// phi(h) given squared distance h2 = h^2 and shaping parameter r2 = R^2 >= 0.
// TPS evaluates to 0 when h2 + r2 <= 0 (i.e. h == 0 and R^2 == 0).
[[nodiscard]] double rbf_kernel_value(double h2, double r2, RbfKernel kernel) noexcept;

// Automatic shaping parameter R^2 = l_diag_squared / (25 * n).
// Returns 0 when n == 0.
[[nodiscard]] Result<double> rbf_auto_r_squared(double l_diag_squared, size_t n);

// -----------------------------------------------------------------------------
//  Dense-system size guard
// -----------------------------------------------------------------------------
// RbfConfig::max_dense_samples value meaning "derive the cap from the
// installed physical memory" (the default).
inline constexpr size_t kRbfDenseSamplesAuto = static_cast<size_t>(-1);

// Fraction of the installed physical memory the automatic cap lets the dense
// solve use.
inline constexpr double kRbfAutoMemoryFraction = 0.5;

// Approximate working memory of the dense fit for n samples: the n x n kernel
// matrix plus its LU copy, 16 n^2 bytes (the ill-conditioned FullPivLU
// fallback transiently needs 24 n^2). Saturates at UINT64_MAX.
[[nodiscard]] uint64_t rbf_dense_memory_bytes(size_t n) noexcept;

// Largest sample count whose dense fit (rbf_dense_memory_bytes) fits in
// `memory_fraction` of `physical_memory_bytes`. physical_memory_bytes == 0
// queries the machine; when it cannot be determined the historical cap of
// 10000 samples is returned. Examples at 50 %: 8 GiB -> 16384, 32 GiB ->
// 32768, 128 GiB -> 65536 samples.
[[nodiscard]] size_t rbf_auto_max_dense_samples(
    uint64_t physical_memory_bytes = 0,
    double memory_fraction = kRbfAutoMemoryFraction) noexcept;

// -----------------------------------------------------------------------------
//  GW-ADAPT: polynomial term and automatic R^2 rule (docs/validation/findings.md V-F4)
// -----------------------------------------------------------------------------
// Polynomial added to the radial sum, with the matching side conditions:
//   None     : z = sum_j w_j phi_j                        (Gridding Studio, default)
//   Constant : z = sum_j w_j phi_j + c,          sum_j w_j = 0
//   Linear   : z = sum_j w_j phi_j + c + a x + b y,
//              sum_j w_j = sum_j w_j x_j = sum_j w_j y_j = 0
// Surfer 30 uses Constant for the multiquadric and inverse multiquadric and
// Linear for multilog, natural cubic spline and thin plate spline (each
// reproduces Surfer's grids to ~1e-6, tests/parity/surfer).
enum class RbfPolynomial : uint8_t { None = 0, Constant = 1, Linear = 2 };

// Surfer's polynomial term for a kernel (see RbfPolynomial).
[[nodiscard]] constexpr RbfPolynomial rbf_surfer_polynomial(RbfKernel kernel) noexcept {
    return (kernel == RbfKernel::Multiquadric || kernel == RbfKernel::InverseMultiquadric)
               ? RbfPolynomial::Constant
               : RbfPolynomial::Linear;
}

// Automatic R^2 (auto_r_squared == true):
//   GriddingStudio : L_diag^2 / (25 n), L_diag in working (anisotropic) space (default)
//   Surfer         : the same formula on the data extent in the input
//                    coordinates, rounded to two significant digits (Surfer
//                    30: 76276.2 -> 76000, 0.10667 -> 0.11)
enum class RbfRSquaredRule : uint8_t { GriddingStudio = 0, Surfer = 1 };

// Rounds a positive value to two significant digits (Surfer's default R^2).
[[nodiscard]] double rbf_round_two_significant(double v) noexcept;

// -----------------------------------------------------------------------------
//  Configuration / model
// -----------------------------------------------------------------------------
struct RbfConfig {
    RbfKernel kernel{RbfKernel::Multiquadric};
    bool auto_r_squared{true};       // true -> automatic L_diag^2 / (25 n)
    double r_squared{0.0};           // used when auto_r_squared == false; must be >= 0
                                     // (strictly > 0 for every kernel except TPS)
    Anisotropy anisotropy{};         // working-space anisotropy (ratio >= 1, angle CCW deg)
    bool merge_duplicates{false};    // true -> average Z of duplicate XY locations; false -> reject
    double duplicate_tolerance{1e-12}; // >= 0, used when merge_duplicates == true
    // The fit solves a dense n x n system (about 16 n^2 bytes, see
    // rbf_dense_memory_bytes; O(n^3) LU that cannot be interrupted once
    // started). More (de-duplicated) samples than the cap are rejected with
    // InvalidArgument before allocation; the error states the memory needed.
    //   kRbfDenseSamplesAuto (default): cap = rbf_auto_max_dense_samples(),
    //       i.e. what fits in half of the installed physical memory
    //   0                             : no cap
    //   any other value               : explicit cap
    // Allocation failure is reported as OutOfMemory.
    size_t max_dense_samples{kRbfDenseSamplesAuto};
    RbfPolynomial polynomial{RbfPolynomial::None};                    // GW-ADAPT
    RbfRSquaredRule r_squared_rule{RbfRSquaredRule::GriddingStudio};  // GW-ADAPT
};

struct RbfModel {
    RbfKernel kernel{RbfKernel::Multiquadric};
    double r_squared{0.0};          // resolved shaping parameter actually used
    double max_fit_residual{0.0};   // max |A w - z| over the sample locations
    Anisotropy anisotropy{};        // working-space anisotropy used for lag h_ki
    std::vector<Point2D> centers;   // sample coordinates (order preserved)
    std::vector<double> weights;    // one weight per center
    // GW-ADAPT: polynomial term c + a (x - poly_x0) / poly_scale + b (y - poly_y0) / poly_scale
    // (all 0 unless RbfConfig::polynomial; a = b = 0 for Constant)
    RbfPolynomial polynomial{RbfPolynomial::None};
    double poly_c{0.0}, poly_a{0.0}, poly_b{0.0};
    double poly_x0{0.0}, poly_y0{0.0}, poly_scale{1.0};

    [[nodiscard]] size_t sample_count() const noexcept { return centers.size(); }
    [[nodiscard]] bool empty() const noexcept { return centers.empty(); }

    // Evaluates the interpolant at a single location.
    [[nodiscard]] double evaluate(double x, double y) const noexcept;
};

// Builds the interpolant from scattered samples. Requires at least one sample,
// finite x/y/z and (when merge_duplicates == false) no duplicate locations.
// On solve failure returns SingularMatrix (or ConvergenceFailed when the
// residual check cannot be met).
[[nodiscard]] Result<RbfModel> fit_rbf(std::span<const PipelinePoint> samples,
                                       const RbfConfig& cfg = {},
                                       JobContext* job = nullptr);

// Evaluates a fitted model at a batch of query locations (one value per query).
[[nodiscard]] Result<std::vector<double>> evaluate_rbf(
    const RbfModel& model, std::span<const Point2D> queries,
    JobContext* job = nullptr);

// Rasterizes a fitted model onto a grid geometry (row 0 = ymin, col 0 = xmin).
[[nodiscard]] Result<Grid2D> evaluate_rbf_grid(const RbfModel& model,
                                               const GridGeometry& geom,
                                               JobContext* job = nullptr);

// Convenience: fit + rasterize in one call.
[[nodiscard]] Result<Grid2D> grid_rbf(std::span<const PipelinePoint> samples,
                                      const GridGeometry& geom,
                                      const RbfConfig& cfg = {},
                                      JobContext* job = nullptr);

} // namespace gs::gridding
