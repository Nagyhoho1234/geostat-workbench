// =============================================================================
//  gs_gridding/cross_val.cpp — Task T-034: cross-validation harness
//  (leave-one-out, random-subset k-fold, exclusion buffer) + 7-column export.
// =============================================================================

#include "cross_val.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>
#include <span>
#include <utility>

namespace gs::gridding {

namespace {

using gs::core::make_error;

[[nodiscard]] double sq_dist(const PipelinePoint& a, const PipelinePoint& b) noexcept {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    return dx * dx + dy * dy;
}

[[nodiscard]] double sq_dist_point(const PipelinePoint& a, const Point2D& b) noexcept {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    return dx * dx + dy * dy;
}

// Deterministic SplitMix64-based shuffle (reproducible across platforms; do not
// depend on std::mt19937 distributions).
class SplitMix64 {
public:
    explicit SplitMix64(uint64_t seed) : state_(seed) {}
    [[nodiscard]] uint64_t next() noexcept {
        uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }
    [[nodiscard]] size_t uniform(size_t bound) noexcept {
        if (bound <= 1) return 0;
        return static_cast<size_t>(next() % static_cast<uint64_t>(bound));
    }
private:
    uint64_t state_;
};

void shuffle_indices(std::vector<size_t>& order, SplitMix64& rng) {
    for (size_t i = order.size(); i > 1; --i) {
        const size_t j = rng.uniform(i);
        std::swap(order[i - 1], order[j]);
    }
}

[[nodiscard]] std::string fmt_num(double v, int precision = 6) {
    if (!std::isfinite(v)) return "nan";
    return std::format("{:.{}f}", v, precision);
}

} // namespace

// -----------------------------------------------------------------------------
//  Exclusion buffer
// -----------------------------------------------------------------------------
std::vector<size_t> filter_exclusion_buffer(std::span<const PipelinePoint> points,
                                            std::span<const Point2D> targets,
                                            double buffer) {
    std::vector<size_t> kept;
    kept.reserve(points.size());
    if (points.empty()) return kept;
    if (!(buffer > 0.0)) {
        kept.resize(points.size());
        std::iota(kept.begin(), kept.end(), size_t{0});
        return kept;
    }
    const double b2 = buffer * buffer;
    for (size_t i = 0; i < points.size(); ++i) {
        bool excluded = false;
        for (const auto& t : targets) {
            if (sq_dist_point(points[i], t) < b2) {
                excluded = true;
                break;
            }
        }
        if (!excluded) kept.push_back(i);
    }
    return kept;
}

// -----------------------------------------------------------------------------
//  Metrics
// -----------------------------------------------------------------------------
CvMetrics compute_cv_metrics(std::span<const CvPointResult> results) {
    CvMetrics m;
    std::vector<const CvPointResult*> ok;
    ok.reserve(results.size());
    for (const auto& r : results) {
        if (r.status == CvStatus::Ok &&
            std::isfinite(r.predicted) && !gs::core::is_nodata(r.predicted) &&
            std::isfinite(r.observed) && !gs::core::is_nodata(r.observed)) {
            ok.push_back(&r);
        }
    }
    if (ok.empty()) return m;

    const size_t n = ok.size();
    m.n = n;
    double sum_res = 0.0;
    double sum_abs = 0.0;
    double sum_sq = 0.0;
    double sum_obs = 0.0;
    double sum_pred = 0.0;
    for (const CvPointResult* r : ok) {
        const double res = r->observed - r->predicted;
        sum_res += res;
        sum_abs += std::abs(res);
        sum_sq += res * res;
        sum_obs += r->observed;
        sum_pred += r->predicted;
    }
    const double dn = static_cast<double>(n);
    m.mean_residual = sum_res / dn;
    m.mean_error = m.mean_residual;
    m.mae = sum_abs / dn;
    m.mse = sum_sq / dn;
    m.rmse = std::sqrt(m.mse);

    // MSPE over non-zero observed values.
    double mspe_sum = 0.0;
    size_t mspe_n = 0;
    for (const CvPointResult* r : ok) {
        if (r->observed != 0.0) {
            const double rel = (r->observed - r->predicted) / r->observed;
            mspe_sum += rel * rel;
            ++mspe_n;
        }
    }
    m.mspe = mspe_n > 0 ? mspe_sum / static_cast<double>(mspe_n) : 0.0;

    const double mean_obs = sum_obs / dn;
    const double mean_pred = sum_pred / dn;
    double sst = 0.0;
    for (const CvPointResult* r : ok) {
        const double d = r->observed - mean_obs;
        sst += d * d;
    }
    m.r2 = sst > 0.0 ? 1.0 - sum_sq / sst : 0.0;

    double cov = 0.0;
    double var_obs = 0.0;
    double var_pred = 0.0;
    for (const CvPointResult* r : ok) {
        const double dobs = r->observed - mean_obs;
        const double dpred = r->predicted - mean_pred;
        cov += dobs * dpred;
        var_obs += dobs * dobs;
        var_pred += dpred * dpred;
    }
    if (var_obs > 0.0 && var_pred > 0.0) {
        m.correlation = std::clamp(cov / std::sqrt(var_obs * var_pred), -1.0, 1.0);
    } else {
        m.correlation = 0.0;
    }

    double var_res = 0.0;
    for (const CvPointResult* r : ok) {
        const double d = (r->observed - r->predicted) - m.mean_residual;
        var_res += d * d;
    }
    m.std_residual = std::sqrt(var_res / dn);
    return m;
}

// -----------------------------------------------------------------------------
//  Harness
// -----------------------------------------------------------------------------
Result<CvReport> run_cross_validation(std::span<const PipelinePoint> points,
                                      const CvConfig& cfg,
                                      const CvPredictor& predictor,
                                      JobContext* job) {
    if (!predictor) {
        return make_error(ErrorCode::InvalidArgument, "cross-validation requires a predictor");
    }
    if (points.size() < 2) {
        return make_error(ErrorCode::InvalidArgument,
                          "cross-validation requires at least two samples");
    }
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return make_error(ErrorCode::InvalidArgument,
                              "cross-validation samples must be finite");
        }
    }
    if (!(cfg.exclusion_buffer >= 0.0) || !std::isfinite(cfg.exclusion_buffer)) {
        return make_error(ErrorCode::InvalidArgument,
                          "exclusion buffer must be a finite value >= 0");
    }
    if (cfg.repeats == 0) {
        return make_error(ErrorCode::InvalidArgument, "cross-validation repeats must be >= 1");
    }
    if (cfg.mode == CvMode::RandomSubset) {
        if (cfg.folds < 2) {
            return make_error(ErrorCode::InvalidArgument,
                              "random-subset cross-validation requires folds >= 2");
        }
        if (cfg.folds > points.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "random-subset fold count exceeds sample count");
        }
    }

    const size_t n = points.size();
    CvReport report;
    report.mode = cfg.mode;
    report.n_points = n;
    report.repeats = cfg.repeats;
    report.exclusion_buffer = cfg.exclusion_buffer;

    // Build fold test-index lists per repeat.
    struct FoldJob {
        size_t fold_id;
        size_t repeat;
        std::vector<size_t> test_indices;
    };
    std::vector<FoldJob> jobs;

    if (cfg.mode == CvMode::LeaveOneOut) {
        const size_t tested = cfg.max_folds == 0
                                  ? n
                                  : std::min(n, static_cast<size_t>(cfg.max_folds));
        report.folds = tested;
        jobs.reserve(tested);
        for (size_t i = 0; i < tested; ++i) {
            jobs.push_back(FoldJob{i, 0, {i}});
        }
    } else {
        report.folds = cfg.folds;
        jobs.reserve(cfg.folds * cfg.repeats);
        SplitMix64 rng(cfg.seed);
        std::vector<size_t> order(n);
        for (size_t rep = 0; rep < cfg.repeats; ++rep) {
            std::iota(order.begin(), order.end(), size_t{0});
            shuffle_indices(order, rng);
            std::vector<std::vector<size_t>> buckets(cfg.folds);
            for (size_t i = 0; i < n; ++i) {
                buckets[i % cfg.folds].push_back(order[i]);
            }
            for (size_t f = 0; f < cfg.folds; ++f) {
                // Sort each fold's test indices for deterministic output order.
                std::sort(buckets[f].begin(), buckets[f].end());
                jobs.push_back(FoldJob{rep * cfg.folds + f, rep, std::move(buckets[f])});
            }
        }
    }

    report.points.reserve(n * cfg.repeats);
    report.per_fold.reserve(jobs.size());
    report.per_repeat.assign(cfg.repeats, CvMetrics{});

    std::vector<uint8_t> is_test(n, 0);
    size_t completed = 0;
    size_t predicted_folds = 0;          // folds whose predictor call succeeded
    gs::core::Error first_fold_error{};  // first predictor error (failed folds)
    const size_t total_jobs = jobs.size();

    for (const FoldJob& fj : jobs) {
        if (job && job->is_cancelled()) {
            return make_error(ErrorCode::Cancelled, "cross-validation cancelled");
        }
        for (size_t idx : fj.test_indices) is_test[idx] = 1;

        // Build training set = all non-test indices minus exclusion buffer.
        std::vector<PipelinePoint> train;
        train.reserve(n);
        size_t buffered_out = 0;
        const double b2 = cfg.exclusion_buffer * cfg.exclusion_buffer;
        for (size_t i = 0; i < n; ++i) {
            if (is_test[i]) continue;
            bool excluded = false;
            if (b2 > 0.0) {
                for (size_t t : fj.test_indices) {
                    if (sq_dist(points[i], points[t]) < b2) {
                        excluded = true;
                        break;
                    }
                }
            }
            if (excluded) {
                ++buffered_out;
                continue;
            }
            train.push_back(points[i]);
        }

        std::vector<PipelinePoint> targets;
        targets.reserve(fj.test_indices.size());
        for (size_t t : fj.test_indices) targets.push_back(points[t]);

        std::vector<double> predictions;
        CvStatus fold_status = CvStatus::Ok;
        if (train.empty()) {
            fold_status = CvStatus::NoTrainingData;
            predictions.assign(targets.size(), std::numeric_limits<double>::quiet_NaN());
        } else {
            auto pr = predictor(std::span<const PipelinePoint>(train),
                                std::span<const PipelinePoint>(targets));
            if (job && job->is_cancelled()) {
                return make_error(ErrorCode::Cancelled, "cross-validation cancelled");
            }
            if (!pr) {
                // A failing fold (e.g. a singular local system) marks its test
                // points as failed instead of aborting the whole run.
                // Cancellation still aborts; if no fold succeeds at all the
                // first error is returned after the loop.
                if (pr.error().code == ErrorCode::Cancelled) return pr.error();
                if (report.failed_folds == 0) first_fold_error = pr.error();
                ++report.failed_folds;
                predictions.assign(targets.size(), std::numeric_limits<double>::quiet_NaN());
            } else {
                if (pr->size() != targets.size()) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "predictor returned wrong number of predictions",
                                      std::format("expected {}, got {}", targets.size(),
                                                  pr->size()));
                }
                predictions = std::move(*pr);
                ++predicted_folds;
            }
        }

        CvFoldMetrics fm;
        fm.fold = fj.fold_id;
        fm.repeat = fj.repeat;
        fm.n_test = targets.size();

        for (size_t k = 0; k < targets.size(); ++k) {
            const size_t idx = fj.test_indices[k];
            const double pred = predictions[k];
            CvPointResult pr;
            pr.index = idx;
            pr.fold = fj.fold_id;
            pr.repeat = fj.repeat;
            pr.x = points[idx].x;
            pr.y = points[idx].y;
            pr.observed = points[idx].z;
            pr.training_count = train.size();
            pr.buffered_out = buffered_out;

            if (fold_status == CvStatus::NoTrainingData) {
                pr.status = CvStatus::NoTrainingData;
                pr.predicted = std::numeric_limits<double>::quiet_NaN();
                pr.residual = std::numeric_limits<double>::quiet_NaN();
            } else if (!std::isfinite(pred) || gs::core::is_nodata(pred)) {
                pr.status = CvStatus::PredictFailed;
                pr.predicted = std::numeric_limits<double>::quiet_NaN();
                pr.residual = std::numeric_limits<double>::quiet_NaN();
            } else {
                pr.status = CvStatus::Ok;
                pr.predicted = pred;
                pr.residual = pr.observed - pred;
                ++fm.n_ok;
            }
            report.points.push_back(pr);
        }

        // Fold metrics over the fold's own results (the tail of report.points).
        {
            const size_t count = targets.size();
            const size_t start = report.points.size() - count;
            fm.metrics = compute_cv_metrics(
                std::span<const CvPointResult>(report.points.data() + start, count));
        }
        report.per_fold.push_back(fm);

        for (size_t idx : fj.test_indices) is_test[idx] = 0;
        ++completed;
        if (job) {
            job->report_progress(static_cast<double>(completed) /
                                     static_cast<double>(std::max<size_t>(1, total_jobs)),
                                 "cross-validation");
        }
    }

    // Every attempted fold failed: the predictor cannot work for this data /
    // configuration at all, so report its error rather than an all-fail table.
    if (report.failed_folds > 0 && predicted_folds == 0) return first_fold_error;
    if (report.failed_folds > 0) report.first_fold_error = first_fold_error;
    for (const auto& pr : report.points) {
        if (pr.status != CvStatus::Ok) ++report.failed_points;
    }

    // Per-repeat aggregates.
    for (size_t rep = 0; rep < cfg.repeats; ++rep) {
        std::vector<CvPointResult> slice;
        slice.reserve(n);
        for (const auto& pr : report.points) {
            if (pr.repeat == rep) slice.push_back(pr);
        }
        report.per_repeat[rep] = compute_cv_metrics(std::span<const CvPointResult>(slice));
    }

    report.aggregate = compute_cv_metrics(std::span<const CvPointResult>(report.points));
    return report;
}

