#pragma once
// =============================================================================
//  gs_gridding/src/grid_metrics.hpp -- Task T-045:
//    Data Metrics -- exact 20-neighbourhood statistics (Doc 03 §3.5)
//
//  Spec reference: docs/03_MATHEMATICAL_SPEC.md §3.5
//    "Moving Average & Data Metrics: Arithmetic mean or exact 20 neighborhood
//     statistics (Z order/moment/other, distance/density/offset, local OLS
//     plane slope arctan(sqrt(A^2+B^2)) and aspect atan2(-A, -B))."
//
//  For every grid node the neighbourhood is the set of valid, fault-unblocked
//  samples inside the anisotropic search ellipse (Doc 03 §1 working space,
//  semi-axes R1 = search_radius, R2 = radius_minor, R2 = R1 when 0);
//  search_radius == 0 selects all valid samples. Breakline Z superseding is
//  applied to the samples first (highest priority wins, later wins ties),
//  exactly as in the other gridders.
//
//  The 20 statistics (enum order):
//    Z order    : ZMin, ZMax, ZRange, ZMedian, ZIqr
//    Z moments  : ZMean, ZVariance, ZStdDev, ZSkewness, ZKurtosis, ZCv
//    Z other    : ZCount, ZSum
//    dist/dens. : NearestDistance, MeanDistance, Density, Offset
//    plane fit  : PlaneSlope, PlaneAspect, PlaneResidualRms
//
//  Definitions (n = neighbour count, z_1..z_n):
//    ZMin/ZMax        : min / max of z.
//    ZRange           : ZMax - ZMin.
//    ZMedian          : middle value of the sorted z (n even: mean of the two
//                       middle values).
//    ZIqr             : Q3 - Q1 with linear-interpolation percentiles
//                       (position h = (n - 1) * p, p = 0.25 / 0.75).
//    ZMean            : sum(z) / n.
//    ZVariance        : population variance sum((z - mean)^2) / n.
//    ZStdDev          : sqrt(ZVariance).
//    ZSkewness        : m3 / sigma^3, m3 = sum((z - mean)^3) / n
//                       (NoData when sigma == 0).
//    ZKurtosis        : m4 / sigma^4, m4 = sum((z - mean)^4) / n, non-excess
//                       (NoData when sigma == 0).
//    ZCv              : sigma / mean (NoData when mean == 0).
//    ZCount           : n (as a double).
//    ZSum             : sum(z).
//    NearestDistance  : min Euclidean distance from the query to a neighbour
//                       (Euclidean, not anisotropic).
//    MeanDistance     : mean Euclidean distance from the query to neighbours.
//    Density          : n / search area. Search area is pi * R1 * R2 when
//                       R1 > 0; when the radius is unlimited it is
//                       pi * dmax^2 with dmax the largest Euclidean neighbour
//                       distance (count when dmax == 0).
//    Offset           : Euclidean distance from the query to the unweighted
//                       centroid of the neighbours.
//    Plane fit        : ordinary least squares plane
//                         Z(x, y) = A * (x - qx) + B * (y - qy) + C
//                       over the neighbourhood (query at the origin).
//    PlaneSlope       : arctan(sqrt(A^2 + B^2))           [radians, Doc 03 §3.5]
//    PlaneAspect      : atan2(-A, -B)                     [radians, Doc 03 §3.5]
//    PlaneResidualRms : sqrt(sum((z - fitted)^2) / n).
//    A plane fit needs n >= 3 non-collinear neighbours; otherwise PlaneSlope,
//    PlaneAspect and PlaneResidualRms are NoData (kNoDataValue, 1.70141e+038).
//    Any statistic that is undefined for the neighbourhood (empty set,
//    sigma == 0 moments, degenerate plane) is NoData.
//
//  Coordinate convention follows gs::core::GridGeometry: row 0 = ymin,
//  col 0 = xmin, node (r, c) at (x_at(c), y_at(r)).
// =============================================================================

#include "grid_nn_ma_poly.hpp"
#include "pipeline_core.hpp"
#include "variogram_exp.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  The 20 Data Metrics
// -----------------------------------------------------------------------------
enum class DataMetric : uint8_t {
    ZMin = 0,
    ZMax,
    ZRange,
    ZMedian,
    ZIqr,
    ZMean,
    ZVariance,
    ZStdDev,
    ZSkewness,
    ZKurtosis,
    ZCv,
    ZCount,
    ZSum,
    NearestDistance,
    MeanDistance,
    Density,
    Offset,
    PlaneSlope,
    PlaneAspect,
    PlaneResidualRms,
};

inline constexpr std::size_t kDataMetricCount = 20;

