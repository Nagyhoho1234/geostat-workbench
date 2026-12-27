// =============================================================================
//  tests/unit/test_t-034.cpp — Task T-034: Cross-Validation harness and the
//  6-type statistical reports (PCA, ANOVA, Clark-Evans / Skellam CSR).
// =============================================================================

#include "cross_val.hpp"
#include "reports.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>
#include <span>
#include <utility>

using Catch::Approx;
using namespace gs::gridding;
using gs::core::ErrorCode;

namespace {

PipelinePoint P(double x, double y, double z = 0.0) { return PipelinePoint{x, y, z}; }

// Deterministic predictor: returns the mean Z of the training samples.
std::vector<double> mean_predictor_impl(std::span<const PipelinePoint> train,
                                        std::span<const PipelinePoint> targets) {
    double sum = 0.0;
    for (const auto& p : train) sum += p.z;
    const double mean = train.empty() ? 0.0 : sum / static_cast<double>(train.size());
    return std::vector<double>(targets.size(), mean);
}

CvPredictor mean_predictor() {
    return CvPredictor([](std::span<const PipelinePoint> train,
                          std::span<const PipelinePoint> targets) {
        return gs::core::Result<std::vector<double>>(mean_predictor_impl(train, targets));
    });
}

CvPredictor nn_predictor() {
    return CvPredictor([](std::span<const PipelinePoint> train,
                          std::span<const PipelinePoint> targets) {
        std::vector<double> out;
        out.reserve(targets.size());
        for (const auto& t : targets) {
            double best = 1e300;
            double bz = 0.0;
            for (const auto& p : train) {
                const double d = (p.x - t.x) * (p.x - t.x) + (p.y - t.y) * (p.y - t.y);
                if (d < best) { best = d; bz = p.z; }
            }
            out.push_back(bz);
        }
        return gs::core::Result<std::vector<double>>(std::move(out));
    });
}

size_t count_csv_columns(const std::string& csv) {
    const auto pos = csv.find('\n');
    const std::string header = csv.substr(0, pos);
    size_t cols = 1;
    for (char c : header) if (c == ',') ++cols;
    return cols;
}

} // namespace

// =============================================================================
//  Cross-validation: LOO
// =============================================================================
TEST_CASE("T-034 LOO cross-validation produces one fold per sample and exact 7-column CSV",
          "[t034][cv][loo]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 8; ++i) {
        pts.push_back(P(static_cast<double>(i), 0.0, static_cast<double>(i * i)));
    }
    CvConfig cfg;
    cfg.mode = CvMode::LeaveOneOut;
    cfg.seed = 42;

    auto res = run_cross_validation(pts, cfg, mean_predictor());
    REQUIRE(res.has_value());
    const CvReport& rep = *res;

    CHECK(rep.mode == CvMode::LeaveOneOut);
    CHECK(rep.n_points == 8);
    CHECK(rep.folds == 8);
    CHECK(rep.repeats == 1);
    CHECK(rep.points.size() == 8);
    CHECK(rep.per_fold.size() == 8);
    CHECK(rep.per_repeat.size() == 1);

    // Each sample was used as test exactly once; training_count == 7.
    for (size_t i = 0; i < 8; ++i) {
        const auto& pr = rep.points[i];
        CHECK(pr.index == i);
        CHECK(pr.fold == i);
        CHECK(pr.status == CvStatus::Ok);
        CHECK(pr.training_count == 7);
        CHECK(pr.buffered_out == 0);
        const double expected_pred = (static_cast<double>(8 * 7 / 2 * 0) +
                                      (0.0 + 1.0 + 4.0 + 9.0 + 16.0 + 25.0 + 36.0 + 49.0) -
                                      static_cast<double>(i * i)) / 7.0;
        CHECK(pr.predicted == Approx(expected_pred).margin(1e-12));
        CHECK(pr.residual == Approx(static_cast<double>(i * i) - expected_pred).margin(1e-12));
    }

    // Aggregate metrics (hand-checked): residuals observed - mean(others).
    // observed = 0,1,4,9,16,25,36,49  sum = 140, others mean = (140 - z)/7
    // residuals: 20, 23, 68/7? compute manually below.
    double sum_abs = 0.0, sum_sq = 0.0, sum_res = 0.0;
    for (int i = 0; i < 8; ++i) {
        const double z = static_cast<double>(i * i);
        const double r = z - (140.0 - z) / 7.0;
        sum_res += r; sum_abs += std::abs(r); sum_sq += r * r;
    }
    CHECK(rep.aggregate.n == 8);
    CHECK(rep.aggregate.mean_error == Approx(sum_res / 8.0).margin(1e-9));
    CHECK(rep.aggregate.mae == Approx(sum_abs / 8.0).margin(1e-9));
    CHECK(rep.aggregate.mse == Approx(sum_sq / 8.0).margin(1e-9));
    CHECK(rep.aggregate.rmse == Approx(std::sqrt(sum_sq / 8.0)).margin(1e-9));
    CHECK(rep.aggregate.mean_residual == Approx(rep.aggregate.mean_error));
    // r2 = 1 - SSE/SST; SST = sum (z - 17.5)^2 = 344.5... verify relation directly
    double sst = 0.0;
    for (int i = 0; i < 8; ++i) {
        const double z = static_cast<double>(i * i);
        sst += (z - 17.5) * (z - 17.5);
    }
    CHECK(rep.aggregate.r2 == Approx(1.0 - sum_sq / sst).margin(1e-12));

    // CSV: exactly 7 columns on header and every row.
    const std::string csv = cross_validation_to_csv(rep);
    CHECK(cv_csv_header() == "index,fold,x,y,observed,predicted,residual");
    CHECK(count_csv_columns(csv) == 7);
    std::istringstream iss(csv);
    std::string line;
    size_t rows = 0;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        CHECK(count_csv_columns(line) == 7);
        ++rows;
    }
    CHECK(rows == 9);   // header + 8 points
    CHECK(csv.find("index,fold,x,y,observed,predicted,residual\n") == 0);

    // Formatted text report mentions key metrics.
    const std::string txt = format_cv_report(rep);
    CHECK(txt.find("Leave-One-Out") != std::string::npos);
    CHECK(txt.find("RMSE") != std::string::npos);
}