// -----------------------------------------------------------------------------
//  Export
// -----------------------------------------------------------------------------
std::string cv_csv_header() { return "index,fold,x,y,observed,predicted,residual"; }

namespace {

// "message: detail" of the first failed fold on a single line.
std::string first_fold_error_text(const CvReport& report) {
    std::string t = report.first_fold_error.message;
    if (!report.first_fold_error.detail.empty()) {
        if (!t.empty()) t += ": ";
        t += report.first_fold_error.detail;
    }
    for (char& ch : t) {
        if (ch == '\n' || ch == '\r') ch = ' ';
    }
    return t;
}

std::string cv_html_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default:  out += ch; break;
        }
    }
    return out;
}

}  // namespace

std::string cross_validation_to_csv(const CvReport& report) {
    std::string s = cv_csv_header();
    s += '\n';
    for (const auto& p : report.points) {
        s += std::format("{},{},{},{},{},{},{}\n",
                         p.index, p.fold, fmt_num(p.x), fmt_num(p.y),
                         fmt_num(p.observed), fmt_num(p.predicted), fmt_num(p.residual));
    }
    if (report.failed_folds > 0) {
        s += std::format("# failed_folds={} of {}\n", report.failed_folds,
                         report.per_fold.size());
        s += std::format("# failed_points={} of {}\n", report.failed_points,
                         report.points.size());
        const std::string why = first_fold_error_text(report);
        if (!why.empty()) s += "# first_fold_error=" + why + "\n";
    }
    return s;
}

