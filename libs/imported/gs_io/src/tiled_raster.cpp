// =============================================================================
//  gs_io/tiled_raster.cpp — Image-to-grid luminance converter & disk-backed
//  out-of-core TiledRasterStore (Task T-025).
// =============================================================================

#include "tiled_raster.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace gs::io {
namespace {
std::atomic<uint64_t> g_tile_file_seq{1};

std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
} // namespace

core::Result<core::Grid2D> image_to_grid_u8(
    std::span<const uint8_t> pixels,
    uint32_t width,
    uint32_t height,
    uint8_t channels,
    const core::BBox2D& extents,
    core::JobContext& job) {
    if (width == 0 || height == 0 || (channels != 1 && channels != 3 && channels != 4)) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                "Invalid image dimensions or channel count (expected 1, 3, or 4)");
    }
    const uint64_t expected_bytes = static_cast<uint64_t>(width) * height * channels;
    if (pixels.size() < expected_bytes) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Pixel buffer smaller than expected");
    }

    core::Grid2D g;
    g.geom.cols = width;
    g.geom.rows = height;
    if (extents.xmax > extents.xmin && extents.ymax > extents.ymin) {
        g.geom.xmin = extents.xmin;
        g.geom.xmax = extents.xmax;
        g.geom.ymin = extents.ymin;
        g.geom.ymax = extents.ymax;
    } else {
        g.geom.xmin = 0.0;
        g.geom.xmax = static_cast<double>(width > 1 ? width - 1 : 0);
        g.geom.ymin = 0.0;
        g.geom.ymax = static_cast<double>(height > 1 ? height - 1 : 0);
    }
    g.z.resize(static_cast<size_t>(width) * static_cast<size_t>(height));

    for (uint32_t y_img = 0; y_img < height; ++y_img) {
        if ((y_img & 63u) == 0) {
            if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
            job.report_progress(double(y_img) / double(height), "image_to_grid");
        }
        // Flip Y: image row 0 is top (ymax), grid row 0 is bottom (ymin)
        const uint64_t r = static_cast<uint64_t>(height - 1u - y_img);
        const uint8_t* row_ptr = pixels.data() + static_cast<size_t>(y_img) * width * channels;
        for (uint32_t c = 0; c < width; ++c) {
            const uint8_t* px = row_ptr + static_cast<size_t>(c) * channels;
            if (channels == 1) {
                g.at(r, c) = static_cast<double>(px[0]);
            } else if (channels == 3) {
                g.at(r, c) = rgba_to_luminance(px[0], px[1], px[2], 255);
            } else {
                g.at(r, c) = rgba_to_luminance(px[0], px[1], px[2], px[3]);
            }
        }
    }
    g.recompute_extents();
    job.report_progress(1.0, "image_to_grid");
    return g;
}

core::Result<core::Grid2D> grayscale16_to_grid(
    std::span<const uint16_t> pixels,
    uint32_t width,
    uint32_t height,
    const core::BBox2D& extents,
    core::JobContext& job) {
    if (width == 0 || height == 0 || pixels.size() < static_cast<uint64_t>(width) * height) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Invalid 16-bit grayscale buffer");
    }
    core::Grid2D g;
    g.geom.cols = width;
    g.geom.rows = height;
    if (extents.xmax > extents.xmin && extents.ymax > extents.ymin) {
        g.geom.xmin = extents.xmin;
        g.geom.xmax = extents.xmax;
        g.geom.ymin = extents.ymin;
        g.geom.ymax = extents.ymax;
    } else {
        g.geom.xmin = 0.0;
        g.geom.xmax = static_cast<double>(width > 1 ? width - 1 : 0);
        g.geom.ymin = 0.0;
        g.geom.ymax = static_cast<double>(height > 1 ? height - 1 : 0);
    }
    g.z.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
    for (uint32_t y_img = 0; y_img < height; ++y_img) {
        if ((y_img & 63u) == 0 && job.is_cancelled()) {
            return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        }
        const uint64_t r = static_cast<uint64_t>(height - 1u - y_img);
        for (uint32_t c = 0; c < width; ++c) {
            g.at(r, c) = static_cast<double>(pixels[static_cast<size_t>(y_img) * width + c]);
        }
    }
    g.recompute_extents();
    return g;
}

TiledRasterStore::~TiledRasterStore() {
    close();
}

void TiledRasterStore::close() noexcept {
    std::lock_guard<std::mutex> lk(mu_);
    if (backing_file_.is_open()) {
        backing_file_.close();
    }
    if (!backing_path_.empty()) {
        std::error_code ec;
        std::filesystem::remove(backing_path_, ec);
        backing_path_.clear();
    }
    lru_.clear();
    cache_map_.clear();
    written_tiles_.clear();
    width_ = height_ = tiles_x_ = tiles_y_ = tile_bytes_ = 0;
    disk_backed_ = false;
}

