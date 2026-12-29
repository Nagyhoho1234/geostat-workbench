#pragma once
// =============================================================================
//  gs/gridding/src/pipeline_core.hpp — Shared gridding pipeline core (T-033)
//
//  Implements the stages every interpolator in gs_gridding builds on:
//    1. Preprocess   : finite/bbox filtering, duplicate removal, optional
//                      log10 Z transform and Z clamping.
//    2. Search       : KD-tree with AABB node bounds supporting an anisotropic
//                      rotated-ellipse query split into 1..32 sectors
//                      (weighted angular sectors in the ellipse frame).
//    3. Visibility   : fault/breakline visibility graph. Faults are barriers
//                      that block any edge crossing them; breaklines are
//                      traversable and carry Z values that supersede nearby
//                      sample values (highest priority wins, later wins ties).
//    4. Masking      : convex-hull, alpha-shape (Delaunay circumradius) and
//                      polygon masks rasterized onto a GridGeometry.
//
//  Coordinate convention for grids follows gs::core::Grid2D:
//    row 0 = ymin, col 0 = xmin.
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/scheduler.hpp>
#include <gs/core/types.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstddef>

namespace gs::gridding {

using gs::core::BBox2D;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Sample point
// -----------------------------------------------------------------------------
struct PipelinePoint {
    double x{0.0};
    double y{0.0};
    double z{0.0};
};

// -----------------------------------------------------------------------------
//  1. Preprocess
// -----------------------------------------------------------------------------
struct PreprocessConfig {
    bool remove_nonfinite{true};       // drop NaN/Inf x, y or z
    bool remove_duplicates{true};      // drop points closer than duplicate_tolerance
    double duplicate_tolerance{1e-9};  // >= 0; 0 == exact bitwise match
    bool clip_to_bounds{false};        // drop points outside `bounds`
    BBox2D bounds{0.0, 0.0, 0.0, 0.0};
    bool apply_log10{false};           // out z = log10(z); requires z > 0
    bool clamp_z{false};               // clamp out z into [z_clamp_min, z_clamp_max]
    double z_clamp_min{0.0};
    double z_clamp_max{0.0};
};

// GW-ADAPT (Gridding Studio ebaaf2b, not exposed by the Workbench services)
// Duplicate-data policy applied before gridding (GriddingOptions::duplicates).
// Two samples are duplicates when |dx| <= x_tolerance and |dy| <= y_tolerance
// (each sample is compared with the first sample of an existing group).
//   KeepAll:   no change (default; kriging, natural neighbour, triangulation
//              and Shepard still merge exact duplicates first-wins themselves).
//   DeleteAll: drop every sample of a duplicate group (Surfer "None").
//   First / Last: keep the first / last sample of a group in input order.
//   Average:   one sample at the centroid of the group with the mean Z.
enum class DuplicatePolicy : uint8_t {
    KeepAll = 0,
    DeleteAll = 1,
    First = 2,
    Last = 3,
    Average = 4,
};

struct DuplicateConfig {
    DuplicatePolicy policy{DuplicatePolicy::KeepAll};
    double x_tolerance{0.0};  // >= 0
    double y_tolerance{0.0};  // >= 0
};

// Applies `cfg` and returns the surviving samples (input order of each group's
// first sample). Non-finite tolerances are treated as 0.
[[nodiscard]] std::vector<PipelinePoint>
apply_duplicate_policy(std::span<const PipelinePoint> pts, const DuplicateConfig& cfg);

struct PreprocessStats {
    size_t input_count{0};
    size_t output_count{0};
    size_t dropped_nonfinite{0};
    size_t dropped_duplicates{0};
    size_t dropped_outside{0};
    size_t clamped_count{0};
    double z_input_min{0.0};
    double z_input_max{0.0};
    double z_output_min{0.0};
    double z_output_max{0.0};
};

// Clears `out` (unless it aliases `in` in which case it is overwritten) and
// appends the surviving processed points. `cfg.bounds` must satisfy
// xmax >= xmin and ymax >= ymin when clip_to_bounds is enabled.
[[nodiscard]] Result<PreprocessStats> preprocess_points(std::span<const PipelinePoint> in,
                                                        const PreprocessConfig& cfg,
                                                        std::vector<PipelinePoint>& out);

// log10 Z transform / inverse. Errors with InvalidArgument when any z <= 0
// (or non-finite) and leaves `pts` untouched in that case.
[[nodiscard]] Result<void> apply_log10_z(std::vector<PipelinePoint>& pts);
[[nodiscard]] Result<void> apply_inverse_log10_z(std::vector<PipelinePoint>& pts);

// Clamps every finite z into [lo, hi]. lo must be <= hi. NoData grid nodes are
// skipped by the grid overload. `clamped_count` (optional) receives the number
// of values that changed.
[[nodiscard]] Result<size_t> clamp_z_points(std::span<PipelinePoint> pts, double lo, double hi);
[[nodiscard]] Result<size_t> clamp_z_grid(Grid2D& grid, double lo, double hi);

// -----------------------------------------------------------------------------
//  2. Anisotropic rotated-ellipse sector search
// -----------------------------------------------------------------------------
// GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
// Surfer's search boundary (opt-in per method, "surfer_search_boundary"):
// Surfer scales the ellipse-frame offsets by the reciprocal radii rounded to
// single precision and keeps a datum when u^2 + v^2 <= 1. It only matters for
// data (numerically) on the ellipse: with R = 20 (1/R rounds up in float) such
// data are excluded, with R = 4 (1/R exact) they are included. Reproduces
// Surfer 30.1 moving average / data metrics on the Franke (R = 20) and
// synthetic (R = 4) fixtures. The default rule keeps data with d <= R.
[[nodiscard]] inline double surfer_inverse_radius(double r) noexcept {
    return static_cast<double>(static_cast<float>(1.0 / r));
}
// True when the ellipse-frame offset (lx along the major axis, ly across) is
// outside the Surfer boundary of semi-axes (r1, r2).
[[nodiscard]] inline bool outside_surfer_boundary(double lx, double ly, double r1,
                                                  double r2) noexcept {
    const double u = lx * surfer_inverse_radius(r1);
    const double v = ly * surfer_inverse_radius(r2);
    return u * u + v * v > 1.0;
}
// Candidate radius factor that is a safe superset of the Surfer boundary.
inline constexpr double kSurferBoundarySlack = 1.0 + 1e-6;

struct EllipseSectorQuery {
    Point2D center{0.0, 0.0};
    double semi_major{1.0};          // a > 0  (along local x axis)
    double semi_minor{1.0};          // 0 < b <= a
    double rotation_rad{0.0};        // CCW rotation of the ellipse major axis
    int sectors{1};                  // 1..32 angular sectors (equal-area in the ellipse frame)
    size_t max_neighbors{16};        // total cap, must be > 0
    size_t max_per_sector{0};        // 0 == unlimited
    double max_normalized_distance{1.0};  // > 0; 1.0 == on the ellipse
    bool include_center{false};      // include a point at exactly the center (nd == 0)
    // true: Surfer's boundary rule (outside_surfer_boundary on the semi-axes
    // scaled by max_normalized_distance) decides about hits instead of
    // nd <= max_normalized_distance.
    // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
    bool surfer_boundary{false};
};

struct NeighborHit {
    size_t index{0};                   // index into the source point array
    int sector{0};                     // 0 .. sectors-1
    double normalized_distance{0.0};   // sqrt((lx/a)^2 + (ly/b)^2); 0 at center, 1 on ellipse
    double local_x{0.0};               // rotated ellipse-frame coordinates
    double local_y{0.0};
};

// Rotation of the ellipse frame: local = R(-rotation) * (p - center).
[[nodiscard]] inline Point2D to_ellipse_local(Point2D p, Point2D center,
                                             double rotation_rad) noexcept {
    const double dx = p.x - center.x;
    const double dy = p.y - center.y;
    const double c = std::cos(rotation_rad);
    const double s = std::sin(rotation_rad);
    return Point2D{c * dx + s * dy, -s * dx + c * dy};
}

// Sector index in [0, sectors-1] of an ellipse-frame point (lx, ly) scaled by
// the semi-axes: angle = atan2(ly / b, lx / a), mapped onto 2*pi.
[[nodiscard]] int ellipse_sector_of(double local_x, double local_y,
                                    double semi_major, double semi_minor,
                                    int sectors) noexcept;

// Shared check of a (min_neighbors, max_neighbors) pair for every method with a
// neighbour-count search (kriging, indicator kriging, moving average).
// max_neighbors == 0 means "no cap" and is always accepted. An explicit cap
// below min_neighbors can never be satisfied — every node would be NoData — so
// it is rejected with InvalidArgument:
//   "<method>: max_neighbors (4) is smaller than min_neighbors (8)"
// (`method` is omitted from the message when empty). UI / CLI front ends can
// call this before starting a job to report the conflict next to the inputs.
[[nodiscard]] Result<void> validate_neighbor_limits(std::size_t min_neighbors,
                                                    std::size_t max_neighbors,
                                                    std::string_view method = {});

// KD-tree with axis-aligned bounding boxes. Supports anisotropic rotated-ellipse
// range queries with sector caps.
class SpatialIndex2D {
public:
    SpatialIndex2D() = default;