std::string format_cv_report(const CvReport& report) {
    std::string s;
    s += "Cross-Validation Report\n";
    s += "=======================\n";
    s += std::format("Mode: {}\n",
                     report.mode == CvMode::LeaveOneOut ? "Leave-One-Out" : "Random-Subset");
    s += std::format("Points: {}  Folds: {}  Repeats: {}  Buffer: {}\n",
                     report.n_points, report.folds, report.repeats,
                     fmt_num(report.exclusion_buffer));
    const CvMetrics& m = report.aggregate;
    s += std::format("N(ok): {}  ME: {}  MAE: {}\n", m.n, fmt_num(m.mean_error), fmt_num(m.mae));
    s += std::format("MSE: {}  RMSE: {}  MSPE: {}\n", fmt_num(m.mse), fmt_num(m.rmse),
                     fmt_num(m.mspe));
    s += std::format("R2: {}  r: {}\n", fmt_num(m.r2), fmt_num(m.correlation));
    s += std::format("Residual mean: {}  std: {}\n", fmt_num(m.mean_residual),
                     fmt_num(m.std_residual));
    if (report.failed_folds > 0 || report.failed_points > 0) {
        s += std::format("Failed folds: {} of {}  Failed points: {} of {} "
                         "(excluded from the metrics above)\n",
                         report.failed_folds, report.per_fold.size(), report.failed_points,
                         report.points.size());
        const std::string why = first_fold_error_text(report);
        if (!why.empty()) s += "First fold error: " + why + "\n";
    }
    return s;
}

