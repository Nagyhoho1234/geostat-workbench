// =============================================================================
//  tests/unit/test_t-022.cpp — .georef I/O, 4k x 4k Raster Warping, GDAL
//  Raster Warp Adapter & Vector "Convert Coordinates" Math Ops (Task T-022).
// =============================================================================

#include "georef_io.hpp"
#include "warp_raster.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <gdal.h>
#include <gdal_priv.h>

#include <cmath>
#include <filesystem>
#include <vector>
#include <cstddef>
#include <string>
#include <system_error>

using Catch::Approx;
using namespace gs::crs;
using gs::core::ErrorCode;
using gs::core::Point2D;

TEST_CASE("T-022 .georef JSON roundtrip & enabled GCP filtering", "[t022][georef]") {
    GeorefDoc doc;
    doc.warp_method = "ThinPlateSpline";
    doc.source_units = "pixel";
    doc.target_crs_wkt2 = "EPSG:4326";
    doc.points = {
        {"P1", 0.0, 0.0, -105.0, 41.0, true},
        {"P2", 100.0, 0.0, -104.0, 41.0, true},
        {"P3", 100.0, 100.0, -104.0, 40.0, true},
        {"P4", 0.0, 100.0, -105.0, 40.0, true},
        {"OUTLIER", 50.0, 50.0, 999.0, -999.0, false},  // disabled!
    };

    const auto tmp = std::filesystem::temp_directory_path() / "gs_t022_test.georef";
    REQUIRE(save_georef_file(tmp, doc).has_value());

    auto loaded = load_georef_file(tmp);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->format == "georef");
    REQUIRE(loaded->version == 1);
    REQUIRE(loaded->warp_method == "ThinPlateSpline");
    REQUIRE(loaded->points.size() == 5);
    REQUIRE_FALSE(loaded->points[4].enabled);

    // Unified SpatialWarp ignores the disabled outlier GCP
    auto w = SpatialWarp::fit_forward(*loaded);
    REQUIRE(w.has_value());
    const Point2D mid = w->apply(50.0, 50.0);
    REQUIRE(mid.x == Approx(-104.5).margin(1e-9));
    REQUIRE(mid.y == Approx(40.5).margin(1e-9));

    // Legacy "Marcov" alias works seamlessly
    loaded->warp_method = "Marcov";
    auto w_m = SpatialWarp::fit_forward(*loaded);
    REQUIRE(w_m.has_value());
    REQUIRE(w_m->method_name() == "MarkovSpline");

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

TEST_CASE("T-022 4096x4096 raster warps cleanly with exact pixel recovery", "[t022][raster]") {
    constexpr uint32_t kSize = 4096;
    RasterImage src;
    src.width = kSize;
    src.height = kSize;
    src.bands = 1;
    src.pixels.resize(static_cast<std::size_t>(kSize) * kSize);
    // Smooth linear gradient: pixel(r, c) = (c * 255 / (kSize-1))
    for (uint32_t r = 0; r < kSize; ++r) {
        for (uint32_t c = 0; c < kSize; ++c) {
            src.at(r, c, 0) = static_cast<uint8_t>((c * 255U) / (kSize - 1));
        }
    }

    // Affine mapping pixel (0..4095, 0..4095) -> world ([100..200], [50..150])
    GeorefDoc georef;
    georef.warp_method = "Affine";
    georef.target_crs_wkt2 = "EPSG:32613";
    georef.points = {
        {"TL", 0.0, 0.0, 100.0, 150.0, true},
        {"TR", 4095.0, 0.0, 200.0, 150.0, true},
        {"BR", 4095.0, 4095.0, 200.0, 50.0, true},
        {"BL", 0.0, 4095.0, 100.0, 50.0, true},
    };

    RasterWarpOptions opts;
    opts.resample = RasterResample::Bilinear;
    auto warped = warp_raster(src, georef, opts);
    REQUIRE(warped.has_value());
    REQUIRE(warped->width == kSize);
    REQUIRE(warped->height == kSize);
    REQUIRE(warped->bounds.xmin == Approx(100.0).margin(1e-6));
    REQUIRE(warped->bounds.xmax == Approx(200.0).margin(1e-6));
    REQUIRE(warped->bounds.ymin == Approx(50.0).margin(1e-6));
    REQUIRE(warped->bounds.ymax == Approx(150.0).margin(1e-6));
    REQUIRE(warped->at(2048, 0) <= 1);
    REQUIRE(warped->at(2048, 2048) >= 126);
    REQUIRE(warped->at(2048, 2048) <= 129);
    REQUIRE(warped->at(2048, 4095) >= 254);
}