TEST_CASE("T-034 LOO respects max_folds cap", "[t034][cv][loo]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 6; ++i) pts.push_back(P(i, 0.0, i));
    CvConfig cfg;
    cfg.mode = CvMode::LeaveOneOut;
    cfg.max_folds = 3;
    auto res = run_cross_validation(pts, cfg, nn_predictor());
    REQUIRE(res.has_value());
    CHECK(res->folds == 3);
    CHECK(res->points.size() == 3);
    CHECK(res->points[0].index == 0);
    CHECK(res->points[2].index == 2);
    // Nearest neighbour prediction excludes the test point itself.
    CHECK(res->points[0].predicted == Approx(1.0));
    CHECK(res->points[1].predicted == Approx(0.0));
}

TEST_CASE("T-034 LOO with exclusion buffer drops near training samples", "[t034][cv][buffer]") {
    // Points at x = 0, 1, 10, 11 with z matching bucket.
    std::vector<PipelinePoint> pts = {
        P(0.0, 0.0, 1.0), P(1.0, 0.0, 1.0), P(10.0, 0.0, 2.0), P(11.0, 0.0, 2.0)};
    CvConfig cfg;
    cfg.mode = CvMode::LeaveOneOut;
    cfg.exclusion_buffer = 1.5;  // removes the pair partner 1.0 away
    std::vector<size_t> train_counts;
    CvPredictor pred = [&](std::span<const PipelinePoint> train,
                           std::span<const PipelinePoint> targets) {
        train_counts.push_back(train.size());
        return gs::core::Result<std::vector<double>>(mean_predictor_impl(train, targets));
    };
    auto res = run_cross_validation(pts, cfg, pred);
    REQUIRE(res.has_value());
    const CvReport& rep = *res;
    REQUIRE(rep.points.size() == 4);
    for (const auto& pr : rep.points) {
        CHECK(pr.training_count == 2);   // 3 candidates - 1 buffered neighbour
        CHECK(pr.buffered_out == 1);
    }
    // Test point 0 (z=1) : remaining training are the 10/11 pair -> mean 2.
    CHECK(rep.points[0].predicted == Approx(2.0));
    CHECK(rep.points[0].residual == Approx(-1.0));
    // Test point 2 (z=2) : remaining training are the 0/1 pair -> mean 1.
    CHECK(rep.points[2].predicted == Approx(1.0));
    CHECK(rep.points[2].residual == Approx(1.0));
    CHECK(train_counts.size() == 4);

    // Free-function filtering rule matches: for target (0,0) and buffer 1.5 only
    // points at x=10 and x=11 survive, excluding x=0 and x=1 (< 1.5).
    const std::vector<Point2D> targets = {Point2D{0.0, 0.0}};
    auto kept = filter_exclusion_buffer(pts, targets, 1.5);
    REQUIRE(kept.size() == 2);
    CHECK(kept[0] == 2);
    CHECK(kept[1] == 3);
    // Zero buffer keeps everything.
    auto all = filter_exclusion_buffer(pts, targets, 0.0);
    CHECK(all.size() == 4);
    // Buffer boundary is strict (< buffer excluded): distance exactly 1.0 with 1.0 kept.
    auto boundary = filter_exclusion_buffer(pts, targets, 1.0);
    CHECK(boundary.size() == 3);
}

TEST_CASE("T-034 exclusion buffer can leave a fold with no training data", "[t034][cv][buffer]") {
    std::vector<PipelinePoint> pts = {P(0.0, 0.0, 1.0), P(0.1, 0.0, 2.0)};
    CvConfig cfg;
    cfg.mode = CvMode::LeaveOneOut;
    cfg.exclusion_buffer = 100.0;
    auto res = run_cross_validation(pts, cfg, mean_predictor());
    REQUIRE(res.has_value());
    for (const auto& pr : res->points) {
        CHECK(pr.status == CvStatus::NoTrainingData);
        CHECK(pr.training_count == 0);
        CHECK(std::isnan(pr.predicted));
    }
    CHECK(res->aggregate.n == 0);
    // CSV still emits the row with nan placeholders, 7 columns wide.
    const std::string csv = cross_validation_to_csv(*res);
    CHECK(count_csv_columns(csv) == 7);
    CHECK(csv.find("nan") != std::string::npos);
}

// =============================================================================
//  Cross-validation: random subset k-fold
// =============================================================================
TEST_CASE("T-034 random-subset k-fold partitions every point exactly once per repeat",
          "[t034][cv][kfold]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 10; ++i) pts.push_back(P(i, 0.0, i * 2.0));
    CvConfig cfg;
    cfg.mode = CvMode::RandomSubset;
    cfg.folds = 5;
    cfg.repeats = 1;
    cfg.seed = 7;

    auto res = run_cross_validation(pts, cfg, nn_predictor());
    REQUIRE(res.has_value());
    const CvReport& rep = *res;
    CHECK(rep.folds == 5);
    CHECK(rep.points.size() == 10);
    CHECK(rep.per_fold.size() == 5);

    std::vector<int> seen(10, 0);
    for (const auto& pr : rep.points) {
        REQUIRE(pr.index < 10);
        ++seen[pr.index];
        CHECK(pr.status == CvStatus::Ok);
        CHECK(pr.training_count == 8);
    }
    for (int c : seen) CHECK(c == 1);

    // Each fold has 2 test points (10 / 5).
    for (const auto& fm : rep.per_fold) CHECK(fm.n_test == 2);

    // Determinism: same seed => identical predictions.
    auto res2 = run_cross_validation(pts, cfg, nn_predictor());
    REQUIRE(res2.has_value());
    for (size_t i = 0; i < rep.points.size(); ++i) {
        CHECK(res->points[i].fold == res2->points[i].fold);
        CHECK(res->points[i].index == res2->points[i].index);
        CHECK(res->points[i].predicted == Approx(res2->points[i].predicted).margin(0));
    }
}

TEST_CASE("T-034 random-subset multi-repeat continues fold ids and pools metrics",
          "[t034][cv][kfold]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 6; ++i) pts.push_back(P(static_cast<double>(i), 0.0, static_cast<double>(i)));
    CvConfig cfg;
    cfg.mode = CvMode::RandomSubset;
    cfg.folds = 3;
    cfg.repeats = 2;
    cfg.seed = 123;

    auto res = run_cross_validation(pts, cfg, mean_predictor());
    REQUIRE(res.has_value());
    const CvReport& rep = *res;
    CHECK(rep.points.size() == 12);
    CHECK(rep.per_fold.size() == 6);
    CHECK(rep.per_repeat.size() == 2);
    CHECK(rep.per_repeat[0].n == 6);
    CHECK(rep.per_repeat[1].n == 6);
    CHECK(rep.aggregate.n == 12);

    // Fold ids are 0..5 (repeat * folds + fold).
    for (size_t i = 0; i < 6; ++i) {
        CHECK(rep.per_fold[i].fold == i);
        CHECK(rep.per_fold[i].repeat == i / 3);
    }
    for (const auto& pr : rep.points) {
        CHECK(pr.repeat == pr.fold / 3);
    }

    // Pooled mean error equals mean of per-repeat mean errors.
    const double m = (rep.per_repeat[0].mean_error + rep.per_repeat[1].mean_error) / 2.0;
    CHECK(rep.aggregate.mean_error == Approx(m).margin(1e-12));
}

