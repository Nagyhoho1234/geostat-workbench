// =============================================================================
//  gs_gridding/grid_nn_ma_poly.cpp -- Task T-045 implementation:
//    Nearest Neighbor, Moving Average, Polynomial Regression, Local Polynomial
//
//  Spec reference: docs/03_MATHEMATICAL_SPEC.md §3.5 and §1 (anisotropy).
// =============================================================================

#include "grid_nn_ma_poly.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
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

[[nodiscard]] double effective_minor(double radius_major, double radius_minor) noexcept {
    if (radius_major <= 0.0) return 0.0;
    return radius_minor > 0.0 ? radius_minor : radius_major;
}

// Householder QR least squares (no pivoting) of A (n x m) against b (n).
// Returns true when the system is numerically full column rank and `coeffs`
// (size m) was filled. Rejects non-finite input.
[[nodiscard]] bool solve_ols(std::vector<double> a, std::vector<double> b,
                             std::size_t n, std::size_t m,
                             std::vector<double>& coeffs) {
    coeffs.clear();
    if (n == 0 || m == 0 || n < m) return false;
    if (a.size() != n * m || b.size() != n) return false;

    for (double v : a) {
        if (!std::isfinite(v)) return false;
    }
    for (double v : b) {
        if (!std::isfinite(v)) return false;
    }

    std::vector<double> diag_max(m, 0.0);
    for (std::size_t k = 0; k < m; ++k) {
        double s = 0.0;
        for (std::size_t i = 0; i < n; ++i) s += a[i * m + k] * a[i * m + k];
        diag_max[k] = std::sqrt(s);
    }
    double scale = 0.0;
    for (double d : diag_max) scale = std::max(scale, d);
    if (!(scale > 0.0)) return false;

    // Apply Householder reflections.
    for (std::size_t k = 0; k < m; ++k) {
        double norm2 = 0.0;
        for (std::size_t i = k; i < n; ++i) norm2 += a[i * m + k] * a[i * m + k];
        const double norm = std::sqrt(norm2);
        if (!(norm > 0.0)) return false;
        const double alpha = a[k * m + k] >= 0.0 ? -norm : norm;
        std::vector<double> v(n - k);
        for (std::size_t i = k; i < n; ++i) v[i - k] = a[i * m + k];
        v[0] -= alpha;
        double vnorm2 = 0.0;
        for (double x : v) vnorm2 += x * x;
        if (vnorm2 <= 0.0) continue;
        const double beta = 2.0 / vnorm2;

        // Apply to remaining columns.
        for (std::size_t j = k; j < m; ++j) {
            double dot = 0.0;
            for (std::size_t i = k; i < n; ++i) dot += v[i - k] * a[i * m + j];
            const double f = beta * dot;
            for (std::size_t i = k; i < n; ++i) a[i * m + j] -= f * v[i - k];
        }
        // Apply to rhs.
        double dotb = 0.0;
        for (std::size_t i = k; i < n; ++i) dotb += v[i - k] * b[i];
        const double fb = beta * dotb;
        for (std::size_t i = k; i < n; ++i) b[i] -= fb * v[i - k];
    }

    // Back substitution with rank check.
    const double tol = 1e-12 * scale;
    std::vector<double> r_diag(m, 0.0);
    for (std::size_t k = 0; k < m; ++k) {
        r_diag[k] = a[k * m + k];
        if (std::abs(r_diag[k]) <= tol) return false;
    }
    coeffs.assign(m, 0.0);
    for (std::size_t idx = m; idx-- > 0;) {
        double s = b[idx];
        for (std::size_t j = idx + 1; j < m; ++j) s -= a[idx * m + j] * coeffs[j];
        coeffs[idx] = s / r_diag[idx];
        if (!std::isfinite(coeffs[idx])) return false;
    }
    return true;
}

[[nodiscard]] double evaluate_terms(const std::vector<PolyTerm>& terms,
                                    std::span<const double> coeffs,
                                    double tx, double ty) noexcept {
    const std::size_t m = terms.size();
    if (m == 0 || coeffs.size() != m) return gs::core::kNoDataValue;
    // Maximum total degree across the basis.
    int max_deg = 0;
    for (const PolyTerm& t : terms) max_deg = std::max(max_deg, t.a + t.b);
    std::vector<double> px(static_cast<std::size_t>(max_deg) + 1, 1.0);
    std::vector<double> py(static_cast<std::size_t>(max_deg) + 1, 1.0);
    for (int d = 1; d <= max_deg; ++d) {
        px[static_cast<std::size_t>(d)] = px[static_cast<std::size_t>(d - 1)] * tx;
        py[static_cast<std::size_t>(d)] = py[static_cast<std::size_t>(d - 1)] * ty;
    }
    double acc = 0.0;
    double comp = 0.0;  // Neumaier compensation
    for (std::size_t k = 0; k < m; ++k) {
        const PolyTerm& t = terms[k];
        const double term = coeffs[k] * px[static_cast<std::size_t>(t.a)] *
                            py[static_cast<std::size_t>(t.b)];
        const double s = acc + term;
        if (std::abs(acc) >= std::abs(term)) {
            comp += (acc - s) + term;
        } else {
            comp += (term - s) + acc;
        }
        acc = s;
    }
    acc += comp;
    return std::isfinite(acc) ? acc : gs::core::kNoDataValue;
}

