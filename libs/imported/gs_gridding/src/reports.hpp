#pragma once
// =============================================================================
//  gs_gridding/reports.hpp — Task T-034: Cross-Validation harness
//  (leave-one-out, random-subset k-fold, exclusion buffer) and the six
//  statistical report types (PCA, one-way ANOVA, Clark-Evans CSR,
//  Skellam quadrat CSR, cross-validation, descriptive statistics).
//
//  Spec reference: Doc 04 / Ch. 4 (statistics & validation).
//
//  Conventions
//    * residual = observed - predicted  (positive == over-estimate)
//    * covariance defaults to POPULATION covariance (divide by n); pass
//      sample_covariance = true to divide by n - 1.
//    * PCA eigenvectors are stored as loadings: loadings[component * vars + i]
//      is the loading of variable i on `component`; components are ordered by
//      descending eigenvalue and each loading vector is sign-normalised so its
//      largest-magnitude entry is positive (deterministic).
//    * Clark-Evans / Skellam assume a homogeneous Poisson (CSR) null with
//      intensity lambda = n / area.
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

using gs::core::BBox2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// =============================================================================
//  Special functions (used for p-values; exposed for reuse and testing)
// =============================================================================

// Upper-tail probability P(X > x) of a chi-square variable with `df` degrees
// of freedom. Returns 0 when x <= 0, 1 for invalid df, and 0 for x == +inf.
[[nodiscard]] double chi_square_sf(double x, double df) noexcept;

// Upper-tail probability P(F > x) of an F(df1, df2) variable.
[[nodiscard]] double f_sf(double x, double df1, double df2) noexcept;

// Two-sided p-value of a standard normal statistic z: erfc(|z| / sqrt(2)).
[[nodiscard]] double normal_two_sided_p(double z) noexcept;

// =============================================================================
//  Report 1: PCA (principal component analysis)
// =============================================================================
struct PcaResult {
    size_t count{0};                    // number of observations
    size_t variables{0};                // number of variables (columns)
    bool sample_covariance{false};      // true => divide by n - 1
    std::vector<double> means;          // size = variables
    std::vector<double> stddevs;        // size = variables (sqrt of covariance diagonal)
    std::vector<double> covariance;     // row-major, variables x variables
    std::vector<double> eigenvalues;    // descending, size = variables (clamped to >= 0)
    std::vector<double> loadings;       // component-major: loadings[k * variables + i]
    std::vector<double> explained_ratio; // eigenvalues[k] / sum(eigenvalues)

    // 2-variable convenience accessors (valid when variables == 2)
    [[nodiscard]] double pc1_loading_x() const noexcept {
        return variables == 2 && loadings.size() >= 2 ? loadings[0] : 0.0;
    }
    [[nodiscard]] double pc1_loading_y() const noexcept {
        return variables == 2 && loadings.size() >= 2 ? loadings[1] : 0.0;
    }
    [[nodiscard]] double pc1_angle_degrees() const noexcept; // [0, 180)
    [[nodiscard]] double correlation() const noexcept;       // Pearson r for 2 variables
};

// PCA of a row-major data matrix (n_rows observations x n_cols variables).
// Requires n_rows >= 2, n_cols >= 1, non-empty, finite values.
[[nodiscard]] Result<PcaResult> pca_matrix(std::span<const double> data,
                                           size_t n_rows,
                                           size_t n_cols,
                                           bool sample_covariance = false);

// PCA of 2D coordinates (variables = x, y).
[[nodiscard]] Result<PcaResult> pca_2d(std::span<const Point2D> points,
                                       bool sample_covariance = false);

// Projects a data matrix (n_rows x pca.variables, row-major) onto the principal
// components. Output is row-major n_rows x pca.variables: scores[row * vars + k].
[[nodiscard]] Result<std::vector<double>> pca_scores(const PcaResult& pca,
                                                     std::span<const double> data,
                                                     size_t n_rows);

// =============================================================================
//  Report 2: One-way ANOVA (fixed-effects, ordinary least squares)
// =============================================================================
struct AnovaResult {
    size_t group_count{0};
    size_t total_n{0};
    std::vector<double> group_means;
    std::vector<size_t> group_sizes;
    double grand_mean{0.0};
    double ss_between{0.0};
    double ss_within{0.0};
    double ss_total{0.0};
    double df_between{0.0};
    double df_within{0.0};
    double ms_between{0.0};
    double ms_within{0.0};
    double f_statistic{0.0};
    double p_value{1.0};
    double eta_squared{0.0};
};

// Requires at least 2 non-empty groups and total_n > group_count.
[[nodiscard]] Result<AnovaResult> anova_one_way(
    std::span<const std::vector<double>> groups);

// Same, from parallel value / group-id arrays. Group ids are remapped in
// ascending order of first appearance; every group must appear at least once.
[[nodiscard]] Result<AnovaResult> anova_one_way(std::span<const double> values,
                                                std::span<const int> group_ids);