    // `points` must outlive the returned index? No — coordinates are copied.
    [[nodiscard]] static Result<SpatialIndex2D> build(std::span<const PipelinePoint> points);

    [[nodiscard]] size_t size() const noexcept { return points_.size(); }
    [[nodiscard]] bool empty() const noexcept { return points_.empty(); }

    // Tie-break of equally distant points in query() / query_filtered() /
    // query_knn_aniso(): false (default) prefers the smaller input index;
    // true prefers the smaller x, then the smaller y, then the smaller index
    // (Surfer-compatible). Returned indices stay input indices.
    // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
    void set_xy_tie_break(bool on);
    [[nodiscard]] bool xy_tie_break() const noexcept { return !tie_rank_.empty(); }

    [[nodiscard]] Result<std::vector<NeighborHit>> query(const EllipseSectorQuery& q) const;

    // Like query(), but applies `accept(hit)` BEFORE enforcing per-sector and
    // total neighbor caps so blocked candidates (e.g. behind faults) do not
    // consume sector slots.
    [[nodiscard]] Result<std::vector<NeighborHit>> query_filtered(
        const EllipseSectorQuery& q,
        const std::function<bool(const NeighborHit&)>& accept) const;

    [[nodiscard]] Result<std::vector<size_t>> query_radius(Point2D center, double radius) const;

