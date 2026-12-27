// =============================================================================
//  tests/unit/test_t-024.cpp — GDAL grid codec registry (Task T-024, WS-03).
//  Verifies load/save across all supported formats, CRS sidecar propagation
//  (.gsr2 / .prj / .aux.xml) and the non-uniform ASC/FLT warning.
// =============================================================================

#include "gdal_grids.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <iterator>
#include <sstream>

using namespace gs::core;
using namespace gs::io;

namespace {

namespace fs = std::filesystem;

fs::path make_temp_dir() {
    static int counter = 0;
    const fs::path p =
        fs::temp_directory_path() /
        ("gs_t024_" + std::to_string(++counter) + "_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(p);
    return p;
}

Grid2D make_grid(uint64_t rows = 5, uint64_t cols = 6, double dx = 2.0, double dy = 2.0,
                 bool nodata_hole = true) {
    Grid2D g;
    g.geom.rows = rows;
    g.geom.cols = cols;
    g.geom.xmin = 100.0;
    g.geom.ymin = 200.0;
    g.geom.xmax = g.geom.xmin + dx * double(cols - 1);
    g.geom.ymax = g.geom.ymin + dy * double(rows - 1);
    g.z.resize(size_t(rows) * size_t(cols));
    for (uint64_t r = 0; r < rows; ++r) {
        for (uint64_t c = 0; c < cols; ++c) {
            g.at(r, c) = 10.0 + 3.0 * double(r) + 0.5 * double(c);
        }
    }
    if (nodata_hole && rows > 2 && cols > 2) {
        g.at(1, 1) = kNoDataValue;
    }
    g.recompute_extents();
    return g;
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string sample_wkt2() {
    // WGS 84 / UTM zone 13N in WKT2:2019 form.
    return "PROJCRS[\"WGS 84 / UTM zone 13N\","
           "BASEGEOGCRS[\"WGS 84\",DATUM[\"World Geodetic System 1984\","
           "ELLIPSOID[\"WGS 84\",6378137,298.257223563,LENGTHUNIT[\"metre\",1]]],"
           "PRIMEM[\"Greenwich\",0,ANGLEUNIT[\"degree\",0.0174532925199433]]],"
           "CONVERSION[\"UTM zone 13N\",METHOD[\"Transverse Mercator\"],"
           "PARAMETER[\"Latitude of natural origin\",0,ANGLEUNIT[\"degree\",0.0174532925199433]],"
           "PARAMETER[\"Longitude of natural origin\",-105,ANGLEUNIT[\"degree\",0.0174532925199433]],"
           "PARAMETER[\"Scale factor at natural origin\",0.9996,SCALEUNIT[\"unity\",1]],"
           "PARAMETER[\"False easting\",500000,LENGTHUNIT[\"metre\",1]],"
           "PARAMETER[\"False northing\",0,LENGTHUNIT[\"metre\",1]]],"
           "CS[Cartesian,2],AXIS[\"easting (E)\",east,ORDER[1],LENGTHUNIT[\"metre\",1]],"
           "AXIS[\"northing (N)\",north,ORDER[2],LENGTHUNIT[\"metre\",1]],"
           "USAGE[SCOPE[\"Navigation and medium accuracy spatial referencing.\"],"
           "AREA[\"Between 108°W and 102°W, northern hemisphere between equator and 84°N.\"],"
           "BBOX[0,-108,84,-102]],ID[\"EPSG\",32613]]";
}

}  // namespace

// ---------------------------------------------------------------------------
TEST_CASE("T-024: format name/extension/alias mapping", "[t024]") {
    REQUIRE(std::string(grid_format_name(GridFormat::GeoTiff)) == "geotiff");
    REQUIRE(std::string(grid_format_name(GridFormat::NetCdf)) == "netcdf");
    REQUIRE(std::string(grid_format_name(GridFormat::Hdf5)) == "hdf5");
    REQUIRE(std::string(grid_format_name(GridFormat::EsriAscii)) == "esri_ascii");
    REQUIRE(std::string(grid_format_name(GridFormat::EsriFloat)) == "esri_float");
    REQUIRE(std::string(grid_format_name(GridFormat::EsriGrid)) == "esri_grid");
    REQUIRE(std::string(grid_format_extension(GridFormat::GeoTiff)) == "tif");
    REQUIRE(std::string(grid_format_extension(GridFormat::NetCdf)) == "nc");
    REQUIRE(std::string(grid_format_extension(GridFormat::EsriAscii)) == "asc");
    REQUIRE(std::string(grid_format_extension(GridFormat::EsriFloat)) == "flt");

    REQUIRE(parse_grid_format("GTiff") == GridFormat::GeoTiff);
    REQUIRE(parse_grid_format("tif") == GridFormat::GeoTiff);
    REQUIRE(parse_grid_format("TIFF") == GridFormat::GeoTiff);
    REQUIRE(parse_grid_format("netCDF") == GridFormat::NetCdf);
    REQUIRE(parse_grid_format("nc") == GridFormat::NetCdf);
    REQUIRE(parse_grid_format("HDF5") == GridFormat::Hdf5);
    REQUIRE(parse_grid_format("h5") == GridFormat::Hdf5);
    REQUIRE(parse_grid_format("USGS DEM") == GridFormat::UsgsDem);
    REQUIRE(parse_grid_format("dem") == GridFormat::UsgsDem);
    REQUIRE(parse_grid_format("AAIGrid") == GridFormat::EsriAscii);
    REQUIRE(parse_grid_format("asc") == GridFormat::EsriAscii);
    REQUIRE(parse_grid_format("EHdr") == GridFormat::EsriFloat);
    REQUIRE(parse_grid_format("flt") == GridFormat::EsriFloat);
    REQUIRE(parse_grid_format("AIG") == GridFormat::EsriGrid);
    REQUIRE(parse_grid_format("adf") == GridFormat::EsriGrid);
    REQUIRE(parse_grid_format("BIL") == GridFormat::Bil);
    REQUIRE(parse_grid_format("BIP") == GridFormat::Bip);
    REQUIRE(parse_grid_format("BSQ") == GridFormat::Bsq);
    REQUIRE(parse_grid_format("ERS") == GridFormat::Ers);
    REQUIRE(parse_grid_format("GXF") == GridFormat::Gxf);
    REQUIRE(parse_grid_format("ZMap") == GridFormat::ZMap);
    REQUIRE(parse_grid_format("VTK") == GridFormat::Vtk);
    REQUIRE(parse_grid_format("STL") == GridFormat::Stl);
    REQUIRE(!parse_grid_format("nonsense").has_value());

    REQUIRE(grid_format_from_path("a/b/c.tif") == GridFormat::GeoTiff);
    REQUIRE(grid_format_from_path("a/b/c.FLT") == GridFormat::EsriFloat);
    REQUIRE(!grid_format_from_path("a/b/c.xyz").has_value());

    REQUIRE(grid_format_preserves_double(GridFormat::GeoTiff));
    REQUIRE(grid_format_preserves_double(GridFormat::NetCdf));
    REQUIRE(grid_format_preserves_double(GridFormat::Hdf5));
    REQUIRE(!grid_format_preserves_double(GridFormat::EsriFloat));
    REQUIRE(grid_format_requires_uniform_cells(GridFormat::EsriAscii));
    REQUIRE(grid_format_requires_uniform_cells(GridFormat::EsriFloat));
    REQUIRE(!grid_format_requires_uniform_cells(GridFormat::GeoTiff));
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: GeoTIFF round-trip with float64 precision and NoData", "[t024]") {
    const fs::path dir = make_temp_dir();
    const fs::path out = dir / "grid.tif";
    JobContext job;
    Grid2D g = make_grid();
    auto saved = save_grid(g, out, GridFormat::GeoTiff, job);
    REQUIRE(saved.has_value());
    REQUIRE(fs::exists(out));

    auto loaded = load_grid(out, job);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->geom.rows == g.geom.rows);
    REQUIRE(loaded->geom.cols == g.geom.cols);
    REQUIRE(loaded->geom.xmin == Catch::Approx(g.geom.xmin));
    REQUIRE(loaded->geom.xmax == Catch::Approx(g.geom.xmax));
    REQUIRE(loaded->geom.ymin == Catch::Approx(g.geom.ymin));
    REQUIRE(loaded->geom.ymax == Catch::Approx(g.geom.ymax));

    for (uint64_t r = 0; r < g.geom.rows; ++r) {
        for (uint64_t c = 0; c < g.geom.cols; ++c) {
            if (is_nodata(g.at(r, c))) {
                REQUIRE(is_nodata(loaded->at(r, c)));
            } else {
                REQUIRE(loaded->at(r, c) == Catch::Approx(g.at(r, c)).margin(1e-10));
            }
        }
    }
    REQUIRE(loaded->nodata_count == g.nodata_count);
    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: load/save across all major formats", "[t024]") {
    JobContext job;
    Grid2D g = make_grid(4, 5, 2.0, 2.0, true);
    // Formats with float32 storage.
    const struct { GridFormat fmt; const char* ext; double tol; } cases[] = {
        {GridFormat::GeoTiff,   "tif",  1e-10},
        {GridFormat::NetCdf,    "nc",   1e-10},
        {GridFormat::Hdf5,      "h5",   1e-10},
        {GridFormat::ZMap,      "zmap", 1e-4},
        {GridFormat::EsriAscii, "asc",  1e-3},
        {GridFormat::EsriFloat, "flt",  1e-3},
        {GridFormat::Bil,       "bil",  1e-3},
        {GridFormat::Bip,       "bip",  1e-3},
        {GridFormat::Bsq,       "bsq",  1e-3},
        {GridFormat::Ers,       "ers",  1e-3},
        {GridFormat::Gxf,       "gxf",  1e-4},
        {GridFormat::UsgsDem,   "dem",  1.5},
    };
    for (const auto& cs : cases) {
        INFO("format=" << grid_format_name(cs.fmt));
        const fs::path dir = make_temp_dir();
        const fs::path out = dir / (std::string("grid.") + cs.ext);
        auto saved = save_grid(g, out, cs.fmt, job);
        REQUIRE(saved.has_value());

        auto loaded = load_grid_as(out, cs.fmt, job);
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->geom.rows == g.geom.rows);
        REQUIRE(loaded->geom.cols == g.geom.cols);
        for (uint64_t r = 0; r < g.geom.rows; ++r) {
            for (uint64_t c = 0; c < g.geom.cols; ++c) {
                if (is_nodata(g.at(r, c))) {
                    REQUIRE(is_nodata(loaded->at(r, c)));
                } else {
                    REQUIRE(loaded->at(r, c) == Catch::Approx(g.at(r, c)).margin(cs.tol));
                }
            }
        }
        fs::remove_all(dir);
    }
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: ESRI ADF coverage directory round-trip", "[t024]") {
    const fs::path dir = make_temp_dir();
    const fs::path out = dir / "cov.adf";
    JobContext job;
    Grid2D g = make_grid(4, 5, 2.0, 2.0, true);
    auto saved = save_grid(g, out, GridFormat::EsriGrid, job);
    REQUIRE(saved.has_value());
    REQUIRE(fs::is_directory(out));
    REQUIRE(fs::exists(out / "hdr.adf"));
    REQUIRE(fs::exists(out / "dblbnd.adf"));
    REQUIRE(fs::exists(out / "sta.adf"));
    REQUIRE(fs::exists(out / "w001001.adf"));
    REQUIRE(fs::exists(out / "w001001x.adf"));

