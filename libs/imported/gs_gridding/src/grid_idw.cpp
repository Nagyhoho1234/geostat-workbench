// =============================================================================
//  gs_gridding/grid_idw.cpp — Task T-040 implementation: Inverse Distance to
//  a Power (IDW) with power, smoothing, anisotropy, breaklines and faults.
//
//  Spec reference: Docs/03_MATHEMATICAL_SPEC.md §3.1 (IDW) and §1 (anisotropic
//  coordinate transform).
// =============================================================================

#include "grid_idw.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace gs::gridding {

namespace {

constexpr double kDegToRad = 3.141592653589793238462643383279502884 / 180.0;

[[nodiscard]] bool finite_point(const PipelinePoint& p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           !gs::core::is_nodata(p.z);
}

[[nodiscard]] bool constraint_sane(const ConstraintLine& line) noexcept {
    for (const Point2D& v : line.vertices) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return false;
    }
    return true;
}

} // namespace

// -----------------------------------------------------------------------------
//  Configuration validation
// -----------------------------------------------------------------------------
Result<void> validate_idw_config(const IdwConfig& cfg) {
    if (!std::isfinite(cfg.power) || !(cfg.power > 0.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW power must be finite and > 0",
                                    "power = " + std::to_string(cfg.power));
    }
    if (!std::isfinite(cfg.smooth) || cfg.smooth < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW smoothing parameter must be finite and >= 0",
                                    "smooth = " + std::to_string(cfg.smooth));
    }
    if (!std::isfinite(cfg.anisotropy.ratio) || cfg.anisotropy.ratio < 1.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW anisotropy ratio must be finite and >= 1",
                                    "ratio = " + std::to_string(cfg.anisotropy.ratio));
    }
    if (!std::isfinite(cfg.anisotropy.angle_degrees)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW anisotropy angle must be finite",
                                    "angle_degrees = " +
                                        std::to_string(cfg.anisotropy.angle_degrees));
    }
    if (!std::isfinite(cfg.search_radius) || cfg.search_radius < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW search_radius must be finite and >= 0",
                                    "search_radius = " + std::to_string(cfg.search_radius));
    }
    if (!std::isfinite(cfg.breakline_tolerance) || cfg.breakline_tolerance < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW breakline_tolerance must be finite and >= 0",
                                    "breakline_tolerance = " +
                                        std::to_string(cfg.breakline_tolerance));
    }
    for (const ConstraintLine& line : cfg.constraints) {
        if (!constraint_sane(line)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "IDW constraint line has a non-finite vertex");
        }
    }
    return gs::core::ok_result();
}

// -----------------------------------------------------------------------------
//  Anisotropic lag (Doc 03 §1)
// -----------------------------------------------------------------------------
double idw_anisotropic_lag(Point2D a, Point2D b, const Anisotropy& aniso) noexcept {
    const double theta = aniso.angle_degrees * kDegToRad;
    const double ct = std::cos(theta);
    const double st = std::sin(theta);
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double u = ct * dx + st * dy;
    const double v = -aniso.ratio * st * dx + aniso.ratio * ct * dy;
    return std::sqrt(u * u + v * v);
}

// -----------------------------------------------------------------------------
//  Sample preparation
// -----------------------------------------------------------------------------
Result<std::vector<PipelinePoint>>
idw_prepare_samples(std::span<const PipelinePoint> samples, const IdwConfig& cfg) {
    auto valid = validate_idw_config(cfg);
    if (!valid) return valid.error();

    std::vector<PipelinePoint> pts;
    pts.reserve(samples.size());
    for (const PipelinePoint& p : samples) {
        if (finite_point(p)) pts.push_back(p);
    }
    if (pts.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW: no valid samples");
    }
    if (cfg.apply_breakline_supersede && !cfg.constraints.empty()) {
        // Breakline Z superseding: traversable lines whose Z value replaces
        // the Z of samples within the tolerance (highest priority wins, later
        // line wins ties). Faults are ignored here.
        (void)supersede_points_by_breaklines(std::span<PipelinePoint>(pts), cfg.constraints,
                                             cfg.breakline_tolerance);
    }
    return pts;
}

