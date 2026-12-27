// =============================================================================
//  tests/gs_io/test_f32_io.cpp — F-32 Regression Tests
//  Covers:
//    * USGS DEM projected (meters) vs geographic (arc-seconds) round-trip
//    * GXF non-WGS84 CRS metadata + valid -9999 data preservation
//    * Float64 GeoTIFF PREDICTOR=3, NoData, stored extents, EsriFloat NoData,
//      warn_non_uniform=false, and ADF >32,767-cell tiled round-trip
//    * True streaming export_tiled_raster, MapInfo .tab CoordSys, PNG/JPEG/BMP DPI
//    * Surfer GRD stream-seek inspect_surfer_grd, .gsr2 sidecars, file_blank
//    * XLSX date1904 + ISO t="d" preservation + ExcelSheetInfo::hidden
//    * style_codecs .LBT font, Symbology full fields, .CLR <interp> & stretch
//    * write_dbf wide-number formatting (no leading-digit truncation)
//    * project_io modified_utc refresh on re-save & atomic SQLite snapshots
// =============================================================================

#include "db_import.hpp"
#include "excel_codec.hpp"
#include "gdal_grids.hpp"
#include "project_io.hpp"
#include "raster_export.hpp"
#include "style_codecs.hpp"
#include "surfer_grd.hpp"
#include "tabular_text.hpp"
#include "tiled_raster.hpp"

#include "../../libs/gs_crs/src/sidecars.hpp"
#include "../../libs/gs_mathtext/src/datetime_format.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
#include <gdal.h>
#endif
#if defined(GS_IO_HAS_LIBZIP) && GS_IO_HAS_LIBZIP
#include <zip.h>
#endif
#if defined(GS_IO_HAS_SQLITE3) && GS_IO_HAS_SQLITE3
#include <sqlite3.h>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <array>
#include <cstdlib>
#include <iterator>

using Catch::Approx;
using namespace gs::core;
using namespace gs::io;

namespace {

namespace fs = std::filesystem;

fs::path make_temp_dir(const char* tag) {
    static std::atomic<uint64_t> seq{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path p = fs::temp_directory_path() /
                 (std::string("gs_f32_") + tag + "_" + std::to_string(stamp) + "_" +
                  std::to_string(++seq));
    fs::create_directories(p);
    return p;
}

std::string read_text(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> read_binary(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
}

std::string utm13n_wkt2() {
    auto sc = gs::crs::sidecar_from_epsg(32613);
    if (sc) return sc->crs_wkt2;
    return "EPSG:32613";
}

std::string wgs84_geo_wkt2() {
    auto sc = gs::crs::sidecar_from_epsg(4326);
    if (sc) return sc->crs_wkt2;
    return "EPSG:4326";
}

}  // namespace

// =============================================================================
//  1. USGS DEM Projected vs Geographic Round-Trip
// =============================================================================

TEST_CASE("F-32: USGS DEM projected (meters) vs geographic (arc-seconds) round-trip",
          "[f32][io][usgsdem]") {
    const fs::path dir = make_temp_dir("dem");
    JobContext job;

    // 1A. Projected UTM 13N grid (meters)
    {
        Grid2D g;
        g.geom = {4, 5, 500000.0, 500040.0, 4400000.0, 4400030.0};
        g.z.resize(20);
        for (uint64_t r = 0; r < 4; ++r) {
            for (uint64_t c = 0; c < 5; ++c) {
                g.at(r, c) = 120.25 + double(r) * 10.5 + double(c) * 2.15;
            }
        }
        g.at(1, 2) = kNoDataValue;
        g.crs_wkt = utm13n_wkt2();
        g.recompute_extents();

        GridSaveOptions opts;
        opts.write_prj = false;
        opts.write_gsr2 = false;
        opts.write_aux_xml = false;

        const fs::path dem = dir / "utm13.dem";
        REQUIRE(save_grid(g, dem, GridFormat::UsgsDem, job, opts).has_value());

        // Inspect fixed A-record fields directly.
        const std::string raw = read_text(dem);
        REQUIRE(raw.size() >= 1024);
        REQUIRE(std::atoi(raw.substr(156, 6).c_str()) == 1);   // UTM
        REQUIRE(std::atoi(raw.substr(162, 6).c_str()) == 13);  // Zone 13N
        REQUIRE(std::atoi(raw.substr(528, 6).c_str()) == 2);   // meters
        REQUIRE(std::atoi(raw.substr(534, 6).c_str()) == 2);   // meters
        REQUIRE(std::strtod(raw.substr(786, 24).c_str(), nullptr) == Approx(0.0));
        REQUIRE(std::strtod(raw.substr(816, 12).c_str(), nullptr) == Approx(10.0));
        REQUIRE(std::strtod(raw.substr(828, 12).c_str(), nullptr) == Approx(10.0));

        auto loaded = load_grid_as(dem, GridFormat::UsgsDem, job);
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->geom.rows == 4);
        REQUIRE(loaded->geom.cols == 5);
        REQUIRE(loaded->geom.xmin == Approx(500000.0).margin(1e-3));
        REQUIRE(loaded->geom.xmax == Approx(500040.0).margin(1e-3));
        REQUIRE(loaded->geom.ymin == Approx(4400000.0).margin(1e-3));
        REQUIRE(loaded->geom.ymax == Approx(4400030.0).margin(1e-3));
        REQUIRE(is_nodata(loaded->at(1, 2)));
        for (uint64_t r = 0; r < 4; ++r) {
            for (uint64_t c = 0; c < 5; ++c) {
                if (r == 1 && c == 2) continue;
                REQUIRE(loaded->at(r, c) == Approx(g.at(r, c)).margin(0.05));
            }
        }
#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
        REQUIRE(!loaded->crs_wkt.empty());
        REQUIRE(loaded->crs_wkt.find("UTM") != std::string::npos);
#endif
    }

    // 1B. Geographic WGS 84 grid (decimal degrees -> arc-seconds in file)
    {
        Grid2D g;
        g.geom = {4, 5, -105.0, -104.96, 39.0, 39.03};
        g.z.resize(20);
        for (uint64_t r = 0; r < 4; ++r) {
            for (uint64_t c = 0; c < 5; ++c) {
                g.at(r, c) = 1500.0 + double(r) * 25.0 + double(c) * 5.5;
            }
        }
        g.at(2, 1) = kNoDataValue;
        g.crs_wkt = wgs84_geo_wkt2();
        g.recompute_extents();

        GridSaveOptions opts;
        opts.write_prj = false;
        opts.write_gsr2 = false;
        opts.write_aux_xml = false;

        const fs::path dem = dir / "geo.dem";
        REQUIRE(save_grid(g, dem, GridFormat::UsgsDem, job, opts).has_value());

        const std::string raw = read_text(dem);
        REQUIRE(std::atoi(raw.substr(156, 6).c_str()) == 0);  // Geographic
        REQUIRE(std::atoi(raw.substr(528, 6).c_str()) == 3);  // arc-seconds
        REQUIRE(std::strtod(raw.substr(816, 12).c_str(), nullptr) == Approx(36.0).margin(1e-3));

        auto loaded = load_grid_as(dem, GridFormat::UsgsDem, job);
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->geom.rows == 4);
        REQUIRE(loaded->geom.cols == 5);
        REQUIRE(loaded->geom.xmin == Approx(-105.0).margin(1e-5));
        REQUIRE(loaded->geom.xmax == Approx(-104.96).margin(1e-5));
        REQUIRE(loaded->geom.ymin == Approx(39.0).margin(1e-5));
        REQUIRE(loaded->geom.ymax == Approx(39.03).margin(1e-5));
        REQUIRE(is_nodata(loaded->at(2, 1)));
        REQUIRE(loaded->at(0, 0) == Approx(1500.0).margin(0.2));
        REQUIRE(loaded->at(3, 4) == Approx(1597.0).margin(0.2));
    }