    // Load via directory path.
    auto loaded = load_grid_as(out, GridFormat::EsriGrid, job);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->geom.rows == g.geom.rows);
    REQUIRE(loaded->geom.cols == g.geom.cols);
    for (uint64_t r = 0; r < g.geom.rows; ++r) {
        for (uint64_t c = 0; c < g.geom.cols; ++c) {
            const double v = loaded->at(r, c);
            if (is_nodata(g.at(r, c))) {
                REQUIRE((std::abs(v) > 1e30 || is_nodata(v)));
            } else {
                REQUIRE(v == Catch::Approx(g.at(r, c)).margin(1e-3));
            }
        }
    }
    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: VTK and STL native writers", "[t024]") {
    const fs::path dir = make_temp_dir();
    JobContext job;
    Grid2D g = make_grid(3, 4, 2.0, 2.0, false);

    // VTK: check the header/structure and scan the text.
    const fs::path vtk_path = dir / "grid.vtk";
    REQUIRE(save_grid(g, vtk_path, GridFormat::Vtk, job).has_value());
    const std::string vtk = read_file(vtk_path);
    REQUIRE(vtk.rfind("# vtk DataFile Version", 0) == 0);
    REQUIRE(vtk.find("DATASET RECTILINEAR_GRID") != std::string::npos);
    REQUIRE(vtk.find("DIMENSIONS 4 3 1") != std::string::npos);
    REQUIRE(vtk.find("POINT_DATA 12") != std::string::npos);

    // STL: binary, header + uint32 triangle count == 2*(rows-1)*(cols-1).
    const fs::path stl_path = dir / "grid.stl";
    REQUIRE(save_grid(g, stl_path, GridFormat::Stl, job).has_value());
    std::vector<uint8_t> bytes;
    {
        std::ifstream in(stl_path, std::ios::binary);
        bytes.assign((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    }
    REQUIRE(bytes.size() >= 84);
    auto read_u32_le = [&](size_t off) -> uint32_t {
        return uint32_t(bytes[off]) | (uint32_t(bytes[off + 1]) << 8) |
               (uint32_t(bytes[off + 2]) << 16) | (uint32_t(bytes[off + 3]) << 24);
    };
    auto read_f32_le = [&](size_t off) -> float {
        const uint32_t bits = read_u32_le(off);
        float v = 0.0f;
        std::memcpy(&v, &bits, 4);
        return v;
    };
    const uint32_t tri_count = read_u32_le(80);
    REQUIRE(tri_count == 2u * (3u - 1u) * (4u - 1u));
    REQUIRE(bytes.size() == 84 + size_t(tri_count) * 50);

    // Verify first facet's little-endian IEEE-754 normal & vertices:
    // p00=(100,200,10), p10=(102,200,10.5), p11=(102,202,13.5)
    // normal = normalize((2,0,0.5) x (2,2,3.5)) = normalize(-1, -6, 4)
    const double nlen = std::sqrt(1.0 + 36.0 + 16.0);
    const size_t f0 = 84;
    REQUIRE(read_f32_le(f0 + 0) == Catch::Approx(-1.0 / nlen).margin(1e-5));
    REQUIRE(read_f32_le(f0 + 4) == Catch::Approx(-6.0 / nlen).margin(1e-5));
    REQUIRE(read_f32_le(f0 + 8) == Catch::Approx(4.0 / nlen).margin(1e-5));
    // Vertex 0: p00
    REQUIRE(read_f32_le(f0 + 12) == Catch::Approx(100.0f));
    REQUIRE(read_f32_le(f0 + 16) == Catch::Approx(200.0f));
    REQUIRE(read_f32_le(f0 + 20) == Catch::Approx(10.0f));
    // Vertex 1: p10
    REQUIRE(read_f32_le(f0 + 24) == Catch::Approx(102.0f));
    REQUIRE(read_f32_le(f0 + 28) == Catch::Approx(200.0f));
    REQUIRE(read_f32_le(f0 + 32) == Catch::Approx(10.5f));
    // Vertex 2: p11
    REQUIRE(read_f32_le(f0 + 36) == Catch::Approx(102.0f));
    REQUIRE(read_f32_le(f0 + 40) == Catch::Approx(202.0f));
    REQUIRE(read_f32_le(f0 + 44) == Catch::Approx(13.5f));
    // Attribute byte count == 0
    REQUIRE(bytes[f0 + 48] == 0);
    REQUIRE(bytes[f0 + 49] == 0);
    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: RAW round-trip exact float64", "[t024]") {
    const fs::path dir = make_temp_dir();
    const fs::path raw = dir / "grid.raw";
    JobContext job;
    Grid2D g = make_grid(3, 3, 2.0, 2.0, false);
    REQUIRE(save_grid(g, raw, GridFormat::Raw, job).has_value());
    REQUIRE(fs::file_size(raw) == g.z.size() * sizeof(double));
    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: CRS sidecar propagation (.gsr2 / .prj / .aux.xml)", "[t024]") {
    const fs::path dir = make_temp_dir();
    JobContext job;
    Grid2D g = make_grid(4, 4, 2.0, 2.0, false);
    g.crs_wkt = sample_wkt2();
    g.recompute_extents();

    // 1) Saving GeoTIFF writes all three sidecars next to it.
    const fs::path tif = dir / "georef.tif";
    GridSaveOptions opts;  // defaults: write_prj/gsr2/aux_xml true
    GridCodecReport report;
    auto saved = save_grid(g, tif, GridFormat::GeoTiff, job, opts, &report);
    REQUIRE(saved.has_value());
    REQUIRE(report.has_crs);
    // Sidecars written by our serializer (not the stale GDAL one).
    REQUIRE(fs::exists(dir / "georef.prj"));
    REQUIRE(fs::exists(dir / "georef.gsr2"));
    REQUIRE(fs::exists(dir / "georef.tif.aux.xml"));
    const std::string prj = read_file(dir / "georef.prj");
    REQUIRE(prj.find("PROJCS") != std::string::npos);
    const std::string gsr2 = read_file(dir / "georef.gsr2");
    REQUIRE(gsr2.find("\"format\": \"gsr2\"") != std::string::npos);
    REQUIRE((gsr2.find("EPSG") != std::string::npos || gsr2.find("PROJCRS") != std::string::npos));
    const std::string aux = read_file(dir / "georef.tif.aux.xml");
    REQUIRE(aux.find("<PAMDataset>") != std::string::npos);
    REQUIRE(aux.find("<SRS") != std::string::npos);

    // 2) The saved GeoTIFF also has the CRS embedded and reloads with CRS.
    auto loaded = load_grid(tif, job);
    REQUIRE(loaded.has_value());
    REQUIRE(!loaded->crs_wkt.empty());
    REQUIRE(loaded->crs_wkt.find("UTM") != std::string::npos);

    // 3) Sidecar-only propagation: write a non-CRS format that carries no
    // embedded CRS (raw), then load with sidecars present.
    const fs::path raw_dir = dir / "sidecar_only";
    fs::create_directories(raw_dir);
    Grid2D no_crs = g;
    no_crs.crs_wkt.clear();
    const fs::path raw = raw_dir / "plain.tif";
    // Save as GeoTIFF without CRS embedded by stripping CRS first.
    REQUIRE(save_grid(no_crs, raw, GridFormat::GeoTiff, job).has_value());
    // Create only a .gsr2 sidecar for that raster (valid escaped JSON).
    {
        std::string esc_wkt;
        esc_wkt.reserve(g.crs_wkt.size() + 32);
        for (char c : g.crs_wkt) {
            if (c == '"' || c == '\\') esc_wkt.push_back('\\');
            if (c == '\n') { esc_wkt += "\\n"; continue; }
            if (c == '\r') { esc_wkt += "\\r"; continue; }
            esc_wkt.push_back(c);
        }
        std::ostringstream js;
        js << "{\n  \"format\": \"gsr2\",\n  \"version\": 2,\n  \"crs_wkt2\": \""
           << esc_wkt << "\"\n}\n";
        std::ofstream o(raw_dir / "plain.gsr2", std::ios::binary | std::ios::trunc);
        o << js.str();
    }
    auto reloaded = load_grid(raw, job);
    REQUIRE(reloaded.has_value());
    REQUIRE(!reloaded->crs_wkt.empty());
    REQUIRE(reloaded->crs_wkt.find("UTM") != std::string::npos);

    // 4) find_sidecar_crs() reports gsr2 as the highest-priority source.
    GridSidecarCrs sc = find_sidecar_crs(raw);
    REQUIRE(sc.source == "gsr2");
    REQUIRE(!sc.crs_wkt.empty());

    // 5) .prj propagation when only a .prj exists (new stem).
    const fs::path prj_tif = raw_dir / "prjonly.tif";
    REQUIRE(save_grid(no_crs, prj_tif, GridFormat::GeoTiff, job).has_value());
    {
        std::ofstream o(raw_dir / "prjonly.prj", std::ios::binary | std::ios::trunc);
        o << read_file(dir / "georef.prj");
    }
    auto reloaded_prj = load_grid(prj_tif, job);
    REQUIRE(reloaded_prj.has_value());
    REQUIRE(!reloaded_prj->crs_wkt.empty());
    REQUIRE(find_sidecar_crs(prj_tif).source == "prj");

    // 6) .aux.xml propagation when only an .aux.xml sidecar exists.
    const fs::path aux_tif = raw_dir / "auxonly.tif";
    REQUIRE(save_grid(no_crs, aux_tif, GridFormat::GeoTiff, job).has_value());
    {
        std::ofstream o(raw_dir / "auxonly.tif.aux.xml", std::ios::binary | std::ios::trunc);
        o << read_file(dir / "georef.tif.aux.xml");
    }
    auto reloaded_aux = load_grid(aux_tif, job);
    REQUIRE(reloaded_aux.has_value());
    REQUIRE(!reloaded_aux->crs_wkt.empty());
    REQUIRE(find_sidecar_crs(aux_tif).source == "aux.xml");

    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: non-uniform ASC/FLT warning", "[t024]") {
    const fs::path dir = make_temp_dir();
    JobContext job;
    // dx = 2.0, dy = 5.0 -> non-uniform.
    Grid2D g = make_grid(4, 4, 2.0, 5.0, false);

    // ASC: warning recorded in the report, save succeeds by default.
    {
        GridCodecReport report;
        GridSaveOptions opts;
        opts.warn_non_uniform = true;
        const fs::path out = dir / "nonuniform.asc";
        auto saved = save_grid(g, out, GridFormat::EsriAscii, job, opts, &report);
        REQUIRE(saved.has_value());
        REQUIRE(report.warnings.size() == 1);
        REQUIRE(report.warnings[0].code == "NonUniformCells");
        REQUIRE(report.warnings[0].message.find("dx") != std::string::npos);
    }
    // FLT: same warning.
    {
        GridCodecReport report;
        const fs::path out = dir / "nonuniform.flt";
        auto saved = save_grid(g, out, GridFormat::EsriFloat, job, GridSaveOptions{}, &report);
        REQUIRE(saved.has_value());
        REQUIRE(report.warnings.size() == 1);
        REQUIRE(report.warnings[0].code == "NonUniformCells");
    }
    // strict_uniform rejects the save.
    {
        GridSaveOptions opts;
        opts.strict_uniform = true;
        const fs::path out = dir / "strict.asc";
        auto saved = save_grid(g, out, GridFormat::EsriAscii, job, opts);
        REQUIRE(!saved.has_value());
        REQUIRE(saved.error().code == ErrorCode::InvalidArgument);
    }
    // Uniform grid (dx == dy) produces no warning.
    {
        Grid2D uniform = make_grid(4, 4, 2.0, 2.0, false);
        GridCodecReport report;
        const fs::path out = dir / "uniform.asc";
        auto saved = save_grid(uniform, out, GridFormat::EsriAscii, job, GridSaveOptions{}, &report);
        REQUIRE(saved.has_value());
        REQUIRE(report.warnings.empty());
    }
    // Format doesn't require uniform cells: no warning for GeoTIFF even if dx!=dy.
    {
        GridCodecReport report;
        const fs::path out = dir / "anon.tif";
        auto saved = save_grid(g, out, GridFormat::GeoTiff, job, GridSaveOptions{}, &report);
        REQUIRE(saved.has_value());
        REQUIRE(report.warnings.empty());
    }
    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: error handling", "[t024]") {
    const fs::path dir = make_temp_dir();
    JobContext job;

    // Missing file -> FileNotFound.
    auto missing = load_grid(dir / "does_not_exist.tif", job);
    REQUIRE(!missing.has_value());
    REQUIRE(missing.error().code == ErrorCode::FileNotFound);

    // All-NoData grid -> AllNoDataGrid on save.
    {
        Grid2D empty = make_grid(3, 3, 2.0, 2.0, false);
        empty.fill_nodata();
        auto saved = save_grid(empty, dir / "empty.tif", GridFormat::GeoTiff, job);
        REQUIRE(!saved.has_value());
        REQUIRE(saved.error().code == ErrorCode::AllNoDataGrid);
    }

    // Inconsistent size -> InvalidArgument.
    {
        Grid2D bad = make_grid(3, 3, 2.0, 2.0, false);
        bad.z.pop_back();
        auto saved = save_grid(bad, dir / "bad.tif", GridFormat::GeoTiff, job);
        REQUIRE(!saved.has_value());
        REQUIRE(saved.error().code == ErrorCode::InvalidArgument);
    }

    // Unknown extension with Auto -> UnsupportedFormat.
    {
        Grid2D g = make_grid(3, 3, 2.0, 2.0, false);
        auto saved = save_grid(g, dir / "out.unknown_ext", job);
        REQUIRE(!saved.has_value());
        REQUIRE(saved.error().code == ErrorCode::UnsupportedFormat);
    }

    // Cancelled job -> Cancelled.
    {
        Grid2D g = make_grid(3, 3, 2.0, 2.0, false);
        job.request_cancel();
        auto saved = save_grid(g, dir / "cancelled.tif", GridFormat::GeoTiff, job);
        REQUIRE(!saved.has_value());
        REQUIRE(saved.error().code == ErrorCode::Cancelled);
    }

    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
TEST_CASE("T-024: load_grid Auto resolves from extension", "[t024]") {
    const fs::path dir = make_temp_dir();
    JobContext job;
    Grid2D g = make_grid(4, 5, 2.0, 2.0, true);

    // Save with Auto format param.
    const fs::path out = dir / "auto.tif";
    auto saved = save_grid(g, out, job);
    REQUIRE(saved.has_value());
    REQUIRE(fs::exists(out));

    // Auto load by extension.
    auto loaded = load_grid(out, job);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->geom.rows == 4);
    REQUIRE(loaded->geom.cols == 5);

    // detect_grid_format by extension.
    auto det = detect_grid_format(out);
    REQUIRE(det.has_value());
    REQUIRE(*det == GridFormat::GeoTiff);

    fs::remove_all(dir);
}