// Total-degree ordered basis up to `order` (1 -> 3, 2 -> 6, 3 -> 10 terms).
[[nodiscard]] std::vector<PolyTerm> total_degree_terms(int order) {
    std::vector<PolyTerm> out;
    for (int t = 0; t <= order; ++t) {
        for (int a = t; a >= 0; --a) out.push_back(PolyTerm{a, t - a});
    }
    return out;
}

// Generic driver: evaluate every node of `geom` through `fn(x, y)`.
template <typename Fn>
[[nodiscard]] Result<Grid2D> rasterize(const GridGeometry& geom, JobContext* job,
                                       const char* stage, Fn&& fn) {
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(stage) + ": invalid grid geometry");
    }
    const auto node_count = geom.checked_node_count();
    if (!node_count) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    std::string(stage) + ": grid node count overflows");
    }
    Grid2D out;
    out.geom = geom;
    out.z.assign(static_cast<std::size_t>(*node_count), gs::core::kNoDataValue);

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        rows, cols, job, stage,
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t base =
                    static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    out.z[base + static_cast<std::size_t>(c)] = fn(x, y);
                }
            }
        });
    if (!run_res) return run_res.error();

    out.recompute_extents();
    return out;
}

} // namespace

// -----------------------------------------------------------------------------
//  Shared helpers
// -----------------------------------------------------------------------------
Result<void> validate_ellipse_params(const Anisotropy& anisotropy, double radius_major,
                                     double radius_minor, double breakline_tolerance,
                                     std::span<const ConstraintLine> constraints,
                                     const char* method) {
    if (!std::isfinite(anisotropy.ratio) || anisotropy.ratio < 1.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(method) +
                                        ": anisotropy ratio must be finite and >= 1",
                                    "ratio = " + std::to_string(anisotropy.ratio));
    }
    if (!std::isfinite(anisotropy.angle_degrees)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(method) + ": anisotropy angle must be finite",
                                    "angle_degrees = " +
                                        std::to_string(anisotropy.angle_degrees));
    }
    if (!std::isfinite(radius_major) || radius_major < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(method) +
                                        ": search_radius must be finite and >= 0",
                                    "search_radius = " + std::to_string(radius_major));
    }
    if (!std::isfinite(radius_minor) || radius_minor < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(method) +
                                        ": radius_minor must be finite and >= 0",
                                    "radius_minor = " + std::to_string(radius_minor));
    }
    if (radius_major > 0.0 && radius_minor > 0.0 && radius_minor > radius_major) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(method) +
                                        ": radius_minor must be <= search_radius",
                                    "radius_minor = " + std::to_string(radius_minor) +
                                        ", search_radius = " + std::to_string(radius_major));
    }
    if (!std::isfinite(breakline_tolerance) || breakline_tolerance < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    std::string(method) +
                                        ": breakline_tolerance must be finite and >= 0",
                                    "breakline_tolerance = " +
                                        std::to_string(breakline_tolerance));
    }
    for (const ConstraintLine& line : constraints) {
        if (!constraint_sane(line)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        std::string(method) +
                                            ": constraint line has a non-finite vertex");
        }
    }
    return gs::core::ok_result();
}

Result<std::vector<PipelinePoint>>
grid_prepare_samples(std::span<const PipelinePoint> samples,
                     std::span<const ConstraintLine> constraints,
                     double breakline_tolerance, bool apply_breakline_supersede) {
    if (!std::isfinite(breakline_tolerance) || breakline_tolerance < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "breakline_tolerance must be finite and >= 0");
    }
    for (const ConstraintLine& line : constraints) {
        if (!constraint_sane(line)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "constraint line has a non-finite vertex");
        }
    }
    std::vector<PipelinePoint> pts;
    pts.reserve(samples.size());
    for (const PipelinePoint& p : samples) {
        if (finite_point(p)) pts.push_back(p);
    }
    if (pts.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "no valid samples");
    }
    if (apply_breakline_supersede && !constraints.empty()) {
        (void)supersede_points_by_breaklines(std::span<PipelinePoint>(pts), constraints,
                                             breakline_tolerance);
    }
    return pts;
}