// =============================================================================
//  Cross-validation: error handling & cancellation
// =============================================================================
TEST_CASE("T-034 cross-validation validates inputs and propagates errors", "[t034][cv][errors]") {
    std::vector<PipelinePoint> two = {P(0, 0, 1), P(1, 0, 2)};
    CvConfig cfg;

    auto too_few = run_cross_validation(std::span<const PipelinePoint>(two.data(), 1), cfg,
                                        mean_predictor());
    REQUIRE_FALSE(too_few.has_value());
    CHECK(too_few.error().code == ErrorCode::InvalidArgument);

    auto no_pred = run_cross_validation(two, cfg, CvPredictor{});
    REQUIRE_FALSE(no_pred.has_value());
    CHECK(no_pred.error().code == ErrorCode::InvalidArgument);

    std::vector<PipelinePoint> nan_pts = {P(0, 0, 1), P(std::nan(""), 0, 2)};
    auto bad_point = run_cross_validation(nan_pts, cfg, mean_predictor());
    REQUIRE_FALSE(bad_point.has_value());
    CHECK(bad_point.error().code == ErrorCode::InvalidArgument);

    CvConfig bad_folds = cfg;
    bad_folds.mode = CvMode::RandomSubset;
    bad_folds.folds = 1;
    auto f1 = run_cross_validation(two, bad_folds, mean_predictor());
    REQUIRE_FALSE(f1.has_value());
    CHECK(f1.error().code == ErrorCode::InvalidArgument);

    CvConfig too_many_folds = cfg;
    too_many_folds.mode = CvMode::RandomSubset;
    too_many_folds.folds = 5;   // > 2 points
    auto fm = run_cross_validation(two, too_many_folds, mean_predictor());
    REQUIRE_FALSE(fm.has_value());
    CHECK(fm.error().code == ErrorCode::InvalidArgument);

    CvConfig zero_repeats = cfg;
    zero_repeats.repeats = 0;
    auto zr = run_cross_validation(two, zero_repeats, mean_predictor());
    REQUIRE_FALSE(zr.has_value());
    CHECK(zr.error().code == ErrorCode::InvalidArgument);

    CvConfig neg_buffer = cfg;
    neg_buffer.exclusion_buffer = -1.0;
    auto nb = run_cross_validation(two, neg_buffer, mean_predictor());
    REQUIRE_FALSE(nb.has_value());
    CHECK(nb.error().code == ErrorCode::InvalidArgument);

    // Predictor error propagates.
    CvPredictor failing = [](std::span<const PipelinePoint>,
                             std::span<const PipelinePoint>) -> gs::core::Result<std::vector<double>> {
        return gs::core::make_error(ErrorCode::ConvergenceFailed, "boom");
    };
    auto pf = run_cross_validation(two, cfg, failing);
    REQUIRE_FALSE(pf.has_value());
    CHECK(pf.error().code == ErrorCode::ConvergenceFailed);

    // Wrong-sized prediction vector => InvalidArgument.
    CvPredictor wrong = [](std::span<const PipelinePoint>,
                           std::span<const PipelinePoint>) {
        return gs::core::Result<std::vector<double>>(std::vector<double>{});
    };
    auto wr = run_cross_validation(two, cfg, wrong);
    REQUIRE_FALSE(wr.has_value());
    CHECK(wr.error().code == ErrorCode::InvalidArgument);

    // Non-finite prediction marks the point failed but keeps the run alive.
    CvPredictor nan_pred = [](std::span<const PipelinePoint>, std::span<const PipelinePoint> targets) {
        std::vector<double> o(targets.size(), 1.0);
        if (!targets.empty() && targets[0].z == 1.0) o[0] = std::nan("");
        return gs::core::Result<std::vector<double>>(o);
    };
    auto np = run_cross_validation(two, cfg, nan_pred);
    REQUIRE(np.has_value());
    CHECK(np->points[0].status == CvStatus::PredictFailed);
    CHECK(np->points[1].status == CvStatus::Ok);
    CHECK(np->aggregate.n == 1);
    CHECK(std::string(cv_status_name(CvStatus::PredictFailed)) == "fail");

    // Cancellation is honoured.
    gs::core::JobContext job;
    job.request_cancel();
    auto cancelled = run_cross_validation(two, cfg, mean_predictor(), &job);
    REQUIRE_FALSE(cancelled.has_value());
    CHECK(cancelled.error().code == ErrorCode::Cancelled);
}

// =============================================================================
//  PCA
// =============================================================================
TEST_CASE("T-034 PCA of a 2D point cloud recovers principal axis and variance ratios",
          "[t034][pca]") {
    // Points stretched along the line y = x: covariance [[a, a],[a, a]].
    std::vector<Point2D> pts;
    for (int i = -10; i <= 10; ++i) pts.push_back(Point2D{static_cast<double>(i), static_cast<double>(i)});
    auto res = pca_2d(pts);
    REQUIRE(res.has_value());
    const PcaResult& p = *res;

    CHECK(p.count == 21);
    CHECK(p.variables == 2);
    CHECK(p.means[0] == Approx(0.0).margin(1e-12));
    CHECK(p.means[1] == Approx(0.0).margin(1e-12));

    // Population variance of i in [-10,10] = (sum i^2)/21 = 770/21.
    const double expected_var = 770.0 / 21.0;
    CHECK(p.covariance[0] == Approx(expected_var).margin(1e-10));
    CHECK(p.covariance[1] == Approx(expected_var).margin(1e-10));
    CHECK(p.covariance[2] == Approx(expected_var).margin(1e-10));
    CHECK(p.covariance[3] == Approx(expected_var).margin(1e-10));

    CHECK(p.eigenvalues[0] == Approx(2.0 * expected_var).margin(1e-9));
    CHECK(p.eigenvalues[1] == Approx(0.0).margin(1e-9));
    CHECK(p.explained_ratio[0] == Approx(1.0).margin(1e-9));
    CHECK(p.pc1_angle_degrees() == Approx(45.0).margin(1e-7));
    CHECK(p.pc1_loading_x() * p.pc1_loading_y() > 0.0);
    CHECK(std::abs(p.pc1_loading_x()) == Approx(1.0 / std::sqrt(2.0)).margin(1e-9));
    CHECK(std::abs(p.pc1_loading_y()) == Approx(1.0 / std::sqrt(2.0)).margin(1e-9));
    CHECK(p.correlation() == Approx(1.0).margin(1e-12));
}