    // Fast branch-and-bound k-nearest-neighbor search in the anisotropic metric:
    //   u = cos(rotation_rad) * dx + sin(rotation_rad) * dy
    //   v = ratio * (-sin(rotation_rad) * dx + cos(rotation_rad) * dy)
    //   d = hypot(u, v)
    // When max_distance > 0, only points with d <= max_distance are returned.
    // Returns pairs of (anisotropic_distance, index) sorted by (dist, index).
    [[nodiscard]] std::vector<std::pair<double, size_t>> query_knn_aniso(
        Point2D center, size_t k, double rotation_rad = 0.0, double ratio = 1.0,
        double max_distance = 0.0) const;

    // Hits of `q` sorted by normalized distance and index.
    [[nodiscard]] Result<std::vector<NeighborHit>> query_impl(const EllipseSectorQuery& q) const;

private:
    struct Node {
        double xmin{0.0}, xmax{0.0}, ymin{0.0}, ymax{0.0};
        size_t begin{0}, end{0};   // range in points_ for leaf nodes
        int left{-1}, right{-1};   // -1 for leaves
    };

    int build_node(size_t begin, size_t end, int depth);
    void collect(int node, Point2D center, double a, double b, double c_rot, double s_rot,
                 double dmax, double box_xmin, double box_xmax,
                 double box_ymin, double box_ymax,
                 std::vector<NeighborHit>& hits) const;
    Result<std::vector<NeighborHit>> finish_query(
        const EllipseSectorQuery& q,
        std::vector<NeighborHit>& raw,
        const std::function<bool(const NeighborHit&)>& accept) const;

    std::vector<PipelinePoint> points_;
    std::vector<size_t> perm_;   // node ranges index into this permutation
    // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
    std::vector<size_t> tie_rank_;  // empty: tie-break by index; else rank by (x, y, index)
    [[nodiscard]] size_t tie_key(size_t i) const noexcept {
        return tie_rank_.empty() ? i : tie_rank_[i];
    }
    std::vector<Node> nodes_;
    int root_{-1};
};

// -----------------------------------------------------------------------------
//  3. Fault / breakline visibility graph and breakline superseding
// -----------------------------------------------------------------------------
struct ConstraintLine {
    std::vector<Point2D> vertices;
    bool closed{false};
    bool is_fault{true};          // fault == barrier; false == breakline (traversable)
    int priority{0};              // higher priority supersedes lower (later wins ties)
    std::optional<double> z;      // Z value for breaklines (faults ignore z)
};

// Proper segment intersection (crossing or collinear overlap).
[[nodiscard]] bool segments_intersect(Point2D a, Point2D b, Point2D c, Point2D d) noexcept;

// Distance from p to the polyline (minimum over segments).
[[nodiscard]] double distance_to_polyline(Point2D p, const ConstraintLine& line) noexcept;

// True when the open segment (p0, p1) crosses any fault barrier (ConstraintLine
// with is_fault == true). Samples lying exactly on a fault are not treated as
// crossing it. Breaklines never block visibility.
[[nodiscard]] bool crossed_by_fault(Point2D p0, Point2D p1,
                                    std::span<const ConstraintLine> constraints) noexcept;

struct VisibilityGraph {
    std::vector<std::vector<size_t>> adj;   // sorted, no self edges, symmetric