[[nodiscard]] constexpr std::string_view data_metric_name(DataMetric m) noexcept {
    switch (m) {
        case DataMetric::ZMin:             return "ZMin";
        case DataMetric::ZMax:             return "ZMax";
        case DataMetric::ZRange:           return "ZRange";
        case DataMetric::ZMedian:          return "ZMedian";
        case DataMetric::ZIqr:             return "ZIqr";
        case DataMetric::ZMean:            return "ZMean";
        case DataMetric::ZVariance:        return "ZVariance";
        case DataMetric::ZStdDev:          return "ZStdDev";
        case DataMetric::ZSkewness:        return "ZSkewness";
        case DataMetric::ZKurtosis:        return "ZKurtosis";
        case DataMetric::ZCv:              return "ZCv";
        case DataMetric::ZCount:           return "ZCount";
        case DataMetric::ZSum:             return "ZSum";
        case DataMetric::NearestDistance:  return "NearestDistance";
        case DataMetric::MeanDistance:     return "MeanDistance";
        case DataMetric::Density:          return "Density";
        case DataMetric::Offset:           return "Offset";
        case DataMetric::PlaneSlope:       return "PlaneSlope";
        case DataMetric::PlaneAspect:      return "PlaneAspect";
        case DataMetric::PlaneResidualRms: return "PlaneResidualRms";
    }
    return "Unknown";
}

// Case-insensitive exact-name lookup; returns false when the name is unknown.
[[nodiscard]] bool parse_data_metric(std::string_view name, DataMetric& out) noexcept;

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
struct DataMetricsConfig {
    Anisotropy anisotropy{};
    double search_radius{0.0};     // R1 > 0 ellipse major radius; 0 == unlimited
    double radius_minor{0.0};      // R2; 0 => R2 = R1
    std::size_t max_neighbors{0};  // > 0: use only the k nearest; 0 == all
    std::vector<ConstraintLine> constraints{};
    double breakline_tolerance{0.0};
    bool apply_breakline_supersede{true};
};

[[nodiscard]] Result<void> validate_data_metrics_config(const DataMetricsConfig& cfg);

// -----------------------------------------------------------------------------
//  Result of the 20 statistics at one location
// -----------------------------------------------------------------------------
struct DataMetricsResult {
    std::array<double, kDataMetricCount> values{};  // enum order, NoData if undefined
    std::size_t neighbor_count{0};

    [[nodiscard]] double operator[](DataMetric m) const noexcept {
        return values[static_cast<std::size_t>(m)];
    }
};

// -----------------------------------------------------------------------------
//  Evaluator
// -----------------------------------------------------------------------------
class DataMetricsEvaluator {
public:
    DataMetricsEvaluator() = default;

    [[nodiscard]] static Result<DataMetricsEvaluator>
    create(std::span<const PipelinePoint> samples, const DataMetricsConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] std::size_t sample_count() const noexcept { return pts_.size(); }
    [[nodiscard]] const std::vector<PipelinePoint>& samples() const noexcept { return pts_; }
    [[nodiscard]] const DataMetricsConfig& config() const noexcept { return cfg_; }

    // All 20 statistics at one query. Never fails when ready; an empty
    // neighbourhood yields neighbor_count == 0 and all-NoData values.
    [[nodiscard]] Result<DataMetricsResult> evaluate(Point2D query) const;

    // All 20 statistics at every node of `geom`, in enum order (grid k holds
    // metric k).
    [[nodiscard]] Result<std::vector<Grid2D>>
    grid_all(const GridGeometry& geom, JobContext* job = nullptr) const;

    // One statistic rasterized on `geom`.
    [[nodiscard]] Result<Grid2D>
    grid(DataMetric metric, const GridGeometry& geom, JobContext* job = nullptr) const;

private:
    DataMetricsResult evaluate_node(Point2D query) const noexcept;
    double evaluate_single_metric(Point2D query, DataMetric metric) const noexcept;

    DataMetricsConfig cfg_{};
    std::vector<PipelinePoint> pts_;
    std::vector<ConstraintLine> faults_;
    SpatialIndex2D index_;
    bool ready_{false};
};

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
[[nodiscard]] Result<DataMetricsResult>
compute_data_metrics(std::span<const PipelinePoint> samples, Point2D query,
                     const DataMetricsConfig& cfg);

[[nodiscard]] Result<Grid2D>
grid_data_metric(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                 DataMetric metric, const DataMetricsConfig& cfg, JobContext& job);

[[nodiscard]] Result<Grid2D>
grid_data_metric(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                 DataMetric metric, const DataMetricsConfig& cfg);

[[nodiscard]] Result<std::vector<Grid2D>>
grid_all_data_metrics(std::span<const PipelinePoint> samples, const GridGeometry& geom,
                      const DataMetricsConfig& cfg, JobContext& job);

} // namespace gs::gridding
