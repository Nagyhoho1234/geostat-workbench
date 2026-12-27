#pragma once
// =============================================================================
//  gs_core/grid2d.hpp — 2D grid geometry, raster container, fault traces and
//  tile-based undo deltas (Doc 02 §2.2). ZERO heavy dependencies.
// =============================================================================
//
//  Memory invariant:
//    z is a contiguous row-major std::vector<double> indexed with size_t
//    (row * cols + col), 64-bit safe up to RAM limits.
//
//  Coordinate convention:
//    row = 0            is ymin (bottom)   .. row = rows - 1 is ymax (top)
//    col = 0            is xmin (left)     .. col = cols - 1 is xmax (right)
//
//  NoData:
//    kNoDataValue (1.70141e+038) is kept on the node as the exact sentinel.
//    is_nodata() also treats NaN as "no data" for statistics purposes, but the
//    stored double is never rewritten by the helpers in this header.
// =============================================================================

#include <gs/core/types.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gs::core {

// --- Grid geometry -----------------------------------------------------------
struct GridGeometry {
    uint64_t rows{0};
    uint64_t cols{0};
    double xmin{0.0}, xmax{0.0};
    double ymin{0.0}, ymax{0.0};

    [[nodiscard]] double dx() const noexcept { return cols > 1 ? (xmax - xmin) / double(cols - 1) : 0.0; }
    [[nodiscard]] double dy() const noexcept { return rows > 1 ? (ymax - ymin) / double(rows - 1) : 0.0; }
    [[nodiscard]] double x_at(uint64_t c) const noexcept { return xmin + double(c) * dx(); }
    [[nodiscard]] double y_at(uint64_t r) const noexcept { return ymin + double(r) * dy(); }
    [[nodiscard]] uint64_t node_count() const noexcept { return rows * cols; }

    // Overflow-safe node count: nullopt when rows * cols would overflow uint64_t.
    [[nodiscard]] std::optional<uint64_t> checked_node_count() const noexcept {
        if (rows != 0 && cols > UINT64_MAX / rows) return std::nullopt;
        return rows * cols;
    }

    // Structural sanity for allocation / IO validation.
    [[nodiscard]] bool is_valid() const noexcept {
        if (rows == 0 || cols == 0) return false;
        if (!(xmax >= xmin) || !(ymax >= ymin)) return false;
        return !is_nodata(xmin) && !is_nodata(xmax) && !is_nodata(ymin) && !is_nodata(ymax);
    }
};

// --- Fault traces preserved in native .gproj and Surfer 7 .GRD ---------------
struct FaultTrace {
    std::vector<Point2D> vertices;
    bool closed{false};
};

// --- Grid content revisions ---------------------------------------------------
// Process-wide, monotonically increasing revision stamp (never 0, thread-safe).
// Every stamp is unique, so (grid address, revision) identifies one content
// state even when an address is reused by a different grid.
[[nodiscard]] uint64_t next_grid_revision() noexcept;

// --- 2D grid container -------------------------------------------------------
struct Grid2D {
    GridGeometry geom;
    std::vector<double> z;              // size == geom.rows * geom.cols; sentinel = kNoDataValue
    std::string crs_wkt;                // Canonical WKT2 (empty = unreferenced local)
    std::vector<FaultTrace> faults;     // Preserved ONLY in native .gproj and Surfer 7 .GRD
    double zmin{0.0}, zmax{0.0};
    uint64_t nodata_count{0};

    // Content revision used by render / contour caches to detect in-place
    // edits.  A new grid gets a fresh stamp; a copy keeps its source's stamp
    // (identical content at a different address).  It is re-stamped by every
    // mutator in this header: fill(), recompute_extents(), apply_tile_delta()
    // and revert_tile_delta().  `z` is public and at() hands out raw
    // references (hot loops, possibly parallel), so code that writes nodes
    // directly MUST finish with recompute_extents() — which it needs anyway to
    // refresh zmin / zmax / nodata_count — or call touch().
    uint64_t revision{next_grid_revision()};

    // Marks the grid content as changed (invalidates revision-keyed caches).
    // Not thread-safe against concurrent readers of `revision`, like any other
    // grid mutation.
    void touch() noexcept { revision = next_grid_revision(); }

    [[nodiscard]] double at(uint64_t r, uint64_t c) const noexcept { return z[index(r, c)]; }
    double& at(uint64_t r, uint64_t c) noexcept { return z[index(r, c)]; }

    // 64-bit safe row-major linear index (no bounds check; caller validates).
    [[nodiscard]] size_t index(uint64_t r, uint64_t c) const noexcept {
        return static_cast<size_t>(r) * static_cast<size_t>(geom.cols) + static_cast<size_t>(c);
    }

    [[nodiscard]] bool in_bounds(uint64_t r, uint64_t c) const noexcept {
        return r < geom.rows && c < geom.cols;
    }

    // True when z holds exactly geom.rows * geom.cols nodes.
    [[nodiscard]] bool has_consistent_size() const noexcept {
        uint64_t n = 0;
        if (geom.rows != 0 && geom.cols > UINT64_MAX / geom.rows) return false;
        n = geom.rows * geom.cols;
        return static_cast<uint64_t>(z.size()) == n;
    }

    void fill(double value) noexcept {
        for (double& v : z) v = value;
        touch();
    }
    void fill_nodata() noexcept { fill(kNoDataValue); }

    // Recomputes zmin, zmax (over finite, non-NoData nodes) and nodata_count.
    // When the grid has no valid node, zmin and zmax are both set to 0.0.
    // Also bumps `revision`: it is the canonical "node values changed" hook.
    void recompute_extents() noexcept;
};

// --- Tile delta for interactive Grid Editor undo/redo ------------------------
// A GridTileDelta captures a rectangular patch (default 64x64 nodes) of a grid
// before and after a mutation. before/after are row-major, height * width each.
struct GridTileDelta {
    uint64_t row_start{0}, col_start{0};
    uint32_t height{0}, width{0};
    std::vector<double> before;
    std::vector<double> after;
};

// Default node-tile edge used by the interactive Grid Editor.
inline constexpr uint32_t kGridTileSize = 64;

// Validates a delta against a grid geometry: non-zero dimensions, size overflow,
// patch inside the grid bounds, and before/after arrays of exactly height*width.
[[nodiscard]] Result<void> validate_tile_delta(const GridTileDelta& delta,
                                               const GridGeometry& geom);

// Captures the current grid contents of the patch as `before` and stores `after`
// (which must already hold height*width row-major values) in the returned delta.
[[nodiscard]] Result<GridTileDelta> capture_tile_delta(const Grid2D& grid,
                                                       uint64_t row_start,
                                                       uint64_t col_start,
                                                       uint32_t height,
                                                       uint32_t width,
                                                       std::vector<double> after);

// Applies delta.after to the grid and refreshes extents / nodata_count.
// When verify_before is true (default), the current patch must equal delta.before
// node-for-node, otherwise InvalidArgument is returned and the grid is untouched.
[[nodiscard]] Result<void> apply_tile_delta(Grid2D& grid,
                                            const GridTileDelta& delta,
                                            bool verify_before = true);

// Reverts the grid patch to delta.before and refreshes extents / nodata_count.
// When verify_after is true (default), the current patch must equal delta.after.
[[nodiscard]] Result<void> revert_tile_delta(Grid2D& grid,
                                             const GridTileDelta& delta,
                                             bool verify_after = true);

} // namespace gs::core