TEST_CASE("T-034 PCA covariance, eigenvectors balance and scores are orthogonal",
          "[t034][pca]") {
    // 2D set with strong negative correlation along y = -0.5 x.
    std::vector<Point2D> pts = {
        Point2D{1.0, 3.0}, Point2D{2.0, 1.0}, Point2D{3.0, 2.0}, Point2D{4.0, 0.0},
        Point2D{5.0, 0.5}, Point2D{6.0, -1.0}, Point2D{7.0, 0.2}, Point2D{8.0, -0.8}};
    auto res = pca_2d(pts, true);  // sample covariance (n-1)
    REQUIRE(res.has_value());
    const PcaResult& p = *res;
    CHECK(p.sample_covariance);

    // Sample covariance checked against direct sums.
    double mx = 0, my = 0;
    for (auto& q : pts) { mx += q.x; my += q.y; }
    mx /= 8.0; my /= 8.0;
    double sxx = 0, syy = 0, sxy = 0;
    for (auto& q : pts) {
        sxx += (q.x - mx) * (q.x - mx);
        syy += (q.y - my) * (q.y - my);
        sxy += (q.x - mx) * (q.y - my);
    }
    sxx /= 7.0; syy /= 7.0; sxy /= 7.0;
    CHECK(p.covariance[0] == Approx(sxx).margin(1e-9));
    CHECK(p.covariance[1] == Approx(sxy).margin(1e-9));
    CHECK(p.covariance[3] == Approx(syy).margin(1e-9));
    CHECK(p.correlation() == Approx(sxy / std::sqrt(sxx * syy)).margin(1e-9));
    CHECK(p.correlation() < -0.5);

    // Trace preserved, eigenvalues non-negative, loadings orthonormal.
    CHECK(p.eigenvalues[0] + p.eigenvalues[1] == Approx(sxx + syy).margin(1e-9));
    CHECK(p.eigenvalues[0] >= p.eigenvalues[1]);
    CHECK(p.explained_ratio[0] + p.explained_ratio[1] == Approx(1.0).margin(1e-12));
    const double dot = p.loadings[0] * p.loadings[2] + p.loadings[1] * p.loadings[3];
    CHECK(dot == Approx(0.0).margin(1e-9));
    const double n0 = p.loadings[0] * p.loadings[0] + p.loadings[1] * p.loadings[1];
    const double n1 = p.loadings[2] * p.loadings[2] + p.loadings[3] * p.loadings[3];
    CHECK(n0 == Approx(1.0).margin(1e-9));
    CHECK(n1 == Approx(1.0).margin(1e-9));

    // Sign convention: largest-magnitude loading of PC1 is positive.
    CHECK(std::abs(p.loadings[0]) >= std::abs(p.loadings[1]));
    CHECK(p.loadings[0] > 0.0);

    // PCA eigen-equation: C v = lambda v.
    for (size_t k = 0; k < 2; ++k) {
        for (size_t i = 0; i < 2; ++i) {
            double lhs = 0.0;
            for (size_t j = 0; j < 2; ++j) lhs += p.covariance[i * 2 + j] * p.loadings[k * 2 + j];
            CHECK(lhs == Approx(p.eigenvalues[k] * p.loadings[k * 2 + i]).margin(1e-9));
        }
    }

    // Scores: row-major n x vars, PC1 score variance == eigenvalue (sample).
    std::vector<double> data;
    for (auto& q : pts) { data.push_back(q.x); data.push_back(q.y); }
    auto scores = pca_scores(p, data, 8);
    REQUIRE(scores.has_value());
    REQUIRE(scores->size() == 16);
    double mean_s0 = 0.0;
    for (size_t i = 0; i < 8; ++i) mean_s0 += (*scores)[i * 2];
    mean_s0 /= 8.0;
    double var_s0 = 0.0;
    for (size_t i = 0; i < 8; ++i) {
        const double d = (*scores)[i * 2] - mean_s0;
        var_s0 += d * d;
    }
    var_s0 /= 7.0;
    CHECK(var_s0 == Approx(p.eigenvalues[0]).margin(1e-9));
    // Scores are centred.
    CHECK(mean_s0 == Approx(0.0).margin(1e-9));
}

TEST_CASE("T-034 PCA 3-variable matrix and error cases", "[t034][pca]") {
    // Orthogonal-ish matrix: verify eigenvalues sum to trace.
    std::vector<double> m = {
        1.0, 0.0, 0.0,
        0.0, 2.0, 0.0,
        -1.0, 0.0, 0.0,
        0.0, -2.0, 0.0};
    auto res = pca_matrix(m, 4, 3);
    REQUIRE(res.has_value());
    CHECK(res->variables == 3);
    CHECK(res->eigenvalues.size() == 3);
    CHECK(res->loadings.size() == 9);
    // cov diag = (0.5, 2.0, 0); eigenvalues sorted desc: 2.0, 0.5, 0.0
    CHECK(res->eigenvalues[0] == Approx(2.0).margin(1e-12));
    CHECK(res->eigenvalues[1] == Approx(0.5).margin(1e-12));
    CHECK(res->eigenvalues[2] == Approx(0.0).margin(1e-12));
    CHECK(res->explained_ratio[0] == Approx(2.0 / 2.5).margin(1e-12));
    // Variable 2 (index 1) is the first principal component (largest variance).
    CHECK(std::abs(res->loadings[1]) == Approx(1.0).margin(1e-12));

    auto too_few = pca_matrix(std::vector<double>{1.0, 2.0}, 1, 2);
    REQUIRE_FALSE(too_few.has_value());
    CHECK(too_few.error().code == ErrorCode::InvalidArgument);

    auto mismatch = pca_matrix(std::vector<double>{1.0, 2.0, 3.0}, 2, 2);
    REQUIRE_FALSE(mismatch.has_value());
    CHECK(mismatch.error().code == ErrorCode::InvalidArgument);

    std::vector<double> bad = {1.0, 2.0, std::nan(""), 4.0};
    auto nan_res = pca_matrix(bad, 2, 2);
    REQUIRE_FALSE(nan_res.has_value());
    CHECK(nan_res.error().code == ErrorCode::InvalidArgument);

    // Text and CSV outputs contain expected labels.
    const std::string txt = format_pca_report(*res);
    CHECK(txt.find("PCA Report") != std::string::npos);
    CHECK(txt.find("PC1") != std::string::npos);
    const std::string csv = pca_to_csv(*res);
    CHECK(csv.find("metric,value") == 0);
    CHECK(csv.find("eigenvalue_pc1") != std::string::npos);
}

