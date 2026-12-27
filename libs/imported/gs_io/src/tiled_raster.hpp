#pragma once
// =============================================================================
//  gs_io/tiled_raster.hpp — Image-to-grid luminance converter & disk-backed
//  out-of-core TiledRasterStore (Task T-025, Spec Ch. 6, 32, 33).
//
//  * Color image -> Grid2D luminance: I = A * (0.30*R + 0.59*G + 0.11*B)
//    where A is normalized alpha in [0, 1] and R, G, B are 0..255.
//  * Grayscale image -> Grid2D exact pixel value without normalization.
//  * Rasters exceeding `image_threshold_mb` automatically page 256x256 RGBA
//    tiles through an on-disk binary backing file with a bounded LRU tile cache
//    so >2 GB rasters operate cleanly under a configurable RAM budget (<256 MB).
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <list>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace gs::io {

inline constexpr uint32_t kDefaultTileSize = 256;

struct RasterDescriptor {
    uint32_t width{0};
    uint32_t height{0};
    uint8_t channels{4};           // 1 (gray), 3 (RGB), 4 (RGBA)
    uint8_t bits_per_channel{8};   // 8 or 16
    core::BBox2D extents{0.0, 0.0, 0.0, 0.0};
    std::string crs_wkt;

    [[nodiscard]] uint64_t uncompressed_bytes() const noexcept {
        return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) *
               static_cast<uint64_t>(channels) * static_cast<uint64_t>(bits_per_channel / 8);
    }
};

// Exact Ch. 6 luminance formula: I = A * (0.30*R + 0.59*G + 0.11*B)
[[nodiscard]] inline double rgba_to_luminance(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept {
    const double alpha = static_cast<double>(a) / 255.0;
    return alpha * (0.30 * static_cast<double>(r) +
                    0.59 * static_cast<double>(g) +
                    0.11 * static_cast<double>(b));
}

// Converts an in-memory 8-bit image (row 0 = top, standard image order) into a
// Grid2D (row 0 = bottom / ymin, row height-1 = top / ymax).
// - channels == 1: exact grayscale pixel value (0..255) without normalization.
// - channels == 3 or 4: I = A * (0.30*R + 0.59*G + 0.11*B).
[[nodiscard]] core::Result<core::Grid2D> image_to_grid_u8(
    std::span<const uint8_t> pixels,
    uint32_t width,
    uint32_t height,
    uint8_t channels,
    const core::BBox2D& extents,
    core::JobContext& job);

// Converts 16-bit grayscale image (row 0 = top) directly to Grid2D without normalization.
[[nodiscard]] core::Result<core::Grid2D> grayscale16_to_grid(
    std::span<const uint16_t> pixels,
    uint32_t width,
    uint32_t height,
    const core::BBox2D& extents,
    core::JobContext& job);

struct TiledRasterOptions {
    uint32_t tile_size{kDefaultTileSize};
    uint64_t image_threshold_mb{512};     // Switch to disk-backed paging above this size
    uint64_t max_cache_mb{128};           // Bounded LRU tile cache RAM cap
    std::filesystem::path temp_dir;       // Empty -> std::filesystem::temp_directory_path()
};

// Out-of-core tiled RGBA8 raster store with transparent in-memory vs disk-paged
// backing determined by `image_threshold_mb`. Thread-safe tile reads/writes.
class TiledRasterStore {
public:
    TiledRasterStore() = default;
    ~TiledRasterStore();

    TiledRasterStore(const TiledRasterStore&) = delete;
    TiledRasterStore& operator=(const TiledRasterStore&) = delete;

    // Allocates either an in-memory tile store or an on-disk sparse/paged tile file
    // if width*height*4 > image_threshold_mb * 1 MiB.
    [[nodiscard]] core::Result<void> create(uint32_t width, uint32_t height,
                                            const TiledRasterOptions& opts = {});

    [[nodiscard]] bool is_open() const noexcept { return width_ > 0 && height_ > 0; }
    [[nodiscard]] bool is_disk_backed() const noexcept { return disk_backed_; }
    [[nodiscard]] uint32_t width() const noexcept { return width_; }
    [[nodiscard]] uint32_t height() const noexcept { return height_; }
    [[nodiscard]] uint32_t tile_size() const noexcept { return tile_size_; }
    [[nodiscard]] uint32_t tiles_x() const noexcept { return tiles_x_; }
    [[nodiscard]] uint32_t tiles_y() const noexcept { return tiles_y_; }
    [[nodiscard]] uint64_t logical_bytes() const noexcept {
        return static_cast<uint64_t>(width_) * static_cast<uint64_t>(height_) * 4ULL;
    }
    [[nodiscard]] uint64_t resident_cache_bytes() const noexcept;
    [[nodiscard]] uint64_t max_cache_bytes() const noexcept { return max_cache_bytes_; }

    // Writes a full tile (tile_size x tile_size x 4 RGBA8 bytes).
    [[nodiscard]] core::Result<void> write_tile(uint32_t tx, uint32_t ty,
                                                std::span<const uint8_t> rgba_tile);

    // Reads a full tile (returns tile_size * tile_size * 4 RGBA8 bytes; unwritten tiles = 0).
    [[nodiscard]] core::Result<std::vector<uint8_t>> read_tile(uint32_t tx, uint32_t ty);

    // Reads a single RGBA pixel (x in [0, width), y in [0, height)).
    [[nodiscard]] core::Result<core::ColorRGBA> read_pixel(uint32_t x, uint32_t y);

    // Streams an arbitrary sub-rectangle [x0, x0+w) x [y0, y0+h) into an RGBA8 buffer.
    [[nodiscard]] core::Result<std::vector<uint8_t>> read_region(
        uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, core::JobContext& job);

    void close() noexcept;

private:
    using TileKey = uint64_t;
    [[nodiscard]] static constexpr TileKey make_key(uint32_t tx, uint32_t ty) noexcept {
        return (static_cast<uint64_t>(ty) << 32) | static_cast<uint64_t>(tx);
    }
    [[nodiscard]] uint64_t tile_file_offset(uint32_t tx, uint32_t ty) const noexcept {
        return (static_cast<uint64_t>(ty) * static_cast<uint64_t>(tiles_x_) +
                static_cast<uint64_t>(tx)) * static_cast<uint64_t>(tile_bytes_);
    }

    struct CacheEntry {
        TileKey key{0};
        std::vector<uint8_t> bytes;
        bool dirty{false};
    };

    [[nodiscard]] core::Result<void> evict_if_needed_locked();
    [[nodiscard]] core::Result<void> flush_entry_locked(CacheEntry& e);
    [[nodiscard]] core::Result<std::vector<uint8_t>> load_tile_from_disk_locked(
        uint32_t tx, uint32_t ty);

    mutable std::mutex mu_;
    uint32_t width_{0}, height_{0};
    uint32_t tile_size_{kDefaultTileSize};
    uint32_t tiles_x_{0}, tiles_y_{0};
    uint32_t tile_bytes_{0};
    bool disk_backed_{false};
    uint64_t max_cache_bytes_{128ULL * 1024ULL * 1024ULL};
    size_t max_cached_tiles_{512};

    std::filesystem::path backing_path_;
    std::fstream backing_file_;
    std::unordered_map<TileKey, bool> written_tiles_;

    // LRU cache (front = MRU, back = LRU)
    std::list<CacheEntry> lru_;
    std::unordered_map<TileKey, std::list<CacheEntry>::iterator> cache_map_;
};

} // namespace gs::io
