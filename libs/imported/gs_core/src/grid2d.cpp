// =============================================================================
//  gs_core/src/grid2d.cpp — Grid2D extents and GridTileDelta apply / revert.
//  See include/gs/core/grid2d.hpp and Doc 02 §2.2.
// =============================================================================

#include <gs/core/grid2d.hpp>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <string>
#include <vector>

namespace gs::core {

namespace {

// Exact node equality treating NaN == NaN, so untouched NaN nodes never cause
// a false stale-delta error.
inline bool same_node(double a, double b) noexcept {
    if (std::isnan(a) && std::isnan(b)) return true;
    return a == b;
}

// Computes height * width in 64-bit arithmetic without overflow.
bool tile_element_count(uint32_t height, uint32_t width, uint64_t& out) noexcept {
    const uint64_t h = static_cast<uint64_t>(height);
    const uint64_t w = static_cast<uint64_t>(width);
    if (h == 0 || w == 0) return false;
    if (h > UINT64_MAX / w) return false;
    out = h * w;
    return true;
}

Result<void> validate_delta_against_grid(const Grid2D& grid, const GridTileDelta& delta) {
    if (!grid.has_consistent_size()) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "grid z size does not match geometry",
                               "expected " + std::to_string(grid.geom.node_count()) +
                                   " nodes, got " + std::to_string(grid.z.size()));
    }
    return validate_tile_delta(delta, grid.geom);
}

} // namespace

// --- Grid2D ------------------------------------------------------------------

uint64_t next_grid_revision() noexcept {
    static std::atomic<uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

void Grid2D::recompute_extents() noexcept {
    touch();
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    uint64_t nodata = 0;
    bool any_finite = false;

    for (const double v : z) {
        if (is_nodata(v)) {
            ++nodata;
            continue;
        }
        if (!std::isfinite(v)) continue;  // +/-inf never contributes to extents
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        any_finite = true;
    }

    nodata_count = nodata;
    if (any_finite) {
        zmin = lo;
        zmax = hi;
    } else {
        zmin = 0.0;
        zmax = 0.0;
    }
}

// --- GridTileDelta -----------------------------------------------------------

Result<void> validate_tile_delta(const GridTileDelta& delta, const GridGeometry& geom) {
    uint64_t count = 0;
    if (!tile_element_count(delta.height, delta.width, count)) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "tile delta has zero or overflowing dimensions",
                               "height=" + std::to_string(delta.height) +
                                   " width=" + std::to_string(delta.width));
    }

    if (delta.row_start > geom.rows || delta.col_start > geom.cols ||
        static_cast<uint64_t>(delta.height) > geom.rows - delta.row_start ||
        static_cast<uint64_t>(delta.width) > geom.cols - delta.col_start) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "tile delta extends outside grid bounds",
                               "patch rows=[" + std::to_string(delta.row_start) + "," +
                                   std::to_string(delta.row_start + delta.height) +
                                   ") cols=[" + std::to_string(delta.col_start) + "," +
                                   std::to_string(delta.col_start + delta.width) +
                                   ") grid rows=" + std::to_string(geom.rows) +
                                   " cols=" + std::to_string(geom.cols));
    }

    if (static_cast<uint64_t>(delta.before.size()) != count) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "tile delta before array size mismatch",
                               "expected " + std::to_string(count) + ", got " +
                                   std::to_string(delta.before.size()));
    }
    if (static_cast<uint64_t>(delta.after.size()) != count) {
        return make_unexpected(ErrorCode::InvalidArgument,
                               "tile delta after array size mismatch",
                               "expected " + std::to_string(count) + ", got " +
                                   std::to_string(delta.after.size()));
    }
    return ok_result();
}