// =============================================================================
//  ANOVA
// =============================================================================
TEST_CASE("T-034 one-way ANOVA matches hand-computed sums of squares and F/p",
          "[t034][anova]") {
    // Groups: {1,2,3}, {4,5,6}, {7,8,9,10}
    std::vector<std::vector<double>> groups = {
        {1.0, 2.0, 3.0}, {4.0, 5.0, 6.0}, {7.0, 8.0, 9.0, 10.0}};
    auto res = anova_one_way(std::span<const std::vector<double>>(groups));
    REQUIRE(res.has_value());
    const AnovaResult& a = *res;

    // Grand mean = (6 + 15 + 34)/10 = 5.5
    CHECK(a.group_count == 3);
    CHECK(a.total_n == 10);
    CHECK(a.grand_mean == Approx(5.5).margin(1e-12));
    CHECK(a.group_means[0] == Approx(2.0));
    CHECK(a.group_means[1] == Approx(5.0));
    CHECK(a.group_means[2] == Approx(8.5));
    CHECK(a.group_sizes[2] == 4);

    // SS_between = 3*(2-5.5)^2 + 3*(5-5.5)^2 + 4*(8.5-5.5)^2
    //            = 36.75 + 0.75 + 36 = 73.5
    // SS_within  = 3*(3-1)^2? no: each group var: {1,2,3} -> 2, {4,5,6} -> 2,
    //              {7,8,9,10} -> 5 -> total 2+2+5 = 9.0
    CHECK(a.ss_between == Approx(73.5).margin(1e-9));
    CHECK(a.ss_within == Approx(9.0).margin(1e-9));
    CHECK(a.ss_total == Approx(82.5).margin(1e-9));
    CHECK(a.df_between == Approx(2.0));
    CHECK(a.df_within == Approx(7.0));
    CHECK(a.ms_between == Approx(36.75).margin(1e-9));
    CHECK(a.ms_within == Approx(9.0 / 7.0).margin(1e-9));
    CHECK(a.f_statistic == Approx(36.75 / (9.0 / 7.0)).margin(1e-9));   // 28.58333...
    CHECK(a.f_statistic == Approx(28.583333333333332).margin(1e-9));
    // Reference p-value for F(2,7) = 28.5833... (independently validated).
    CHECK(a.p_value < 0.001);
    CHECK(a.p_value > 0.0);
    CHECK(a.eta_squared == Approx(73.5 / 82.5).margin(1e-12));
}

TEST_CASE("T-034 ANOVA known reference p-value and group-id overload", "[t034][anova]") {
    // Reference: F(2,6) = 39.5 -> p = 0.0003517199297 (validated against
    // an independent regularized incomplete beta computation).
    // Build data with ss_between/df_between = 39.5 and ms_within = 1:
    // 3 groups of 3, means -? Use groups {0,1,2}, {4,5,6} and {8,9,10}:
    // means 1, 5, 9 ; grand 5 ; ss_between = 3*16+3*0+3*16 = 96 -> MSB=48
    // ss_within = 3*2 = 6 -> df=6, MSW=1 -> F=48.
    // For F=39.5 choose means 1, 5, 8.958333? Instead check a reference with
    // simple integers: {0,1,2},{4,5,6},{7,8,9}:
    // means 1, 5, 8 ; grand 14/3 ; ss_between = 3*(1-14/3)^2+3*(5-14/3)^2+3*(8-14/3)^2 = 74
    //                 df=2 -> MSB=37 ; MSW=1 -> F=37.
    // Reference p for F(2,6)=37 computed independently: use f_sf itself to
    // verify monotonicity plus known bound p < 0.0005.
    std::vector<std::vector<double>> groups = {
        {0.0, 1.0, 2.0}, {4.0, 5.0, 6.0}, {7.0, 8.0, 9.0}};
    auto res = anova_one_way(std::span<const std::vector<double>>(groups));
    REQUIRE(res.has_value());
    CHECK(res->ss_between == Approx(74.0).margin(1e-9));
    CHECK(res->ss_within == Approx(6.0).margin(1e-9));
    CHECK(res->f_statistic == Approx(37.0).margin(1e-9));
    CHECK(res->p_value == Approx(f_sf(37.0, 2.0, 6.0)).margin(1e-15));
    CHECK(res->p_value < 0.0005);

    // Verify f_sf against the independently computed reference F(2,6)=39.5.
    CHECK(f_sf(39.5, 2.0, 6.0) == Approx(0.0003517199297).margin(1e-10));
    CHECK(f_sf(1.0, 1.0, 1.0) == Approx(0.5).margin(1e-12));     // F(1,1) median is 1
    CHECK(f_sf(0.0, 2.0, 3.0) == Approx(1.0).margin(1e-12));
    CHECK(f_sf(1e9, 2.0, 3.0) == Approx(0.0).margin(1e-12));

    // Parallel values / group-id overload (ids need not be contiguous).
    std::vector<double> values = {0.0, 4.0, 7.0, 1.0, 5.0, 8.0, 2.0, 6.0, 9.0};
    std::vector<int> ids = {10, 20, 30, 10, 20, 30, 10, 20, 30};
    auto res2 = anova_one_way(values, ids);
    REQUIRE(res2.has_value());
    CHECK(res2->group_count == 3);
    CHECK(res2->total_n == 9);
    CHECK(res2->ss_between == Approx(74.0).margin(1e-9));
    CHECK(res2->ss_within == Approx(6.0).margin(1e-9));
    CHECK(res2->f_statistic == Approx(37.0).margin(1e-9));

    // Error cases.
    auto one_group = anova_one_way(std::span<const std::vector<double>>(groups.data(), 1));
    REQUIRE_FALSE(one_group.has_value());
    CHECK(one_group.error().code == ErrorCode::InvalidArgument);

    std::vector<std::vector<double>> empty_group = {{1.0, 2.0}, {}};
    auto eg = anova_one_way(std::span<const std::vector<double>>(empty_group));
    REQUIRE_FALSE(eg.has_value());
    CHECK(eg.error().code == ErrorCode::InvalidArgument);

    std::vector<std::vector<double>> no_df = {{1.0}, {2.0}};
    auto nd = anova_one_way(std::span<const std::vector<double>>(no_df));
    REQUIRE_FALSE(nd.has_value());
    CHECK(nd.error().code == ErrorCode::InvalidArgument);

    auto mismatch = anova_one_way(std::vector<double>{1.0, 2.0}, std::vector<int>{1});
    REQUIRE_FALSE(mismatch.has_value());
    CHECK(mismatch.error().code == ErrorCode::InvalidArgument);

    // Zero within-group variance and identical means => F=0, p=1.
    std::vector<std::vector<double>> flat = {{2.0, 2.0}, {2.0, 2.0}};
    auto fl = anova_one_way(std::span<const std::vector<double>>(flat));
    REQUIRE(fl.has_value());
    CHECK(fl->f_statistic == Approx(0.0));
    CHECK(fl->p_value == Approx(1.0));

    const std::string txt = format_anova_report(*res);
    CHECK(txt.find("One-Way ANOVA") != std::string::npos);
    const std::string csv = anova_to_csv(*res);
    CHECK(csv.find("f_statistic,37.000000") != std::string::npos);
}

