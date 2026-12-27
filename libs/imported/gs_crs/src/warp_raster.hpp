#pragma once
// =============================================================================
//  gs_crs/warp_raster.hpp — Parallel 10-method Raster Warper, GDAL Raster Warp
//  Adapter & Vector "Convert Coordinates" Math Operations (Task T-022, Ch. 26).
// =============================================================================

#include "georef_io.hpp"

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <cstddef>

namespace gs::crs {

// --- Resampling modes --------------------------------------------------------
enum class RasterResample : uint8_t {
    Nearest = 0,
    Bilinear = 1,
    Cubic = 2
};

// Lightweight interleaved 8-bit multi-band raster buffer (1=Gray, 3=RGB, 4=RGBA).
struct RasterImage {
    uint32_t width{0};
    uint32_t height{0};
    uint32_t bands{1};
    // Target/current world bounds [xmin, xmax, ymin, ymax]
    core::BBox2D bounds{0.0, 0.0, 0.0, 0.0};
    std::string crs_wkt;
    // Row-major top-down (row 0 = ymax / top) interleaved pixels: size == width*height*bands
    std::vector<uint8_t> pixels;

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 && bands >= 1 && bands <= 4 &&
               pixels.size() == static_cast<std::size_t>(width) * height * bands;
    }
    [[nodiscard]] uint8_t at(uint32_t row, uint32_t col, uint32_t band = 0) const noexcept {
        return pixels[(static_cast<std::size_t>(row) * width + col) * bands + band];
    }
    uint8_t& at(uint32_t row, uint32_t col, uint32_t band = 0) noexcept {
        return pixels[(static_cast<std::size_t>(row) * width + col) * bands + band];
    }
};

struct RasterWarpOptions {
    uint32_t dst_width{0};      // 0 => keep source width
    uint32_t dst_height{0};     // 0 => keep source height
    std::optional<core::BBox2D> dst_bounds{};  // unset => derived from warped source corners
    RasterResample resample{RasterResample::Bilinear};
    uint8_t nodata_fill{0};
    uint32_t max_threads{0};    // 0 => hardware concurrency
    core::JobContext* job{nullptr};
};

// Parallel backward-mapped raster warp supporting all 10 Surfer warp methods
// (Affine, 1st/2nd/3rd Polynomial, TPS, NatCubic, Markov, Exp, RatQuad, IDW²).
// Source coordinates in `georef` are pixel coordinates (col, row) where col in
// [0..width-1], row in [0..height-1].
[[nodiscard]] core::Result<RasterImage> warp_raster(
    const RasterImage& src,
    const GeorefDoc& georef,
    const RasterWarpOptions& opts = {});

// GDAL raster warp adapter: reads `src_path`, attaches enabled GCPs from
// `georef`, warps via GDALWarpOperation (GCP polynomial order 1..3 or TPS) and
// writes a georeferenced GeoTIFF to `dst_path` with embedded target CRS WKT2.
[[nodiscard]] core::Result<void> warp_raster_gdal(
    const std::filesystem::path& src_path,
    const std::filesystem::path& dst_path,
    const GeorefDoc& georef,
    const RasterWarpOptions& opts = {});

// --- Vector "Convert Coordinates" Math Operations (Ch. 26) -------------------
enum class VectorMathOp : uint8_t {
    Add = 0,       // x' = x + param_x,   y' = y + param_y
    Subtract,      // x' = x - param_x,   y' = y - param_y
    Multiply,      // x' = x * param_x,   y' = y * param_y
    Divide,        // x' = x / param_x,   y' = y / param_y  (rejects 0)
    MirrorX,       // x' = 2*pivot_x - x, y' = y            (horizontal flip across x = pivot_x)
    MirrorY,       // x' = x,             y' = 2*pivot_y - y (vertical flip across y = pivot_y)
    RotateCCW,     // rotate CCW by angle_deg around (pivot_x, pivot_y)
    SwapXY         // (x', y') = (y, x)
};

struct VectorCoordTransform {
    VectorMathOp op{VectorMathOp::Add};
    double param_x{0.0};    // operand X (or pivot_x for MirrorX / RotateCCW)
    double param_y{0.0};    // operand Y (or pivot_y for MirrorY / RotateCCW)
    double angle_deg{0.0};  // CCW angle in degrees for RotateCCW
};

// Apply an atomic coordinate math transform to a span of 2D points (in-place or
// returning a new vector). Rejects non-finite operands and division by zero.
[[nodiscard]] core::Result<std::vector<core::Point2D>> convert_vector_coordinates(
    std::span<const core::Point2D> points,
    const VectorCoordTransform& xform);

// Apply a chain of VectorCoordTransform steps in order.
[[nodiscard]] core::Result<std::vector<core::Point2D>> convert_vector_coordinates(
    std::span<const core::Point2D> points,
    std::span<const VectorCoordTransform> pipeline);

}  // namespace gs::crs