std::vector<ConstraintLine> grid_extract_faults(std::span<const ConstraintLine> constraints) {
    std::vector<ConstraintLine> faults;
    for (const ConstraintLine& line : constraints) {
        if (line.is_fault && line.vertices.size() >= 2) faults.push_back(line);
    }
    return faults;
}

std::vector<GridNeighbor> gather_neighbors(Point2D query, std::span<const PipelinePoint> points,
                                           const SpatialIndex2D* index,
                                           const Anisotropy& anisotropy, double radius_major,
                                           double radius_minor,
                                           std::span<const ConstraintLine> faults,
                                           // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
                                           bool surfer_boundary) {
    std::vector<GridNeighbor> out;
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) return out;
    if (points.empty()) return out;

    const double theta = anisotropy.angle_degrees * kDegToRad;
    const double ct = std::cos(theta);
    const double st = std::sin(theta);
    const double rho = anisotropy.ratio;
    const double r1 = radius_major;
    const double r2 = effective_minor(radius_major, radius_minor);

    std::vector<std::size_t> candidates;
    if (index != nullptr && index->size() == points.size() && r1 > 0.0) {
        // Euclidean distance <= anisotropic lag <= r1, so a Euclidean radius
        // query with r1 is a safe superset of the ellipse.
        // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
        auto hits = index->query_radius(query, surfer_boundary ? r1 * kSurferBoundarySlack : r1);
        if (hits) {
            candidates = std::move(*hits);
        } else {
            candidates.resize(points.size());
            for (std::size_t i = 0; i < points.size(); ++i) candidates[i] = i;
        }
    } else {
        candidates.resize(points.size());
        for (std::size_t i = 0; i < points.size(); ++i) candidates[i] = i;
    }

    const bool explicit_minor = (r1 > 0.0 && radius_minor > 0.0);
    for (std::size_t i : candidates) {
        if (i >= points.size()) continue;
        const PipelinePoint& p = points[i];
        const double dx = p.x - query.x;
        const double dy = p.y - query.y;
        // Rotate into ellipse principal axes once; never double-apply anisotropy
        // ratio `rho` when an explicit `radius_minor` is supplied.
        const double lx = ct * dx + st * dy;
        const double ly = -st * dx + ct * dy;
        const double u = lx;
        const double v = explicit_minor ? ly : (rho * ly);
        double d2 = 0.0;
        if (r1 > 0.0) {
            const double nr = u / r1;
            const double nv = explicit_minor ? (ly / r2) : (v / r1);
            const double nd2 = nr * nr + nv * nv;
            // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
            if (surfer_boundary
                    ? outside_surfer_boundary(lx, ly, r1, explicit_minor ? r2 : r1 / rho)
                    : (nd2 > 1.0 + 1e-12)) {
                continue;
            }
            d2 = nd2 * (r1 * r1);
        } else {
            d2 = u * u + v * v;
        }
        if (d2 > 0.0 && !faults.empty()) {
            if (crossed_by_fault(query, Point2D{p.x, p.y}, faults)) continue;
        }
        out.push_back(GridNeighbor{i, u, v, d2});
    }

    std::sort(out.begin(), out.end(), [](const GridNeighbor& a, const GridNeighbor& b) {
        if (a.d2 != b.d2) return a.d2 < b.d2;
        return a.index < b.index;
    });
    return out;
}

// -----------------------------------------------------------------------------
//  Nearest Neighbor
// -----------------------------------------------------------------------------
Result<void> validate_nearest_neighbor_config(const NearestNeighborConfig& cfg) {
    return validate_ellipse_params(cfg.anisotropy, cfg.search_radius, 0.0,
                                   cfg.breakline_tolerance, cfg.constraints, "Nearest Neighbor");
}

Result<NearestNeighborInterpolator>
NearestNeighborInterpolator::create(std::span<const PipelinePoint> samples,
                                    const NearestNeighborConfig& cfg) {
    auto valid = validate_nearest_neighbor_config(cfg);
    if (!valid) return valid.error();
    auto prepared = grid_prepare_samples(samples, cfg.constraints, cfg.breakline_tolerance,
                                         cfg.apply_breakline_supersede);
    if (!prepared) return prepared.error();

    NearestNeighborInterpolator interp;
    interp.cfg_ = cfg;
    interp.pts_ = std::move(*prepared);
    interp.faults_ = grid_extract_faults(cfg.constraints);
    auto idx = SpatialIndex2D::build(interp.pts_);
    if (!idx) return idx.error();
    interp.index_ = std::move(*idx);
    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    interp.index_.set_xy_tie_break(cfg.xy_tie_break);
    interp.ready_ = true;
    return interp;
}