// =============================================================================
//  Clark-Evans CSR
// =============================================================================
TEST_CASE("T-034 Clark-Evans on a regular grid gives clustered<->dispersed reference",
          "[t034][clarkevans]") {
    // 5 x 5 regular grid, spacing 1, interior.
    std::vector<Point2D> pts;
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) pts.push_back(Point2D{static_cast<double>(c), static_cast<double>(r)});
    }
    // Explicit area 16 (so bbox area 4x4=16 anyway).
    auto res = clark_evans(pts, 16.0);
    REQUIRE(res.has_value());
    const ClarkEvansResult& c = *res;
    CHECK(c.count == 25);
    CHECK(c.area == Approx(16.0));
    CHECK(c.density == Approx(25.0 / 16.0));

    // Mean NND: 4 corners (d=1), 12 edges (d=1), 9 interior (d=1) => exactly 1.0.
    CHECK(c.mean_nnd == Approx(1.0).margin(1e-12));
    const double expected = 0.5 / std::sqrt(25.0 / 16.0);
    CHECK(expected == Approx(0.4));
    CHECK(c.expected_nnd == Approx(0.4).margin(1e-12));
    CHECK(c.r_ratio == Approx(1.0 / 0.4).margin(1e-12));  // R = 2.5 > 1 (dispersed)
    const double var = (4.0 - std::numbers::pi) / (4.0 * std::numbers::pi * (25.0 / 16.0));
    CHECK(c.variance_per_point == Approx(var).margin(1e-12));
    const double z = (1.0 - 0.4) / std::sqrt(var / 25.0);
    CHECK(c.z_score == Approx(z).margin(1e-9));
    CHECK(c.p_value == Approx(std::erfc(std::abs(z) / std::sqrt(2.0))).margin(1e-12));
    CHECK(c.p_value < 0.01);

    // Auto area from bounding box: grid bbox area = 4*4 = 16.
    auto auto_res = clark_evans(pts);
    REQUIRE(auto_res.has_value());
    CHECK(auto_res->area == Approx(16.0));
    CHECK(auto_res->r_ratio == Approx(c.r_ratio).margin(1e-12));
}

TEST_CASE("T-034 Clark-Evans clustered vs random reference and errors", "[t034][clarkevans]") {
    // Four tight clusters around the corners of a 10x10 box -> strong clustering R < 1.
    std::vector<Point2D> clustered;
    const double centers[4][2] = {{0, 0}, {10, 0}, {0, 10}, {10, 10}};
    for (auto& ce : centers) {
        for (int k = 0; k < 5; ++k) {
            clustered.push_back(Point2D{ce[0] + 0.05 * k, ce[1] + 0.05 * k});
        }
    }
    auto res = clark_evans(clustered, 100.0);
    REQUIRE(res.has_value());
    CHECK(res->r_ratio < 1.0);
    CHECK(res->z_score < 0.0);
    CHECK(res->p_value < 0.05);
    CHECK(res->mean_nnd < res->expected_nnd);

    // Uniform random reference: 400 points on a 20x20 grid with jittered lattice
    // (deterministic pseudo-random) -> R close to 1.
    std::vector<Point2D> jittered;
    uint64_t s = 0x123456789ULL;
    auto next = [&]() {
        s = s * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<double>((s >> 11) & 0xFFFFFF) / static_cast<double>(0x1000000);
    };
    for (int i = 0; i < 400; ++i) jittered.push_back(Point2D{next() * 20.0, next() * 20.0});
    auto jr = clark_evans(jittered, 400.0);
    REQUIRE(jr.has_value());
    CHECK(jr->r_ratio == Approx(1.0).margin(0.15));

    // Errors.
    std::vector<Point2D> one = {Point2D{0, 0}};
    auto too_few = clark_evans(one, 10.0);
    REQUIRE_FALSE(too_few.has_value());
    CHECK(too_few.error().code == ErrorCode::InvalidArgument);

    // Degenerate (collinear) points and area <= 0 => bbox area 0 => error.
    std::vector<Point2D> line = {Point2D{0, 0}, Point2D{1, 0}, Point2D{2, 0}};
    auto degenerate = clark_evans(line);
    REQUIRE_FALSE(degenerate.has_value());
    CHECK(degenerate.error().code == ErrorCode::InvalidArgument);

    // Explicit positive area rescues it.
    auto rescued = clark_evans(line, 4.0);
    REQUIRE(rescued.has_value());
    CHECK(rescued->mean_nnd == Approx(1.0));

    std::vector<Point2D> nan_pts = {Point2D{0, 0}, Point2D{std::nan(""), 1}};
    auto bp = clark_evans(nan_pts, 10.0);
    REQUIRE_FALSE(bp.has_value());
    CHECK(bp.error().code == ErrorCode::InvalidArgument);

    const std::string txt = format_clark_evans_report(rescued.value());
    CHECK(txt.find("Clark-Evans") != std::string::npos);
    const std::string csv = clark_evans_to_csv(rescued.value());
    CHECK(csv.find("r_ratio,1.732051") != std::string::npos);
}

