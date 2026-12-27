// =============================================================================
//  tests/unit/test_t-026.cpp — Raster Exporter, Color Quantization (1/4/8-bit
//  dither / popularity / median-cut 555/666/888) & Sidecars (Task T-026, Ch. 32)
// =============================================================================

#include "../../libs/gs_io/src/raster_export.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>
#include <cstddef>
#include <string>

using Catch::Approx;
using namespace gs::io;

namespace {

std::filesystem::path make_temp_dir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path p = std::filesystem::temp_directory_path() / ("gs_t026_" + std::to_string(stamp));
    std::filesystem::create_directories(p);
    return p;
}

std::vector<uint8_t> make_color_gradient(uint32_t w, uint32_t h) {
    std::vector<uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
            rgba[i + 0] = static_cast<uint8_t>((x * 255) / (w - 1));
            rgba[i + 1] = static_cast<uint8_t>((y * 255) / (h - 1));
            rgba[i + 2] = static_cast<uint8_t>(((x + y) * 127) / (w + h - 2));
            rgba[i + 3] = 255;
        }
    }
    return rgba;
}

}  // namespace

TEST_CASE("T-026 Color quantization: 1/4/8-bit, Popularity, MedianCut 555/666/888 & dithering", "[t026][io]") {
    constexpr uint32_t kW = 64, kH = 64;
    const auto rgba = make_color_gradient(kW, kH);

    // 1-bit threshold + Floyd-Steinberg dither
    auto q1 = quantize_rgba(rgba, kW, kH, QuantizeOptions{ColorDepth::Bit1, QuantizeMethod::Threshold, DitherMethod::FloydSteinberg, 128});
    REQUIRE(q1.has_value());
    REQUIRE(q1->palette.size() == 2);
    REQUIRE(q1->indices.size() == kW * kH);

    // 4-bit Popularity (<= 16 colors)
    auto q4 = quantize_rgba(rgba, kW, kH, QuantizeOptions{ColorDepth::Bit4, QuantizeMethod::Popularity, DitherMethod::None});
    REQUIRE(q4.has_value());
    REQUIRE(q4->palette.size() <= 16);

    // 8-bit Median-Cut 555, 666, 888 (<= 256 colors, high fidelity RMSE < 12)
    for (QuantizeMethod m : {QuantizeMethod::MedianCut555, QuantizeMethod::MedianCut666, QuantizeMethod::MedianCut888}) {
        auto q8 = quantize_rgba(rgba, kW, kH, QuantizeOptions{ColorDepth::Bit8, m, DitherMethod::None});
        REQUIRE(q8.has_value());
        REQUIRE(q8->palette.size() <= 256);
        REQUIRE(q8->rmse < 12.0);
    }

    // Ordered Bayer 4x4 dithering
    auto qb = quantize_rgba(rgba, kW, kH, QuantizeOptions{ColorDepth::Bit4, QuantizeMethod::MedianCut666, DitherMethod::OrderedBayer4});
    REQUIRE(qb.has_value());
    REQUIRE(qb->palette.size() <= 16);
}

TEST_CASE("T-026 Exports PNG/TIF/JPG/JP2/BMP/GIF(72 DPI) + .tfw/.prj/.gsr2/.tab/.rsf sidecars", "[t026][io]") {
    const auto dir = make_temp_dir();
    constexpr uint32_t kW = 32, kH = 24;
    const auto rgba = make_color_gradient(kW, kH);
    const auto crs_utm13 = gs::crs::sidecar_from_epsg(32613).value();

    // 1. GeoTIFF + ALL 5 sidecars (.tfw, .prj, .gsr2, .tab, .rsf)
    {
        RasterExportOptions opts;
        opts.color_depth = ColorDepth::Bit32;
        opts.dpi_x = 300.0;
        opts.dpi_y = 300.0;
        opts.world_extents = {500000.0, 503200.0, 4400000.0, 4402400.0};
        opts.crs = crs_utm13;
        opts.sidecars = {true, true, true, true, true};

        const auto p = dir / "map.tif";
        auto rep = export_raster_rgba(p, rgba, kW, kH, opts);
        REQUIRE(rep.has_value());
        REQUIRE(rep->effective_dpi_x == Approx(300.0));
        REQUIRE(rep->written_files.size() == 6);  // map.tif + .tfw + .prj + .gsr2 + .tab + .rsf
        REQUIRE(std::filesystem::exists(dir / "map.tif"));
        REQUIRE(std::filesystem::exists(dir / "map.tfw"));
        REQUIRE(std::filesystem::exists(dir / "map.prj"));
        REQUIRE(std::filesystem::exists(dir / "map.tif.gsr2"));
        REQUIRE(std::filesystem::exists(dir / "map.tab"));
        REQUIRE(std::filesystem::exists(dir / "map.rsf"));
    }

    // 2. GIF: Ch. 32 forces 72 DPI and <= 256 indexed palette
    {
        RasterExportOptions opts;
        opts.dpi_x = 600.0;
        opts.dpi_y = 600.0;
        opts.sidecars.rsf = true;
        const auto p = dir / "map.gif";
        auto rep = export_raster_rgba(p, rgba, kW, kH, opts);
        REQUIRE(rep.has_value());
        REQUIRE(rep->format == RasterExportFormat::Gif);
        REQUIRE(rep->effective_dpi_x == Approx(72.0));
        REQUIRE(rep->effective_dpi_y == Approx(72.0));
        REQUIRE(rep->palette_size > 0);
        REQUIRE(rep->palette_size <= 256);
        REQUIRE(std::filesystem::exists(p));
    }

    // 3. PNG (8-bit quantized), JPG, JP2, BMP
    for (const char* fname : {"map.png", "map.jpg", "map.jp2", "map.bmp"}) {
        RasterExportOptions opts;
        opts.color_depth = (std::string(fname) == "map.png") ? ColorDepth::Bit8 : ColorDepth::Bit24;
        opts.jpeg_quality = 92;
        opts.world_extents = {0.0, 320.0, 0.0, 240.0};
        opts.sidecars.world_file = true;
        const auto p = dir / fname;
        auto rep = export_raster_rgba(p, rgba, kW, kH, opts);
        REQUIRE(rep.has_value());
        REQUIRE(std::filesystem::exists(p));
        REQUIRE(std::filesystem::file_size(p) > 0);
        REQUIRE(std::filesystem::exists(world_file_path_for(p)));
    }

    std::filesystem::remove_all(dir);
}
