#pragma once
// =============================================================================
//  gs_io/raster_export.hpp — Raster Exporter, Color Quantization (1/4/8-bit
//  dither / popularity / median-cut 555 / 666 / 888) & Georeferencing Sidecars
//  (Task T-026, Spec Ch. 32)
//
//  Exports: PNG, GeoTIFF (.tif), JPEG (.jpg), JPEG2000 (.jp2), BMP (.bmp),
//           GIF (.gif — fixed 72 DPI, indexed <= 256 colors)
//  Sidecars: World File (.tfw/.pgw/.jgw/.bpw/.gfw/.j2w), .prj, .gsr2, .tab, .rsf
// =============================================================================

#include "tiled_raster.hpp"
#include "../../gs_crs/src/sidecars.hpp"

#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <cstddef>

namespace gs::io {

enum class RasterExportFormat : uint8_t {
    Auto = 0,
    Png,
    Tiff,
    Jpeg,
    Jp2,
    Bmp,
    Gif,
    Tga,
    Pnm,
    Sun,
    Rgb,
};

enum class ColorDepth : uint8_t {
    Bit1    = 1,
    Bit4    = 4,
    Bit8    = 8,
    Bit24   = 24,
    Bit32   = 32,
    Gray8   = 108,
    Gray16  = 116,
    Gray32F = 132,
};

enum class QuantizeMethod : uint8_t {
    Popularity   = 0,
    MedianCut555 = 1,
    MedianCut666 = 2,
    MedianCut888 = 3,
    Threshold    = 4,  ///< 1-bit luminance threshold
};

enum class DitherMethod : uint8_t {
    None           = 0,
    FloydSteinberg = 1,
    OrderedBayer4  = 2,
};

struct QuantizeOptions {
    ColorDepth depth{ColorDepth::Bit8};
    QuantizeMethod method{QuantizeMethod::MedianCut888};
    DitherMethod dither{DitherMethod::FloydSteinberg};
    uint8_t threshold{128};  ///< For 1-bit Threshold mode
};

struct IndexedImage {
    uint32_t width{0};
    uint32_t height{0};
    ColorDepth depth{ColorDepth::Bit8};
    std::vector<core::ColorRGBA> palette;  ///< Size <= 2 (1-bit), 16 (4-bit), 256 (8-bit)
    std::vector<uint8_t> indices;          ///< width * height palette indices
    double rmse{0.0};                      ///< RGB root-mean-square quantization error
};

struct RasterSidecarFlags {
    bool world_file{false};  ///< Format-specific world file (.tfw, .pgw, .jgw, .j2w, .bpw, .gfw)
    bool prj{false};         ///< ESRI .prj
    bool gsr2{false};        ///< Golden Software .gsr2 JSON
    bool tab{false};         ///< MapInfo .tab raster registration
    bool rsf{false};         ///< Golden Software .rsf raster spatial reference
};

struct RasterExportOptions {
    RasterExportFormat format{RasterExportFormat::Auto};
    ColorDepth color_depth{ColorDepth::Bit32};
    QuantizeMethod quantize_method{QuantizeMethod::MedianCut888};
    DitherMethod dither_method{DitherMethod::FloydSteinberg};
    int jpeg_quality{90};       ///< 1..100 for JPEG / JP2
    double dpi_x{96.0};         ///< Ignored for GIF (Ch. 32: GIF is fixed 72 DPI)
    double dpi_y{96.0};
    core::BBox2D world_extents{0.0, 0.0, 0.0, 0.0};  ///< Valid if max > min
    std::optional<crs::SpatialReferenceSidecar> crs{};
    RasterSidecarFlags sidecars{};
};

struct RasterExportReport {
    RasterExportFormat format{RasterExportFormat::Png};
    double effective_dpi_x{96.0};
    double effective_dpi_y{96.0};
    ColorDepth effective_depth{ColorDepth::Bit32};
    std::size_t palette_size{0};
    double quantize_rmse{0.0};
    std::vector<std::filesystem::path> written_files;
};

// --- Color Quantization (1/4/8-bit, Popularity, Median-Cut 555/666/888) -----

[[nodiscard]] core::Result<IndexedImage> quantize_rgba(
    std::span<const uint8_t> rgba,
    uint32_t width,
    uint32_t height,
    const QuantizeOptions& opts = {});

// --- Sidecar formatting helpers ---------------------------------------------

[[nodiscard]] std::filesystem::path world_file_path_for(const std::filesystem::path& image_path);

[[nodiscard]] core::Result<std::string> format_world_file(
    uint32_t width, uint32_t height, const core::BBox2D& extents);

[[nodiscard]] core::Result<std::string> format_mapinfo_tab(
    const std::string& image_filename,
    uint32_t width,
    uint32_t height,
    const core::BBox2D& extents,
    const std::optional<crs::SpatialReferenceSidecar>& crs);

[[nodiscard]] core::Result<std::string> format_rsf_sidecar(
    const std::string& image_filename,
    uint32_t width,
    uint32_t height,
    double dpi_x,
    double dpi_y,
    const core::BBox2D& extents,
    const std::optional<crs::SpatialReferenceSidecar>& crs);

// --- Raster Exporter --------------------------------------------------------

[[nodiscard]] RasterExportFormat detect_raster_export_format(
    const std::filesystem::path& path) noexcept;

/// Export an RGBA8 image (row 0 = top) to PNG / TIF / JPG / JP2 / BMP / GIF
/// with optional 1/4/8-bit quantization and georeferencing sidecars.
[[nodiscard]] core::Result<RasterExportReport> export_raster_rgba(
    const std::filesystem::path& output_path,
    std::span<const uint8_t> rgba,
    uint32_t width,
    uint32_t height,
    const RasterExportOptions& opts = {});

/// Convenience overload exporting directly from a TiledRasterStore.
[[nodiscard]] core::Result<RasterExportReport> export_tiled_raster(
    const std::filesystem::path& output_path,
    TiledRasterStore& store,
    const RasterExportOptions& opts = {});

}  // namespace gs::io