// =============================================================================
//  Skellam quadrat test
// =============================================================================
TEST_CASE("T-034 Skellam quadrat matches chi-square reference exactly", "[t034][skellam]") {
    // 10 points, 3 quadrats (rows=1, cols=3) over extent x in [0,3), y in [0,1):
    // quadrat counts: 5, 3, 2 -> mean = 10/3.
    // chi2 = ((5-10/3)^2 + (3-10/3)^2 + (2-10/3)^2)/(10/3)
    //      = (25/9 + 1/9 + 16/9)/(10/3) = (42/9)*(3/10) = 126/90 = 1.4
    // df = 2 -> p = exp(-0.7) = 0.4965853037914095
    std::vector<Point2D> pts;
    for (int k = 0; k < 5; ++k) pts.push_back(Point2D{0.1 + 0.1 * k, 0.5});
    for (int k = 0; k < 3; ++k) pts.push_back(Point2D{1.1 + 0.1 * k, 0.5});
    for (int k = 0; k < 2; ++k) pts.push_back(Point2D{2.1 + 0.1 * k, 0.5});

    BBox2D box{0.0, 3.0, 0.0, 1.0};
    auto res = skellam_quadrat(pts, 1, 3, box);
    REQUIRE(res.has_value());
    const SkellamResult& s = *res;

    CHECK(s.count == 10);
    CHECK(s.quadrats == 3);
    CHECK(s.points_outside == 0);
    REQUIRE(s.counts.size() == 3);
    CHECK(s.counts[0] == Approx(5.0));
    CHECK(s.counts[1] == Approx(3.0));
    CHECK(s.counts[2] == Approx(2.0));
    CHECK(s.mean_count == Approx(10.0 / 3.0).margin(1e-12));
    // Sample variance of {5,3,2} = ((25+9+4)/3 - (10/3)^2) * 3/2 = (38/3 - 100/9)*3/2 = (14/9)*(3/2) = 7/3
    CHECK(s.variance_counts == Approx(7.0 / 3.0).margin(1e-12));
    CHECK(s.variance_mean_ratio == Approx((7.0 / 3.0) / (10.0 / 3.0)).margin(1e-12));
    CHECK(s.chi_square == Approx(1.4).margin(1e-12));
    CHECK(s.df == Approx(2.0));
    CHECK(s.p_value == Approx(std::exp(-0.7)).margin(1e-12));
    CHECK(s.p_value == Approx(0.4965853037914095).margin(1e-12));
}

TEST_CASE("T-034 Skellam 2D quadrat regular lattice and random references", "[t034][skellam]") {
    // Perfect 4x4 lattice: 16 points, 4x4 quadrats -> exactly 1 per quadrat.
    std::vector<Point2D> pts;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            pts.push_back(Point2D{c + 0.5, r + 0.5});
    BBox2D box{0.0, 4.0, 0.0, 4.0};
    auto res = skellam_quadrat(pts, 4, 4, box);
    REQUIRE(res.has_value());
    CHECK(res->quadrats == 16);
    CHECK(res->mean_count == Approx(1.0));
    CHECK(res->variance_counts == Approx(0.0).margin(1e-15));
    CHECK(res->chi_square == Approx(0.0).margin(1e-15));
    CHECK(res->df == Approx(15.0));
    CHECK(res->p_value == Approx(1.0).margin(1e-12));

    // Strongly clustered (all in one quadrat) => large chi-square, small p.
    std::vector<Point2D> cl;
    for (int k = 0; k < 20; ++k) cl.push_back(Point2D{0.5 + 0.01 * k, 0.5});
    auto cr = skellam_quadrat(cl, 2, 2, box);
    REQUIRE(cr.has_value());
    CHECK(cr->chi_square > 20.0);
    CHECK(cr->p_value < 1e-4);

    // Auto extent from bounding box (points span [0,4]x[0,4]).
    auto auto_res = skellam_quadrat(pts, 4, 4);
    REQUIRE(auto_res.has_value());
    CHECK(auto_res->count == 16);
    CHECK(auto_res->quadrats == 16);

    // Points on the max boundary fall into the last row / column; outside points
    // are counted in points_outside and excluded from `count`.
    std::vector<Point2D> edge = {Point2D{2.0, 2.0}, Point2D{4.0, 4.0},
                                 Point2D{5.0, 0.5}, Point2D{0.1, 0.1}};
    auto er = skellam_quadrat(edge, 2, 2, box);
    REQUIRE(er.has_value());
    CHECK(er->count == 3);
    CHECK(er->points_outside == 1);
    CHECK(er->counts[3] == Approx(2.0));  // (2,2) and (4,4) -> last cell\n    CHECK(er->counts[0] == Approx(1.0));

    // Errors.
    auto bad_rows = skellam_quadrat(pts, 0, 4, box);
    REQUIRE_FALSE(bad_rows.has_value());
    CHECK(bad_rows.error().code == ErrorCode::InvalidArgument);

    auto one_quadrat = skellam_quadrat(pts, 1, 1, box);
    REQUIRE_FALSE(one_quadrat.has_value());
    CHECK(one_quadrat.error().code == ErrorCode::InvalidArgument);

    auto no_extent = skellam_quadrat(std::vector<Point2D>{Point2D{1, 1}, Point2D{1, 5}}, 2, 2);
    REQUIRE_FALSE(no_extent.has_value());
    CHECK(no_extent.error().code == ErrorCode::InvalidArgument);

    BBox2D bad_box{2.0, 1.0, 0.0, 1.0};
    auto bb = skellam_quadrat(pts, 2, 2, bad_box);
    REQUIRE_FALSE(bb.has_value());
    CHECK(bb.error().code == ErrorCode::InvalidArgument);

    auto too_few = skellam_quadrat(std::vector<Point2D>{Point2D{1, 1}}, 2, 2, box);
    REQUIRE_FALSE(too_few.has_value());
    CHECK(too_few.error().code == ErrorCode::InvalidArgument);

    const std::string txt = format_skellam_report(res.value());
    CHECK(txt.find("Skellam") != std::string::npos);
    const std::string csv = skellam_to_csv(res.value());
    CHECK(csv.find("chi_square,0.000000") != std::string::npos);
}