Result<GridTileDelta> capture_tile_delta(const Grid2D& grid, uint64_t row_start,
                                         uint64_t col_start, uint32_t height,
                                         uint32_t width, std::vector<double> after) {
    GridTileDelta delta;
    delta.row_start = row_start;
    delta.col_start = col_start;
    delta.height = height;
    delta.width = width;
    delta.after = std::move(after);

    uint64_t count = 0;
    if (!tile_element_count(height, width, count)) {
        return Unexpected<Error>{make_error(ErrorCode::InvalidArgument,
                                            "tile dimensions must be non-zero",
                                            "height=" + std::to_string(height) +
                                                " width=" + std::to_string(width))};
    }
    if (!grid.has_consistent_size()) {
        return Unexpected<Error>{make_error(ErrorCode::InvalidArgument,
                                            "grid z size does not match geometry",
                                            "expected " + std::to_string(grid.geom.node_count()) +
                                                " nodes, got " + std::to_string(grid.z.size()))};
    }
    if (row_start > grid.geom.rows || col_start > grid.geom.cols ||
        static_cast<uint64_t>(height) > grid.geom.rows - row_start ||
        static_cast<uint64_t>(width) > grid.geom.cols - col_start) {
        return Unexpected<Error>{
            make_error(ErrorCode::InvalidArgument, "tile patch extends outside grid bounds")};
    }
    if (static_cast<uint64_t>(delta.after.size()) != count) {
        return Unexpected<Error>{make_error(ErrorCode::InvalidArgument,
                                            "tile after array size mismatch",
                                            "expected " + std::to_string(count) + ", got " +
                                                std::to_string(delta.after.size()))};
    }

    delta.before.resize(static_cast<size_t>(count));
    const size_t cols = static_cast<size_t>(grid.geom.cols);
    const size_t w = static_cast<size_t>(width);
    for (size_t r = 0; r < static_cast<size_t>(height); ++r) {
        const size_t src = (static_cast<size_t>(row_start) + r) * cols +
                           static_cast<size_t>(col_start);
        const size_t dst = r * w;
        for (size_t c = 0; c < w; ++c) {
            delta.before[dst + c] = grid.z[src + c];
        }
    }

    const Result<void> ok = validate_tile_delta(delta, grid.geom);
    if (!ok) return Unexpected<Error>{ok.error()};
    return delta;
}

namespace {

Result<void> transfer_tile(Grid2D& grid, const GridTileDelta& delta,
                           const std::vector<double>& expected,
                           const std::vector<double>& replacement,
                           bool verify) {
    const Result<void> check = validate_delta_against_grid(grid, delta);
    if (!check) return Unexpected<Error>{check.error()};

    const size_t cols = static_cast<size_t>(grid.geom.cols);
    const size_t w = static_cast<size_t>(delta.width);
    const size_t h = static_cast<size_t>(delta.height);
    const size_t row0 = static_cast<size_t>(delta.row_start);
    const size_t col0 = static_cast<size_t>(delta.col_start);

    if (verify) {
        for (size_t r = 0; r < h; ++r) {
            const size_t base = (row0 + r) * cols + col0;
            const size_t patch = r * w;
            for (size_t c = 0; c < w; ++c) {
                const double cur = grid.z[base + c];
                const double exp = expected[patch + c];
                if (!same_node(cur, exp)) {
                    return make_unexpected(
                        ErrorCode::InvalidArgument,
                        "grid patch does not match delta state",
                        "mismatch at row=" + std::to_string(row0 + r) +
                            " col=" + std::to_string(col0 + c));
                }
            }
        }
    }

    for (size_t r = 0; r < h; ++r) {
        const size_t base = (row0 + r) * cols + col0;
        const size_t patch = r * w;
        for (size_t c = 0; c < w; ++c) {
            grid.z[base + c] = replacement[patch + c];
        }
    }

    grid.recompute_extents();
    return ok_result();
}

} // namespace

Result<void> apply_tile_delta(Grid2D& grid, const GridTileDelta& delta, bool verify_before) {
    return transfer_tile(grid, delta, delta.before, delta.after, verify_before);
}

Result<void> revert_tile_delta(Grid2D& grid, const GridTileDelta& delta, bool verify_after) {
    return transfer_tile(grid, delta, delta.after, delta.before, verify_after);
}

} // namespace gs::core
