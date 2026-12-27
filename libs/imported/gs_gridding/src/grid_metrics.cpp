// =============================================================================
//  gs_gridding/grid_metrics.cpp -- Task T-045 implementation: Data Metrics
//  (exact 20 neighbourhood statistics, Doc 03 §3.5).
// =============================================================================

#include "grid_metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <limits>
#include <numbers>
#include <utility>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace gs::gridding {

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

[[nodiscard]] bool finite_value(double v) noexcept {
    return std::isfinite(v) && !gs::core::is_nodata(v);
}

// Linear-interpolation percentile of an ascending sorted vector, p in [0,1].
[[nodiscard]] double percentile_sorted(const std::vector<double>& s, double p) noexcept {
    const std::size_t n = s.size();
    if (n == 0) return gs::core::kNoDataValue;
    if (n == 1) return s[0];
    const double h = static_cast<double>(n - 1) * p;
    const std::size_t lo = static_cast<std::size_t>(std::floor(h));
    const std::size_t hi = std::min(lo + 1, n - 1);
    const double frac = h - static_cast<double>(lo);
    return s[lo] + frac * (s[hi] - s[lo]);
}

[[nodiscard]] double median_sorted(const std::vector<double>& s) noexcept {
    const std::size_t n = s.size();
    if (n == 0) return gs::core::kNoDataValue;
    const std::size_t mid = n / 2;
    if ((n & 1u) != 0u) return s[mid];
    return 0.5 * (s[mid - 1] + s[mid]);
}

// Least squares plane Z = A*(x - qx) + B*(y - qy) + C through the neighbours.
// Solves the 3x3 normal equations in centred coordinates using 2x2 Schur.
[[nodiscard]] bool fit_local_plane(const std::vector<double>& dx,
                                   const std::vector<double>& dy,
                                   const std::vector<double>& z,
                                   double& a, double& b, double& c) noexcept {
    const std::size_t n = z.size();
    if (n < 3) return false;
    double sx = 0.0, sy = 0.0, sz = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        sx += dx[i];
        sy += dy[i];
        sz += z[i];
    }
    const double mx = sx / static_cast<double>(n);
    const double my = sy / static_cast<double>(n);
    const double mz = sz / static_cast<double>(n);

    double sxx = 0.0, syy = 0.0, sxy = 0.0, sxz = 0.0, syz = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double ux = dx[i] - mx;
        const double uy = dy[i] - my;
        const double uz = z[i] - mz;
        sxx += ux * ux;
        syy += uy * uy;
        sxy += ux * uy;
        sxz += ux * uz;
        syz += uy * uz;
    }
    const double det = sxx * syy - sxy * sxy;
    const double scale = std::max(sxx * syy, 1e-300);
    if (!(std::abs(det) > 1e-14 * scale)) return false;
    a = (syy * sxz - sxy * syz) / det;
    b = (sxx * syz - sxy * sxz) / det;
    c = mz - a * mx - b * my;  // value at the query (origin of dx, dy)
    return std::isfinite(a) && std::isfinite(b) && std::isfinite(c);
}

} // namespace

