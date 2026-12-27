#pragma once
// =============================================================================
//  gs_gridding/src/grid_triang.hpp -- Task T-044:
//  Triangulation with Linear Interpolation (Delaunay, CGAL-style robust
//  predicates implemented locally).
//
//  Spec reference: docs/03_MATHEMATICAL_SPEC.md section 3.5
//    "Triangulation with Linear Interpolation: Delaunay triangulation (CGAL 2D);
//     barycentric linear interpolation inside enclosing triangle; NoData outside
//     convex hull."
//
//  Method
//  ------
//    * Samples are preprocessed (non-finite removal, duplicate removal) and
//      triangulated with an incremental Bowyer-Watson Delaunay algorithm using
//      long-double in-circle / orientation predicates.
//    * Every query inside the convex hull is located in the triangle mesh and
//      interpolated with barycentric weights:
//          Zhat(q) = wa * Z_a + wb * Z_b + wc * Z_c
//    * Queries outside the convex hull (or on a degenerate mesh) yield
//      kNoDataValue.
//    * Evaluating at a sample location reproduces the sample Z exactly.
//
//  The DelaunayMesh / locate_in_mesh helpers are shared with the Natural
//  Neighbor interpolator (grid_natneigh.*).
//
//  Mesh export
//  -----------
//    * to_bln()/export_bln(): every triangle is written as a closed polygon
//      (4 vertices, first == last) in canonical Surfer .BLN syntax, with an
//      optional Z column holding the sample Z of each vertex.
//    * export_shp(): writes an ESRI Shapefile set (.shp/.shx/.dbf, 2D Polygon
//      shape type 5) with one record per triangle and ID/Z attributes.
//
//  Coordinate convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
// =============================================================================

#include "pipeline_core.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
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
//  Configuration / statistics
// -----------------------------------------------------------------------------
struct TriangConfig {
    bool remove_nonfinite{true};       // drop NaN/Inf x, y or z
    bool remove_duplicates{true};      // drop points closer than duplicate_tolerance
    double duplicate_tolerance{1e-9};  // >= 0; 0 == exact coordinate match
    std::vector<ConstraintLine> constraints{};  // optional fault/breakline constraint edges (CGAL CDT)
    double breakline_tolerance{0.0};   // >= 0, distance for breakline Z superseding
    bool apply_breakline_supersede{true};
};

struct TriangStats {
    size_t input_count{0};
    size_t output_count{0};      // samples used in the mesh
    size_t dropped_nonfinite{0};
    size_t dropped_duplicates{0};
    size_t triangle_count{0};
};

// Validates duplicate_tolerance >= 0 (finite).
[[nodiscard]] Result<void> validate_triang_config(const TriangConfig& cfg);

// -----------------------------------------------------------------------------
//  Delaunay mesh
// -----------------------------------------------------------------------------
struct TriangTriangle {
    size_t a{0}, b{0}, c{0};   // CCW indices into DelaunayMesh::points
};

struct DelaunayMesh {
    std::vector<PipelinePoint> points;
    std::vector<TriangTriangle> triangles;
    // Per triangle: neighbor across the edge opposite a (edge b-c), opposite b
    // (edge c-a) and opposite c (edge a-b). -1 when the edge is on the hull.
    std::vector<std::array<int, 3>> adjacency;

    [[nodiscard]] size_t vertex_count() const noexcept { return points.size(); }
    [[nodiscard]] size_t triangle_count() const noexcept { return triangles.size(); }
    [[nodiscard]] bool empty() const noexcept { return triangles.empty(); }
};

// Twice the signed area of (a, b, c); > 0 when CCW.
[[nodiscard]] double mesh_orient2d(Point2D a, Point2D b, Point2D c) noexcept;

// In-circle determinant of `p` against CCW triangle (a, b, c). > 0 when p lies
// strictly inside the circumcircle of (a, b, c).
[[nodiscard]] double mesh_incircle(Point2D p, Point2D a, Point2D b, Point2D c) noexcept;

// Circumcenter of (a, b, c). Returns {+inf, +inf} when the triangle is
// degenerate (collinear / zero area).
[[nodiscard]] Point2D mesh_circumcenter(Point2D a, Point2D b, Point2D c) noexcept;

// Builds the Delaunay triangulation of `points` using CGAL 2D Delaunay.
// Fewer than 3 non-collinear points yields an empty mesh (zero triangles)
// without error. Accumulates triangles in a deterministic order.
[[nodiscard]] Result<DelaunayMesh> build_delaunay_mesh(std::span<const PipelinePoint> points);