double NearestNeighborInterpolator::evaluate_node(Point2D query) const noexcept {
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) return gs::core::kNoDataValue;
    try {
        // Keep KD-tree enabled even when search_radius == 0 via anisotropic k-NN.
        // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
        if (faults_.empty() && !(cfg_.surfer_search_boundary && cfg_.search_radius > 0.0)) {
            const double theta = cfg_.anisotropy.angle_degrees * kDegToRad;
            auto knn = index_.query_knn_aniso(query, 1, theta, cfg_.anisotropy.ratio,
                                              cfg_.search_radius);
            if (knn.empty()) return gs::core::kNoDataValue;
            return pts_[knn.front().second].z;
        }
        auto nb = gather_neighbors(query, pts_, &index_, cfg_.anisotropy, cfg_.search_radius, 0.0,
                                   // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
                                   faults_, cfg_.surfer_search_boundary);
        if (nb.empty()) return gs::core::kNoDataValue;
        return pts_[nb.front().index].z;
    } catch (...) {
        return gs::core::kNoDataValue;
    }
}

Result<double> NearestNeighborInterpolator::evaluate(Point2D query) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "NearestNeighborInterpolator is not initialised");
    }
    return evaluate_node(query);
}

Result<std::vector<double>>
NearestNeighborInterpolator::evaluate_batch(std::span<const Point2D> queries,
                                            JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "NearestNeighborInterpolator is not initialised");
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const std::size_t total = queries.size();
    for (std::size_t i = 0; i < total; ++i) {
        if ((i & 0xFFu) == 0u && job != nullptr) {
            if (job->is_cancelled()) {
                return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                            "Nearest Neighbor evaluation cancelled");
            }
            if (total > 0) {
                job->report_progress(static_cast<double>(i) / static_cast<double>(total),
                                     "nearest_neighbor");
            }
        }
        out.push_back(evaluate_node(queries[i]));
    }
    if (job != nullptr && !job->is_cancelled()) job->report_progress(1.0, "nearest_neighbor");
    return out;
}

Result<Grid2D> NearestNeighborInterpolator::grid(const GridGeometry& geom, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "NearestNeighborInterpolator is not initialised");
    }
    return rasterize(geom, job, "nearest_neighbor",
                     [this](double x, double y) { return evaluate_node(Point2D{x, y}); });
}

Result<double> nearest_neighbor_interpolate(std::span<const PipelinePoint> samples, Point2D query,
                                            const NearestNeighborConfig& cfg) {
    auto interp = NearestNeighborInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->evaluate(query);
}

Result<Grid2D> grid_nearest_neighbor(std::span<const PipelinePoint> samples,
                                     const GridGeometry& geom, const NearestNeighborConfig& cfg,
                                     JobContext& job) {
    auto interp = NearestNeighborInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, &job);
}

Result<Grid2D> grid_nearest_neighbor(std::span<const PipelinePoint> samples,
                                     const GridGeometry& geom, const NearestNeighborConfig& cfg) {
    auto interp = NearestNeighborInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, nullptr);
}

// -----------------------------------------------------------------------------
//  Moving Average
// -----------------------------------------------------------------------------
Result<void> validate_moving_average_config(const MovingAverageConfig& cfg) {
    auto valid = validate_ellipse_params(cfg.anisotropy, cfg.search_radius, cfg.radius_minor,
                                         cfg.breakline_tolerance, cfg.constraints,
                                         "Moving Average");
    if (!valid) return valid;
    if (cfg.min_neighbors == 0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Moving Average: min_neighbors must be >= 1");
    }
    if (auto nl = validate_neighbor_limits(cfg.min_neighbors, cfg.max_neighbors,
                                           "Moving Average");
        !nl) {
        return nl;
    }
    return gs::core::ok_result();
}

Result<MovingAverageInterpolator>
MovingAverageInterpolator::create(std::span<const PipelinePoint> samples,
                                  const MovingAverageConfig& cfg) {
    auto valid = validate_moving_average_config(cfg);
    if (!valid) return valid.error();
    auto prepared = grid_prepare_samples(samples, cfg.constraints, cfg.breakline_tolerance,
                                         cfg.apply_breakline_supersede);
    if (!prepared) return prepared.error();

    MovingAverageInterpolator interp;
    interp.cfg_ = cfg;
    interp.pts_ = std::move(*prepared);
    interp.faults_ = grid_extract_faults(cfg.constraints);
    auto idx = SpatialIndex2D::build(interp.pts_);
    if (!idx) return idx.error();
    interp.index_ = std::move(*idx);
    interp.ready_ = true;
    return interp;
}