std::string format_cv_html(const CvReport& report) {
    const CvMetrics& m = report.aggregate;
    std::string s;
    s += "<section class=\"gs-report\" data-kind=\"cross-validation\">";
    s += "<h2>Cross-Validation Report</h2>";
    s += "<table><thead><tr><th>Metric</th><th>Value</th></tr></thead><tbody>\n";
    auto row = [&](std::string_view k, const std::string& v) {
        s += "<tr><td>";
        s += k;
        s += "</td><td>";
        s += v;
        s += "</td></tr>\n";
    };
    row("Mode", report.mode == CvMode::LeaveOneOut ? "Leave-One-Out" : "Random-Subset");
    row("Points", std::to_string(report.n_points));
    row("Folds", std::to_string(report.folds));
    row("Repeats", std::to_string(report.repeats));
    row("Exclusion Buffer", fmt_num(report.exclusion_buffer));
    row("Usable Predictions (N)", std::to_string(m.n));
    row("Mean Error (ME)", fmt_num(m.mean_error));
    row("MAE", fmt_num(m.mae));
    row("MSE", fmt_num(m.mse));
    row("RMSE", fmt_num(m.rmse));
    row("MSPE", fmt_num(m.mspe));
    row("R2", fmt_num(m.r2));
    row("Correlation (r)", fmt_num(m.correlation));
    row("Residual StdDev", fmt_num(m.std_residual));
    if (report.failed_folds > 0 || report.failed_points > 0) {
        row("Failed folds", std::format("{} of {}", report.failed_folds, report.per_fold.size()));
        row("Failed points (excluded from the metrics)",
            std::format("{} of {}", report.failed_points, report.points.size()));
        const std::string why = first_fold_error_text(report);
        if (!why.empty()) row("First fold error", cv_html_escape(why));
    }
    s += "</tbody></table></section>\n";
    return s;
}

} // namespace gs::gridding
