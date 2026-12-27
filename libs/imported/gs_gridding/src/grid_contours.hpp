#pragma once
// =============================================================================
//  gs_gridding/grid_contours.hpp -- Task T-046: Grid from Contours
//  (Koshel algorithm)
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §3.5 ("Grid from Contours
//  (Koshel Algorithm)"), Docs/02_ARCHITECTURE_AND_CONTRACTS.md (gs_gridding).
//
//  Model
//    Input is a set of contour polylines, each carrying a level Z value. Open
//    polylines are auto-closed (last vertex joined back to the first) when
//    `auto_close_open_contours` is true (default), so every contour acts as a
//    closed curve for ray-enclosure tests.
//
//    For each grid node q, `ray_count` radial rays (even, >= 4; default 32) are
//    cast as `ray_count / 2` full lines through q. Along each ray direction we
//    collect the contour-segment intersections sorted by distance and stop at
//    the first fault crossing (ConstraintLine with is_fault == true), so faults
//    act as barriers that hide contours behind them.
//
//    For a ray line (+u, -u):
//      * nearest crossing on each side with different levels z1 (distance d1)
//        and z2 (distance d2)  =>  linear interpolation by ray distance:
//              z = (z1 * d2 + z2 * d1) / (d1 + d2)
//      * crossings on one side only (node outside the contour envelope), with
//        a second crossing farther out on that ray => linear extrapolation from
//        the two crossings, the extrapolated offset scaled by
//        `extrapolation_factor` (0 => flat at the contour level):
//              m = (z2 - z1) / (t2 - t1),  z = z1 - factor * m * t1
//      * nearest crossing on BOTH sides at the SAME level (node inside a closed
//        inner contour) => smooth quadratic peak/basin extrapolation scaled by
//        `extrapolation_factor` (0 => flat plateau at the contour level):
//              z = z1 + factor * s * (m * d + 0.5 * (m / L) * d^2)
//        where d = min(d1, d2) is the distance to the nearest contour, m and L
//        are the slope and spacing of the adjacent outer contour (taken from
//        the first distinct-level crossing farther out), and s = +1 for a peak
//        (level drops outward) or -1 for a basin (level rises outward).
//
//    The node value is the arithmetic mean of all line estimates. For a linear
//    field every line reproduces the exact value, so the mean is exact. When a
//    line yields no crossing at all, the node falls back to the Z of the
//    nearest contour point; with empty input the configuration is rejected.
//
//  Grid convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
//  Results are fully deterministic and independent of thread count.
// =============================================================================

#include "pipeline_core.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace gs::gridding {

using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Input contour
// -----------------------------------------------------------------------------
struct ContourLine {
    std::vector<Point2D> vertices;   // polyline; auto-closed when open
    double z{0.0};                   // contour level (finite, not NoData)
};

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
struct ContourGridConfig {
    double extrapolation_factor{1.0};     // >= 0, finite; 0 => flat plateau outside/inside
    int ray_count{32};                    // even, >= 4 (typical 16 or 32)
    bool auto_close_open_contours{true};  // join last vertex back to first
    std::vector<ConstraintLine> faults{}; // is_fault lines block rays; others ignored
    std::string crs_wkt;                  // optional CRS copied onto the grid
};

// Validates extrapolation_factor / ray_count and the contour inputs (non-empty,
// finite vertices, at least one vertex pair, finite non-NoData levels).
[[nodiscard]] Result<void> validate_contour_grid_config(
    std::span<const ContourLine> contours, const ContourGridConfig& cfg);

// Number of open contours that will be auto-closed under `cfg` (0 when the
// contours are already closed or auto-closing is disabled).
[[nodiscard]] std::size_t count_auto_closed_contours(
    std::span<const ContourLine> contours, const ContourGridConfig& cfg) noexcept;

// -----------------------------------------------------------------------------
//  Contour gridder
// -----------------------------------------------------------------------------
class ContourGridder {
public:
    ContourGridder() = default;

    [[nodiscard]] static Result<ContourGridder>
    create(std::span<const ContourLine> contours, const ContourGridConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] std::size_t segment_count() const noexcept { return segments_.size(); }
    [[nodiscard]] std::size_t closed_contour_count() const noexcept { return closed_count_; }
    [[nodiscard]] const ContourGridConfig& config() const noexcept { return cfg_; }

    // Evaluates Z at one query point. Returns kNoDataValue for non-finite
    // coordinates; errors only when not ready.
    [[nodiscard]] Result<double> evaluate(Point2D query) const;

    // Batch evaluation. Cancellation is checked every 256 queries; progress is
    // reported as "grid_from_contours".
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> queries, JobContext* job = nullptr) const;

    // Rasterizes on `geom`; node (r, c) is evaluated at (x_at(c), y_at(r)).
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext* job = nullptr) const;

private:
    struct Segment {
        Point2D a{};
        Point2D b{};
        double z{0.0};
        uint64_t contour_index{0};
    };
    struct Hit {
        double t{0.0};
        double z{0.0};
    };

    void collect_hits(Point2D q, double ux, double uy, std::vector<Hit>& hits) const;
    double nearest_fault_distance(Point2D q, double ux, double uy) const noexcept;
    double nearest_contour_z(Point2D q) const noexcept;
    double evaluate_node(Point2D q) const noexcept;

    ContourGridConfig cfg_{};
    std::vector<Segment> segments_;
    std::vector<ConstraintLine> fault_lines_;
    std::size_t closed_count_{0};
    double scale_{1.0};
    bool ready_{false};
};

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
[[nodiscard]] Result<double>
contour_interpolate_point(std::span<const ContourLine> contours, Point2D query,
                          const ContourGridConfig& cfg);

[[nodiscard]] Result<Grid2D>
grid_from_contours(std::span<const ContourLine> contours, const GridGeometry& geom,
                   const ContourGridConfig& cfg, JobContext* job = nullptr);

[[nodiscard]] Result<Grid2D>
grid_from_contours(std::span<const ContourLine> contours, const GridGeometry& geom,
                   const ContourGridConfig& cfg, JobContext& job);

} // namespace gs::gridding
