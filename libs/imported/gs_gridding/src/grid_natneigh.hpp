#pragma once
// =============================================================================
//  gs_gridding/src/grid_natneigh.hpp -- Task T-044:
//  Natural Neighbor interpolation (Sibson 1980/1981, Voronoi area stealing).
//
//  Spec reference: docs/03_MATHEMATICAL_SPEC.md section 3.5
//    "Natural Neighbor (Sibson 1980/1981): Insert query node q virtually into
//     Delaunay triangulation; compute stolen Voronoi areas A_i(q) from natural
//     neighbors i in N(q); Zhat(q) = sum A_i(q) Z_i / sum A_i(q).
//     Returns NoData outside convex hull."
//
//  Method
//  ------
//    * Samples are preprocessed (non-finite + duplicate removal) and
//      triangulated with a Delaunay mesh (shared with grid_triang.*).
//    * For a query q inside the convex hull the "natural neighbor cavity" is
//      found by a Bowyer-Watson style walk over the triangles whose circum-
//      circles contain q. Its vertices are the natural neighbors N(q).
//    * The new Voronoi cell of q is the intersection of the half-planes
//      closer to q than to any natural neighbor; the old Voronoi cell of a
//      natural neighbor i is the intersection of the half-planes closer to i
//      than to any of i's Delaunay neighbors.  The stolen area is
//          A_i(q) = area( new_cell(q)  intersect  old_cell(i) ).
//    * Zhat(q) = sum_i A_i(q) Z_i / sum_i A_i(q).
//    * q outside the convex hull (or non-finite, or degenerate mesh) yields
//      kNoDataValue.  Evaluating at a sample location reproduces that sample's
//      Z exactly.
//
//  Properties: the interpolant is exact at the data, bounded by the data
//  range (all A_i >= 0), reproduces a constant surface, and is C^0 continuous.
//
//  Coordinate convention follows gs::core::Grid2D: row 0 = ymin, col 0 = xmin.
// =============================================================================

#include "grid_triang.hpp"
#include "pipeline_core.hpp"
#include "variogram_exp.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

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
struct NatNeighConfig {
    bool remove_nonfinite{true};       // drop NaN/Inf x, y or z
    bool remove_duplicates{true};      // drop points closer than duplicate_tolerance
    double duplicate_tolerance{1e-9};  // >= 0; 0 == exact coordinate match
    Anisotropy anisotropy{};           // working-space anisotropy (ratio >= 1, angle CCW deg)
    // GW-ADAPT: Surfer-compatible blanking at the hull (docs/validation/findings.md V-F9).
    // > 0: grid() also blanks nodes inside the convex hull whose Euclidean
    // distance to the hull boundary is below hull_margin_cells * min(dx, dy).
    // Surfer 30 blanks below 0.4 (kNatNeighSurferHullMargin). 0 (default):
    // Gridding Studio, every node inside the hull (boundary included) is
    // interpolated.
    double hull_margin_cells{0.0};
};

// GW-ADAPT: Surfer 30's margin (measured on square and rectangular cells:
// blanked up to 0.3946, kept from 0.4004 times the smaller grid spacing).
inline constexpr double kNatNeighSurferHullMargin = 0.4;

struct NatNeighStats {
    size_t input_count{0};
    size_t output_count{0};
    size_t dropped_nonfinite{0};
    size_t dropped_duplicates{0};
    size_t triangle_count{0};
};

[[nodiscard]] Result<void> validate_natneigh_config(const NatNeighConfig& cfg);

// -----------------------------------------------------------------------------
//  Natural Neighbor interpolator
// -----------------------------------------------------------------------------
class NaturalNeighbor {
public:
    NaturalNeighbor() = default;

    [[nodiscard]] static Result<NaturalNeighbor>
    build(std::span<const PipelinePoint> samples, const NatNeighConfig& cfg,
          JobContext& job);

    [[nodiscard]] static Result<NaturalNeighbor>
    build(std::span<const PipelinePoint> samples, const NatNeighConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] bool empty() const noexcept { return mesh_.triangles.empty(); }
    [[nodiscard]] size_t size() const noexcept { return mesh_.points.size(); }
    [[nodiscard]] const NatNeighStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const NatNeighConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] const std::vector<PipelinePoint>& points() const noexcept { return mesh_.points; }
    [[nodiscard]] const std::vector<TriangTriangle>& triangles() const noexcept {
        return mesh_.triangles;
    }
    [[nodiscard]] const DelaunayMesh& mesh() const noexcept { return mesh_; }

    // True when (x, y) lies inside the convex hull of the samples.
    [[nodiscard]] bool contains(double x, double y) const noexcept;

    // Single query: kNoDataValue outside the convex hull / non-finite / empty.
    [[nodiscard]] double evaluate(double x, double y) const noexcept;

    // Batch evaluation. `out.size()` must equal `query.size()`.
    // Cancellation is checked every 256 queries; progress stage "natneigh".
    [[nodiscard]] Result<void> evaluate(std::span<const Point2D> query,
                                        std::span<double> out,
                                        JobContext& job) const;

    // Rasterizes onto `geom` (row 0 = ymin, col 0 = xmin); nodes outside the
    // convex hull are kNoDataValue. Fills zmin/zmax/nodata_count.
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom, JobContext& job) const;

    // Reuses the triangle-mesh exporters of the linear triangulation.
    [[nodiscard]] Result<std::string> to_bln(const MeshExportOptions& opts = {}) const;
    [[nodiscard]] Result<void> export_bln(const std::filesystem::path& path,
                                          const MeshExportOptions& opts = {}) const;
    [[nodiscard]] Result<void> export_shp(const std::filesystem::path& path) const;

private:
    [[nodiscard]] Point2D to_work(Point2D p) const noexcept;
    [[nodiscard]] const DelaunayMesh& active_mesh() const noexcept {
        return is_anisotropic_ ? work_mesh_ : mesh_;
    }
    [[nodiscard]] double eval_impl(Point2D q, int& hint) const noexcept;

    NatNeighConfig cfg_{};
    NatNeighStats stats_{};
    DelaunayMesh mesh_;
    DelaunayMesh work_mesh_;
    std::vector<std::vector<size_t>> vertex_neighbors_;  // precomputed Delaunay vertex adjacency
    double bbox_xmin_{0.0}, bbox_xmax_{0.0}, bbox_ymin_{0.0}, bbox_ymax_{0.0};
    double ct_{1.0}, st_{0.0}, rho_{1.0};
    bool is_anisotropic_{false};
    bool ready_{false};
};

// One-shot convenience helper: preprocess + natural neighbor + rasterize.
[[nodiscard]] Result<Grid2D> grid_natural_neighbor(std::span<const PipelinePoint> samples,
                                                   const GridGeometry& geom,
                                                   const NatNeighConfig& cfg,
                                                   JobContext& job);

} // namespace gs::gridding
