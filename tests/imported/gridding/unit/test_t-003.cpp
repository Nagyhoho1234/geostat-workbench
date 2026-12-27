// =============================================================================
//  tests/unit/test_t-003.cpp — gs_core Grid2D / GridGeometry / FaultTrace /
//  GridTileDelta contracts (T-003, Doc 02 §2.2).
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/types.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
#include <utility>

using namespace gs::core;

namespace {

Grid2D make_grid(uint64_t rows, uint64_t cols, double xmin, double xmax, double ymin, double ymax) {
    Grid2D g;
    g.geom.rows = rows;
    g.geom.cols = cols;
    g.geom.xmin = xmin;
    g.geom.xmax = xmax;
    g.geom.ymin = ymin;
    g.geom.ymax = ymax;
    g.z.assign(static_cast<size_t>(rows * cols), 0.0);
    double v = 0.0;
    for (double& node : g.z) node = v++;
    return g;
}

} // namespace

TEST_CASE("GridGeometry coordinates follow Doc 02 convention", "[t003][geometry]") {
    GridGeometry geom;
    REQUIRE(geom.rows == 0);
    REQUIRE(geom.cols == 0);
    REQUIRE(geom.xmin == 0.0);
    REQUIRE(geom.xmax == 0.0);
    REQUIRE(geom.ymin == 0.0);
    REQUIRE(geom.ymax == 0.0);
    REQUIRE(geom.dx() == 0.0);
    REQUIRE(geom.dy() == 0.0);
    REQUIRE(geom.node_count() == 0);

    GridGeometry g{11, 21, 100.0, 300.0, 50.0, 150.0};
    REQUIRE(g.dx() == Catch::Approx(10.0));
    REQUIRE(g.dy() == Catch::Approx(10.0));
    REQUIRE(g.x_at(0) == 100.0);
    REQUIRE(g.x_at(20) == 300.0);
    REQUIRE(g.y_at(0) == 50.0);
    REQUIRE(g.y_at(10) == 150.0);
    REQUIRE(g.node_count() == 231ULL);
    REQUIRE(g.is_valid());

    // Single row / single column do not divide by zero.
    GridGeometry one_row{1, 5, 0.0, 4.0, -1.0, 1.0};
    REQUIRE(one_row.dy() == 0.0);
    REQUIRE(one_row.y_at(0) == -1.0);
    REQUIRE(one_row.dx() == Catch::Approx(1.0));

    GridGeometry one_col{5, 1, 0.0, 1.0, 0.0, 4.0};
    REQUIRE(one_col.dx() == 0.0);
    REQUIRE(one_col.dy() == Catch::Approx(1.0));
    REQUIRE(one_col.x_at(0) == 0.0);
}

TEST_CASE("GridGeometry rejects degenerate or inverted extents", "[t003][geometry]") {
    GridGeometry ok{2, 2, 0.0, 1.0, 0.0, 1.0};
    REQUIRE(ok.is_valid());

    GridGeometry zero_rows{0, 2, 0.0, 1.0, 0.0, 1.0};
    REQUIRE_FALSE(zero_rows.is_valid());

    GridGeometry inverted{2, 2, 1.0, 0.0, 0.0, 1.0};
    REQUIRE_FALSE(inverted.is_valid());

    GridGeometry nodata_extent{2, 2, kNoDataValue, 1.0, 0.0, 1.0};
    REQUIRE_FALSE(nodata_extent.is_valid());

    // Degenerate but legal: zero width/height (a single column/row line).
    GridGeometry line{1, 1, 5.0, 5.0, 7.0, 7.0};
    REQUIRE(line.is_valid());
}