    fs::remove_all(dir);
}

// =============================================================================
//  2. GXF Non-WGS84 CRS + Valid -9999 Data Preservation
// =============================================================================

TEST_CASE("F-32: GXF emits real projected CRS metadata and preserves valid -9999 values",
          "[f32][io][gxf]") {
    const fs::path dir = make_temp_dir("gxf");
    JobContext job;

    Grid2D g;
    g.geom = {3, 4, 500000.0, 500030.0, 4400000.0, 4400020.0};
    g.z = {
        1.0,    2.0,     3.0,  4.0,
        5.0, -9999.0, kNoDataValue, 8.0,
        9.0,   10.0,    11.0, 12.0,
    };
    g.crs_wkt = utm13n_wkt2();
    g.recompute_extents();

    // Disable sidecars to ensure CRS comes strictly from GXF #MAP_PROJECTION.
    GridSaveOptions opts;
    opts.write_prj = false;
    opts.write_gsr2 = false;
    opts.write_aux_xml = false;

    const fs::path gxf = dir / "utm_neg9999.gxf";
    REQUIRE(save_grid(g, gxf, GridFormat::Gxf, job, opts).has_value());

    const std::string text = read_text(gxf);
#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    REQUIRE(text.find("\"Transverse Mercator\"") != std::string::npos);
    REQUIRE(text.find("\"Geographic\"") == std::string::npos);
#endif
    REQUIRE(text.find("#DUMMY\n-9999\n") == std::string::npos);

    auto loaded = load_grid_as(gxf, GridFormat::Gxf, job);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->geom.rows == 3);
    REQUIRE(loaded->geom.cols == 4);
    REQUIRE_FALSE(is_nodata(loaded->at(1, 1)));
    REQUIRE(loaded->at(1, 1) == Approx(-9999.0).margin(1e-3));
    REQUIRE(is_nodata(loaded->at(1, 2)));
#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    REQUIRE(!loaded->crs_wkt.empty());
    REQUIRE((loaded->crs_wkt.find("Transverse Mercator") != std::string::npos ||
             loaded->crs_wkt.find("UTM") != std::string::npos));