// -----------------------------------------------------------------------------
//  Names / parsing
// -----------------------------------------------------------------------------
bool parse_data_metric(std::string_view name, DataMetric& out) noexcept {
    for (std::size_t i = 0; i < kDataMetricCount; ++i) {
        const DataMetric m = static_cast<DataMetric>(i);
        const std::string_view cand = data_metric_name(m);
        if (cand.size() != name.size()) continue;
        bool eq = true;
        for (std::size_t k = 0; k < name.size(); ++k) {
            const unsigned char a = static_cast<unsigned char>(name[k]);
            const unsigned char b = static_cast<unsigned char>(cand[k]);
            if (std::tolower(a) != std::tolower(b)) {
                eq = false;
                break;
            }
        }
        if (eq) {
            out = m;
            return true;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
Result<void> validate_data_metrics_config(const DataMetricsConfig& cfg) {
    return validate_ellipse_params(cfg.anisotropy, cfg.search_radius, cfg.radius_minor,
                                   cfg.breakline_tolerance, cfg.constraints, "Data Metrics");
}

// -----------------------------------------------------------------------------
//  DataMetricsEvaluator
// -----------------------------------------------------------------------------
Result<DataMetricsEvaluator>
DataMetricsEvaluator::create(std::span<const PipelinePoint> samples,
                             const DataMetricsConfig& cfg) {
    auto valid = validate_data_metrics_config(cfg);
    if (!valid) return valid.error();
    auto prepared = grid_prepare_samples(samples, cfg.constraints, cfg.breakline_tolerance,
                                         cfg.apply_breakline_supersede);
    if (!prepared) return prepared.error();

    DataMetricsEvaluator ev;
    ev.cfg_ = cfg;
    ev.pts_ = std::move(*prepared);
    ev.faults_ = grid_extract_faults(cfg.constraints);
    auto idx = SpatialIndex2D::build(ev.pts_);
    if (!idx) return idx.error();
    ev.index_ = std::move(*idx);
    ev.ready_ = true;
    return ev;
}

DataMetricsResult DataMetricsEvaluator::evaluate_node(Point2D query) const noexcept {
    DataMetricsResult res;
    res.values.fill(gs::core::kNoDataValue);
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) return res;

    std::vector<GridNeighbor> nb;
    try {
        nb = gather_neighbors(query, pts_, &index_, cfg_.anisotropy, cfg_.search_radius,
                              cfg_.radius_minor, faults_);
    } catch (...) {
        return res;
    }
    if (cfg_.max_neighbors > 0 && nb.size() > cfg_.max_neighbors) nb.resize(cfg_.max_neighbors);
    const std::size_t n = nb.size();
    res.neighbor_count = n;
    if (n == 0) return res;

    std::vector<double> z(n), dz(n), dx(n), dy(n);
    std::vector<double> zs(n);
    double sum = 0.0;
    double sum_d = 0.0;
    double d_min = std::numeric_limits<double>::infinity();
    double d_max = 0.0;
    double sx = 0.0, sy = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const PipelinePoint& p = pts_[nb[i].index];
        const double ex = p.x - query.x;
        const double ey = p.y - query.y;
        const double dist = std::sqrt(ex * ex + ey * ey);
        dz[i] = dist;
        dx[i] = ex;
        dy[i] = ey;
        z[i] = p.z;
        zs[i] = p.z;
        sum += p.z;
        sum_d += dist;
        d_min = std::min(d_min, dist);
        d_max = std::max(d_max, dist);
        sx += p.x;
        sy += p.y;
    }

    const double dn = static_cast<double>(n);
    const double mean = sum / dn;

    std::sort(zs.begin(), zs.end());
    const double zmin = zs.front();
    const double zmax = zs.back();
    const double median = median_sorted(zs);
    const double q1 = percentile_sorted(zs, 0.25);
    const double q3 = percentile_sorted(zs, 0.75);

    double m2 = 0.0, m3 = 0.0, m4 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double d = z[i] - mean;
        const double d2 = d * d;
        m2 += d2;
        m3 += d2 * d;
        m4 += d2 * d2;
    }
    const double var = m2 / dn;
    const double sd = std::sqrt(var);
    const double skew = (sd > 0.0) ? (m3 / dn) / (sd * sd * sd)
                                   : gs::core::kNoDataValue;
    const double kurt = (sd > 0.0) ? (m4 / dn) / (var * var) : gs::core::kNoDataValue;
    const double cv = (mean != 0.0) ? sd / mean : gs::core::kNoDataValue;

    // Density: neighbours per unit world-space search ellipse area, including
    // anisotropy.ratio when radius_minor is not explicitly overridden.
    double area = 0.0;
    const double r1 = cfg_.search_radius;
    const double rho = cfg_.anisotropy.ratio >= 1.0 ? cfg_.anisotropy.ratio : 1.0;
    if (r1 > 0.0) {
        const double r2 = cfg_.radius_minor > 0.0 ? cfg_.radius_minor : (r1 / rho);
        area = kPi * r1 * r2;
    } else {
        double d_aniso_max2 = 0.0;
        for (const GridNeighbor& g : nb) d_aniso_max2 = std::max(d_aniso_max2, g.d2);
        area = (rho > 1.0) ? (kPi * d_aniso_max2 / rho) : (kPi * d_max * d_max);
    }
    const double density = (area > 0.0) ? (dn / area) : dn;

    // Offset: distance from the query to the unweighted neighbour centroid.
    const double cx = sx / dn;
    const double cy = sy / dn;
    const double offset = std::sqrt((cx - query.x) * (cx - query.x) +
                                    (cy - query.y) * (cy - query.y));

    res.values[static_cast<std::size_t>(DataMetric::ZMin)] = zmin;
    res.values[static_cast<std::size_t>(DataMetric::ZMax)] = zmax;
    res.values[static_cast<std::size_t>(DataMetric::ZRange)] = zmax - zmin;
    res.values[static_cast<std::size_t>(DataMetric::ZMedian)] = median;
    res.values[static_cast<std::size_t>(DataMetric::ZIqr)] = q3 - q1;
    res.values[static_cast<std::size_t>(DataMetric::ZMean)] = mean;
    res.values[static_cast<std::size_t>(DataMetric::ZVariance)] = var;
    res.values[static_cast<std::size_t>(DataMetric::ZStdDev)] = sd;
    res.values[static_cast<std::size_t>(DataMetric::ZSkewness)] = skew;
    res.values[static_cast<std::size_t>(DataMetric::ZKurtosis)] = kurt;
    res.values[static_cast<std::size_t>(DataMetric::ZCv)] = cv;
    res.values[static_cast<std::size_t>(DataMetric::ZCount)] = dn;
    res.values[static_cast<std::size_t>(DataMetric::ZSum)] = sum;
    res.values[static_cast<std::size_t>(DataMetric::NearestDistance)] = d_min;
    res.values[static_cast<std::size_t>(DataMetric::MeanDistance)] = sum_d / dn;
    res.values[static_cast<std::size_t>(DataMetric::Density)] = density;
    res.values[static_cast<std::size_t>(DataMetric::Offset)] = offset;

    // Local OLS plane: Z = A*dx + B*dy + C, query at the origin.
    double a = 0.0, b = 0.0, c = 0.0;
    if (fit_local_plane(dx, dy, z, a, b, c)) {
        const double slope = std::atan(std::sqrt(a * a + b * b));
        const double aspect = std::atan2(-a, -b);
        double sse = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const double pred = a * dx[i] + b * dy[i] + c;
            const double r = z[i] - pred;
            sse += r * r;
        }
        res.values[static_cast<std::size_t>(DataMetric::PlaneSlope)] = slope;
        res.values[static_cast<std::size_t>(DataMetric::PlaneAspect)] = aspect;
        res.values[static_cast<std::size_t>(DataMetric::PlaneResidualRms)] = std::sqrt(sse / dn);
    }

    // Mask any non-finite value to NoData.
    for (double& v : res.values) {
        if (!finite_value(v)) v = gs::core::kNoDataValue;
    }
    return res;
}