double MovingAverageInterpolator::evaluate_node(Point2D query) const noexcept {
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) return gs::core::kNoDataValue;
    std::vector<GridNeighbor> nb;
    try {
        if (cfg_.search_radius == 0.0 && cfg_.max_neighbors > 0 &&
            cfg_.max_neighbors < pts_.size() && faults_.empty()) {
            const double theta = cfg_.anisotropy.angle_degrees * kDegToRad;
            auto knn = index_.query_knn_aniso(query, cfg_.max_neighbors, theta,
                                              cfg_.anisotropy.ratio, 0.0);
            nb.reserve(knn.size());
            for (const auto& entry : knn) {
                nb.push_back(GridNeighbor{entry.second, 0.0, 0.0, entry.first * entry.first});
            }
        } else {
            nb = gather_neighbors(query, pts_, &index_, cfg_.anisotropy, cfg_.search_radius,
                                  // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
                                  cfg_.radius_minor, faults_, cfg_.surfer_search_boundary);
        }
    } catch (...) {
        return gs::core::kNoDataValue;
    }
    std::size_t count = nb.size();
    if (cfg_.max_neighbors > 0 && count > cfg_.max_neighbors) count = cfg_.max_neighbors;
    if (count == 0 || count < cfg_.min_neighbors) return gs::core::kNoDataValue;

    double sum = 0.0;
    double comp = 0.0;
    for (std::size_t k = 0; k < count; ++k) {
        const double term = pts_[nb[k].index].z;
        const double s = sum + term;
        if (std::abs(sum) >= std::abs(term)) {
            comp += (sum - s) + term;
        } else {
            comp += (term - s) + sum;
        }
        sum = s;
    }
    sum += comp;
    const double mean = sum / static_cast<double>(count);
    if (!std::isfinite(mean)) return gs::core::kNoDataValue;
    return mean;
}

Result<double> MovingAverageInterpolator::evaluate(Point2D query) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "MovingAverageInterpolator is not initialised");
    }
    return evaluate_node(query);
}

Result<std::vector<double>>
MovingAverageInterpolator::evaluate_batch(std::span<const Point2D> queries,
                                          JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "MovingAverageInterpolator is not initialised");
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const std::size_t total = queries.size();
    for (std::size_t i = 0; i < total; ++i) {
        if ((i & 0xFFu) == 0u && job != nullptr) {
            if (job->is_cancelled()) {
                return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                            "Moving Average evaluation cancelled");
            }
            if (total > 0) {
                job->report_progress(static_cast<double>(i) / static_cast<double>(total),
                                     "moving_average");
            }
        }
        out.push_back(evaluate_node(queries[i]));
    }
    if (job != nullptr && !job->is_cancelled()) job->report_progress(1.0, "moving_average");
    return out;
}

Result<Grid2D> MovingAverageInterpolator::grid(const GridGeometry& geom, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "MovingAverageInterpolator is not initialised");
    }
    return rasterize(geom, job, "moving_average",
                     [this](double x, double y) { return evaluate_node(Point2D{x, y}); });
}

Result<Grid2D> grid_moving_average(std::span<const PipelinePoint> samples,
                                   const GridGeometry& geom, const MovingAverageConfig& cfg,
                                   JobContext& job) {
    auto interp = MovingAverageInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, &job);
}

Result<Grid2D> grid_moving_average(std::span<const PipelinePoint> samples,
                                   const GridGeometry& geom, const MovingAverageConfig& cfg) {
    auto interp = MovingAverageInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, nullptr);
}

// -----------------------------------------------------------------------------
//  Polynomial Regression
// -----------------------------------------------------------------------------
Result<std::vector<PolyTerm>> polynomial_terms(const PolynomialConfig& cfg) {
    if (cfg.degree < 1) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Polynomial: degree must be >= 1",
                                    "degree = " + std::to_string(cfg.degree));
    }
    const int px = cfg.px > 0 ? cfg.px : cfg.degree;
    const int py = cfg.py > 0 ? cfg.py : cfg.degree;
    const int pt = cfg.pt > 0 ? cfg.pt : cfg.degree;
    if (px < 0 || py < 0 || pt < 0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Polynomial: exponents must be >= 0");
    }
    std::vector<PolyTerm> terms;
    for (int t = 0; t <= pt; ++t) {
        for (int a = std::min(t, px); a >= 0; --a) {
            const int b = t - a;
            if (b > py) continue;
            terms.push_back(PolyTerm{a, b});
        }
    }
    if (terms.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Polynomial: empty basis");
    }
    return terms;
}

