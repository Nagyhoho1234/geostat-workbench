// =============================================================================
//  gs_gridding/grid_indicator.cpp — Indicator Kriging (F-29):
//  Binary indicator transform, multi-cutoff ordinary/simple indicator kriging,
//  Deutsch & Journel order-relation correction, E-type & quantile estimation.
// =============================================================================

#include "grid_indicator.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <string>
#include <utility>
#include <cstddef>
#include <span>
#include <vector>

namespace gs::gridding {

using gs::core::ErrorCode;

// -----------------------------------------------------------------------------
//  Order-relation correction & ccdf integration helpers
// -----------------------------------------------------------------------------
void indicator_order_relation_correct(std::span<double> probs) noexcept {
    const std::size_t k = probs.size();
    if (k == 0) return;

    // 1. Clamp raw indicator kriging estimates to [0, 1].
    for (double& p : probs) {
        if (!std::isfinite(p)) {
            p = 0.0;
        } else {
            p = std::clamp(p, 0.0, 1.0);
        }
    }
    if (k == 1) return;

    // 2. Upward cumulative max envelope and downward cumulative min envelope.
    std::vector<double> up(k);
    std::vector<double> down(k);

    up[0] = probs[0];
    for (std::size_t i = 1; i < k; ++i) {
        up[i] = std::max(up[i - 1], probs[i]);
    }
    down[k - 1] = probs[k - 1];
    for (std::size_t i = k - 1; i-- > 0;) {
        down[i] = std::min(down[i + 1], probs[i]);
    }

    // 3. Average the two envelopes (Deutsch & Journel 1998): guaranteed in [0,1]
    // and monotonically non-decreasing.
    for (std::size_t i = 0; i < k; ++i) {
        probs[i] = 0.5 * (up[i] + down[i]);
    }
}

double indicator_etype_from_ccdf(std::span<const double> cutoffs,
                                 std::span<const double> probs,
                                 double z_min, double z_max) noexcept {
    const std::size_t k = cutoffs.size();
    if (k == 0 || probs.size() != k) return gs::core::kNoDataValue;

    const double lo = std::min(z_min, cutoffs.front());
    const double hi = std::max(z_max, cutoffs.back());

    // Lower tail [lo, z_0]
    double etype = 0.5 * (lo + cutoffs[0]) * probs[0];
    // Interior classes [z_{i-1}, z_i]
    for (std::size_t i = 1; i < k; ++i) {
        const double dp = std::max(0.0, probs[i] - probs[i - 1]);
        etype += 0.5 * (cutoffs[i - 1] + cutoffs[i]) * dp;
    }
    // Upper tail [z_{k-1}, hi]
    const double upper_p = std::max(0.0, 1.0 - probs[k - 1]);
    etype += 0.5 * (cutoffs[k - 1] + hi) * upper_p;
    return std::isfinite(etype) ? etype : gs::core::kNoDataValue;
}

double indicator_quantile_from_ccdf(std::span<const double> cutoffs,
                                    std::span<const double> probs,
                                    double z_min, double z_max,
                                    double p) noexcept {
    const std::size_t k = cutoffs.size();
    if (k == 0 || probs.size() != k || !std::isfinite(p)) return gs::core::kNoDataValue;

    const double q = std::clamp(p, 0.0, 1.0);
    const double lo = std::min(z_min, cutoffs.front());
    const double hi = std::max(z_max, cutoffs.back());

    double prev_z = lo;
    double prev_f = 0.0;
    for (std::size_t i = 0; i < k; ++i) {
        const double cur_z = cutoffs[i];
        const double cur_f = probs[i];
        if (q <= cur_f) {
            const double df = cur_f - prev_f;
            if (df <= 1e-15) return cur_z;
            return prev_z + ((q - prev_f) / df) * (cur_z - prev_z);
        }
        prev_z = cur_z;
        prev_f = cur_f;
    }
    const double df = 1.0 - prev_f;
    if (df <= 1e-15) return prev_z;
    return prev_z + ((q - prev_f) / df) * (hi - prev_z);
}

// -----------------------------------------------------------------------------
//  Validation
// -----------------------------------------------------------------------------
Result<void> validate_indicator_kriging_config(const IndicatorKrigingConfig& cfg) {
    auto err = [](std::string msg, std::string detail = {}) -> Result<void> {
        return Result<void>(gs::core::make_error(ErrorCode::InvalidArgument,
                                                 std::move(msg), std::move(detail)));
    };

    if (cfg.cutoffs.empty()) {
        return err("indicator kriging requires at least one cutoff threshold");
    }
    for (std::size_t i = 0; i < cfg.cutoffs.size(); ++i) {
        if (!std::isfinite(cfg.cutoffs[i])) {
            return err("indicator kriging cutoff must be finite",
                       "cutoff[" + std::to_string(i) + "]");
        }
    }
    if (!cfg.models.empty() && cfg.models.size() != 1 &&
        cfg.models.size() != cfg.cutoffs.size()) {
        return err("indicator kriging models count must be 0, 1, or equal to cutoffs count");
    }
    if (cfg.models.empty()) {
        if (auto r = cfg.default_model.validate(); !r) return r;
    } else {
        for (const VariogramModel& m : cfg.models) {
            if (auto r = m.validate(); !r) return r;
        }
    }
    if (!cfg.prior_cdf.empty()) {
        if (cfg.prior_cdf.size() != cfg.cutoffs.size()) {
            return err("prior_cdf size must be 0 or match cutoffs size");
        }
        for (double p : cfg.prior_cdf) {
            if (!std::isfinite(p) || p < 0.0 || p > 1.0) {
                return err("prior_cdf values must be finite and in [0, 1]");
            }
        }
    }
    if (cfg.output_mode == IndicatorOutputMode::Quantile) {
        if (!std::isfinite(cfg.quantile) || cfg.quantile < 0.0 || cfg.quantile > 1.0) {
            return err("indicator kriging quantile must be finite and in [0, 1]");
        }
    }
    if (cfg.lower_tail_min.has_value() && !std::isfinite(*cfg.lower_tail_min)) {
        return err("lower_tail_min must be finite");
    }
    if (cfg.upper_tail_max.has_value() && !std::isfinite(*cfg.upper_tail_max)) {
        return err("upper_tail_max must be finite");
    }
    if (cfg.lower_tail_min.has_value() && cfg.upper_tail_max.has_value() &&
        *cfg.lower_tail_min > *cfg.upper_tail_max) {
        return err("lower_tail_min must be <= upper_tail_max");
    }

    // Validate forwarded kriging search parameters using a sample KrigingConfig.
    KrigingConfig kc;
    kc.model = cfg.models.empty() ? cfg.default_model : cfg.models.front();
    kc.drift = (cfg.type == IndicatorKrigingType::Simple) ? KrigingDrift::Simple
                                                          : KrigingDrift::Ordinary;
    kc.max_neighbors = cfg.max_neighbors;
    kc.duplicate_tolerance = cfg.duplicate_tolerance;
    kc.search_radius = cfg.search_radius;
    kc.radius_minor = cfg.radius_minor;
    kc.anisotropy = cfg.anisotropy;
    kc.sectors = cfg.sectors;
    kc.max_per_sector = cfg.max_per_sector;
    kc.min_neighbors = cfg.min_neighbors;
    kc.constraints = cfg.constraints;
    kc.breakline_tolerance = cfg.breakline_tolerance;
    kc.apply_breakline_supersede = cfg.apply_breakline_supersede;
    kc.global_max_samples = cfg.global_max_samples;
    kc.auto_local_neighbors = cfg.auto_local_neighbors;
    kc.allow_large_global = cfg.allow_large_global;
    kc.singular_jitter = cfg.singular_jitter;
    return validate_kriging_config(kc);
}

// -----------------------------------------------------------------------------
//  Full multi-cutoff Indicator Kriging
// -----------------------------------------------------------------------------
Result<IndicatorKrigingResult>
grid_indicator_kriging_full(std::span<const PipelinePoint> samples,
                            const GridGeometry& geom,
                            const IndicatorKrigingConfig& cfg,
                            JobContext* job) {
    if (auto vr = validate_indicator_kriging_config(cfg); !vr) return vr.error();
    if (!geom.is_valid()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "indicator kriging: invalid grid geometry");
    }
    const auto node_count = geom.checked_node_count();
    if (!node_count.has_value()) {
        return gs::core::make_error(ErrorCode::OutOfMemory,
                                    "indicator kriging: grid node count overflows");
    }
    if (job != nullptr && job->is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "indicator kriging cancelled");
    }

    // Preprocess samples (non-finite + duplicate merge + breakline Z supersede).
    PreprocessConfig pcfg;
    pcfg.remove_nonfinite = true;
    pcfg.remove_duplicates = true;
    pcfg.duplicate_tolerance = cfg.duplicate_tolerance;
    std::vector<PipelinePoint> clean;
    auto ps = preprocess_points(samples, pcfg, clean);
    if (!ps) return ps.error();
    if (clean.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "indicator kriging requires at least one valid sample");
    }
    if (cfg.apply_breakline_supersede && !cfg.constraints.empty()) {
        (void)supersede_points_by_breaklines(std::span<PipelinePoint>(clean),
                                             cfg.constraints, cfg.breakline_tolerance);
    }

    double sample_zmin = clean.front().z;
    double sample_zmax = clean.front().z;
    for (const PipelinePoint& p : clean) {
        sample_zmin = std::min(sample_zmin, p.z);
        sample_zmax = std::max(sample_zmax, p.z);
    }

    // Sort cutoffs ascending while preserving association with per-cutoff models / priors.
    const std::size_t K = cfg.cutoffs.size();
    std::vector<std::size_t> order(K);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return cfg.cutoffs[a] < cfg.cutoffs[b];
    });

    IndicatorKrigingResult res;
    res.cutoffs.resize(K);
    res.probabilities.resize(K);

    // Solve indicator kriging for each cutoff z_c: I(x; z_c) = 1[z(x) <= z_c].
    std::vector<PipelinePoint> ind_pts(clean.size());
    for (std::size_t k = 0; k < K; ++k) {
        if (job != nullptr && job->is_cancelled()) {
            return gs::core::make_error(ErrorCode::Cancelled, "indicator kriging cancelled");
        }
        const std::size_t orig_k = order[k];
        const double zc = cfg.cutoffs[orig_k];
        res.cutoffs[k] = zc;

        std::size_t count_le = 0;
        for (std::size_t i = 0; i < clean.size(); ++i) {
            const bool le = clean[i].z <= zc;
            if (le) ++count_le;
            ind_pts[i] = PipelinePoint{clean[i].x, clean[i].y, le ? 1.0 : 0.0};
        }

        KrigingConfig kc;
        if (cfg.models.empty()) {
            kc.model = cfg.default_model;
        } else if (cfg.models.size() == 1) {
            kc.model = cfg.models[0];
        } else {
            kc.model = cfg.models[orig_k];
        }
        kc.drift = (cfg.type == IndicatorKrigingType::Simple) ? KrigingDrift::Simple
                                                              : KrigingDrift::Ordinary;
        if (cfg.type == IndicatorKrigingType::Simple) {
            if (!cfg.prior_cdf.empty()) {
                kc.simple_mean = cfg.prior_cdf[orig_k];
            } else {
                kc.simple_mean = static_cast<double>(count_le) / static_cast<double>(clean.size());
            }
        }
        kc.kind = KrigingKind::Point;
        kc.solver_mode = KrigingSolverMode::Fast;
        kc.max_neighbors = cfg.max_neighbors;
        kc.duplicate_tolerance = 0.0;  // already deduplicated
        kc.search_radius = cfg.search_radius;
        kc.radius_minor = cfg.radius_minor;
        kc.anisotropy = cfg.anisotropy;
        kc.sectors = cfg.sectors;
        kc.max_per_sector = cfg.max_per_sector;
        kc.min_neighbors = cfg.min_neighbors;
        kc.constraints = cfg.constraints;
        kc.breakline_tolerance = 0.0;
        kc.apply_breakline_supersede = false;  // already superseded on raw Z
        kc.global_max_samples = cfg.global_max_samples;
        kc.auto_local_neighbors = cfg.auto_local_neighbors;
        kc.allow_large_global = cfg.allow_large_global;
        kc.singular_jitter = cfg.singular_jitter;

        KrigingGridStats cutoff_stats{};
        auto grid_k = grid_kriging(ind_pts, geom, kc, job, &cutoff_stats);
        if (!grid_k) return grid_k.error();
        res.probabilities[k] = std::move(*grid_k);
        res.stats.merge(cutoff_stats);
    }
    res.warnings = kriging_stats_warnings(res.stats, "indicator kriging");

    // Prepare E-type and Quantile grids.
    const std::size_t n_nodes = static_cast<std::size_t>(*node_count);
    res.e_type.geom = geom;
    res.e_type.z.assign(n_nodes, gs::core::kNoDataValue);
    res.quantile_grid.geom = geom;
    res.quantile_grid.z.assign(n_nodes, gs::core::kNoDataValue);

    const double z_min = cfg.lower_tail_min.value_or(sample_zmin);
    const double z_max = cfg.upper_tail_max.value_or(sample_zmax);
    const double q_prob = std::clamp(cfg.quantile, 0.0, 1.0);

    // Order-relation correction + E-type + quantile computation in parallel across rows.
    auto corr_res = detail::parallel_for_row_chunks(
        geom.rows, geom.cols, job, "indicator_kriging",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            std::vector<double> probs(K);
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const std::size_t row_off =
                    static_cast<std::size_t>(r) * static_cast<std::size_t>(geom.cols);
                for (uint64_t c = 0; c < geom.cols; ++c) {
                    const std::size_t idx = row_off + static_cast<std::size_t>(c);
                    bool any_nodata = false;
                    for (std::size_t k = 0; k < K; ++k) {
                        const double v = res.probabilities[k].z[idx];
                        if (!std::isfinite(v) || gs::core::is_nodata(v)) {
                            any_nodata = true;
                            break;
                        }
                        probs[k] = v;
                    }
                    if (any_nodata) {
                        for (std::size_t k = 0; k < K; ++k) {
                            res.probabilities[k].z[idx] = gs::core::kNoDataValue;
                        }
                        res.e_type.z[idx] = gs::core::kNoDataValue;
                        res.quantile_grid.z[idx] = gs::core::kNoDataValue;
                        continue;
                    }
                    indicator_order_relation_correct(probs);
                    for (std::size_t k = 0; k < K; ++k) {
                        res.probabilities[k].z[idx] = probs[k];
                    }
                    res.e_type.z[idx] = indicator_etype_from_ccdf(res.cutoffs, probs, z_min, z_max);
                    res.quantile_grid.z[idx] =
                        indicator_quantile_from_ccdf(res.cutoffs, probs, z_min, z_max, q_prob);
                }
            }
        });
    if (!corr_res) return corr_res.error();

    for (Grid2D& pg : res.probabilities) pg.recompute_extents();
    res.e_type.recompute_extents();
    res.quantile_grid.recompute_extents();
    return res;
}