// -----------------------------------------------------------------------------
//  IdwInterpolator
// -----------------------------------------------------------------------------
Result<IdwInterpolator>
IdwInterpolator::create(std::span<const PipelinePoint> samples, const IdwConfig& cfg) {
    auto prepared = idw_prepare_samples(samples, cfg);
    if (!prepared) return prepared.error();

    IdwInterpolator interp;
    interp.cfg_ = cfg;
    interp.pts_ = std::move(*prepared);

    interp.rho_ = cfg.anisotropy.ratio;
    interp.theta_rad_ = cfg.anisotropy.angle_degrees * kDegToRad;
    interp.ct_ = std::cos(interp.theta_rad_);
    interp.st_ = std::sin(interp.theta_rad_);

    // Working-space translation origin: first sample keeps values conditioned.
    interp.origin_x_ = interp.pts_.front().x;
    interp.origin_y_ = interp.pts_.front().y;

    const std::size_t n = interp.pts_.size();
    interp.ux_.resize(n);
    interp.vy_.resize(n);
    double extent = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = interp.pts_[i].x - interp.origin_x_;
        const double y = interp.pts_[i].y - interp.origin_y_;
        interp.ux_[i] = interp.ct_ * x + interp.st_ * y;
        interp.vy_[i] = -interp.rho_ * interp.st_ * x + interp.rho_ * interp.ct_ * y;
        extent = std::max(extent, std::abs(x) + std::abs(y));
    }
    interp.sample_extent_ = extent;

    interp.faults_.clear();
    for (const ConstraintLine& line : cfg.constraints) {
        if (line.is_fault && line.vertices.size() >= 2) interp.faults_.push_back(line);
    }

    auto idx = SpatialIndex2D::build(interp.pts_);
    if (!idx) return idx.error();
    interp.index_ = std::move(*idx);
    // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
    interp.index_.set_xy_tie_break(cfg.xy_tie_break);

    interp.ready_ = true;
    return interp;
}