Result<void> validate_polynomial_config(const PolynomialConfig& cfg) {
    auto terms = polynomial_terms(cfg);
    if (!terms) return terms.error();
    auto valid = validate_ellipse_params(Anisotropy{}, 0.0, 0.0, cfg.breakline_tolerance,
                                         cfg.constraints, "Polynomial Regression");
    if (!valid) return valid;
    return gs::core::ok_result();
}

double PolynomialModel::evaluate(double x, double y) const noexcept {
    if (!std::isfinite(x) || !std::isfinite(y)) return gs::core::kNoDataValue;
    const double tx = (x - center_x) / scale_x;
    const double ty = (y - center_y) / scale_y;
    return evaluate_terms(terms, std::span<const double>(coefficients), tx, ty);
}

Result<PolynomialModel> fit_polynomial_regression(std::span<const PipelinePoint> samples,
                                                  const PolynomialConfig& cfg) {
    auto valid = validate_polynomial_config(cfg);
    if (!valid) return valid.error();
    auto terms_res = polynomial_terms(cfg);
    if (!terms_res) return terms_res.error();
    const std::vector<PolyTerm>& terms = *terms_res;
    const std::size_t m = terms.size();

    auto prepared = grid_prepare_samples(samples, cfg.constraints, cfg.breakline_tolerance,
                                         cfg.apply_breakline_supersede);
    if (!prepared) return prepared.error();
    const std::vector<PipelinePoint>& pts = *prepared;
    const std::size_t n = pts.size();

    if (n < m) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Polynomial Regression: insufficient samples for basis",
                                    "samples = " + std::to_string(n) +
                                        ", terms = " + std::to_string(m));
    }

    // Centre and scale on the sample bounding box for conditioning.
    double xmin = pts[0].x, xmax = pts[0].x, ymin = pts[0].y, ymax = pts[0].y;
    for (const PipelinePoint& p : pts) {
        xmin = std::min(xmin, p.x);
        xmax = std::max(xmax, p.x);
        ymin = std::min(ymin, p.y);
        ymax = std::max(ymax, p.y);
    }
    PolynomialModel model;
    model.terms = terms;
    model.center_x = 0.5 * (xmin + xmax);
    model.center_y = 0.5 * (ymin + ymax);
    const double hx = 0.5 * (xmax - xmin);
    const double hy = 0.5 * (ymax - ymin);
    model.scale_x = hx > 0.0 ? hx : 1.0;
    model.scale_y = hy > 0.0 ? hy : 1.0;
    model.sample_count = n;

    std::vector<double> a(n * m, 0.0);
    std::vector<double> b(n, 0.0);
    std::vector<double> tx_pow(static_cast<std::size_t>(cfg.pt > 0 ? cfg.pt : cfg.degree) + 1u,
                               1.0);
    std::vector<double> ty_pow(static_cast<std::size_t>(cfg.pt > 0 ? cfg.pt : cfg.degree) + 1u,
                               1.0);
    const std::size_t max_pow = tx_pow.size();
    for (std::size_t i = 0; i < n; ++i) {
        const double tx = (pts[i].x - model.center_x) / model.scale_x;
        const double ty = (pts[i].y - model.center_y) / model.scale_y;
        for (std::size_t d = 1; d < max_pow; ++d) {
            tx_pow[d] = tx_pow[d - 1] * tx;
            ty_pow[d] = ty_pow[d - 1] * ty;
        }
        for (std::size_t k = 0; k < m; ++k) {
            const PolyTerm& t = terms[k];
            const std::size_t a_idx = static_cast<std::size_t>(t.a);
            const std::size_t b_idx = static_cast<std::size_t>(t.b);
            double val = 1.0;
            if (a_idx < max_pow) val *= tx_pow[a_idx];
            else val *= std::pow(tx, t.a);
            if (b_idx < max_pow) val *= ty_pow[b_idx];
            else val *= std::pow(ty, t.b);
            a[i * m + k] = val;
        }
        b[i] = pts[i].z;
    }

    std::vector<double> coeffs;
    if (!solve_ols(a, b, n, m, coeffs)) {
        return gs::core::make_error(gs::core::ErrorCode::SingularMatrix,
                                    "Polynomial Regression: design matrix is rank deficient");
    }
    model.coefficients = std::move(coeffs);

    double sse = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double pred = model.evaluate(pts[i].x, pts[i].y);
        const double r = pts[i].z - pred;
        sse += r * r;
    }
    model.rms_residual = std::sqrt(sse / static_cast<double>(n));
    return model;
}