#endif

    fs::remove_all(dir);
}

// =============================================================================
//  3. Float64 GeoTIFF PREDICTOR=3 + NoData + EsriFloat + ADF >32,767 cells
// =============================================================================

TEST_CASE("F-32: Float64 GeoTIFF PREDICTOR=3, NoData, warn_non_uniform, & large ADF",
          "[f32][io][geotiff][adf]") {
    const fs::path dir = make_temp_dir("gtiff");
    JobContext job;

#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    {
        Grid2D g;
        g.geom = {4, 5, 10.0, 50.0, 20.0, 50.0};
        g.z.resize(20);
        for (size_t i = 0; i < 20; ++i) g.z[i] = 100.123456789012 + double(i) * 1.25;
        g.at(2, 3) = kNoDataValue;
        g.zmin = -50.0;  // custom stored extents
        g.zmax = 500.0;

        GridSaveOptions opts;
        opts.deflate_level = 6;
        opts.use_stored_extents = true;
        opts.write_prj = false;
        opts.write_gsr2 = false;
        opts.write_aux_xml = false;

        const fs::path tif = dir / "f64_pred3.tif";
        REQUIRE(save_grid(g, tif, GridFormat::GeoTiff, job, opts).has_value());

        ensure_gdal_registered();
        const auto u8 = tif.u8string();
        std::string tif_u8(reinterpret_cast<const char*>(u8.data()), u8.size());
        GDALDatasetH ds = GDALOpen(tif_u8.c_str(), GA_ReadOnly);
        REQUIRE(ds != nullptr);
        GDALRasterBandH band = GDALGetRasterBand(ds, 1);
        REQUIRE(GDALGetRasterDataType(band) == GDT_Float64);
        int has_nd = 0;
        const double nd = GDALGetRasterNoDataValue(band, &has_nd);
        REQUIRE(has_nd != 0);
        REQUIRE(std::isnan(nd));
        const char* pred = GDALGetMetadataItem(ds, "PREDICTOR", "IMAGE_STRUCTURE");
        if (pred != nullptr) {
            REQUIRE(std::string(pred) == "3");
        }
        const char* smin = GDALGetMetadataItem(band, "STATISTICS_MINIMUM", nullptr);
        const char* smax = GDALGetMetadataItem(band, "STATISTICS_MAXIMUM", nullptr);
        REQUIRE(smin != nullptr);
        REQUIRE(smax != nullptr);
        REQUIRE(std::strtod(smin, nullptr) == Approx(-50.0));
        REQUIRE(std::strtod(smax, nullptr) == Approx(500.0));
        GDALClose(ds);

        auto loaded = load_grid(tif, job);
        REQUIRE(loaded.has_value());
        REQUIRE(is_nodata(loaded->at(2, 3)));
        REQUIRE(loaded->at(0, 0) == Approx(100.123456789012).margin(1e-11));
    }

    // EsriFloat (.flt) NoData + warn_non_uniform == false
    {
        Grid2D g;
        g.geom = {4, 4, 0.0, 6.0, 0.0, 15.0};  // dx=2, dy=5 (non-uniform)
        g.z.assign(16, 42.5);
        g.at(1, 1) = kNoDataValue;
        g.recompute_extents();

        GridSaveOptions opts;
        opts.warn_non_uniform = false;
        opts.write_prj = false;
        opts.write_gsr2 = false;
        opts.write_aux_xml = false;
        GridCodecReport rep;
        const fs::path flt = dir / "nodata_nonunif.flt";
        REQUIRE(save_grid(g, flt, GridFormat::EsriFloat, job, opts, &rep).has_value());
        REQUIRE(rep.warnings.empty());

        auto loaded = load_grid_as(flt, GridFormat::EsriFloat, job);
        REQUIRE(loaded.has_value());
        REQUIRE(is_nodata(loaded->at(1, 1)));
        REQUIRE(loaded->at(0, 0) == Approx(42.5).margin(1e-3));
    }
#endif

    // ADF coverage with >32,767 cells (200x200 = 40,000 cells -> tiled blocks, no uint16 overflow)
    {
        Grid2D g;
        g.geom = {200, 200, 0.0, 199.0, 0.0, 199.0};
        g.z.resize(40000);
        for (uint64_t r = 0; r < 200; ++r) {
            for (uint64_t c = 0; c < 200; ++c) {
                g.at(r, c) = double(r) + 0.01 * double(c);
            }
        }
        g.at(150, 175) = kNoDataValue;
        g.recompute_extents();

        const fs::path adf = dir / "large_cov.adf";
        REQUIRE(save_grid(g, adf, GridFormat::EsriGrid, job).has_value());
        auto loaded = load_grid_as(adf, GridFormat::EsriGrid, job);
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->geom.rows == 200);
        REQUIRE(loaded->geom.cols == 200);
        REQUIRE(loaded->at(0, 0) == Approx(0.0).margin(1e-3));
        REQUIRE(loaded->at(199, 199) == Approx(200.99).margin(1e-2));
        REQUIRE((is_nodata(loaded->at(150, 175)) || std::abs(loaded->at(150, 175)) > 1e30));
    }

    fs::remove_all(dir);
}