// =============================================================================
//  Report 3: Clark-Evans nearest-neighbour index (CSR test)
// =============================================================================
struct ClarkEvansResult {
    size_t count{0};
    double area{0.0};              // study area (0 input => bounding-box area)
    double density{0.0};           // lambda = count / area
    double mean_nnd{0.0};          // observed mean nearest-neighbour distance
    double expected_nnd{0.0};      // 0.5 / sqrt(lambda)
    double variance_per_point{0.0};// (4 - pi) / (4 * pi * lambda)
    double r_ratio{0.0};           // mean_nnd / expected_nnd
    double z_score{0.0};           // (mean_nnd - expected) / sqrt(var / n)
    double p_value{1.0};           // two-sided, normal approximation
};

// `area` <= 0 uses the area of the points' axis-aligned bounding box.
// Requires at least 2 points and an area > 0.
[[nodiscard]] Result<ClarkEvansResult> clark_evans(std::span<const Point2D> points,
                                                   double area = 0.0);

// =============================================================================
//  Report 4: Skellam quadrat count test (CSR via chi-square)
// =============================================================================
struct SkellamResult {
    size_t count{0};               // total points
    size_t quadrats{0};            // rows * cols
    size_t points_outside{0};      // points clamped to the extent boundary (0 if no extent)
    double mean_count{0.0};        // expected count per quadrat = count / quadrats
    double variance_counts{0.0};   // sample variance (n - 1) of quadrat counts
    double variance_mean_ratio{0.0}; // variance_counts / mean_count (cluster < 1? see note)
    double chi_square{0.0};        // sum (O - E)^2 / E
    double df{0.0};                // quadrats - 1
    double p_value{1.0};           // chi-square upper tail (df = quadrats - 1)
    std::vector<double> counts;    // row-major quadrat counts (rows x cols)
};

// Quadrat partition of the bounding box of `extent` (or of the points when
// extent is nullopt) into rows x cols equal cells. Requires rows >= 1,
// cols >= 1, rows * cols >= 2, at least 2 points, and positive extent.
[[nodiscard]] Result<SkellamResult> skellam_quadrat(std::span<const Point2D> points,
                                                    uint32_t rows,
                                                    uint32_t cols,
                                                    std::optional<BBox2D> extent = std::nullopt);

// =============================================================================
//  Report 6: Descriptive statistics
// =============================================================================
struct DescriptiveStats {
    size_t count{0};
    double sum{0.0};
    double min{0.0};
    double max{0.0};
    double range{0.0};
    double mean{0.0};
    double variance{0.0};       // population variance (divide by n)
    double stddev{0.0};
    double skewness{0.0};       // population-moment skewness (g1)
    double kurtosis_excess{0.0};// population excess kurtosis (g2)
    double q1{0.0};             // linear interpolation (R type 7 / numpy default)
    double median{0.0};
    double q3{0.0};
    double iqr{0.0};
    double coefficient_of_variation{0.0}; // stddev / mean (0 when mean == 0)
};

// Requires at least one finite value.
[[nodiscard]] Result<DescriptiveStats> descriptive_stats(std::span<const double> values);

// =============================================================================
//  Report formatting (text, CSV, HTML) — the "6-type statistical report"
// =============================================================================
enum class ReportKind : uint8_t {
    Pca = 0,
    Anova = 1,
    ClarkEvans = 2,
    Skellam = 3,
    CrossValidation = 4,
    Descriptive = 5,
};

[[nodiscard]] inline constexpr std::string_view report_kind_name(ReportKind k) noexcept {
    switch (k) {
        case ReportKind::Pca:             return "PCA";
        case ReportKind::Anova:           return "ANOVA";
        case ReportKind::ClarkEvans:      return "Clark-Evans";
        case ReportKind::Skellam:         return "Skellam";
        case ReportKind::CrossValidation: return "Cross-Validation";
        case ReportKind::Descriptive:     return "Descriptive";
    }
    return "Unknown";
}

[[nodiscard]] std::string format_pca_report(const PcaResult& r);
[[nodiscard]] std::string format_anova_report(const AnovaResult& r);
[[nodiscard]] std::string format_clark_evans_report(const ClarkEvansResult& r);
[[nodiscard]] std::string format_skellam_report(const SkellamResult& r);
[[nodiscard]] std::string format_descriptive_report(const DescriptiveStats& r);

// Key,value CSV exports ("metric","value" header + one row per metric).
[[nodiscard]] std::string pca_to_csv(const PcaResult& r);
[[nodiscard]] std::string anova_to_csv(const AnovaResult& r);
[[nodiscard]] std::string clark_evans_to_csv(const ClarkEvansResult& r);
[[nodiscard]] std::string skellam_to_csv(const SkellamResult& r);
[[nodiscard]] std::string descriptive_to_csv(const DescriptiveStats& r);

// HTML report formatters (structured <section> + <table> with HTML escaping).
[[nodiscard]] std::string format_pca_html(const PcaResult& r);
[[nodiscard]] std::string format_anova_html(const AnovaResult& r);
[[nodiscard]] std::string format_clark_evans_html(const ClarkEvansResult& r);
[[nodiscard]] std::string format_skellam_html(const SkellamResult& r);
[[nodiscard]] std::string format_descriptive_html(const DescriptiveStats& r);

} // namespace gs::gridding