TEST_CASE("GridGeometry node count is 64-bit safe and overflow-checked", "[t003][geometry]") {
    STATIC_REQUIRE(sizeof(uint64_t) == 8);
    STATIC_REQUIRE(sizeof(size_t) == 8);  // 64-bit indexing requirement

    // Exceeds 32-bit range: 100000 x 100000 = 10,000,000,000 nodes.
    GridGeometry big{100'000ULL, 100'000ULL, 0.0, 1.0, 0.0, 1.0};
    REQUIRE(big.node_count() == 10'000'000'000ULL);
    REQUIRE(big.node_count() > 0xFFFFFFFFULL);
    REQUIRE(big.checked_node_count().has_value());
    REQUIRE(*big.checked_node_count() == 10'000'000'000ULL);

    // Max-dimension grid within uint64: rows = 2^32, cols = 2^32 => 2^64 overflow.
    GridGeometry overflowing{1ULL << 32, 1ULL << 32, 0.0, 1.0, 0.0, 1.0};
    REQUIRE_FALSE(overflowing.checked_node_count().has_value());

    GridGeometry near_max{(1ULL << 32) - 1, (1ULL << 32) - 1, 0.0, 1.0, 0.0, 1.0};
    REQUIRE(near_max.checked_node_count().has_value());

    // Large-ish index arithmetic in Grid2D::index must not truncate at 32 bits.
    Grid2D g;
    g.geom = big;
    REQUIRE(g.index(99'999, 99'999) == 9'999'999'999ULL);
    REQUIRE(g.index(1, 0) == 100'000ULL);
}

TEST_CASE("Grid2D row-major layout and accessors", "[t003][grid2d]") {
    Grid2D g = make_grid(3, 4, 10.0, 40.0, 100.0, 120.0);
    REQUIRE(g.has_consistent_size());
    REQUIRE(g.z.size() == 12);

    // Row-major: element (r, c) = r * cols + c.
    REQUIRE(g.at(0, 0) == 0.0);
    REQUIRE(g.at(0, 3) == 3.0);
    REQUIRE(g.at(1, 0) == 4.0);
    REQUIRE(g.at(2, 3) == 11.0);
    REQUIRE(g.index(2, 3) == 11u);
    REQUIRE(g.in_bounds(2, 3));
    REQUIRE_FALSE(g.in_bounds(3, 0));
    REQUIRE_FALSE(g.in_bounds(0, 4));

    g.at(1, 2) = -7.5;
    REQUIRE(g.z[6] == -7.5);

    // extents refresh
    g.recompute_extents();
    REQUIRE(g.zmin == Catch::Approx(-7.5));
    REQUIRE(g.zmax == Catch::Approx(11.0));
    REQUIRE(g.nodata_count == 0);

    // inconsistent size detection
    Grid2D bad;
    bad.geom.rows = 3;
    bad.geom.cols = 3;
    bad.z.resize(8);
    REQUIRE_FALSE(bad.has_consistent_size());
}

TEST_CASE("kNoDataValue is preserved as exact sentinel in grid storage", "[t003][nodata]") {
    Grid2D g = make_grid(2, 3, 0.0, 2.0, 0.0, 1.0);
    g.z[0] = kNoDataValue;
    g.z[4] = kNoDataValue;
    g.z[5] = std::numeric_limits<double>::quiet_NaN();

    REQUIRE(g.at(0, 0) == kNoDataValue);
    REQUIRE(g.at(0, 0) == 1.70141e+038);
    REQUIRE(is_nodata(g.at(0, 0)));
    REQUIRE(g.at(1, 1) == kNoDataValue);
    REQUIRE(std::isnan(g.at(1, 2)));

    // Sentinels are stored verbatim, never replaced with NaN or a nearby value.
    g.recompute_extents();
    REQUIRE(g.at(0, 0) == kNoDataValue);
    REQUIRE(g.at(1, 1) == kNoDataValue);
    REQUIRE(std::isnan(g.at(1, 2)));

    // 3 nodata nodes (2 sentinel + 1 NaN); extents ignore them.
    REQUIRE(g.nodata_count == 3);
    REQUIRE(g.zmin == Catch::Approx(1.0));
    REQUIRE(g.zmax == Catch::Approx(3.0));

    // fill_nodata writes the exact sentinel everywhere.
    Grid2D all = make_grid(2, 2, 0.0, 1.0, 0.0, 1.0);
    all.fill_nodata();
    for (double v : all.z) REQUIRE(v == kNoDataValue);
    all.recompute_extents();
    REQUIRE(all.nodata_count == 4);
    REQUIRE(all.zmin == 0.0);
    REQUIRE(all.zmax == 0.0);
    REQUIRE(all.at(0, 0) == 1.70141e+038);  // exact, not NaN
}

TEST_CASE("Grid2D::recompute_extents handles infinities and empty grids", "[t003][grid2d]") {
    Grid2D g;
    g.recompute_extents();
    REQUIRE(g.zmin == 0.0);
    REQUIRE(g.zmax == 0.0);
    REQUIRE(g.nodata_count == 0);

    Grid2D inf = make_grid(1, 4, 0.0, 3.0, 0.0, 0.0);
    inf.z = {std::numeric_limits<double>::infinity(),
             -std::numeric_limits<double>::infinity(), 2.5, -3.25};
    inf.recompute_extents();
    REQUIRE(inf.zmin == Catch::Approx(-3.25));
    REQUIRE(inf.zmax == Catch::Approx(2.5));
    REQUIRE(inf.nodata_count == 0);
}

TEST_CASE("FaultTrace preserves vertices and closed flag", "[t003][fault]") {
    FaultTrace f;
    REQUIRE(f.vertices.empty());
    REQUIRE_FALSE(f.closed);

    f.vertices = {{0.0, 0.0}, {10.0, 5.0}, {20.0, -5.0}};
    f.closed = true;
    REQUIRE(f.vertices.size() == 3);
    REQUIRE(f.vertices[1].x == 10.0);
    REQUIRE(f.vertices[2].y == -5.0);

    Grid2D g = make_grid(2, 2, 0.0, 1.0, 0.0, 1.0);
    g.faults.push_back(f);
    REQUIRE(g.faults.size() == 1);
    REQUIRE(g.faults[0].closed);
    REQUIRE(g.crs_wkt.empty());
}

TEST_CASE("GridTileDelta apply/revert round-trip restores exact grid", "[t003][delta]") {
    Grid2D g = make_grid(8, 9, 0.0, 8.0, 0.0, 7.0);
    g.recompute_extents();
    const std::vector<double> original_z = g.z;
    const double original_min = g.zmin;
    const double original_max = g.zmax;
    const uint64_t original_nodata = g.nodata_count;

    // 64x64-style semantic on a smaller tile: 3 rows x 4 cols at (2, 3).
    std::vector<double> after(12);
    for (size_t i = 0; i < after.size(); ++i) after[i] = 1000.0 + static_cast<double>(i);

    auto captured = capture_tile_delta(g, 2, 3, 3, 4, after);
    REQUIRE(captured.has_value());
    const GridTileDelta& delta = *captured;

    REQUIRE(delta.row_start == 2);
    REQUIRE(delta.col_start == 3);
    REQUIRE(delta.height == 3);
    REQUIRE(delta.width == 4);
    REQUIRE(delta.before.size() == 12);
    REQUIRE(delta.after.size() == 12);

    // before holds the pre-mutation patch, row-major.
    REQUIRE(delta.before[0] == original_z[2 * 9 + 3]);  // (2,3) = 21
    REQUIRE(delta.before[1] == original_z[2 * 9 + 4]);
    REQUIRE(delta.before[4] == original_z[3 * 9 + 3]);

    // Apply
    REQUIRE(apply_tile_delta(g, delta).has_value());
    for (uint64_t r = 0; r < 3; ++r) {
        for (uint64_t c = 0; c < 4; ++c) {
            REQUIRE(g.at(2 + r, 3 + c) == 1000.0 + static_cast<double>(r * 4 + c));
        }
    }
    // Untouched nodes are unaffected.
    REQUIRE(g.at(0, 0) == original_z[0]);
    REQUIRE(g.at(7, 8) == original_z[7 * 9 + 8]);
    REQUIRE(g.at(2, 2) == original_z[2 * 9 + 2]);
    // Extents refreshed after mutation.
    REQUIRE(g.zmax == Catch::Approx(1011.0));
    REQUIRE(g.zmin == Catch::Approx(0.0));

    // Apply twice must fail verification and leave the grid unchanged.
    auto again = apply_tile_delta(g, delta, true);
    REQUIRE_FALSE(again.has_value());
    REQUIRE(again.error().code == ErrorCode::InvalidArgument);
    REQUIRE(g.at(2, 3) == 1000.0);

    // Skip verification: idempotent overwrite still permitted.
    REQUIRE(apply_tile_delta(g, delta, false).has_value());
    REQUIRE(g.at(2, 3) == 1000.0);

    // Revert restores exact pre-delta state.
    REQUIRE(revert_tile_delta(g, delta).has_value());
    REQUIRE(g.z == original_z);
    REQUIRE(g.zmin == original_min);
    REQUIRE(g.zmax == original_max);
    REQUIRE(g.nodata_count == original_nodata);

    // Reverting twice fails verification (current patch is `before`, not `after`).
    auto revert_again = revert_tile_delta(g, delta, true);
    REQUIRE_FALSE(revert_again.has_value());
    REQUIRE(g.z == original_z);

    // Full apply -> revert -> apply -> revert loop is stable.
    for (int i = 0; i < 3; ++i) {
        REQUIRE(apply_tile_delta(g, delta).has_value());
        REQUIRE(g.at(2, 3) == 1000.0);
        REQUIRE(revert_tile_delta(g, delta).has_value());
        REQUIRE(g.z == original_z);
    }
}

TEST_CASE("GridTileDelta round-trip preserves NoData sentinel exactly", "[t003][delta][nodata]") {
    Grid2D g = make_grid(4, 4, 0.0, 3.0, 0.0, 3.0);
    g.at(1, 1) = kNoDataValue;
    g.at(1, 2) = std::numeric_limits<double>::quiet_NaN();
    g.recompute_extents();
    const std::vector<double> original_z = g.z;

    std::vector<double> after = {5.0, kNoDataValue, 1.0, 2.0};  // 2x2 tile at (1,1)
    auto captured = capture_tile_delta(g, 1, 1, 2, 2, after);
    REQUIRE(captured.has_value());
    REQUIRE(captured->before[0] == kNoDataValue);
    REQUIRE(std::isnan(captured->before[1]));

    REQUIRE(apply_tile_delta(g, *captured).has_value());
    REQUIRE(g.at(1, 1) == 5.0);
    REQUIRE(g.at(1, 2) == kNoDataValue);
    REQUIRE(g.at(2, 1) == 1.0);
    REQUIRE(g.at(2, 2) == 2.0);

    REQUIRE(revert_tile_delta(g, *captured).has_value());
    // Bit-exact restoration, including exact sentinel and NaN bit pattern.
    for (size_t i = 0; i < original_z.size(); ++i) {
        if (std::isnan(original_z[i])) {
            REQUIRE(std::isnan(g.z[i]));
        } else {
            REQUIRE(g.z[i] == original_z[i]);
        }
    }
    REQUIRE(g.at(1, 1) == kNoDataValue);
    REQUIRE(g.nodata_count == 2);
}

TEST_CASE("GridTileDelta 64x64 tile round-trip on a larger grid", "[t003][delta]") {
    Grid2D g = make_grid(200, 150, 0.0, 149.0, 0.0, 199.0);
    g.recompute_extents();
    const std::vector<double> original_z = g.z;

    const uint64_t rs = 64, cs = 32;
    const uint32_t h = kGridTileSize, w = kGridTileSize;  // 64x64
    REQUIRE(h == 64);
    REQUIRE(w == 64);
    std::vector<double> after(static_cast<size_t>(h) * w, -42.0);
    after[0] = kNoDataValue;

    auto captured = capture_tile_delta(g, rs, cs, h, w, std::move(after));
    REQUIRE(captured.has_value());
    REQUIRE(captured->before.size() == 4096);

    REQUIRE(apply_tile_delta(g, *captured).has_value());
    REQUIRE(g.at(rs, cs) == kNoDataValue);
    REQUIRE(g.at(rs + 1, cs + 1) == -42.0);
    REQUIRE(g.at(rs + 63, cs + 63) == -42.0);
    REQUIRE(g.at(rs + 64, cs) == original_z[static_cast<size_t>((rs + 64) * 150 + cs)]);
    REQUIRE(g.nodata_count == 1);

    REQUIRE(revert_tile_delta(g, *captured).has_value());
    REQUIRE(g.z == original_z);
    REQUIRE(g.nodata_count == 0);

    // Tile at the far bottom-right corner (64-bit-safe indexing near the end).
    const uint64_t rs2 = 200 - 64, cs2 = 150 - 64;
    std::vector<double> after2(4096, 7.0);
    auto corner = capture_tile_delta(g, rs2, cs2, 64, 64, std::move(after2));
    REQUIRE(corner.has_value());
    REQUIRE(apply_tile_delta(g, *corner).has_value());
    REQUIRE(g.at(199, 149) == 7.0);
    REQUIRE(revert_tile_delta(g, *corner).has_value());
    REQUIRE(g.z == original_z);
}

TEST_CASE("GridTileDelta rejects invalid deltas without mutating the grid", "[t003][delta][error]") {
    Grid2D g = make_grid(4, 4, 0.0, 3.0, 0.0, 3.0);
    const std::vector<double> original_z = g.z;

    // Zero dimensions
    GridTileDelta zero_dim;
    zero_dim.height = 0;
    zero_dim.width = 2;
    zero_dim.before = {};
    zero_dim.after = {};
    REQUIRE_FALSE(validate_tile_delta(zero_dim, g.geom).has_value());
    REQUIRE_FALSE(apply_tile_delta(g, zero_dim, false).has_value());

    // Out of bounds (row_start + height > rows)
    GridTileDelta oob;
    oob.row_start = 3;
    oob.col_start = 0;
    oob.height = 2;
    oob.width = 1;
    oob.before = {0.0, 0.0};
    oob.after = {1.0, 1.0};
    auto r = apply_tile_delta(g, oob, false);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    REQUIRE_FALSE(revert_tile_delta(g, oob, false).has_value());

    // col_start + width > cols
    GridTileDelta oob_col = oob;
    oob_col.row_start = 0;
    oob_col.col_start = 3;
    oob_col.height = 1;
    oob_col.width = 2;
    REQUIRE_FALSE(validate_tile_delta(oob_col, g.geom).has_value());

    // Size mismatch between before/after and tile area
    GridTileDelta bad_size;
    bad_size.row_start = 0;
    bad_size.col_start = 0;
    bad_size.height = 2;
    bad_size.width = 2;
    bad_size.before = {0.0, 1.0, 2.0};
    bad_size.after = {0.0, 1.0, 2.0, 3.0};
    REQUIRE_FALSE(validate_tile_delta(bad_size, g.geom).has_value());
    REQUIRE_FALSE(apply_tile_delta(g, bad_size, false).has_value());

    GridTileDelta bad_after = bad_size;
    bad_after.before = {0.0, 1.0, 2.0, 3.0};
    bad_after.after = {0.0};
    REQUIRE_FALSE(validate_tile_delta(bad_after, g.geom).has_value());

    // Stale delta (before does not match current contents)
    GridTileDelta stale;
    stale.row_start = 0;
    stale.col_start = 0;
    stale.height = 1;
    stale.width = 1;
    stale.before = {999.0};
    stale.after = {1.0};
    auto stale_r = apply_tile_delta(g, stale, true);
    REQUIRE_FALSE(stale_r.has_value());
    REQUIRE(stale_r.error().code == ErrorCode::InvalidArgument);

    // Grid untouched by every failed call.
    REQUIRE(g.z == original_z);

    // capture_tile_delta validation errors
    auto cap_zero = capture_tile_delta(g, 0, 0, 0, 1, {});
    REQUIRE_FALSE(cap_zero.has_value());
    auto cap_oob = capture_tile_delta(g, 3, 0, 2, 1, {1.0, 2.0});
    REQUIRE_FALSE(cap_oob.has_value());
    auto cap_size = capture_tile_delta(g, 0, 0, 2, 2, {1.0});
    REQUIRE_FALSE(cap_size.has_value());

    // Inconsistent z array
    Grid2D broken;
    broken.geom = g.geom;
    broken.z.resize(3);
    auto broken_r = apply_tile_delta(broken, stale, false);
    REQUIRE_FALSE(broken_r.has_value());
}

TEST_CASE("GridTileDelta on single-node grid", "[t003][delta][boundary]") {
    Grid2D g = make_grid(1, 1, 5.0, 5.0, 5.0, 5.0);
    g.recompute_extents();
    auto captured = capture_tile_delta(g, 0, 0, 1, 1, {kNoDataValue});
    REQUIRE(captured.has_value());
    REQUIRE(captured->before.size() == 1);
    REQUIRE(captured->before[0] == 0.0);

    REQUIRE(apply_tile_delta(g, *captured).has_value());
    REQUIRE(g.at(0, 0) == kNoDataValue);
    REQUIRE(g.nodata_count == 1);
    REQUIRE(g.zmin == 0.0);
    REQUIRE(g.zmax == 0.0);

    REQUIRE(revert_tile_delta(g, *captured).has_value());
    REQUIRE(g.at(0, 0) == 0.0);
    REQUIRE(g.nodata_count == 0);
    REQUIRE(g.zmin == 0.0);
    REQUIRE(g.zmax == 0.0);
}