TEST_CASE("T-022 GDAL raster warp adapter writes georeferenced GeoTIFF", "[t022][gdal]") {
    GDALAllRegister();
    const auto dir = std::filesystem::temp_directory_path();
    const auto src_tif = dir / "gs_t022_src.tif";
    const auto dst_tif = dir / "gs_t022_dst.tif";

    // Create a 64x64 single-band source GeoTIFF
    GDALDriverH drv = GDALGetDriverByName("GTiff");
    REQUIRE(drv != nullptr);
    GDALDatasetH ds = GDALCreate(drv, src_tif.string().c_str(), 64, 64, 1, GDT_Byte, nullptr);
    REQUIRE(ds != nullptr);
    std::vector<uint8_t> buf(64 * 64);
    for (int r = 0; r < 64; ++r) {
        for (int c = 0; c < 64; ++c) {
            buf[static_cast<std::size_t>(r * 64 + c)] = static_cast<uint8_t>(c * 4);
        }
    }
    REQUIRE(GDALRasterIO(GDALGetRasterBand(ds, 1), GF_Write, 0, 0, 64, 64,
                         buf.data(), 64, 64, GDT_Byte, 0, 0) == CE_None);
    GDALClose(ds);

    GeorefDoc georef;
    georef.warp_method = "ThinPlateSpline";
    georef.target_crs_wkt2 = "EPSG:4326";
    georef.points = {
        {"P1", 0.0, 0.0, -105.0, 41.0, true},
        {"P2", 63.0, 0.0, -104.0, 41.0, true},
        {"P3", 63.0, 63.0, -104.0, 40.0, true},
        {"P4", 0.0, 63.0, -105.0, 40.0, true},
    };

    RasterWarpOptions opts;
    opts.dst_width = 64;
    opts.dst_height = 64;
    auto wr = warp_raster_gdal(src_tif, dst_tif, georef, opts);
    REQUIRE(wr.has_value());

    GDALDatasetH out_ds = GDALOpen(dst_tif.string().c_str(), GA_ReadOnly);
    REQUIRE(out_ds != nullptr);
    REQUIRE(GDALGetRasterXSize(out_ds) == 64);
    REQUIRE(GDALGetRasterYSize(out_ds) == 64);
    double gt[6]{};
    REQUIRE(GDALGetGeoTransform(out_ds, gt) == CE_None);
    REQUIRE(gt[0] == Approx(-105.0).margin(0.05));
    REQUIRE(gt[3] == Approx(41.0).margin(0.05));
    REQUIRE(std::string(GDALGetProjectionRef(out_ds)).find("WGS 84") != std::string::npos);
    GDALClose(out_ds);

    std::error_code ec;
    std::filesystem::remove(src_tif, ec);
    std::filesystem::remove(dst_tif, ec);
}