core::Result<void> TiledRasterStore::create(uint32_t width, uint32_t height,
                                            const TiledRasterOptions& opts) {
    if (width == 0 || height == 0 || opts.tile_size == 0 || opts.tile_size > 4096) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Invalid TiledRasterStore geometry");
    }
    close();

    std::lock_guard<std::mutex> lk(mu_);
    width_ = width;
    height_ = height;
    tile_size_ = opts.tile_size;
    tiles_x_ = (width + tile_size_ - 1u) / tile_size_;
    tiles_y_ = (height + tile_size_ - 1u) / tile_size_;
    tile_bytes_ = tile_size_ * tile_size_ * 4u;

    const uint64_t total_bytes = static_cast<uint64_t>(width) * height * 4ULL;
    const uint64_t thresh_bytes = opts.image_threshold_mb * 1024ULL * 1024ULL;
    disk_backed_ = (total_bytes > thresh_bytes);

    max_cache_bytes_ = std::max<uint64_t>(opts.max_cache_mb * 1024ULL * 1024ULL,
                                          static_cast<uint64_t>(tile_bytes_) * 4ULL);
    max_cached_tiles_ = static_cast<size_t>(std::max<uint64_t>(4ULL, max_cache_bytes_ / tile_bytes_));

    if (disk_backed_) {
        const auto dir = opts.temp_dir.empty() ? std::filesystem::temp_directory_path() : opts.temp_dir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        backing_path_ = dir / ("gs_tiled_raster_" + std::to_string(g_tile_file_seq.fetch_add(1)) + ".bin");
        backing_file_.open(backing_path_, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        if (!backing_file_.is_open()) {
            width_ = height_ = 0;
            return core::make_error(core::ErrorCode::FileNotFound,
                                    "Unable to create disk-backed tiled raster file",
                                    path_to_utf8(backing_path_));
        }
    }
    return core::ok_result();
}

uint64_t TiledRasterStore::resident_cache_bytes() const noexcept {
    std::lock_guard<std::mutex> lk(mu_);
    return static_cast<uint64_t>(lru_.size()) * static_cast<uint64_t>(tile_bytes_);
}

core::Result<void> TiledRasterStore::flush_entry_locked(CacheEntry& e) {
    if (!disk_backed_ || !e.dirty) return core::ok_result();
    const uint32_t tx = static_cast<uint32_t>(e.key & 0xFFFFFFFFULL);
    const uint32_t ty = static_cast<uint32_t>(e.key >> 32);
    const uint64_t off = tile_file_offset(tx, ty);
    backing_file_.clear();
    backing_file_.seekp(static_cast<std::streamoff>(off), std::ios::beg);
    backing_file_.write(reinterpret_cast<const char*>(e.bytes.data()),
                        static_cast<std::streamsize>(tile_bytes_));
    backing_file_.flush();
    if (!backing_file_.good()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Failed writing paged tile to backing file",
                                path_to_utf8(backing_path_));
    }
    written_tiles_[e.key] = true;
    e.dirty = false;
    return core::ok_result();
}

core::Result<void> TiledRasterStore::evict_if_needed_locked() {
    if (!disk_backed_) return core::ok_result();
    while (lru_.size() > max_cached_tiles_) {
        CacheEntry& victim = lru_.back();
        if (auto fr = flush_entry_locked(victim); !fr) return fr;
        cache_map_.erase(victim.key);
        lru_.pop_back();
    }
    return core::ok_result();
}

core::Result<std::vector<uint8_t>> TiledRasterStore::load_tile_from_disk_locked(
    uint32_t tx, uint32_t ty) {
    std::vector<uint8_t> buf(tile_bytes_, 0);
    const TileKey key = make_key(tx, ty);
    if (!disk_backed_ || written_tiles_.find(key) == written_tiles_.end()) {
        return buf;
    }
    const uint64_t off = tile_file_offset(tx, ty);
    backing_file_.clear();
    backing_file_.seekg(static_cast<std::streamoff>(off), std::ios::beg);
    backing_file_.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(tile_bytes_));
    if (!backing_file_ || backing_file_.gcount() != static_cast<std::streamsize>(tile_bytes_)) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Failed reading paged tile from backing file",
                                path_to_utf8(backing_path_));
    }
    return buf;
}