// -----------------------------------------------------------------------------
//  k nearest VISIBLE samples (max_neighbors > 0 together with faults)
//
//  The exhaustive scan in evaluate_node() tests every sample against every
//  fault segment at every node: O(n * segments) per node. Here the KD-tree
//  supplies a growing list of the nearest samples instead, and visibility is
//  tested lazily in order of distance until k visible samples are found.
//
//  The selection is required to be IDENTICAL to the exhaustive scan, which
//  keeps the k smallest (d, index) among the eligible samples, d being the
//  kernel distance computed from the working-space lag h (ux_/vy_). The
//  KD-tree measures its own distance (std::hypot of the rotated offsets), so
//  the two can differ by rounding; near-ties must not be decided differently:
//    * candidates are re-ranked with exactly the scan's d and tie-break;
//    * a candidate is only accepted while its d is strictly below d_safe, a
//      lower bound of the d of every sample NOT in the candidate list
//      (largest KD-tree distance in the list, minus a rigorous rounding
//      margin). Otherwise the list is doubled, up to all samples.
//  Samples are finally handed over in input order, as the scan produces
//  them, so the weighted sum is accumulated in the same order.
//
//  Returns false (nothing selected; the caller falls back to the scan) when
//  the rounding margin cannot be bounded sensibly (extreme anisotropy ratio).
// -----------------------------------------------------------------------------
bool IdwInterpolator::select_knn_behind_faults(Point2D query, std::vector<Candidate>& cands,
                                               std::optional<double>& exact_hit) const {
    const std::size_t n = pts_.size();
    const std::size_t k = cfg_.max_neighbors;
    const double sigma = cfg_.smooth;
    const double sigma2 = sigma * sigma;
    const double radius = cfg_.search_radius;
    const double radius2 = radius * radius;
    // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
    const bool excl = cfg_.surfer_search_boundary && radius > 0.0;

    const double qx = query.x - origin_x_;
    const double qy = query.y - origin_y_;
    const double qu = ct_ * qx + st_ * qy;
    const double qv = -rho_ * st_ * qx + rho_ * ct_ * qy;

    // Rounding bounds. The KD-tree distance has a relative error below `rel`
    // (offsets are differenced first, then rotated and scaled by rho). The
    // working-space lag differences two rotated coordinates, so its error is
    // absolute: a few ulps of the coordinate magnitude, bounded by `slack`.
    constexpr double kEps = std::numeric_limits<double>::epsilon();
    const double rel = 32.0 * kEps * rho_;
    const double slack =
        32.0 * kEps * rho_ * (sample_extent_ + std::abs(qx) + std::abs(qy));
    if (!(rel < 1e-3) || !std::isfinite(slack)) return false;

    // With a search radius the KD-tree may stop a little beyond it: samples
    // farther than kd_limit certainly fail the scan's radius test.
    double kd_limit = 0.0;  // 0 == unlimited
    if (radius > 0.0) {
        kd_limit = radius * (1.0 + 4.0 * rel) + 4.0 * slack;
        if (!std::isfinite(kd_limit)) kd_limit = 0.0;
    }

    struct Ranked {
        double d;
        double h2;
        std::size_t idx;
    };
    std::vector<Ranked> ranked;
    std::size_t want = std::min(n, std::max<std::size_t>(4 * k, 32));
    for (;;) {
        const auto knn = index_.query_knn_aniso(query, want, theta_rad_, rho_, kd_limit);
        // Complete: every sample that could pass the radius test is listed.
        const bool complete = knn.size() < want || want >= n;

        // Lower bounds (working-space metric) for all samples outside the list.
        double h2_safe = std::numeric_limits<double>::infinity();
        double d_safe = std::numeric_limits<double>::infinity();
        if (!complete) {
            const double h_safe = knn.back().first * (1.0 - 2.0 * rel) - slack;
            if (!(h_safe > 0.0)) {
                // The whole list lies within rounding distance of the node.
                want = std::min(n, want * 2);
                continue;
            }
            h2_safe = h_safe * h_safe * (1.0 - 8.0 * kEps);
            d_safe = std::sqrt(h2_safe + sigma2);
        }

        ranked.clear();
        ranked.reserve(knn.size());
        std::size_t exact_idx = n;  // smallest index of a coincident sample
        for (const auto& entry : knn) {
            const std::size_t i = entry.second;
            // Same tests, in the same order, as the exhaustive scan: its
            // radius pre-filter (SpatialIndex2D::query_radius), then the lag.
            if (radius > 0.0 &&
                !(std::hypot(pts_[i].x - query.x, pts_[i].y - query.y) <= radius)) {
                continue;
            }
            const double du = ux_[i] - qu;
            const double dv = vy_[i] - qv;
            const double h2 = du * du + dv * dv;
            if (radius > 0.0 && h2 > radius2) continue;
            // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
            if (excl && outside_surfer_boundary(std::sqrt(h2), 0.0, radius, radius)) continue;
            if (sigma == 0.0 && h2 == 0.0) {
                // Coincident samples are never behind a fault; the scan
                // returns the first one in input order. They all lie below
                // h2_safe (> 0), hence inside the list.
                exact_idx = std::min(exact_idx, i);
                continue;
            }
            ranked.push_back(Ranked{std::sqrt(h2 + sigma2), h2, i});
        }
        if (exact_idx < n) {
            exact_hit = pts_[exact_idx].z;
            return true;
        }
        std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
            if (a.d != b.d) return a.d < b.d;
            return a.idx < b.idx;
        });

        cands.clear();
        for (const Ranked& c : ranked) {
            // An unlisted sample could be at least this close: fetch more.
            if (!complete && !(c.d < d_safe)) break;
            if (c.h2 > 0.0 &&
                crossed_by_fault(query, Point2D{pts_[c.idx].x, pts_[c.idx].y}, faults_)) {
                continue;
            }
            cands.push_back(Candidate{c.d, pts_[c.idx].z, c.idx});
            if (cands.size() >= k) break;
        }
        if (cands.size() >= k || complete) break;
        want = std::min(n, want * 2);
    }
    // Input order, as the exhaustive scan leaves its candidates.
    std::sort(cands.begin(), cands.end(),
              [](const Candidate& a, const Candidate& b) { return a.idx < b.idx; });
    return true;
}