TEST_CASE("T-022 Vector Convert Coordinates: Add, Sub, Mul, Div, Mirror, Rotate, SwapXY",
          "[t022][vector]") {
    const std::vector<Point2D> pts = {{10.0, 20.0}, {-4.0, 8.0}};

    auto r_add = convert_vector_coordinates(pts, {VectorMathOp::Add, 5.0, -3.0, 0.0});
    REQUIRE(r_add.has_value());
    REQUIRE((*r_add)[0].x == Approx(15.0));
    REQUIRE((*r_add)[0].y == Approx(17.0));

    auto r_sub = convert_vector_coordinates(pts, {VectorMathOp::Subtract, 2.0, 4.0, 0.0});
    REQUIRE(r_sub.has_value());
    REQUIRE((*r_sub)[0].x == Approx(8.0));
    REQUIRE((*r_sub)[0].y == Approx(16.0));

    auto r_mul = convert_vector_coordinates(pts, {VectorMathOp::Multiply, 2.0, 0.5, 0.0});
    REQUIRE(r_mul.has_value());
    REQUIRE((*r_mul)[0].x == Approx(20.0));
    REQUIRE((*r_mul)[0].y == Approx(10.0));

    auto r_div = convert_vector_coordinates(pts, {VectorMathOp::Divide, 2.0, 4.0, 0.0});
    REQUIRE(r_div.has_value());
    REQUIRE((*r_div)[0].x == Approx(5.0));
    REQUIRE((*r_div)[0].y == Approx(5.0));

    // Division by zero rejected
    auto r_div0 = convert_vector_coordinates(pts, {VectorMathOp::Divide, 0.0, 2.0, 0.0});
    REQUIRE_FALSE(r_div0.has_value());
    REQUIRE(r_div0.error().code == ErrorCode::InvalidArgument);

    // Mirror X across x = 5: 10 -> 0, -4 -> 14
    auto r_mx = convert_vector_coordinates(pts, {VectorMathOp::MirrorX, 5.0, 0.0, 0.0});
    REQUIRE(r_mx.has_value());
    REQUIRE((*r_mx)[0].x == Approx(0.0));
    REQUIRE((*r_mx)[0].y == Approx(20.0));
    REQUIRE((*r_mx)[1].x == Approx(14.0));

    // Mirror Y across y = 10: 20 -> 0, 8 -> 12
    auto r_my = convert_vector_coordinates(pts, {VectorMathOp::MirrorY, 0.0, 10.0, 0.0});
    REQUIRE(r_my.has_value());
    REQUIRE((*r_my)[0].y == Approx(0.0));
    REQUIRE((*r_my)[1].y == Approx(12.0));

    // Rotate 90 deg CCW around origin: (10, 20) -> (-20, 10)
    auto r_rot = convert_vector_coordinates(pts, {VectorMathOp::RotateCCW, 0.0, 0.0, 90.0});
    REQUIRE(r_rot.has_value());
    REQUIRE((*r_rot)[0].x == Approx(-20.0).margin(1e-12));
    REQUIRE((*r_rot)[0].y == Approx(10.0).margin(1e-12));

    // Pipeline composition
    const VectorCoordTransform pipe[] = {
        {VectorMathOp::Add, 1.0, 2.0, 0.0},
        {VectorMathOp::SwapXY, 0.0, 0.0, 0.0},
    };
    auto r_pipe = convert_vector_coordinates(pts, pipe);
    REQUIRE(r_pipe.has_value());
    REQUIRE((*r_pipe)[0].x == Approx(22.0));
    REQUIRE((*r_pipe)[0].y == Approx(11.0));
}