    [[nodiscard]] size_t size() const noexcept { return adj.size(); }

    // True when i and j are joined by a visible edge (or i == j).
    [[nodiscard]] bool visible(size_t i, size_t j) const noexcept;
};

// Builds a symmetric visibility graph over `points`: an edge (i, j) exists when
// max_edge_length == 0 (infinite) or the Euclidean distance is <= max_edge_length,
// and the segment between them is not blocked by any fault.
[[nodiscard]] Result<VisibilityGraph> build_visibility_graph(
    std::span<const PipelinePoint> points,
    std::span<const ConstraintLine> constraints,
    double max_edge_length = 0.0);

struct BreaklineHit {
    double z{0.0};
    int priority{0};
    size_t line_index{0};
    double distance{0.0};
};

// Highest-priority Z-bearing breakline (is_fault == false, z set) within
// `tolerance` of `p`. On equal priority the later line supersedes the earlier.
[[nodiscard]] std::optional<BreaklineHit> nearest_breakline_z(
    Point2D p,
    std::span<const ConstraintLine> constraints,
    double tolerance);

// Breakline superseding: every point within `tolerance` of a Z-bearing
// breakline has its Z replaced by the breakline Z (highest priority wins, later
// wins ties). Returns the number of points whose Z was changed.
[[nodiscard]] size_t supersede_points_by_breaklines(
    std::span<PipelinePoint> points,
    std::span<const ConstraintLine> constraints,
    double tolerance,
    double* max_vertical_change = nullptr);

// -----------------------------------------------------------------------------
//  4. Convex hull / alpha shape / polygon mask
// -----------------------------------------------------------------------------
enum class MaskMode : uint8_t { None, ConvexHull, AlphaShape, Polygon };

struct MaskConfig {
    MaskMode mode{MaskMode::None};
    double alpha{0.0};                            // AlphaShape: circumradius threshold > 0
    std::vector<std::vector<Point2D>> polygons;   // Polygon: inside any of these
    bool include_boundary{true};                  // boundary counts as inside
};

// Andrew monotone chain convex hull, CCW, starting at the lexicographically
// smallest point. Degenerate input (< 3 non-collinear points) returns fewer
// than 3 vertices.
[[nodiscard]] std::vector<Point2D> convex_hull(std::span<const Point2D> points);

// Point-in-polygon (even-odd). `include_boundary` treats points on an edge as
// inside.
[[nodiscard]] bool point_in_polygon(Point2D p, std::span<const Point2D> polygon,
                                    bool include_boundary = true) noexcept;

// Point-in-convex-polygon using consistent sign tests (CCW or CW input).
[[nodiscard]] bool point_in_convex_polygon(Point2D p, std::span<const Point2D> polygon,
                                           bool include_boundary = true) noexcept;

// Samples inside an alpha shape defined by the Delaunay triangulation of
// `points` (triangles with circumradius <= alpha). Degenerate input yields an
// empty mask.
[[nodiscard]] std::vector<uint8_t> alpha_shape_mask(const GridGeometry& geom,
                                                    std::span<const Point2D> points,
                                                    double alpha);

// Rasterizes the mask (1 = inside / keep, 0 = outside / blank) for `geom`.
// Node order is row-major (row 0 = ymin). Requires a structurally valid geom.
[[nodiscard]] Result<std::vector<uint8_t>> build_mask(const GridGeometry& geom,
                                                      std::span<const Point2D> points,
                                                      const MaskConfig& cfg);

// Blanks every node whose mask entry is 0 and refreshes grid extents.
[[nodiscard]] Result<void> apply_mask(Grid2D& grid, std::span<const uint8_t> mask);

// -----------------------------------------------------------------------------
//  Pipeline facade
// -----------------------------------------------------------------------------
class PipelineCore {
public:
    struct BuildOptions {
        PreprocessConfig preprocess;
        std::vector<ConstraintLine> constraints;
        double max_edge_length{0.0};   // 0 == unlimited visibility edges
        bool build_visibility{true};
    };