Result<Grid2D>
grid_indicator_kriging(std::span<const PipelinePoint> samples,
                       const GridGeometry& geom,
                       const IndicatorKrigingConfig& cfg,
                       JobContext* job) {
    return grid_indicator_kriging(samples, geom, cfg, job, nullptr);
}

Result<Grid2D>
grid_indicator_kriging(std::span<const PipelinePoint> samples,
                       const GridGeometry& geom,
                       const IndicatorKrigingConfig& cfg,
                       JobContext* job, KrigingGridStats* stats) {
    auto full = grid_indicator_kriging_full(samples, geom, cfg, job);
    if (!full) return full.error();
    if (stats != nullptr) *stats = full->stats;
    switch (cfg.output_mode) {
        case IndicatorOutputMode::Probability:
            return std::move(full->probabilities.front());
        case IndicatorOutputMode::EType:
            return std::move(full->e_type);
        case IndicatorOutputMode::Quantile:
            return std::move(full->quantile_grid);
    }
    return std::move(full->probabilities.front());
}

Result<Grid2D>
grid_indicator_kriging(std::span<const PipelinePoint> samples,
                       const GridGeometry& geom,
                       const IndicatorKrigingConfig& cfg,
                       JobContext& job) {
    return grid_indicator_kriging(samples, geom, cfg, &job);
}

}  // namespace gs::gridding
