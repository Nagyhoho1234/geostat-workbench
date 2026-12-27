#pragma once
// =============================================================================
//  gs_gridding/cross_val.hpp — Task T-034: Cross-validation harness
//  (leave-one-out, random-subset k-fold, exclusion buffer).
//
//  Spec reference: Doc 04 / Ch. 4 (validation).
//
//  The harness is predictor-agnostic: the caller supplies a predictor that
//  receives the (buffered) training samples and a batch of target locations
//  and returns one predicted value per target. The harness drives the
//  fold split, exclusion-buffer filtering, residual accumulation and metrics.
//
//  Conventions
//    * residual = observed - predicted.
//    * Metrics are computed over the predictions of a single repeat (the first
//      repeat for per-repeat summary) AND over all predictions pooled, exposed
//      respectively as `per_repeat` and the top-level fields.
//    * Fold ids in the exported CSV are 0-based and continue across repeats:
//      fold_id = repeat * folds + fold.
// =============================================================================

#include "pipeline_core.hpp"

#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <string_view>

namespace gs::gridding {

using gs::core::ErrorCode;
using gs::core::JobContext;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Predictor callback
// -----------------------------------------------------------------------------
// `train`  : training samples for this fold (after exclusion-buffer filtering
//            relative to the target batch).
// `targets`: the points to predict (test points).
// Returns one predicted value per target, same order; non-finite predictions
// mark the target as failed (status "fail") but do not abort the fold.
using CvPredictor = std::function<Result<std::vector<double>>(
    std::span<const PipelinePoint> train,
    std::span<const PipelinePoint> targets)>;

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
enum class CvMode : uint8_t {
    LeaveOneOut = 0,   // every sample is its own test fold
    RandomSubset = 1,  // shuffled k-fold partition
};

struct CvConfig {
    CvMode mode{CvMode::LeaveOneOut};
    size_t folds{10};              // RandomSubset: number of folds (>= 2, <= n)
    size_t repeats{1};             // RandomSubset: shuffle repeats (>= 1)
    uint64_t seed{0x5EED5EEDULL};  // RNG seed for reproducible shuffles
    double exclusion_buffer{0.0};  // >= 0 Euclidean distance; training samples
                                   // closer than this to a test target are dropped
    uint32_t max_folds{0};         // LeaveOneOut cap: 0 = all points; else only
                                   // the first min(n, max_folds) points are tested
};

// -----------------------------------------------------------------------------
//  Results
// -----------------------------------------------------------------------------
enum class CvStatus : uint8_t { Ok = 0, PredictFailed = 1, NoTrainingData = 2 };

[[nodiscard]] inline constexpr std::string_view cv_status_name(CvStatus s) noexcept {
    switch (s) {
        case CvStatus::Ok:             return "ok";
        case CvStatus::PredictFailed:  return "fail";
        case CvStatus::NoTrainingData: return "skipped";
    }
    return "unknown";
}

struct CvPointResult {
    size_t index{0};       // index into the input point array
    size_t fold{0};        // 0-based, continues across repeats
    size_t repeat{0};
    double x{0.0};
    double y{0.0};
    double observed{0.0};
    double predicted{0.0}; // NaN when failed
    double residual{0.0};  // observed - predicted (NaN when failed)
    size_t training_count{0};
    size_t buffered_out{0}; // training samples removed by the exclusion buffer
    CvStatus status{CvStatus::Ok};
};

struct CvMetrics {
    size_t n{0};               // usable predictions
    double mean_error{0.0};    // ME  = mean(observed - predicted)
    double mae{0.0};           // MAE = mean(|residual|)
    double mse{0.0};
    double rmse{0.0};
    double mspe{0.0};          // mean((residual / observed)^2), skipped if observed == 0
    double r2{0.0};            // 1 - SSE / SST (observed variance); 0 if SST == 0
    double correlation{0.0};   // Pearson r(observed, predicted)
    double mean_residual{0.0}; // alias of mean_error
    double std_residual{0.0};  // population std of residuals
};

struct CvFoldMetrics {
    size_t fold{0};
    size_t repeat{0};
    size_t n_test{0};
    size_t n_ok{0};
    CvMetrics metrics;
};

struct CvReport {
    CvMode mode{CvMode::LeaveOneOut};
    size_t n_points{0};
    size_t folds{0};        // number of test folds per repeat
    size_t repeats{0};
    double exclusion_buffer{0.0};
    std::vector<CvPointResult> points;
    std::vector<CvFoldMetrics> per_fold;
    std::vector<CvMetrics> per_repeat;
    CvMetrics aggregate;
    // Folds whose predictor returned an error; their test points carry
    // CvStatus::PredictFailed (NaN prediction). When every fold fails the run
    // returns the first predictor error instead of a report.
    size_t failed_folds{0};
    // Test points whose prediction is not usable (status != Ok: failed folds,
    // folds without training data, non-finite predictions); they are excluded
    // from every metric.
    size_t failed_points{0};
    // Error of the first failed fold (code Ok / empty message when none), so a
    // partially failed run can still say WHY folds failed.
    gs::core::Error first_fold_error{};
};

// -----------------------------------------------------------------------------
//  Harness
// -----------------------------------------------------------------------------
// Validates points (>= 2 finite samples), config, and runs the requested
// split. Cancellation is checked before and after every fold; returns
// Cancelled when `job.is_cancelled()` (or the predictor returns Cancelled).
// A fold whose predictor returns any other error marks its test points as
// PredictFailed and the run continues (CvReport::failed_folds counts them);
// if no fold succeeds the first predictor error is returned. A wrong-sized
// prediction vector is a contract violation and aborts with InvalidArgument.
// Progress is reported in [0, 1] with stage "cross-validation".
[[nodiscard]] Result<CvReport> run_cross_validation(std::span<const PipelinePoint> points,
                                                    const CvConfig& cfg,
                                                    const CvPredictor& predictor,
                                                    JobContext* job = nullptr);

// Applies the exclusion buffer: returns the indices of `points` whose distance
// to every target in `targets` is >= buffer. Kept as a free function so callers
// can reuse the exact filtering rule.
[[nodiscard]] std::vector<size_t> filter_exclusion_buffer(std::span<const PipelinePoint> points,
                                                          std::span<const Point2D> targets,
                                                          double buffer);

// Compute metrics from a set of point results (ignores non-Ok entries).
[[nodiscard]] CvMetrics compute_cv_metrics(std::span<const CvPointResult> results);

// -----------------------------------------------------------------------------
//  Export: 7-column CSV (index,fold,x,y,observed,predicted,residual)
// -----------------------------------------------------------------------------
[[nodiscard]] std::string cv_csv_header();          // "index,fold,x,y,observed,predicted,residual"
// One row per test point. When folds failed (failed_folds > 0) the table is
// followed by "# "-prefixed comment lines with the failed fold / point counts
// and the first fold error; a clean run has no comment lines. The text and
// HTML reports state the same counts ("Failed folds", "Failed points",
// "First fold error").
[[nodiscard]] std::string cross_validation_to_csv(const CvReport& report);
[[nodiscard]] std::string format_cv_report(const CvReport& report);
[[nodiscard]] std::string format_cv_html(const CvReport& report);

} // namespace gs::gridding