double DataMetricsEvaluator::evaluate_single_metric(Point2D query,
                                                    DataMetric metric) const noexcept {
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) return gs::core::kNoDataValue;

    std::vector<GridNeighbor> nb;
    try {
        if (cfg_.search_radius == 0.0 && cfg_.max_neighbors > 0 &&
            cfg_.max_neighbors < pts_.size() && faults_.empty()) {
            const double theta = cfg_.anisotropy.angle_degrees * (kPi / 180.0);
            auto knn = index_.query_knn_aniso(query, cfg_.max_neighbors, theta,
                                              cfg_.anisotropy.ratio, 0.0);
            nb.reserve(knn.size());
            for (const auto& entry : knn) {
                nb.push_back(GridNeighbor{entry.second, 0.0, 0.0, entry.first * entry.first});
            }
        } else {
            nb = gather_neighbors(query, pts_, &index_, cfg_.anisotropy, cfg_.search_radius,
                                  cfg_.radius_minor, faults_);
        }
    } catch (...) {
        return gs::core::kNoDataValue;
    }
    if (cfg_.max_neighbors > 0 && nb.size() > cfg_.max_neighbors) nb.resize(cfg_.max_neighbors);
    const std::size_t n = nb.size();
    if (n == 0) return gs::core::kNoDataValue;
    const double dn = static_cast<double>(n);

    double out_val = gs::core::kNoDataValue;
    switch (metric) {
        case DataMetric::ZCount:
            out_val = dn;
            break;
        case DataMetric::ZMin: {
            double v = pts_[nb[0].index].z;
            for (std::size_t i = 1; i < n; ++i) v = std::min(v, pts_[nb[i].index].z);
            out_val = v;
            break;
        }
        case DataMetric::ZMax: {
            double v = pts_[nb[0].index].z;
            for (std::size_t i = 1; i < n; ++i) v = std::max(v, pts_[nb[i].index].z);
            out_val = v;
            break;
        }
        case DataMetric::ZRange: {
            double lo = pts_[nb[0].index].z, hi = lo;
            for (std::size_t i = 1; i < n; ++i) {
                const double z = pts_[nb[i].index].z;
                lo = std::min(lo, z);
                hi = std::max(hi, z);
            }
            out_val = hi - lo;
            break;
        }
        case DataMetric::ZSum: {
            double s = 0.0;
            for (std::size_t i = 0; i < n; ++i) s += pts_[nb[i].index].z;
            out_val = s;
            break;
        }
        case DataMetric::ZMean: {
            double s = 0.0;
            for (std::size_t i = 0; i < n; ++i) s += pts_[nb[i].index].z;
            out_val = s / dn;
            break;
        }
        case DataMetric::ZMedian:
        case DataMetric::ZIqr: {
            std::vector<double> zs(n);
            for (std::size_t i = 0; i < n; ++i) zs[i] = pts_[nb[i].index].z;
            std::sort(zs.begin(), zs.end());
            out_val = (metric == DataMetric::ZMedian)
                          ? median_sorted(zs)
                          : (percentile_sorted(zs, 0.75) - percentile_sorted(zs, 0.25));
            break;
        }
        case DataMetric::ZVariance:
        case DataMetric::ZStdDev:
        case DataMetric::ZSkewness:
        case DataMetric::ZKurtosis:
        case DataMetric::ZCv: {
            double s = 0.0;
            for (std::size_t i = 0; i < n; ++i) s += pts_[nb[i].index].z;
            const double mean = s / dn;
            double m2 = 0.0, m3 = 0.0, m4 = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const double d = pts_[nb[i].index].z - mean;
                const double d2 = d * d;
                m2 += d2;
                if (metric == DataMetric::ZSkewness) m3 += d2 * d;
                if (metric == DataMetric::ZKurtosis) m4 += d2 * d2;
            }
            const double var = m2 / dn;
            const double sd = std::sqrt(var);
            if (metric == DataMetric::ZVariance) out_val = var;
            else if (metric == DataMetric::ZStdDev) out_val = sd;
            else if (metric == DataMetric::ZSkewness)
                out_val = (sd > 0.0) ? (m3 / dn) / (sd * sd * sd) : gs::core::kNoDataValue;
            else if (metric == DataMetric::ZKurtosis)
                out_val = (sd > 0.0) ? (m4 / dn) / (var * var) : gs::core::kNoDataValue;
            else
                out_val = (mean != 0.0) ? (sd / mean) : gs::core::kNoDataValue;
            break;
        }
        case DataMetric::NearestDistance: {
            double dmin = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < n; ++i) {
                const PipelinePoint& p = pts_[nb[i].index];
                dmin = std::min(dmin, std::hypot(p.x - query.x, p.y - query.y));
            }
            out_val = dmin;
            break;
        }
        case DataMetric::MeanDistance: {
            double sd = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const PipelinePoint& p = pts_[nb[i].index];
                sd += std::hypot(p.x - query.x, p.y - query.y);
            }
            out_val = sd / dn;
            break;
        }
        case DataMetric::Density: {
            double area = 0.0;
            const double r1 = cfg_.search_radius;
            const double rho = cfg_.anisotropy.ratio >= 1.0 ? cfg_.anisotropy.ratio : 1.0;
            if (r1 > 0.0) {
                const double r2 = cfg_.radius_minor > 0.0 ? cfg_.radius_minor : (r1 / rho);
                area = kPi * r1 * r2;
            } else if (rho > 1.0) {
                double d_aniso_max2 = 0.0;
                for (const GridNeighbor& g : nb) d_aniso_max2 = std::max(d_aniso_max2, g.d2);
                area = kPi * d_aniso_max2 / rho;
            } else {
                double dmax = 0.0;
                for (std::size_t i = 0; i < n; ++i) {
                    const PipelinePoint& p = pts_[nb[i].index];
                    dmax = std::max(dmax, std::hypot(p.x - query.x, p.y - query.y));
                }
                area = kPi * dmax * dmax;
            }
            out_val = (area > 0.0) ? (dn / area) : dn;
            break;
        }
        case DataMetric::Offset: {
            double sx = 0.0, sy = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                sx += pts_[nb[i].index].x;
                sy += pts_[nb[i].index].y;
            }
            out_val = std::hypot(sx / dn - query.x, sy / dn - query.y);
            break;
        }
        case DataMetric::PlaneSlope:
        case DataMetric::PlaneAspect:
        case DataMetric::PlaneResidualRms: {
            std::vector<double> dx(n), dy(n), z(n);
            for (std::size_t i = 0; i < n; ++i) {
                const PipelinePoint& p = pts_[nb[i].index];
                dx[i] = p.x - query.x;
                dy[i] = p.y - query.y;
                z[i] = p.z;
            }
            double a = 0.0, b = 0.0, c = 0.0;
            if (fit_local_plane(dx, dy, z, a, b, c)) {
                if (metric == DataMetric::PlaneSlope) {
                    out_val = std::atan(std::sqrt(a * a + b * b));
                } else if (metric == DataMetric::PlaneAspect) {
                    out_val = std::atan2(-a, -b);
                } else {
                    double sse = 0.0;
                    for (std::size_t i = 0; i < n; ++i) {
                        const double r = z[i] - (a * dx[i] + b * dy[i] + c);
                        sse += r * r;
                    }
                    out_val = std::sqrt(sse / dn);
                }
            }
            break;
        }
    }
    return finite_value(out_val) ? out_val : gs::core::kNoDataValue;
}