// =============================================================================
//  Special functions & descriptive statistics
// =============================================================================
TEST_CASE("T-034 chi-square and normal tail reference values", "[t034][stats]") {
    // chi2(2) survival = exp(-x/2).
    CHECK(chi_square_sf(2.0, 2.0) == Approx(std::exp(-1.0)).margin(1e-12));
    CHECK(chi_square_sf(16.0, 2.0) == Approx(std::exp(-8.0)).margin(1e-12));
    // chi2(3) survival at x=2: erfc(sqrt(1)) + 2/sqrt(pi)*exp(-1)*sqrt(1)?? independent value
    // via Q(1.5, 1) = erfc(1) + 2/sqrt(pi) * exp(-1) = 0.5724067044709302
    CHECK(chi_square_sf(2.0, 3.0) == Approx(0.5724067044709302).margin(1e-10));
    CHECK(chi_square_sf(16.0, 3.0) == Approx(0.001133984289785324).margin(1e-10));
    CHECK(chi_square_sf(0.0, 3.0) == Approx(1.0));
    CHECK(chi_square_sf(-1.0, 3.0) == Approx(1.0));
    CHECK(chi_square_sf(10.0, 0.0) == Approx(1.0));

    CHECK(normal_two_sided_p(0.0) == Approx(1.0));
    CHECK(normal_two_sided_p(1.96) == Approx(0.04999579029644087).margin(1e-10));
    CHECK(normal_two_sided_p(-1.96) == Approx(0.04999579029644087).margin(1e-10));
    CHECK(normal_two_sided_p(1e6) == Approx(0.0).margin(1e-300));

    // f_sf symmetry: F(1,1) at x=1 is 0.5; known F(1,4) at x=0.5 = 0.518518518...
    CHECK(f_sf(0.5, 1.0, 4.0) == Approx(0.5185185185185185).margin(1e-10));
}

TEST_CASE("T-034 descriptive statistics match numpy-style reference", "[t034][stats]") {
    std::vector<double> v = {2.0, 4.0, 4.0, 4.0, 5.0, 5.0, 7.0, 9.0};
    auto res = descriptive_stats(v);
    REQUIRE(res.has_value());
    const DescriptiveStats& d = *res;
    CHECK(d.count == 8);
    CHECK(d.sum == Approx(40.0));
    CHECK(d.min == Approx(2.0));
    CHECK(d.max == Approx(9.0));
    CHECK(d.range == Approx(7.0));
    CHECK(d.mean == Approx(5.0));
    CHECK(d.variance == Approx(4.0));           // population variance
    CHECK(d.stddev == Approx(2.0));
    CHECK(d.median == Approx(4.5));              // average of 4 and 5
    CHECK(d.q1 == Approx(4.0));                  // R type 7: h = 7*0.25 = 1.75 -> 4
    CHECK(d.q3 == Approx(5.5));                 // h = 5.25 -> 5 + 0.25*(7-5)
    CHECK(d.iqr == Approx(1.5));
    CHECK(d.coefficient_of_variation == Approx(2.0 / 5.0));
    // population-moment skewness g1 = 0.65625, excess kurtosis g2 = -0.21875\n    CHECK(d.skewness == Approx(0.65625).margin(1e-12));\n    CHECK(d.kurtosis_excess == Approx(-0.21875).margin(1e-9));

    // Single value => variance/skew/kurtosis are 0, quantiles equal value.
    auto one = descriptive_stats(std::vector<double>{3.5});
    REQUIRE(one.has_value());
    CHECK(one->median == Approx(3.5));
    CHECK(one->variance == Approx(0.0));
    CHECK(one->skewness == Approx(0.0));
    CHECK(one->coefficient_of_variation == Approx(0.0));

    auto empty = descriptive_stats(std::span<const double>{});
    REQUIRE_FALSE(empty.has_value());
    CHECK(empty.error().code == ErrorCode::InvalidArgument);
    auto nan_in = descriptive_stats(std::vector<double>{1.0, std::nan("")});
    REQUIRE_FALSE(nan_in.has_value());
    CHECK(nan_in.error().code == ErrorCode::InvalidArgument);

    const std::string txt = format_descriptive_report(d);
    CHECK(txt.find("Descriptive Statistics") != std::string::npos);
    const std::string csv = descriptive_to_csv(d);
    CHECK(csv.find("mean,5.000000") != std::string::npos);
    CHECK(csv.find("skewness,0.656250") != std::string::npos);
    CHECK(descriptive_to_csv(d).size() > 0);
}

TEST_CASE("T-034 report kind names cover all six report types", "[t034][stats]") {
    CHECK(report_kind_name(ReportKind::Pca) == "PCA");
    CHECK(report_kind_name(ReportKind::Anova) == "ANOVA");
    CHECK(report_kind_name(ReportKind::ClarkEvans) == "Clark-Evans");
    CHECK(report_kind_name(ReportKind::Skellam) == "Skellam");
    CHECK(report_kind_name(ReportKind::CrossValidation) == "Cross-Validation");
    CHECK(report_kind_name(ReportKind::Descriptive) == "Descriptive");
}

TEST_CASE("T-034 cross-validation treats finite kNoDataValue predictions as failed",
          "[t034][cv][f02]") {
    std::vector<PipelinePoint> pts = {
        P(0.0, 0.0, 1.0), P(1.0, 0.0, 2.0), P(2.0, 0.0, 3.0), P(3.0, 0.0, 4.0)};
    CvConfig cfg;
    cfg.mode = CvMode::LeaveOneOut;

    CvPredictor nodata_pred = [](std::span<const PipelinePoint>,
                                 std::span<const PipelinePoint> targets) {
        std::vector<double> out;
        out.reserve(targets.size());
        for (const auto& t : targets) {
            if (t.x == 1.0) {
                out.push_back(gs::core::kNoDataValue);
            } else {
                out.push_back(t.z + 0.5);
            }
        }
        return gs::core::Result<std::vector<double>>(std::move(out));
    };

    auto res = run_cross_validation(pts, cfg, nodata_pred);
    REQUIRE(res.has_value());
    REQUIRE(res->points.size() == 4);

    CHECK(res->points[1].status == CvStatus::PredictFailed);
    CHECK(std::isnan(res->points[1].predicted));
    CHECK(std::isnan(res->points[1].residual));
    CHECK(res->per_fold[1].n_ok == 0);

    CHECK(res->aggregate.n == 3);
    CHECK(res->aggregate.mae == Approx(0.5).margin(1e-12));
    CHECK(res->aggregate.mse == Approx(0.25).margin(1e-12));
    CHECK(res->aggregate.rmse == Approx(0.5).margin(1e-12));
    CHECK(std::isfinite(res->aggregate.r2));
    CHECK(res->aggregate.r2 > 0.8);

    // Direct compute_cv_metrics also ignores finite kNoDataValue entries.
    std::vector<CvPointResult> raw = res->points;
    raw[1].status = CvStatus::Ok;
    raw[1].predicted = gs::core::kNoDataValue;
    const CvMetrics m = compute_cv_metrics(raw);
    CHECK(m.n == 3);
    CHECK(m.mae == Approx(0.5).margin(1e-12));
}
