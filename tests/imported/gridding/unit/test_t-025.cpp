#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <vector>

#include "tiled_raster.hpp"

using namespace gs::core;
using namespace gs::io;

TEST_CASE("T-025: Image-to-grid luminance exact Ch. 6 formula & grayscale direct import", "[t025]") {
    JobContext job;
    // 2x2 RGBA image (top-left = pure red opaque, top-right = pure green 50% alpha,
    // bottom-left = pure blue opaque, bottom-right = white opaque)
    std::vector<uint8_t> rgba = {
        255, 0,   0,   255,   0,   255, 0,   128,
        0,   0,   255, 255,   255, 255, 255, 255
    };
    auto g = image_to_grid_u8(rgba, 2, 2, 4, {0.0, 10.0, 0.0, 20.0}, job);
    REQUIRE(g.has_value());
    REQUIRE(g->geom.rows == 2);
    REQUIRE(g->geom.cols == 2);
    // Grid row 1 is top of image; grid row 0 is bottom of image
    REQUIRE(g->at(1, 0) == Catch::Approx(0.30 * 255.0));
    REQUIRE(g->at(1, 1) == Catch::Approx((128.0 / 255.0) * (0.59 * 255.0)));
    REQUIRE(g->at(0, 0) == Catch::Approx(0.11 * 255.0));
    REQUIRE(g->at(0, 1) == Catch::Approx(255.0));

    // Grayscale 8-bit exact unnormalized
    std::vector<uint8_t> gray = {10, 200, 42, 255};
    auto gg = image_to_grid_u8(gray, 2, 2, 1, {}, job);
    REQUIRE(gg.has_value());
    REQUIRE(gg->at(1, 0) == 10.0);
    REQUIRE(gg->at(1, 1) == 200.0);
    REQUIRE(gg->at(0, 0) == 42.0);
    REQUIRE(gg->at(0, 1) == 255.0);

    // Grayscale 16-bit exact unnormalized
    std::vector<uint16_t> g16 = {1000, 65000, 0, 12345};
    auto gg16 = grayscale16_to_grid(g16, 2, 2, {}, job);
    REQUIRE(gg16.has_value());
    REQUIRE(gg16->at(1, 1) == 65000.0);
    REQUIRE(gg16->at(0, 1) == 12345.0);
}

TEST_CASE("T-025: Disk-backed TiledRasterStore opens >2 GB logical raster under <256 MB RAM", "[t025]") {
    TiledRasterStore store;
    TiledRasterOptions opts;
    opts.tile_size = 256;
    opts.image_threshold_mb = 512; // 24000 * 24000 * 4 = 2.304 GB > 512 MB -> disk backed!
    opts.max_cache_mb = 4;         // strict 4 MB LRU cache cap (16 tiles of 256 KB)

    REQUIRE(store.create(24000, 24000, opts).has_value());
    REQUIRE(store.is_disk_backed());
    REQUIRE(store.logical_bytes() > 2ULL * 1024ULL * 1024ULL * 1024ULL);

    // Write 32 distinct tiles (exceeds 16-tile LRU cache, forcing disk eviction + reload)
    const size_t tb = 256u * 256u * 4u;
    std::vector<uint8_t> tile(tb);
    for (uint32_t i = 0; i < 32; ++i) {
        std::fill(tile.begin(), tile.end(), static_cast<uint8_t>(i * 7 + 3));
        REQUIRE(store.write_tile(i, 0, tile).has_value());
    }
    // Resident RAM stays strictly bounded well below 256 MB (<= 4 MB)
    REQUIRE(store.resident_cache_bytes() <= 4ULL * 1024ULL * 1024ULL);

    // Re-read evicted tile 0 from disk and verify exact pixels
    auto px0 = store.read_pixel(10, 10);
    REQUIRE(px0.has_value());
    REQUIRE(px0->r == 3);
    REQUIRE(px0->g == 3);

    auto px31 = store.read_pixel(31 * 256 + 5, 5);
    REQUIRE(px31.has_value());
    REQUIRE(px31->r == static_cast<uint8_t>(31 * 7 + 3));

    // Cross-tile read_region
    JobContext job;
    auto reg = store.read_region(250, 0, 12, 4, job);
    REQUIRE(reg.has_value());
    REQUIRE(reg->size() == 12u * 4u * 4u);
    REQUIRE((*reg)[0] == 3);                // pixel x=250 -> tile 0
    REQUIRE((*reg)[6 * 4] == 10);           // pixel x=256 -> tile 1 (1*7+3=10)
    store.close();
}