Result<DataMetricsResult> DataMetricsEvaluator::evaluate(Point2D query) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "DataMetricsEvaluator is not initialised");
    }
    return evaluate_node(query);
}

Result<std::vector<Grid2D>> DataMetricsEvaluator::grid_all(const GridGeometry& geom,
                                                           JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "DataMetricsEvaluator is not initialised");
    }
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Data Metrics: invalid grid geometry");
    }
    const auto node_count = geom.checked_node_count();
    if (!node_count) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    "Data Metrics: grid node count overflows");
    }

    std::vector<Grid2D> out(kDataMetricCount);
    for (Grid2D& g : out) {
        g.geom = geom;
        g.z.assign(static_cast<std::size_t>(*node_count), gs::core::kNoDataValue);
    }

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        rows, cols, job, "data_metrics",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t base =
                    static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    const DataMetricsResult res = evaluate_node(Point2D{x, y});
                    for (std::size_t k = 0; k < kDataMetricCount; ++k) {
                        out[k].z[base + static_cast<std::size_t>(c)] = res.values[k];
                    }
                }
            }
        });
    if (!run_res) return run_res.error();

    for (Grid2D& g : out) g.recompute_extents();
    return out;
}

Result<Grid2D> DataMetricsEvaluator::grid(DataMetric metric, const GridGeometry& geom,
                                          JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "DataMetricsEvaluator is not initialised");
    }
    const std::size_t k = static_cast<std::size_t>(metric);
    if (k >= kDataMetricCount) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Data Metrics: unknown metric");
    }
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Data Metrics: invalid grid geometry");
    }
    const auto node_count = geom.checked_node_count();
    if (!node_count) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    "Data Metrics: grid node count overflows");
    }

    Grid2D out;
    out.geom = geom;
    out.z.assign(static_cast<std::size_t>(*node_count), gs::core::kNoDataValue);

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        rows, cols, job, "data_metrics",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t base =
                    static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    out.z[base + static_cast<std::size_t>(c)] =
                        evaluate_single_metric(Point2D{x, y}, metric);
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
Result<DataMetricsResult> compute_data_metrics(std::span<const PipelinePoint> samples,
                                               Point2D query, const DataMetricsConfig& cfg) {
    auto ev = DataMetricsEvaluator::create(samples, cfg);
    if (!ev) return ev.error();
    return ev->evaluate(query);
}

Result<Grid2D> grid_data_metric(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                                DataMetric metric, const DataMetricsConfig& cfg,
                                JobContext& job) {
    auto ev = DataMetricsEvaluator::create(samples, cfg);
    if (!ev) return ev.error();
    return ev->grid(metric, geom, &job);
}

Result<Grid2D> grid_data_metric(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                                DataMetric metric, const DataMetricsConfig& cfg) {
    auto ev = DataMetricsEvaluator::create(samples, cfg);
    if (!ev) return ev.error();
    return ev->grid(metric, geom, nullptr);
}

Result<std::vector<Grid2D>> grid_all_data_metrics(std::span<const PipelinePoint> samples,
                                                  const GridGeometry& geom,
                                                  const DataMetricsConfig& cfg, JobContext& job) {
    auto ev = DataMetricsEvaluator::create(samples, cfg);
    if (!ev) return ev.error();
    return ev->grid_all(geom, &job);
}

} // namespace gs::gridding