core::Result<void> TiledRasterStore::write_tile(uint32_t tx, uint32_t ty,
                                                std::span<const uint8_t> rgba_tile) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!is_open() || tx >= tiles_x_ || ty >= tiles_y_ || rgba_tile.size() != tile_bytes_) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Invalid tile coordinates or byte size");
    }
    const TileKey key = make_key(tx, ty);
    auto it = cache_map_.find(key);
    if (it != cache_map_.end()) {
        std::memcpy(it->second->bytes.data(), rgba_tile.data(), tile_bytes_);
        it->second->dirty = true;
        lru_.splice(lru_.begin(), lru_, it->second);
    } else {
        CacheEntry entry;
        entry.key = key;
        entry.bytes.assign(rgba_tile.begin(), rgba_tile.end());
        entry.dirty = true;
        lru_.push_front(std::move(entry));
        cache_map_[key] = lru_.begin();
        if (auto er = evict_if_needed_locked(); !er) return er;
    }
    return core::ok_result();
}

core::Result<std::vector<uint8_t>> TiledRasterStore::read_tile(uint32_t tx, uint32_t ty) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!is_open() || tx >= tiles_x_ || ty >= tiles_y_) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Tile index out of bounds");
    }
    const TileKey key = make_key(tx, ty);
    auto it = cache_map_.find(key);
    if (it != cache_map_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->bytes;
    }
    auto loaded = load_tile_from_disk_locked(tx, ty);
    if (!loaded) return loaded.error();
    CacheEntry entry;
    entry.key = key;
    entry.bytes = std::move(*loaded);
    entry.dirty = false;
    lru_.push_front(std::move(entry));
    cache_map_[key] = lru_.begin();
    if (auto er = evict_if_needed_locked(); !er) return er.error();
    return cache_map_[key]->bytes;
}

core::Result<core::ColorRGBA> TiledRasterStore::read_pixel(uint32_t x, uint32_t y) {
    if (x >= width_ || y >= height_) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Pixel out of bounds");
    }
    const uint32_t tx = x / tile_size_;
    const uint32_t ty = y / tile_size_;
    auto tile_res = read_tile(tx, ty);
    if (!tile_res) return tile_res.error();
    const uint32_t lx = x % tile_size_;
    const uint32_t ly = y % tile_size_;
    const size_t off = (static_cast<size_t>(ly) * tile_size_ + lx) * 4u;
    const auto& b = *tile_res;
    return core::ColorRGBA{b[off], b[off + 1], b[off + 2], b[off + 3]};
}

core::Result<std::vector<uint8_t>> TiledRasterStore::read_region(
    uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, core::JobContext& job) {
    const uint64_t x_end = static_cast<uint64_t>(x0) + static_cast<uint64_t>(w);
    const uint64_t y_end = static_cast<uint64_t>(y0) + static_cast<uint64_t>(h);
    if (!is_open() || w == 0 || h == 0 ||
        x_end > static_cast<uint64_t>(width_) || y_end > static_cast<uint64_t>(height_)) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Invalid read_region rectangle");
    }
    std::vector<uint8_t> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0);
    const uint32_t tx0 = x0 / tile_size_;
    const uint32_t tx1 = static_cast<uint32_t>((x_end - 1ULL) / tile_size_);
    const uint32_t ty0 = y0 / tile_size_;
    const uint32_t ty1 = static_cast<uint32_t>((y_end - 1ULL) / tile_size_);

    for (uint32_t ty = ty0; ty <= ty1; ++ty) {
        if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        for (uint32_t tx = tx0; tx <= tx1; ++tx) {
            auto tile_res = read_tile(tx, ty);
            if (!tile_res) return tile_res.error();
            const uint64_t tile_x0 = static_cast<uint64_t>(tx) * tile_size_;
            const uint64_t tile_y0 = static_cast<uint64_t>(ty) * tile_size_;
            const uint64_t gx_start = std::max<uint64_t>(x0, tile_x0);
            const uint64_t gx_end = std::min<uint64_t>(x_end, tile_x0 + tile_size_);
            const uint64_t gy_start = std::max<uint64_t>(y0, tile_y0);
            const uint64_t gy_end = std::min<uint64_t>(y_end, tile_y0 + tile_size_);
            const size_t copy_bytes = static_cast<size_t>(gx_end - gx_start) * 4u;
            for (uint64_t gy = gy_start; gy < gy_end; ++gy) {
                const size_t src_off = (static_cast<size_t>(gy - tile_y0) * tile_size_ +
                                        static_cast<size_t>(gx_start - tile_x0)) * 4u;
                const size_t dst_off = (static_cast<size_t>(gy - y0) * w +
                                        static_cast<size_t>(gx_start - x0)) * 4u;
                std::memcpy(out.data() + dst_off, tile_res->data() + src_off, copy_bytes);
            }
        }
    }
    return out;
}

} // namespace gs::io