TEST_CASE("T-022 bicubic raster warp preserves multi-band channels safely",
          "[t022][raster][f01]") {
    constexpr uint32_t kSize = 32;
    GeorefDoc georef;
    georef.warp_method = "Affine";
    georef.target_crs_wkt2 = "EPSG:32613";
    georef.points = {
        {"TL", 0.0, 0.0, 0.0, 31.0, true},
        {"TR", 31.0, 0.0, 31.0, 31.0, true},
        {"BR", 31.0, 31.0, 31.0, 0.0, true},
        {"BL", 0.0, 31.0, 0.0, 0.0, true},
    };

    for (uint32_t nb : {1u, 3u, 4u}) {
        RasterImage src;
        src.width = kSize;
        src.height = kSize;
        src.bands = nb;
        src.pixels.resize(static_cast<std::size_t>(kSize) * kSize * nb);
        for (uint32_t r = 0; r < kSize; ++r) {
            for (uint32_t c = 0; c < kSize; ++c) {
                for (uint32_t b = 0; b < nb; ++b) {
                    src.at(r, c, b) = static_cast<uint8_t>(40u * (b + 1u));
                }
            }
        }
        RasterWarpOptions opts;
        opts.resample = RasterResample::Cubic;
        auto warped = warp_raster(src, georef, opts);
        REQUIRE(warped.has_value());
        REQUIRE(warped->bands == nb);
        for (uint32_t b = 0; b < nb; ++b) {
            REQUIRE(warped->at(16, 16, b) == static_cast<uint8_t>(40u * (b + 1u)));
        }
    }

    // Invalid >4 bands rejected cleanly by RasterImage::valid().
    RasterImage bad;
    bad.width = 4;
    bad.height = 4;
    bad.bands = 5;
    bad.pixels.assign(4 * 4 * 5, 128);
    RasterWarpOptions opts;
    opts.resample = RasterResample::Cubic;
    auto bad_res = warp_raster(bad, georef, opts);
    REQUIRE_FALSE(bad_res.has_value());
    REQUIRE(bad_res.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("F-31 warp_raster_gdal routes non-GDAL-native warps accurately, honors dst_bounds & JobContext cancel",
          "[t022][f31][gdal]") {
    GDALAllRegister();
    const auto dir = std::filesystem::temp_directory_path();
    const auto src_tif = dir / "gs_f31_src.tif";
    const auto dst_tif = dir / "gs_f31_dst.tif";

    GDALDriverH drv = GDALGetDriverByName("GTiff");
    REQUIRE(drv != nullptr);
    GDALDatasetH ds = GDALCreate(drv, src_tif.string().c_str(), 32, 32, 1, GDT_Byte, nullptr);
    REQUIRE(ds != nullptr);
    std::vector<uint8_t> buf(32 * 32);
    for (int r = 0; r < 32; ++r) {
        for (int c = 0; c < 32; ++c) {
            buf[static_cast<std::size_t>(r * 32 + c)] = static_cast<uint8_t>(c * 8);
        }
    }
    REQUIRE(GDALRasterIO(GDALGetRasterBand(ds, 1), GF_Write, 0, 0, 32, 32,
                         buf.data(), 32, 32, GDT_Byte, 0, 0) == CE_None);
    GDALClose(ds);

    // Non-GDAL-native methods (FirstOrderBilinear & MarkovSpline) with explicit dst_bounds
    for (const char* method : {"1stOrderBilinear", "MarkovSpline", "InverseDistanceSquared"}) {
        GeorefDoc georef;
        georef.warp_method = method;
        georef.target_crs_wkt2 = "EPSG:4326";
        georef.points = {
            {"P1", 0.0, 0.0, -105.0, 41.0, true},
            {"P2", 31.0, 0.0, -104.0, 41.0, true},
            {"P3", 31.0, 31.0, -104.0, 40.0, true},
            {"P4", 0.0, 31.0, -105.0, 40.0, true},
        };

        RasterWarpOptions opts;
        opts.dst_width = 32;
        opts.dst_height = 32;
        opts.dst_bounds = gs::core::BBox2D{-105.0, -104.0, 40.0, 41.0};
        auto wr = warp_raster_gdal(src_tif, dst_tif, georef, opts);
        REQUIRE(wr.has_value());

        GDALDatasetH out_ds = GDALOpen(dst_tif.string().c_str(), GA_ReadOnly);
        REQUIRE(out_ds != nullptr);
        double gt[6]{};
        REQUIRE(GDALGetGeoTransform(out_ds, gt) == CE_None);
        REQUIRE(gt[0] == Approx(-105.0).margin(1e-6));
        REQUIRE(gt[3] == Approx(41.0).margin(1e-6));
        REQUIRE(gt[1] == Approx(1.0 / 32.0).margin(1e-6));
        REQUIRE(gt[5] == Approx(-1.0 / 32.0).margin(1e-6));
        GDALClose(out_ds);
    }

    // Cancellation via opts.job
    GeorefDoc georef;
    georef.warp_method = "Affine";
    georef.target_crs_wkt2 = "EPSG:4326";
    georef.points = {
        {"P1", 0.0, 0.0, -105.0, 41.0, true},
        {"P2", 31.0, 0.0, -104.0, 41.0, true},
        {"P3", 31.0, 31.0, -104.0, 40.0, true},
    };
    gs::core::JobContext cancelled_job;
    cancelled_job.request_cancel();
    RasterWarpOptions copts;
    copts.job = &cancelled_job;
    auto cres = warp_raster_gdal(src_tif, dst_tif, georef, copts);
    REQUIRE_FALSE(cres.has_value());
    REQUIRE(cres.error().code == ErrorCode::Cancelled);

    std::error_code ec;
    std::filesystem::remove(src_tif, ec);
    std::filesystem::remove(dst_tif, ec);
}