// =============================================================================
//  4. Streaming export_tiled_raster + MapInfo CoordSys + PNG/JPEG/BMP DPI
// =============================================================================

TEST_CASE("F-32: Streaming export_tiled_raster, MapInfo CoordSys & PNG/JPEG/BMP DPI",
          "[f32][io][raster]") {
#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    const fs::path dir = make_temp_dir("tiled_exp");

    // Disk-backed TiledRasterStore (512x512, 128x128 tiles, tiny LRU cache)
    TiledRasterStore store;
    TiledRasterOptions topts;
    topts.tile_size = 128;
    topts.image_threshold_mb = 0;  // force disk-backed paging
    topts.max_cache_mb = 1;        // small LRU cache
    topts.temp_dir = dir;
    REQUIRE(store.create(512, 512, topts).has_value());
    REQUIRE(store.is_disk_backed());

    std::vector<uint8_t> tile(128u * 128u * 4u);
    for (uint32_t ty = 0; ty < 4; ++ty) {
        for (uint32_t tx = 0; tx < 4; ++tx) {
            const uint8_t r = static_cast<uint8_t>(tx * 60 + 10);
            const uint8_t g = static_cast<uint8_t>(ty * 60 + 20);
            const uint8_t b = static_cast<uint8_t>((tx + ty) * 30 + 5);
            for (size_t i = 0; i < 128u * 128u; ++i) {
                tile[i * 4 + 0] = r;
                tile[i * 4 + 1] = g;
                tile[i * 4 + 2] = b;
                tile[i * 4 + 3] = 255;
            }
            REQUIRE(store.write_tile(tx, ty, tile).has_value());
        }
    }

    const auto crs_utm13 = gs::crs::sidecar_from_epsg(32613).value();
    RasterExportOptions eopts;
    eopts.color_depth = ColorDepth::Bit32;
    eopts.dpi_x = 300.0;
    eopts.dpi_y = 300.0;
    eopts.world_extents = {500000.0, 505120.0, 4400000.0, 4405120.0};
    eopts.crs = crs_utm13;
    eopts.sidecars = {true, true, true, true, true};

    const fs::path tif = dir / "streamed.tif";
    auto rep = export_tiled_raster(tif, store, eopts);
    REQUIRE(rep.has_value());
    REQUIRE(store.resident_cache_bytes() <= store.max_cache_bytes());
    REQUIRE(fs::exists(tif));

    // Verify streamed pixels across tile boundaries via GDAL
    ensure_gdal_registered();
    const auto u8 = tif.u8string();
    std::string tif_u8(reinterpret_cast<const char*>(u8.data()), u8.size());
    GDALDatasetH ds = GDALOpen(tif_u8.c_str(), GA_ReadOnly);
    REQUIRE(ds != nullptr);
    REQUIRE(GDALGetRasterXSize(ds) == 512);
    REQUIRE(GDALGetRasterYSize(ds) == 512);
    REQUIRE(GDALGetRasterCount(ds) == 4);

    auto read_rgb = [&](int x, int y) {
        uint8_t rgb[3]{0, 0, 0};
        for (int b = 0; b < 3; ++b) {
            REQUIRE(GDALRasterIO(GDALGetRasterBand(ds, b + 1), GF_Read, x, y, 1, 1,
                                 &rgb[b], 1, 1, GDT_Byte, 0, 0) == CE_None);
        }
        return std::array<uint8_t, 3>{rgb[0], rgb[1], rgb[2]};
    };
    REQUIRE(read_rgb(10, 10) == (std::array<uint8_t, 3>{10, 20, 5}));
    REQUIRE(read_rgb(200, 300) == (std::array<uint8_t, 3>{70, 140, 95}));    // tx=1, ty=2
    REQUIRE(read_rgb(500, 500) == (std::array<uint8_t, 3>{190, 200, 185}));  // tx=3, ty=3
    GDALClose(ds);

    // MapInfo .tab must contain Earth Projection (not NonEarth) for UTM 13N
    const std::string tab = read_text(dir / "streamed.tab");
    REQUIRE(tab.find("CoordSys Earth Projection") != std::string::npos);
    REQUIRE(tab.find("NonEarth") == std::string::npos);

    // Unified .gsr2 sidecar discovery
    REQUIRE(fs::exists(dir / "streamed.tif.gsr2"));
    REQUIRE(fs::exists(dir / "streamed.gsr2"));
    auto found_crs = find_sidecar_crs(tif);
    REQUIRE(found_crs.source == "gsr2");
    REQUIRE(!found_crs.crs_wkt.empty());

    // DPI metadata for PNG, JPEG, BMP (300 DPI -> 11811 px/m)
    std::vector<uint8_t> small_rgba(16u * 16u * 4u, 200);
    RasterExportOptions dopts;
    dopts.color_depth = ColorDepth::Bit24;
    dopts.dpi_x = 300.0;
    dopts.dpi_y = 300.0;

    // PNG pHYs chunk
    const fs::path png = dir / "dpi300.png";
    REQUIRE(export_raster_rgba(png, small_rgba, 16, 16, dopts).has_value());
    {
        const auto bytes = read_binary(png);
        const std::string s(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const size_t pos = s.find("pHYs");
        REQUIRE(pos != std::string::npos);
        REQUIRE(pos + 13 <= bytes.size());
        const uint32_t ppm_x = (uint32_t(bytes[pos + 4]) << 24) | (uint32_t(bytes[pos + 5]) << 16) |
                               (uint32_t(bytes[pos + 6]) << 8) | uint32_t(bytes[pos + 7]);
        REQUIRE(ppm_x == 11811u);
        REQUIRE(bytes[pos + 12] == 1u);
    }

    // JPEG JFIF APP0 DPI
    const fs::path jpg = dir / "dpi300.jpg";
    REQUIRE(export_raster_rgba(jpg, small_rgba, 16, 16, dopts).has_value());
    {
        const auto bytes = read_binary(jpg);
        REQUIRE(bytes.size() >= 18);
        REQUIRE(bytes[2] == 0xFF);
        REQUIRE(bytes[3] == 0xE0);
        REQUIRE(bytes[13] == 1u);
        const uint16_t xd = static_cast<uint16_t>((bytes[14] << 8) | bytes[15]);
        const uint16_t yd = static_cast<uint16_t>((bytes[16] << 8) | bytes[17]);
        REQUIRE(xd == 300u);
        REQUIRE(yd == 300u);
    }

    // BMP biXPelsPerMeter / biYPelsPerMeter
    const fs::path bmp = dir / "dpi300.bmp";
    REQUIRE(export_raster_rgba(bmp, small_rgba, 16, 16, dopts).has_value());
    {
        const auto bytes = read_binary(bmp);
        REQUIRE(bytes.size() >= 46);
        int32_t xp = 0, yp = 0;
        std::memcpy(&xp, bytes.data() + 38, 4);
        std::memcpy(&yp, bytes.data() + 42, 4);
        REQUIRE(xp == 11811);
        REQUIRE(yp == 11811);
    }

    store.close();
    fs::remove_all(dir);
#endif
}

// =============================================================================
//  5. Surfer GRD: Header-Only Inspect, .gsr2 Sidecar, Custom file_blank
// =============================================================================

TEST_CASE("F-32: inspect_surfer_grd header-only, .gsr2 sidecar, and file_blank respect",
          "[f32][io][surfer_grd]") {
    const fs::path dir = make_temp_dir("sgrd");
    JobContext job;

    Grid2D g;
    g.geom = {8, 10, 500000.0, 500090.0, 4400000.0, 4400070.0};
    g.z.resize(80);
    for (size_t i = 0; i < 80; ++i) g.z[i] = 10.0 + double(i);
    g.at(3, 4) = kNoDataValue;
    g.crs_wkt = utm13n_wkt2();
    g.faults.push_back(FaultTrace{{{500010.0, 4400010.0}, {500050.0, 4400050.0}}, false});
    g.recompute_extents();

    const fs::path grd = dir / "terrain.grd";
    const auto u8 = grd.u8string();
    std::string grd_u8(reinterpret_cast<const char*>(u8.data()), u8.size());
    REQUIRE(save_surfer_grd(g, grd_u8, SurferGrdFormat::Surfer7Binary, job).has_value());

    // Sidecars written next to .grd
    REQUIRE(fs::exists(dir / "terrain.gsr2"));
    REQUIRE(fs::exists(dir / "terrain.prj"));
    REQUIRE(fs::exists(dir / "terrain.grd.aux.xml"));

    // Stream-seek inspect_surfer_grd reads header/GRID/FLTI without loading DATA
    auto info = inspect_surfer_grd(grd_u8, job);
    REQUIRE(info.has_value());
    REQUIRE(info->kind == SurferGrdKind::Surfer7Binary);
    REQUIRE(info->rows == 8);
    REQUIRE(info->cols == 10);
    REQUIRE(info->version == 1);
    REQUIRE(info->fault_count == 1);
    REQUIRE(info->fault_vertex_count == 2);

    // Reload recovers CRS from sidecars
    auto loaded = load_surfer_grd(grd_u8, job);
    REQUIRE(loaded.has_value());
    REQUIRE(!loaded->crs_wkt.empty());
    REQUIRE(loaded->crs_wkt.find("UTM") != std::string::npos);

    // Respect custom file_blank instead of unconditionally blanking |v| >= 1.70140e38
    auto s7 = serialize_surfer_grd(g, SurferGrdFormat::Surfer7Binary, job);
    REQUIRE(s7.has_value());
    // Patch GRID.blankValue (offset 12+8+64 = 84) to -9999.0 and DATA[0] to 2.0e+38, DATA[1] to -9999.0
    const double custom_blank = -9999.0;
    const double huge_valid = 2.0e+38;
    std::memcpy(s7->data() + 12 + 8 + 64, &custom_blank, sizeof(double));
    const size_t data_payload_off = 12 + 80 + 8;  // DSRB(12) + GRID(80) + DATA hdr(8)
    std::memcpy(s7->data() + data_payload_off, &huge_valid, sizeof(double));
    std::memcpy(s7->data() + data_payload_off + 8, &custom_blank, sizeof(double));

    auto parsed_custom = parse_surfer_grd(*s7, job);
    REQUIRE(parsed_custom.has_value());
    REQUIRE_FALSE(is_nodata(parsed_custom->z[0]));
    REQUIRE(parsed_custom->z[0] == huge_valid);
    REQUIRE(is_nodata(parsed_custom->z[1]));

    fs::remove_all(dir);
}

// =============================================================================
//  6. XLSX date1904 + ISO t="d" Date Preservation + ExcelSheetInfo::hidden
// =============================================================================

TEST_CASE("F-32: XLSX date1904 does not shift ISO t='d' dates and populates hidden flag",
          "[f32][io][excel]") {
#if defined(GS_IO_HAS_LIBZIP) && GS_IO_HAS_LIBZIP
    const fs::path dir = make_temp_dir("xlsx1904");
    const fs::path xlsx = dir / "date1904.xlsx";

    const std::string ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet2.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        "</Types>";
    const std::string rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "</Relationships>";
    const std::string wb =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<workbookPr date1904=\"1\"/>"
        "<sheets>"
        "<sheet name=\"Visible\" sheetId=\"1\" r:id=\"rId1\"/>"
        "<sheet name=\"Secret\" sheetId=\"2\" state=\"hidden\" r:id=\"rId2\"/>"
        "</sheets></workbook>";
    const std::string wb_rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet2.xml\"/>"
        "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "</Relationships>";
    const std::string styles =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<cellXfs count=\"2\">"
        "<xf numFmtId=\"0\"/>"
        "<xf numFmtId=\"14\" applyNumberFormat=\"1\"/>"
        "</cellXfs></styleSheet>";
    const double expected_serial = gs::mathtext::civil_to_serial({2025, 1, 15, 0, 0, 0, 0}).value();
    const double serial_1904 = expected_serial - 1462.0;
    const std::string sheet1 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData><row r=\"1\">"
        "<c r=\"A1\" t=\"d\"><v>2025-01-15</v></c>"
        "<c r=\"B1\" s=\"1\"><v>" + std::to_string(static_cast<long long>(serial_1904)) + "</v></c>"
        "</row></sheetData></worksheet>";
    const std::string sheet2 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData/></worksheet>";

    int zerr = 0;
    const auto u8 = xlsx.u8string();
    std::string xlsx_u8(reinterpret_cast<const char*>(u8.data()), u8.size());
    zip_t* za = zip_open(xlsx_u8.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zerr);
    REQUIRE(za != nullptr);
    auto put = [&](const char* name, const std::string& data) {
        zip_source_t* src = zip_source_buffer(za, data.data(), data.size(), 0);
        REQUIRE(zip_file_add(za, name, src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE) >= 0);
    };
    put("[Content_Types].xml", ct);
    put("_rels/.rels", rels);
    put("xl/workbook.xml", wb);
    put("xl/_rels/workbook.xml.rels", wb_rels);
    put("xl/styles.xml", styles);
    put("xl/worksheets/sheet1.xml", sheet1);
    put("xl/worksheets/sheet2.xml", sheet2);
    REQUIRE(zip_close(za) == 0);

    auto sheets = excel_list_sheets(xlsx);
    REQUIRE(sheets.has_value());
    REQUIRE(sheets->size() == 2);
    REQUIRE(sheets->at(0).name == "Visible");
    REQUIRE_FALSE(sheets->at(0).hidden);
    REQUIRE(sheets->at(1).name == "Secret");
    REQUIRE(sheets->at(1).hidden);

    ExcelImportOptions opts;
    opts.sheet = "Visible";
    auto tbl = excel_read_sheet(xlsx, opts);
    REQUIRE(tbl.has_value());
    REQUIRE(tbl->row_count() == 1);
    REQUIRE(tbl->at(0, 0).is_datetime());
    REQUIRE(tbl->at(0, 0).number == Approx(expected_serial).margin(1e-9));
    REQUIRE(tbl->at(0, 1).is_datetime());
    REQUIRE(tbl->at(0, 1).number == Approx(expected_serial).margin(1e-9));

    fs::remove_all(dir);
#endif
}

// =============================================================================
//  7. style_codecs: .LBT font, Symbology full round-trip, .CLR <interp> & stretch
// =============================================================================

TEST_CASE("F-32: style_codecs preserves .LBT font, Symbology fields, and .CLR interp/stretch",
          "[f32][io][style]") {
    // 7A. .LBT FontStyle round-trip
    TextTemplate tpl;
    tpl.name = "Fraction";
    tpl.main_symbol_font = "MathSymbol";
    tpl.main_symbol_index = 42;
    TemplateStringItem si;
    si.text = "Numerator";
    si.x = 1.5;
    si.y = 2.5;
    si.align = 2;
    si.font.family = "Times New Roman";
    si.font.size_pt = 16.5f;
    si.font.fg_color = {10, 20, 30, 240};
    si.font.bg_color = {250, 245, 235, 128};
    si.font.flags = FontStyle::kBold | FontStyle::kItalic | FontStyle::kUnderline;
    si.font.h_align = FontStyle::kAlignRight;
    si.font.v_align = FontStyle::kVAlignCenter;
    tpl.strings.push_back(si);

    const std::string lbt_json = serialize_lbt_json({tpl});
    auto lbt_back = parse_lbt(lbt_json);
    REQUIRE(lbt_back.has_value());
    REQUIRE(lbt_back->size() == 1);
    const auto& f = (*lbt_back)[0].strings[0].font;
    REQUIRE(f.family == "Times New Roman");
    REQUIRE(f.size_pt == Approx(16.5f));
    REQUIRE(f.fg_color.r == 10);
    REQUIRE(f.fg_color.a == 240);
    REQUIRE(f.bg_color.r == 250);
    REQUIRE(f.bg_color.a == 128);
    REQUIRE(f.flags == (FontStyle::kBold | FontStyle::kItalic | FontStyle::kUnderline));
    REQUIRE(f.h_align == FontStyle::kAlignRight);
    REQUIRE(f.v_align == FontStyle::kVAlignCenter);

    // 7B. Symbology full symbol / line / fill round-trip
    SymbologyFile sym;
    sym.kind = "ClassedSymbols";
    sym.attribute_field = "GRADE";
    sym.class_method = "Quantile";
    ClassBin bin;
    bin.name = "High";
    bin.min_inclusive = 10.0;
    bin.max_exclusive = 100.0;
    bin.symbol.font_family = "GSI Geology";
    bin.symbol.glyph_index = 77;
    bin.symbol.size_in = 0.28f;
    bin.symbol.fill_color = {255, 100, 0, 255};
    bin.symbol.line_color = {0, 0, 128, 255};
    bin.line.pattern_name = "CustomDash";
    bin.line.custom_dashes_in = {0.1f, 0.05f, 0.02f, 0.05f};
    bin.line.color = {12, 34, 56, 200};
    bin.line.width_in = 0.035f;
    bin.line.start_arrow = "Triangle";
    bin.line.end_arrow = "Stealth";
    bin.line.arrow_scale = 1.75f;
    bin.fill.pattern_name = "USGS 601";
    bin.fill.fg_color = {80, 90, 100, 255};
    bin.fill.bg_color = {240, 240, 220, 255};
    bin.fill.bg_opaque = true;
    bin.fill.stretch = true;
    bin.fill.offset_x = 0.25f;
    bin.fill.offset_y = -0.15f;
    bin.fill.scale_x = 2.0f;
    bin.fill.scale_y = 1.5f;
    sym.bins.push_back(bin);

    auto sym_back = parse_symbology(serialize_symbology_json(sym));
    REQUIRE(sym_back.has_value());
    REQUIRE(sym_back->bins.size() == 1);
    const auto& b2 = sym_back->bins[0];
    REQUIRE(b2.symbol.font_family == "GSI Geology");
    REQUIRE(b2.symbol.glyph_index == 77);
    REQUIRE(b2.symbol.fill_color.r == 255);
    REQUIRE(b2.symbol.line_color.b == 128);
    REQUIRE(b2.line.pattern_name == "CustomDash");
    REQUIRE(b2.line.custom_dashes_in.size() == 4);
    REQUIRE(b2.line.custom_dashes_in[0] == Approx(0.1f));
    REQUIRE(b2.line.width_in == Approx(0.035f));
    REQUIRE(b2.line.start_arrow == "Triangle");
    REQUIRE(b2.line.end_arrow == "Stealth");
    REQUIRE(b2.line.arrow_scale == Approx(1.75f));
    REQUIRE(b2.fill.pattern_name == "USGS 601");
    REQUIRE(b2.fill.bg_opaque);
    REQUIRE(b2.fill.stretch);
    REQUIRE(b2.fill.offset_x == Approx(0.25f));
    REQUIRE(b2.fill.scale_x == Approx(2.0f));
    REQUIRE(b2.fill.scale_y == Approx(1.5f));

    // 7C. .CLR header <interp> and .clr.json stretch
    Colormap cm;
    cm.name = "Viridis";
    cm.interp = InterpolationMode::Cosine;
    cm.color_stops = {{0.0, {68, 1, 84, 255}}, {1.0, {253, 231, 37, 255}}};

    const std::string clr_ascii = serialize_clr_ascii(cm);
    REQUIRE(clr_ascii.rfind("ColorMap 2 3\n", 0) == 0);
    auto cm_ascii = parse_clr(clr_ascii);
    REQUIRE(cm_ascii.has_value());
    REQUIRE(cm_ascii->interp == InterpolationMode::Cosine);

    const std::string clr_json = serialize_clr_json(cm, "Equalize");
    std::string parsed_stretch;
    auto cm_json = parse_clr(clr_json, &parsed_stretch);
    REQUIRE(cm_json.has_value());
    REQUIRE(parsed_stretch == "Equalize");
}

// =============================================================================
//  8. write_dbf Wide-Number Formatting + project_io modified_utc + Atomic Snapshot
// =============================================================================

TEST_CASE("F-32: write_dbf preserves wide numbers without truncating leading digits",
          "[f32][io][dbf]") {
    TabularTable src;
    src.headers = {"WideVal", "Name"};
    src.rows = {
        {TabularCell::from_number(123456789012345.0), TabularCell::from_text("FifteenDigits")},
        {TabularCell::from_number(-987654321098765.0), TabularCell::from_text("NegFifteen")},
        {TabularCell::from_number(1.23456789e+24), TabularCell::from_text("HugeSci")},
        {TabularCell::from_number(-4.56789e+19), TabularCell::from_text("NegHuge")},
        {TabularCell::from_number(0.000123), TabularCell::from_text("Small")},
    };

    auto dbf = write_dbf(src);
    REQUIRE(dbf.has_value());
    auto back = parse_dbf(*dbf);
    REQUIRE(back.has_value());
    REQUIRE(back->row_count() == 5);
    REQUIRE(back->at(0, 0).is_number());
    REQUIRE(back->at(0, 0).number == Approx(123456789012345.0).epsilon(1e-12));
    REQUIRE(back->at(1, 0).number == Approx(-987654321098765.0).epsilon(1e-12));
    REQUIRE(back->at(2, 0).number == Approx(1.23456789e+24).epsilon(1e-8));
    REQUIRE(back->at(3, 0).number == Approx(-4.56789e+19).epsilon(1e-8));
    REQUIRE(back->at(4, 0).number == Approx(0.000123).margin(1e-6));
}

TEST_CASE("F-32: project_io refreshes modified_utc on re-save & db_snapshot_write_sqlite is atomic",
          "[f32][io][project][db]") {
    const fs::path dir = make_temp_dir("proj_snap");

#if defined(GS_IO_HAS_LIBZIP) && GS_IO_HAS_LIBZIP
    {
        const fs::path proj = dir / "resave.gproj";
        ProjectDoc doc;
        doc.manifest.created_utc = "2020-01-01T00:00:00Z";
        doc.manifest.modified_utc = "2020-01-01T00:00:00Z";
        doc.scene = nlohmann::json{{"v", 1}};

        REQUIRE(save_project(doc, proj, ProjectSaveOptions{.backup_before_save = false}).has_value());
        auto first = load_project(proj);
        REQUIRE(first.has_value());
        REQUIRE(first->manifest.modified_utc == "2020-01-01T00:00:00Z");

        // Re-save over existing file refreshes modified_utc automatically.
        first->scene["v"] = 2;
        REQUIRE(save_project(*first, proj, ProjectSaveOptions{.backup_before_save = false}).has_value());
        auto second = load_project(proj);
        REQUIRE(second.has_value());
        REQUIRE(second->scene["v"] == 2);
        REQUIRE(second->manifest.modified_utc != "2020-01-01T00:00:00Z");
        REQUIRE(second->manifest.created_utc == "2020-01-01T00:00:00Z");
    }
#endif

#if defined(GS_IO_HAS_SQLITE3) && GS_IO_HAS_SQLITE3
    {
        const fs::path src_db = dir / "src.sqlite";
        const auto u8 = src_db.u8string();
        std::string src_u8(reinterpret_cast<const char*>(u8.data()), u8.size());
        sqlite3* db = nullptr;
        REQUIRE(sqlite3_open(src_u8.c_str(), &db) == SQLITE_OK);
        REQUIRE(sqlite3_exec(db, "CREATE TABLE pts(x REAL, label TEXT);"
                                 "INSERT INTO pts VALUES (1.5, 'ok');",
                             nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(db);

        DbConnectionSpec spec;
        spec.backend = DbBackend::Sqlite;
        spec.sqlite_path = src_u8;

        const fs::path snap = dir / "snap.sqlite";
        const DbSnapshotItem good_items[] = {{"pts", "SELECT x, label FROM pts"}};
        REQUIRE(db_snapshot_write_sqlite(spec, good_items, snap).has_value());

        // Failed overwrite must NOT destroy the existing valid snapshot.
        const DbSnapshotItem bad_items[] = {{"broken", "SELECT * FROM no_such_table"}};
        REQUIRE_FALSE(db_snapshot_write_sqlite(spec, bad_items, snap).has_value());

        auto back = db_snapshot_read_sqlite(snap, "pts");
        REQUIRE(back.has_value());
        REQUIRE(back->row_count() == 1);
        REQUIRE(back->at(0, 0).number == Approx(1.5));
        REQUIRE(back->at(0, 1).text == "ok");
    }
#endif

    fs::remove_all(dir);
}