    // Preprocess -> (optional log10/clamp happens inside preprocess) -> build
    // index -> build fault visibility graph.
    [[nodiscard]] Result<void> build(std::span<const PipelinePoint> input,
                                     const BuildOptions& opts,
                                     JobContext& job);

    [[nodiscard]] const std::vector<PipelinePoint>& points() const noexcept { return points_; }
    [[nodiscard]] const SpatialIndex2D& index() const noexcept { return index_; }
    [[nodiscard]] const VisibilityGraph& visibility() const noexcept { return graph_; }
    [[nodiscard]] const std::vector<ConstraintLine>& constraints() const noexcept {
        return constraints_;
    }
    [[nodiscard]] const PreprocessStats& stats() const noexcept { return stats_; }

    // Ellipse-sector neighbors of point `source`, sorted by normalized distance,
    // additionally filtered so that no neighbor is separated from `source` by a
    // fault barrier. Requires a built pipeline and source < points().size().
    [[nodiscard]] Result<std::vector<NeighborHit>> neighbors_of_source(
        size_t source, EllipseSectorQuery query) const;

private:
    std::vector<PipelinePoint> points_;
    std::vector<ConstraintLine> constraints_;
    SpatialIndex2D index_;
    VisibilityGraph graph_;
    PreprocessStats stats_;
    bool built_{false};
};

// -----------------------------------------------------------------------------
//  Shared parallel row-chunk executor (JobScheduler + cancellation + progress)
// -----------------------------------------------------------------------------
namespace detail {

template <typename ChunkFn>
[[nodiscard]] inline Result<void> parallel_for_row_chunks(
    uint64_t rows, uint64_t cols, JobContext* job, std::string_view stage,
    ChunkFn&& chunk_fn) {
    if (job != nullptr && job->is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    std::string(stage) + " cancelled");
    }
    if (rows == 0 || cols == 0) {
        if (job != nullptr) job->report_progress(1.0, stage);
        return gs::core::ok_result();
    }

    const uint64_t nodes = rows * cols;
    const uint32_t requested_threads = job != nullptr ? job->max_threads() : 0u;
    const bool run_parallel = (nodes >= 1024ULL && rows >= 4ULL && requested_threads != 1u);

    if (!run_parallel) {
        JobContext local_ctx(1);
        JobContext& ctx = job != nullptr ? *job : local_ctx;
        const uint64_t step = std::max<uint64_t>(1, rows / 16ULL);
        for (uint64_t r0 = 0; r0 < rows; r0 += step) {
            if (ctx.is_cancelled()) {
                return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                            std::string(stage) + " cancelled");
            }
            const uint64_t r1 = std::min<uint64_t>(rows, r0 + step);
            chunk_fn(r0, r1, ctx);
            if (ctx.is_cancelled()) {
                return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                            std::string(stage) + " cancelled");
            }
            if (job != nullptr) {
                job->report_progress(static_cast<double>(r1) / static_cast<double>(rows), stage);
            }
        }
        return gs::core::ok_result();
    }

    JobContext local_ctx(requested_threads);
    JobContext& ctx = job != nullptr ? *job : local_ctx;
    gs::core::JobScheduler sched(requested_threads);
    const uint64_t grain =
        std::max<uint64_t>(1, rows / (static_cast<uint64_t>(sched.max_threads()) * 4ULL + 1ULL));

    std::atomic<uint64_t> rows_done{0};
    std::mutex progress_mu;
    const bool has_cb = (job != nullptr && job->has_progress_callback());

    sched.parallel_for(rows, grain, ctx, [&](uint64_t r0, uint64_t r1, JobContext& jc) {
        if (jc.is_cancelled()) return;
        chunk_fn(r0, r1, jc);
        if (has_cb && !jc.is_cancelled()) {
            const uint64_t done = rows_done.fetch_add(r1 - r0, std::memory_order_relaxed) + (r1 - r0);
            std::lock_guard<std::mutex> lk(progress_mu);
            job->report_progress(static_cast<double>(done) / static_cast<double>(rows), stage);
        }
    });

    if (ctx.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    std::string(stage) + " cancelled");
    }
    if (job != nullptr) job->report_progress(1.0, stage);
    return gs::core::ok_result();
}

} // namespace detail

} // namespace gs::gridding