double IdwInterpolator::evaluate_node(Point2D query) const noexcept {
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) {
        return gs::core::kNoDataValue;
    }

    const double sigma = cfg_.smooth;
    const double sigma2 = sigma * sigma;
    const double power = cfg_.power;
    const double radius = cfg_.search_radius;
    const double radius2 = radius * radius;
    // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
    const bool excl = cfg_.surfer_search_boundary && radius > 0.0;

    const std::size_t n = pts_.size();
    std::vector<Candidate> cands;
    std::optional<double> exact_hit;
    const bool limit_k = cfg_.max_neighbors > 0 && cfg_.max_neighbors < n;

    // Fast KD-tree k-NN path (works even when search_radius == 0).
    if (limit_k && faults_.empty()) {
        auto knn = index_.query_knn_aniso(query, cfg_.max_neighbors, theta_rad_, rho_, radius);
        if (knn.empty()) return gs::core::kNoDataValue;
        cands.reserve(knn.size());
        for (const auto& entry : knn) {
            const double h = entry.first;
            const std::size_t i = entry.second;
            // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
            if (excl && outside_surfer_boundary(h, 0.0, radius, radius)) continue;
            if (sigma == 0.0 && h == 0.0) return pts_[i].z;
            cands.push_back(Candidate{std::sqrt(h * h + sigma2), pts_[i].z, i});
        }
    // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
    } else if (limit_k && cfg_.fault_mode == IdwFaultMode::Exclude &&
               select_knn_behind_faults(query, cands, exact_hit)) {
        // Neighbour cap with faults: growing KD-tree candidate list, selection
        // identical to the exhaustive scan below.
        if (exact_hit.has_value()) return *exact_hit;
    } else {
        // Query in the same working space as the samples.
        const double qx = query.x - origin_x_;
        const double qy = query.y - origin_y_;
        const double qu = ct_ * qx + st_ * qy;
        const double qv = -rho_ * st_ * qx + rho_ * ct_ * qy;

        // Pre-filter via KD-tree when search_radius > 0 (Euclidean dist <= aniso lag <= radius).
        std::vector<std::size_t> subset;
        const bool use_subset = (radius > 0.0);
        if (use_subset) {
            auto r = index_.query_radius(query, radius);
            if (r) {
                subset = std::move(*r);
            } else {
                subset.resize(n);
                for (std::size_t i = 0; i < n; ++i) subset[i] = i;
            }
        }

        if (limit_k) cands.reserve(cfg_.max_neighbors + 1);
        else cands.reserve(use_subset ? subset.size() : n);

        const std::size_t count = use_subset ? subset.size() : n;
        for (std::size_t si = 0; si < count; ++si) {
            const std::size_t i = use_subset ? subset[si] : si;
            const double du = ux_[i] - qu;
            const double dv = vy_[i] - qv;
            const double h2 = du * du + dv * dv;
            if (radius > 0.0 && h2 > radius2) continue;
            // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
            if (excl && outside_surfer_boundary(std::sqrt(h2), 0.0, radius, radius)) continue;

            const Point2D sp{pts_[i].x, pts_[i].y};
            // GW-ADAPT (Gridding Studio 8bc83fb, opt-in Surfer options)
            double h2_eff = h2;
            if (h2 > 0.0 && !faults_.empty() && crossed_by_fault(query, sp, faults_)) {
                if (cfg_.fault_mode != IdwFaultMode::Detour) continue;
                // Shortest one-bend path around the fault vertices.
                double best = std::numeric_limits<double>::infinity();
                for (const ConstraintLine& f : faults_) {
                    for (const Point2D& e : f.vertices) {
                        if (crossed_by_fault(query, e, faults_) ||
                            crossed_by_fault(e, sp, faults_)) {
                            continue;
                        }
                        best = std::min(best, idw_anisotropic_lag(query, e, cfg_.anisotropy) +
                                                  idw_anisotropic_lag(e, sp, cfg_.anisotropy));
                    }
                }
                if (!std::isfinite(best)) continue;
                h2_eff = best * best;
            }

            const double d = std::sqrt(h2_eff + sigma2);
            if (sigma == 0.0 && h2 == 0.0) {
                return pts_[i].z;
            }

            if (!limit_k) {
                cands.push_back(Candidate{d, pts_[i].z, i});
            } else {
                cands.push_back(Candidate{d, pts_[i].z, i});
                if (cands.size() > cfg_.max_neighbors) {
                    std::size_t worst = 0;
                    for (std::size_t k = 1; k < cands.size(); ++k) {
                        if (cands[k].d > cands[worst].d ||
                            (cands[k].d == cands[worst].d && cands[k].idx > cands[worst].idx)) {
                            worst = k;
                        }
                    }
                    cands.erase(cands.begin() + static_cast<std::ptrdiff_t>(worst));
                }
            }
        }
    }

    if (cands.empty()) return gs::core::kNoDataValue;

    double d_min = std::numeric_limits<double>::infinity();
    for (const Candidate& c : cands) {
        if (c.d < d_min) d_min = c.d;
    }
    if (!(d_min > 0.0) || !std::isfinite(d_min)) {
        // Only reachable when sigma == 0 and a zero-distance sample survived
        // the selection above; handled exactly for a single coincident sample.
        for (const Candidate& c : cands) {
            if (c.d == d_min) return c.z;
        }
        return gs::core::kNoDataValue;
    }

    // Normalized weights: (d_min / d)^p in (0, 1]; the common factor d_min^-p
    // cancels in the weighted mean and keeps every weight free of overflow.
    double sum_w = 0.0;
    double sum_wz = 0.0;
    double kahan_c = 0.0;
    for (const Candidate& c : cands) {
        const double ratio = d_min / c.d;
        const double w = (power == 2.0) ? (ratio * ratio) : std::pow(ratio, power);
        sum_w += w;
        // Neumaier-compensated accumulation of w*z for high precision.
        const double term = w * c.z;
        const double t = sum_wz + term;
        if (std::abs(sum_wz) >= std::abs(term)) {
            kahan_c += (sum_wz - t) + term;
        } else {
            kahan_c += (term - t) + sum_wz;
        }
        sum_wz = t;
    }
    sum_wz += kahan_c;

    if (!(sum_w > 0.0) || !std::isfinite(sum_w)) return gs::core::kNoDataValue;
    const double result = sum_wz / sum_w;
    if (!std::isfinite(result)) return gs::core::kNoDataValue;
    return result;
}