Result<Grid2D> grid_polynomial_regression(std::span<const PipelinePoint> samples,
                                          const GridGeometry& geom, const PolynomialConfig& cfg,
                                          JobContext* job) {
    auto model = fit_polynomial_regression(samples, cfg);
    if (!model) return model.error();
    return rasterize(geom, job, "polynomial_regression",
                     [&model](double x, double y) { return model->evaluate(x, y); });
}

// -----------------------------------------------------------------------------
//  Local Polynomial
// -----------------------------------------------------------------------------
Result<void> validate_local_polynomial_config(const LocalPolynomialConfig& cfg) {
    if (cfg.order < 1 || cfg.order > 3) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Local Polynomial: order must be 1, 2 or 3",
                                    "order = " + std::to_string(cfg.order));
    }
    if (!std::isfinite(cfg.weight_power) || !(cfg.weight_power > 0.0)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Local Polynomial: weight_power must be finite and > 0",
                                    "weight_power = " + std::to_string(cfg.weight_power));
    }
    return validate_ellipse_params(cfg.anisotropy, cfg.search_radius, cfg.radius_minor,
                                   cfg.breakline_tolerance, cfg.constraints,
                                   "Local Polynomial");
}

Result<LocalPolynomialInterpolator>
LocalPolynomialInterpolator::create(std::span<const PipelinePoint> samples,
                                    const LocalPolynomialConfig& cfg) {
    auto valid = validate_local_polynomial_config(cfg);
    if (!valid) return valid.error();
    auto prepared = grid_prepare_samples(samples, cfg.constraints, cfg.breakline_tolerance,
                                         cfg.apply_breakline_supersede);
    if (!prepared) return prepared.error();

    LocalPolynomialInterpolator interp;
    interp.cfg_ = cfg;
    interp.pts_ = std::move(*prepared);
    interp.faults_ = grid_extract_faults(cfg.constraints);
    auto idx = SpatialIndex2D::build(interp.pts_);
    if (!idx) return idx.error();
    interp.index_ = std::move(*idx);
    interp.ready_ = true;
    return interp;
}

double LocalPolynomialInterpolator::evaluate_node(Point2D query) const noexcept {
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) return gs::core::kNoDataValue;
    std::vector<GridNeighbor> nb;
    try {
        if (cfg_.search_radius == 0.0 && cfg_.max_neighbors > 0 &&
            cfg_.max_neighbors < pts_.size() && faults_.empty()) {
            const double theta = cfg_.anisotropy.angle_degrees * kDegToRad;
            const double ct = std::cos(theta);
            const double st = std::sin(theta);
            const double rho = cfg_.anisotropy.ratio;
            auto knn = index_.query_knn_aniso(query, cfg_.max_neighbors, theta, rho, 0.0);
            nb.reserve(knn.size());
            for (const auto& entry : knn) {
                const PipelinePoint& p = pts_[entry.second];
                const double dx = p.x - query.x;
                const double dy = p.y - query.y;
                const double u = ct * dx + st * dy;
                const double v = rho * (-st * dx + ct * dy);
                nb.push_back(GridNeighbor{entry.second, u, v, u * u + v * v});
            }
        } else {
            nb = gather_neighbors(query, pts_, &index_, cfg_.anisotropy, cfg_.search_radius,
                                  // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
                                  cfg_.radius_minor, faults_, cfg_.surfer_search_boundary);
        }
    } catch (...) {
        return gs::core::kNoDataValue;
    }
    if (cfg_.max_neighbors > 0 && nb.size() > cfg_.max_neighbors) nb.resize(cfg_.max_neighbors);
    if (nb.empty()) return gs::core::kNoDataValue;

    // Effective ellipse semi-axes used for weights / scaling. With an
    // unlimited radius the farthest neighbour defines the ellipse.
    double r1 = cfg_.search_radius;
    double r2 = effective_minor(cfg_.search_radius, cfg_.radius_minor);
    if (r1 <= 0.0) {
        double smax = 0.0;
        for (const GridNeighbor& g : nb) smax = std::max(smax, std::sqrt(g.d2));
        r1 = smax > 0.0 ? smax : 1.0;
        r2 = r1;
    } else if (r2 <= 0.0) {
        r2 = r1;
    }

    const std::size_t n = nb.size();
    std::vector<double> tu(n), tv(n), w(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double nu = nb[i].u / r1;
        const double nv = nb[i].v / r2;
        tu[i] = nu;
        tv[i] = nv;
        const double nd = std::sqrt(nu * nu + nv * nv);
        double base = 1.0 - nd;
        if (base < 0.0) base = 0.0;
        // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
        // Surfer applies (1 - d~)^p to the residual: the least-squares weight is
        // its square.
        const double pw = cfg_.surfer_compatible ? 2.0 * cfg_.weight_power : cfg_.weight_power;
        w[i] = (pw == 2.0) ? base * base : std::pow(base, pw);
    }

    // Sum of weights must be positive.
    double sw = 0.0;
    for (double wi : w) sw += wi;
    if (!(sw > 0.0)) return gs::core::kNoDataValue;

    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    // Surfer: only the requested order, NoData otherwise.
    const int lowest_order = cfg_.surfer_compatible ? cfg_.order : 0;
    for (int order = cfg_.order; order >= lowest_order; --order) {
        const std::vector<PolyTerm> terms = total_degree_terms(order);
        const std::size_t m = terms.size();

        // Only samples with positive weight can contribute to a weighted fit.
        std::vector<std::size_t> active;
        active.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (w[i] > 0.0) active.push_back(i);
        }
        if (active.size() < m) continue;

        const std::size_t na = active.size();
        std::vector<double> a(na * m, 0.0);
        std::vector<double> b(na, 0.0);
        int max_deg = 0;
        for (const PolyTerm& t : terms) max_deg = std::max(max_deg, t.a + t.b);
        const std::size_t np = static_cast<std::size_t>(max_deg) + 1u;
        std::vector<double> px(np, 1.0), py(np, 1.0);
        for (std::size_t r = 0; r < na; ++r) {
            const std::size_t i = active[r];
            for (std::size_t d = 1; d < np; ++d) {
                px[d] = px[d - 1] * tu[i];
                py[d] = py[d - 1] * tv[i];
            }
            const double sqw = std::sqrt(w[i]);
            for (std::size_t k = 0; k < m; ++k) {
                const PolyTerm& t = terms[k];
                a[r * m + k] = sqw * px[static_cast<std::size_t>(t.a)] *
                               py[static_cast<std::size_t>(t.b)];
            }
            b[r] = sqw * pts_[nb[i].index].z;
        }

        std::vector<double> coeffs;
        if (solve_ols(a, b, na, m, coeffs)) {
            // Query sits at (tu, tv) = (0, 0): the prediction is the constant.
            const double val = coeffs[0];
            if (std::isfinite(val)) return val;
        }
    }
    // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
    if (cfg_.surfer_compatible) return gs::core::kNoDataValue;
    // Degenerate fallback: weighted mean.
    double swz = 0.0;
    for (std::size_t i = 0; i < n; ++i) swz += w[i] * pts_[nb[i].index].z;
    const double val = swz / sw;
    return std::isfinite(val) ? val : gs::core::kNoDataValue;
}