// Builds a Constrained Delaunay Triangulation (CGAL CDT) of `points` preserving
// all fault and breakline polyline edges in `constraints`.
[[nodiscard]] Result<DelaunayMesh> build_constrained_delaunay_mesh(
    std::span<const PipelinePoint> points,
    std::span<const ConstraintLine> constraints);

// Location of a point in the mesh.
struct MeshLocation {
    int triangle{-1};
    double wa{0.0}, wb{0.0}, wc{0.0};
    bool inside{false};
};

// Locates `q` in `mesh`. `hint` is an optional starting triangle. `eps` is the
// barycentric tolerance used to treat points on edges/vertices as inside.
[[nodiscard]] MeshLocation locate_in_mesh(const DelaunayMesh& mesh, Point2D q,
                                          int hint = -1, double eps = 1e-12) noexcept;

// -----------------------------------------------------------------------------
//  Mesh export options
// -----------------------------------------------------------------------------
struct MeshExportOptions {
    bool include_z{true};   // .BLN only: emit 3D vertex rows (x,y,z)
    int blank_flag{0};      // .BLN polygon flag (0 = NoData outside the polygon)
};

// -----------------------------------------------------------------------------
//  Linear triangulation interpolator
// -----------------------------------------------------------------------------
class LinearTriangulation {
public:
    LinearTriangulation() = default;

    // Preprocesses the samples and builds the Delaunay mesh. Returns
    // InvalidArgument when the configuration is invalid or no usable sample
    // survives, Cancelled when `job` is cancelled.
    [[nodiscard]] static Result<LinearTriangulation>
    build(std::span<const PipelinePoint> samples, const TriangConfig& cfg, JobContext& job);

    // Convenience overload without a job context.
    [[nodiscard]] static Result<LinearTriangulation>
    build(std::span<const PipelinePoint> samples, const TriangConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] bool empty() const noexcept { return mesh_.triangles.empty(); }
    [[nodiscard]] size_t size() const noexcept { return mesh_.points.size(); }
    [[nodiscard]] const TriangStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const TriangConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] const std::vector<PipelinePoint>& points() const noexcept { return mesh_.points; }
    [[nodiscard]] const std::vector<TriangTriangle>& triangles() const noexcept { return mesh_.triangles; }
    [[nodiscard]] const DelaunayMesh& mesh() const noexcept { return mesh_; }

    // True when (x, y) lies inside the convex hull of the samples.
    [[nodiscard]] bool contains(double x, double y) const noexcept;

    // Single query evaluation: kNoDataValue outside the hull (or when the mesh
    // is empty / the query is non-finite).
    [[nodiscard]] double evaluate(double x, double y) const noexcept;

    // Batch evaluation. `out.size()` must equal `query.size()`.
    // Cancellation is checked every 256 queries; progress stage "triang".
    [[nodiscard]] Result<void> evaluate(std::span<const Point2D> query,
                                        std::span<double> out,
                                        JobContext& job) const;

    // Rasterizes onto `geom`: node (r, c) is evaluated at
    // (geom.x_at(c), geom.y_at(r)); nodes outside the convex hull are
    // kNoDataValue. Fills zmin/zmax/nodata_count on the returned grid.
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom, JobContext& job) const;

    // Serializes the triangle mesh as canonical Surfer .BLN text (one closed
    // polygon per triangle).
    [[nodiscard]] Result<std::string> to_bln(const MeshExportOptions& opts = {}) const;

    // Writes the triangle mesh to a .bln file.
    [[nodiscard]] Result<void> export_bln(const std::filesystem::path& path,
                                          const MeshExportOptions& opts = {}) const;

    // Writes the triangle mesh as an ESRI Shapefile set (.shp / .shx / .dbf,
    // 2D Polygon shape type). `path` is the .shp path; sibling files share the
    // same stem.
    [[nodiscard]] Result<void> export_shp(const std::filesystem::path& path) const;

private:
    [[nodiscard]] double eval_impl(Point2D q, int& hint) const noexcept;

    TriangConfig cfg_{};
    TriangStats stats_{};
    DelaunayMesh mesh_;
    bool ready_{false};
};

// Shared shapefile writer used by both interpolators.
// `path` is the .shp path; .shx and .dbf are written next to it.
[[nodiscard]] Result<void> detail_export_mesh_shp(const DelaunayMesh& mesh,
                                                  const std::filesystem::path& path);

// One-shot convenience helper: preprocess + triangulate + rasterize.
[[nodiscard]] Result<Grid2D> grid_triangulation(std::span<const PipelinePoint> samples,
                                                const GridGeometry& geom,
                                                const TriangConfig& cfg,
                                                JobContext& job);

} // namespace gs::gridding