Result<double> IdwInterpolator::evaluate(Point2D query) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IdwInterpolator is not initialised");
    }
    return evaluate_node(query);
}

Result<std::vector<double>>
IdwInterpolator::evaluate_batch(std::span<const Point2D> queries, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IdwInterpolator is not initialised");
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const std::size_t total = queries.size();
    for (std::size_t i = 0; i < total; ++i) {
        if ((i & 0xFFu) == 0u) {
            if (job != nullptr) {
                if (job->is_cancelled()) {
                    return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                                "IDW evaluation cancelled");
                }
                if (total > 0) {
                    job->report_progress(static_cast<double>(i) / static_cast<double>(total),
                                         "idw");
                }
            }
        }
        out.push_back(evaluate_node(queries[i]));
    }
    if (job != nullptr && !job->is_cancelled()) job->report_progress(1.0, "idw");
    return out;
}

Result<Grid2D> IdwInterpolator::grid(const GridGeometry& geom, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IdwInterpolator is not initialised");
    }
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "IDW: invalid grid geometry");
    }
    const auto node_count = geom.checked_node_count();
    if (!node_count) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    "IDW: grid node count overflows");
    }

    Grid2D out;
    out.geom = geom;
    out.z.assign(static_cast<std::size_t>(*node_count), gs::core::kNoDataValue);

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        rows, cols, job, "idw",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t base =
                    static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                for (uint64_t c = 0; c < cols; ++c) {
                    if ((c & 63u) == 0u && jc.is_cancelled()) return;
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    out.z[base + static_cast<std::size_t>(c)] = evaluate_node(Point2D{x, y});
                }
            }
        });
    if (!run_res) return run_res.error();

    out.recompute_extents();
    return out;
}

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
Result<double> idw_interpolate_point(std::span<const PipelinePoint> samples, Point2D query,
                                     const IdwConfig& cfg) {
    auto interp = IdwInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->evaluate(query);
}

Result<std::vector<double>>
idw_interpolate_points(std::span<const PipelinePoint> samples, std::span<const Point2D> queries,
                       const IdwConfig& cfg, JobContext* job) {
    auto interp = IdwInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->evaluate_batch(queries, job);
}

Result<Grid2D> grid_idw(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                        const IdwConfig& cfg, JobContext& job) {
    auto interp = IdwInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, &job);
}

Result<Grid2D> grid_idw(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                        const IdwConfig& cfg) {
    auto interp = IdwInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, nullptr);
}

} // namespace gs::gridding