Result<double> LocalPolynomialInterpolator::evaluate(Point2D query) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "LocalPolynomialInterpolator is not initialised");
    }
    return evaluate_node(query);
}

Result<std::vector<double>>
LocalPolynomialInterpolator::evaluate_batch(std::span<const Point2D> queries,
                                            JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "LocalPolynomialInterpolator is not initialised");
    }
    std::vector<double> out;
    out.reserve(queries.size());
    const std::size_t total = queries.size();
    for (std::size_t i = 0; i < total; ++i) {
        if ((i & 0xFFu) == 0u && job != nullptr) {
            if (job->is_cancelled()) {
                return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                            "Local Polynomial evaluation cancelled");
            }
            if (total > 0) {
                job->report_progress(static_cast<double>(i) / static_cast<double>(total),
                                     "local_polynomial");
            }
        }
        out.push_back(evaluate_node(queries[i]));
    }
    if (job != nullptr && !job->is_cancelled()) job->report_progress(1.0, "local_polynomial");
    return out;
}

Result<Grid2D> LocalPolynomialInterpolator::grid(const GridGeometry& geom, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "LocalPolynomialInterpolator is not initialised");
    }
    return rasterize(geom, job, "local_polynomial",
                     [this](double x, double y) { return evaluate_node(Point2D{x, y}); });
}

Result<double> local_polynomial_interpolate(std::span<const PipelinePoint> samples, Point2D query,
                                            const LocalPolynomialConfig& cfg) {
    auto interp = LocalPolynomialInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->evaluate(query);
}

Result<Grid2D> grid_local_polynomial(std::span<const PipelinePoint> samples,
                                     const GridGeometry& geom, const LocalPolynomialConfig& cfg,
                                     JobContext& job) {
    auto interp = LocalPolynomialInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, &job);
}

Result<Grid2D> grid_local_polynomial(std::span<const PipelinePoint> samples,
                                     const GridGeometry& geom, const LocalPolynomialConfig& cfg) {
    auto interp = LocalPolynomialInterpolator::create(samples, cfg);
    if (!interp) return interp.error();
    return interp->grid(geom, nullptr);
}

} // namespace gs::gridding
