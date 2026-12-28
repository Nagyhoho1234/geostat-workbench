// =============================================================================
//  gs_io/gdal_grids.cpp — GDAL grid codec registry implementation
//  (Task T-024, WS-03, Milestone M1).
// =============================================================================

#include "gdal_grids.hpp"
#include "gs_io_internal.hpp"

#include <gs/core/number_parse.hpp>

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#ifndef GS_IO_HAS_GDAL
#define GS_IO_HAS_GDAL 0
#endif
#ifndef GS_IO_HAS_PROJ
#define GS_IO_HAS_PROJ 0
#endif
#ifndef GS_IO_HAS_HDF5
#define GS_IO_HAS_HDF5 0
#endif

#if GS_IO_HAS_GDAL
#include <gdal.h>
#include <gdal_priv.h>
#include <ogr_srs_api.h>
#include <cpl_conv.h>
#include <cpl_string.h>
#include <cpl_error.h>
#endif

#if GS_IO_HAS_PROJ
#include <proj.h>
#endif

#if GS_IO_HAS_HDF5
#include <hdf5.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <cstdlib>
#include <iterator>
#include "gs/core/charconv.hpp"

namespace gs::io {

namespace {

using core::ErrorCode;
using core::Grid2D;
using core::GridGeometry;
using core::JobContext;
using core::make_error;
using core::ok_result;
using core::Result;
using core::kNoDataValue;

namespace fs = std::filesystem;

// =============================================================================
//  Path / string helpers
// =============================================================================

// On Windows, std::filesystem::path::u8string() returns std::u8string, which
// converts implicitly to std::string only in C++20 with char8_t narrowing;
// use the native narrow string for GDAL (UTF-8 on MSYS2).
std::string path_str(const fs::path& p) {
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

bool ends_with_ci(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           iequals(s.substr(s.size() - suffix.size()), suffix);
}

std::string replace_extension_ci(const fs::path& path, std::string_view new_ext) {
    fs::path p = path;
    p.replace_extension(std::string(".") + std::string(new_ext));
    return path_str(p);
}

bool read_text_file(const fs::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

// =============================================================================
//  GDAL / PROJ / HDF5 lifecycle
// =============================================================================

#if GS_IO_HAS_GDAL
void silence_gdal_error_handler(CPLErr, CPLErrorNum, const char*) {
    // Suppresses GDAL's stderr chatter; callers inspect return values.
}
std::once_flag g_gdal_once;
#endif

void remove_pam_sidecar(const fs::path& path, std::string_view ext) {
    // Removes a stale GDAL PAM sidecar so that our own sidecars are the
    // single source of truth for the CRS.
    fs::path p = path;
    p += std::string(".") + std::string(ext);
    std::error_code ec;
    fs::remove(p, ec);
}

// =============================================================================
//  CRS helpers (PROJ)
// =============================================================================

std::string proj_wkt2_from_wkt(const std::string& text) {
    if (text.empty()) return {};
#if GS_IO_HAS_PROJ
    PJ_CONTEXT* ctx = proj_context_create();
    if (!ctx) return {};
    PJ* obj = proj_create_from_wkt(ctx, text.c_str(), nullptr, nullptr, nullptr);
    std::string out;
    if (!obj) {
        // try as authority id / PROJ string
        obj = proj_create(ctx, text.c_str());
    }
    if (obj) {
        const char* wkt = proj_as_wkt(ctx, obj, PJ_WKT2_2019, nullptr);
        if (wkt) out = wkt;
        if (out.empty()) {
            const char* simp = proj_as_wkt(ctx, obj, PJ_WKT2_2019_SIMPLIFIED, nullptr);
            if (simp) out = simp;
        }
        proj_destroy(obj);
    }
    proj_context_destroy(ctx);
    return out;
#else
    return text;
#endif
}

std::string proj_esri_wkt_from_wkt(const std::string& text) {
    if (text.empty()) return {};
#if GS_IO_HAS_PROJ
    PJ_CONTEXT* ctx = proj_context_create();
    if (!ctx) return {};
    PJ* obj = proj_create_from_wkt(ctx, text.c_str(), nullptr, nullptr, nullptr);
    if (!obj) obj = proj_create(ctx, text.c_str());
    std::string out;
    if (obj) {
        const char* wkt = proj_as_wkt(ctx, obj, PJ_WKT1_ESRI, nullptr);
        if (wkt) out = wkt;
        proj_destroy(obj);
    }
    proj_context_destroy(ctx);
    return out;
#else
    return {};
#endif
}

std::string xml_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    return out;
}

std::string extract_xml_element_text(const std::string& xml, std::string_view tag) {
    const std::string open = std::string("<") + std::string(tag);
    const std::string close = std::string("</") + std::string(tag) + ">";
    size_t pos = xml.find(open);
    if (pos == std::string::npos) return {};
    size_t gt = xml.find('>', pos);
    if (gt == std::string::npos) return {};
    // self-closing element?
    if (gt > 0 && xml[gt - 1] == '/') return {};
    size_t end = xml.find(close, gt + 1);
    if (end == std::string::npos) return {};
    std::string raw = xml.substr(gt + 1, end - gt - 1);
    // unescape XML entities
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '&') {
            if (raw.compare(i, 5, "&amp;") == 0) { out.push_back('&'); i += 4; continue; }
            if (raw.compare(i, 4, "&lt;") == 0) { out.push_back('<'); i += 3; continue; }
            if (raw.compare(i, 4, "&gt;") == 0) { out.push_back('>'); i += 3; continue; }
            if (raw.compare(i, 6, "&quot;") == 0) { out.push_back('"'); i += 5; continue; }
            if (raw.compare(i, 6, "&apos;") == 0) { out.push_back('\''); i += 5; continue; }
        }
        out.push_back(raw[i]);
    }
    return out;
}

// Extracts "crs_wkt2" (or "crs_wkt"/"wkt") from a .gsr2 JSON text without a
// full JSON parser.
std::string parse_gsr2_crs(const std::string& json_text) {
    auto find_key = [&](std::string_view key) -> std::string {
        const std::string needle = std::string("\"") + std::string(key) + "\"";
        size_t pos = json_text.find(needle);
        if (pos == std::string::npos) return {};
        pos = json_text.find(':', pos + needle.size());
        if (pos == std::string::npos) return {};
        ++pos;
        while (pos < json_text.size() &&
               (json_text[pos] == ' ' || json_text[pos] == '\t' ||
                json_text[pos] == '\n' || json_text[pos] == '\r'))
            ++pos;
        if (pos >= json_text.size() || json_text[pos] != '"') return {};
        ++pos;
        std::string out;
        while (pos < json_text.size()) {
            char c = json_text[pos++];
            if (c == '"') break;
            if (c == '\\' && pos < json_text.size()) {
                char n = json_text[pos++];
                switch (n) {
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 <= json_text.size()) {
                            unsigned code = 0;
                            for (int k = 0; k < 4; ++k) {
                                char h = json_text[pos + static_cast<size_t>(k)];
                                code <<= 4;
                                if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                                else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                            }
                            pos += 4;
                            out.push_back(static_cast<char>(code & 0xFF));
                        }
                        break;
                    }
                    default: out.push_back(n); break;
                }
                continue;
            }
            out.push_back(c);
        }
        return out;
    };
    for (std::string_view k : {"crs_wkt2", "crs_wkt", "wkt"}) {
        std::string v = find_key(k);
        if (!v.empty()) return v;
    }
    return {};
}

// =============================================================================
//  Sidecar writers
// =============================================================================

Result<void> write_crs_sidecars(const Grid2D& grid, const fs::path& out_path,
                                const GridSaveOptions& options) {
    if (grid.crs_wkt.empty()) return ok_result();
    const std::string wkt2_raw = proj_wkt2_from_wkt(grid.crs_wkt);
    const std::string wkt2 = wkt2_raw.empty() ? grid.crs_wkt : wkt2_raw;

    auto write_file = [&](const fs::path& p, const std::string& text) -> Result<void> {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        if (!out) {
            return core::unexpected(make_error(
                ErrorCode::InvalidArgument, "cannot write sidecar file", path_str(p)));
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            return core::unexpected(make_error(
                ErrorCode::InvalidArgument, "sidecar write failed", path_str(p)));
        }
        return ok_result();
    };

    if (options.write_prj) {
        std::string esri = proj_esri_wkt_from_wkt(wkt2);
        if (!esri.empty()) {
            auto r = write_file(fs::path(replace_extension_ci(out_path, "prj")), esri + "\n");
            if (!r) return r;
        }
    }
    if (options.write_gsr2) {
        std::ostringstream js;
        js << "{\n";
        js << "  \"format\": \"gsr2\",\n";
        js << "  \"version\": 2,\n";
        js << "  \"crs_wkt2\": \"" << json_escape(wkt2) << "\"\n";
        js << "}\n";
        auto r = write_file(fs::path(replace_extension_ci(out_path, "gsr2")), js.str());
        if (!r) return r;
    }
    if (options.write_aux_xml) {
        std::ostringstream ax;
        ax << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        ax << "<PAMDataset>\n";
        ax << "  <SRS dataAxisToSRSAxisMapping=\"1,2\">" << xml_escape(wkt2) << "</SRS>\n";
        ax << "</PAMDataset>\n";
        auto r = write_file(fs::path(path_str(out_path) + ".aux.xml"), ax.str());
        if (!r) return r;
    }
    return ok_result();
}

// =============================================================================
//  Sidecar reader
// =============================================================================

std::string try_crs_text(const std::string& text) {
    std::string w = proj_wkt2_from_wkt(text);
    if (!w.empty()) return w;
    return text;
}

// Strips trailing whitespace / CR/LF from text.
std::string trim_ws(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return std::string(s.substr(b, e - b));
}

GridSidecarCrs probe_sidecars(const fs::path& raster_path) {
    GridSidecarCrs result;
    const std::string base = path_str(raster_path);

    // 1) .gsr2 (JSON versioned sidecar, or legacy INI) — check both <file>.gsr2 and <stem>.gsr2
    {
        fs::path p_full = fs::path(base + ".gsr2");
        fs::path p_stem = raster_path;
        p_stem.replace_extension(".gsr2");
        const std::array<fs::path, 2> gsr_candidates = {p_full, p_stem};
        for (const fs::path& p : gsr_candidates) {
            std::string text;
            if (!read_text_file(p, text)) continue;
            std::string crs = parse_gsr2_crs(text);
            if (crs.empty()) {
                // legacy INI: WKT=... or EPSG=...
                std::istringstream iss(text);
                std::string line;
                while (std::getline(iss, line)) {
                    std::string t = trim_ws(line);
                    if (t.empty() || t[0] == '[' || t[0] == ';' || t[0] == '#') continue;
                    auto eq = t.find('=');
                    if (eq == std::string::npos) continue;
                    std::string key = trim_ws(t.substr(0, eq));
                    std::string val = trim_ws(t.substr(eq + 1));
                    if (iequals(key, "WKT") || iequals(key, "CRS_WKT") ||
                        iequals(key, "CRS_WKT2") || iequals(key, "PROJ")) {
                        crs = val;
                        break;
                    }
                    if (iequals(key, "EPSG") && !val.empty()) {
                        std::string id = val.find(':') != std::string::npos
                                             ? "EPSG:" + val.substr(val.find(':') + 1)
                                             : "EPSG:" + val;
                        crs = id;
                    }
                }
            }
            if (!crs.empty()) {
                result.crs_wkt = try_crs_text(crs);
                if (!result.crs_wkt.empty()) {
                    result.source = "gsr2";
                    return result;
                }
            }
        }
    }
    // 2) .prj
    {
        fs::path p = raster_path;
        p.replace_extension(".prj");
        std::string text;
        if (read_text_file(p, text)) {
            std::string t = trim_ws(text);
            if (!t.empty()) {
                std::string w = proj_wkt2_from_wkt(t);
                if (!w.empty()) {
                    result.crs_wkt = w;
                    result.source = "prj";
                    return result;
                }
            }
        }
    }
    // 3) .aux.xml
    {
        const fs::path p = fs::path(base + ".aux.xml");
        std::string text;
        if (read_text_file(p, text)) {
            std::string srs = extract_xml_element_text(text, "SRS");
            if (!srs.empty()) {
                std::string w = proj_wkt2_from_wkt(srs);
                if (!w.empty()) {
                    result.crs_wkt = w;
                    result.source = "aux.xml";
                    return result;
                }
            }
        }
    }
    // 4) prj.adf for ADF coverage directories
    {
        if (ends_with_ci(base, ".adf") || ends_with_ci(base, "hdr.adf")) {
            fs::path cover = raster_path;
            if (ends_with_ci(base, ".adf")) cover = raster_path.parent_path();
            fs::path p = cover / "prj.adf";
            std::string text;
            if (read_text_file(p, text)) {
                std::string t = trim_ws(text);
                if (!t.empty()) {
                    std::string w = proj_wkt2_from_wkt(t);
                    if (!w.empty()) {
                        result.crs_wkt = w;
                        result.source = "prj.adf";
                        return result;
                    }
                }
            }
        }
    }
    return result;
}

// =============================================================================
//  Job cancellation helper
// =============================================================================

bool cancelled(const JobContext& job) { return job.is_cancelled(); }
Result<void> cancelled_error() {
    return core::unexpected(make_error(ErrorCode::Cancelled, "Cancelled"));
}

// =============================================================================
//  GDAL dataset helpers
// =============================================================================

[[maybe_unused]] const char* driver_name_for(GridFormat format) {
    switch (format) {
        case GridFormat::GeoTiff:   return "GTiff";
        case GridFormat::NetCdf:    return "netCDF";
        case GridFormat::Hdf5:      return "HDF5";
        case GridFormat::UsgsDem:   return "USGSDEM";
        case GridFormat::EsriAscii: return "AAIGrid";
        case GridFormat::EsriFloat: return "EHdr";
        case GridFormat::EsriGrid:  return "AIG";
        case GridFormat::Bil:       return "EHdr";
        case GridFormat::Bip:       return "ENVI";
        case GridFormat::Bsq:       return "ENVI";
        case GridFormat::Ers:       return "ERS";
        case GridFormat::Gxf:       return "GXF";
        case GridFormat::ZMap:      return "ZMap";
        case GridFormat::Vtk:       return nullptr;
        case GridFormat::Stl:       return nullptr;
        case GridFormat::Raw:       return nullptr;
        default:                    return nullptr;
    }
}

#if GS_IO_HAS_GDAL
struct DatasetCloser {
    GDALDatasetH ds{nullptr};
    ~DatasetCloser() {
        if (ds) GDALClose(ds);
    }
};

// Picks a finite numeric nodata sentinel that does not collide with any finite
// non-nodata value in `grid`.
double choose_numeric_nodata(const Grid2D& grid, bool float32_target, double preferred = -9999.0) {
    const std::array<double, 5> candidates = float32_target
        ? std::array<double, 5>{preferred, -99999.0, -999999.0, -1.0e20, -3.4028234e38}
        : std::array<double, 5>{preferred, -99999.0, -999999.0, -1.0e32, -1.0e37};
    for (double cand : candidates) {
        if (float32_target) cand = static_cast<double>(static_cast<float>(cand));
        const double tol = std::max(1.0, std::abs(cand) * 1.0e-5);
        bool collides = false;
        for (double v : grid.z) {
            if (core::is_nodata(v) || !std::isfinite(v)) continue;
            if (std::abs(v - cand) <= tol) {
                collides = true;
                break;
            }
        }
        if (!collides) return cand;
    }
    double lo = std::numeric_limits<double>::infinity();
    for (double v : grid.z) {
        if (!core::is_nodata(v) && std::isfinite(v) && v < lo) lo = v;
    }
    if (!std::isfinite(lo)) return preferred;
    double fallback = lo - std::max(1000.0, std::abs(lo) * 10.0 + 1000.0);
    return float32_target ? static_cast<double>(static_cast<float>(fallback)) : fallback;
}

// Builds a GDAL MEM dataset from a Grid2D (rows flipped top-down; bands are
// single band; nodata maps to `nodata_val`). Used as the source for
// CreateCopy-based drivers.
struct MemDataset {
    GDALDatasetH ds{nullptr};
    ~MemDataset() {
        if (ds) GDALClose(ds);
    }
    MemDataset() = default;
    MemDataset(const MemDataset&) = delete;
    MemDataset& operator=(const MemDataset&) = delete;
    MemDataset(MemDataset&& o) noexcept : ds(o.ds) { o.ds = nullptr; }
    MemDataset& operator=(MemDataset&& o) noexcept {
        if (this != &o) {
            if (ds) GDALClose(ds);
            ds = o.ds;
            o.ds = nullptr;
        }
        return *this;
    }
};

Result<MemDataset> make_mem_dataset(const Grid2D& grid, GDALDataType dt, double nodata_val) {
    ensure_gdal_registered();
    MemDataset m;
    GDALDriverH mem_drv = GDALGetDriverByName("MEM");
    if (!mem_drv) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "GDAL MEM driver unavailable"));
    }
    if (grid.geom.rows > static_cast<uint64_t>(INT_MAX) ||
        grid.geom.cols > static_cast<uint64_t>(INT_MAX)) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "grid dimensions exceed GDAL limits"));
    }
    m.ds = GDALCreate(mem_drv, "gs_mem", static_cast<int>(grid.geom.cols),
                      static_cast<int>(grid.geom.rows), 1, dt, nullptr);
    if (!m.ds) {
        return core::unexpected(make_error(ErrorCode::OutOfMemory,
                                           "GDAL MEM dataset creation failed"));
    }
    const int rows = static_cast<int>(grid.geom.rows);
    const int cols = static_cast<int>(grid.geom.cols);

    // Copy rows top-down (GDAL row 0 == ymax == Grid2D row rows-1).
    std::vector<double> buf(static_cast<size_t>(cols));
    for (int gdal_row = 0; gdal_row < rows; ++gdal_row) {
        const uint64_t src_row = grid.geom.rows - 1u - static_cast<uint64_t>(gdal_row);
        for (int c = 0; c < cols; ++c) {
            double v = grid.z[static_cast<size_t>(src_row) * grid.geom.cols +
                             static_cast<size_t>(c)];
            if (core::is_nodata(v) || !std::isfinite(v)) v = nodata_val;
            buf[static_cast<size_t>(c)] = v;
        }
        if (GDALRasterIO(GDALGetRasterBand(m.ds, 1), GF_Write, 0, gdal_row, cols, 1,
                         buf.data(), cols, 1, GDT_Float64, 0, 0) != CE_None) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "GDAL MEM raster write failed"));
        }
    }

    // GeoTransform: GDAL outer UL corner (xmin - dx/2, ymax + dy/2).
    const double dx = grid.geom.dx();
    const double dy = grid.geom.dy();
    double gt[6] = {grid.geom.xmin - dx * 0.5, dx, 0.0,
                    grid.geom.ymax + dy * 0.5, 0.0, -dy};
    GDALSetGeoTransform(m.ds, gt);

    if (!grid.crs_wkt.empty()) {
        OGRSpatialReferenceH srs = OSRNewSpatialReference(nullptr);
        if (srs) {
            if (OSRSetFromUserInput(srs, grid.crs_wkt.c_str()) == OGRERR_NONE) {
                char* wkt1 = nullptr;
                if (OSRExportToWkt(srs, &wkt1) == OGRERR_NONE && wkt1) {
                    GDALSetProjection(m.ds, wkt1);
                    CPLFree(wkt1);
                }
            }
            OSRDestroySpatialReference(srs);
        }
    }

    GDALRasterBandH band = GDALGetRasterBand(m.ds, 1);
    GDALSetRasterNoDataValue(band, nodata_val);
    return m;
}

// Reads a full GDAL dataset into Grid2D (flipping rows and mapping nodata).
Result<Grid2D> read_gdal_dataset(GDALDatasetH ds, JobContext& job,
                                 std::string* crs_source_out = nullptr) {
    const int cols = GDALGetRasterXSize(ds);
    const int rows = GDALGetRasterYSize(ds);
    if (cols <= 0 || rows <= 0) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "raster has invalid dimensions"));
    }
    if (GDALGetRasterCount(ds) < 1) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "raster has no bands"));
    }
    Grid2D g;
    g.geom.cols = static_cast<uint64_t>(cols);
    g.geom.rows = static_cast<uint64_t>(rows);
    g.z.assign(static_cast<size_t>(rows) * static_cast<size_t>(cols), kNoDataValue);

    GDALRasterBandH band = GDALGetRasterBand(ds, 1);
    int has_nodata = 0;
    const double nodata = GDALGetRasterNoDataValue(band, &has_nodata);
    const bool nodata_is_nan = has_nodata && std::isnan(nodata);
    const double nodata_tol = (has_nodata && std::isfinite(nodata))
                                  ? 1.0e-6 * std::max(1.0, std::abs(nodata))
                                  : 0.0;

    double gt[6] = {0, 1, 0, 0, 0, 1};
    const bool has_gt = GDALGetGeoTransform(ds, gt) == CE_None;
    if (has_gt && gt[2] == 0.0 && gt[4] == 0.0) {
        const double dx = gt[1];
        const double dy = -gt[5];
        // Honor AREA_OR_POINT=Point metadata:
        // Under GDAL RFC 33, drivers shift GeoTransform by -0.5*dx / +0.5*dy
        // so that gt[0] + 0.5*dx is the pixel center unless GTIFF_POINT_GEO_IGNORE
        // is active, in which case gt[0]/gt[3] is already the point center.
        const char* aop = GDALGetMetadataItem(ds, "AREA_OR_POINT", nullptr);
        const bool is_point = (aop != nullptr && iequals(aop, "Point"));
        const bool point_geo_ignored =
            is_point && CSLTestBoolean(CPLGetConfigOption("GTIFF_POINT_GEO_IGNORE", "FALSE"));
        const double half_px = point_geo_ignored ? 0.0 : 0.5;
        g.geom.xmin = gt[0] + dx * half_px;
        g.geom.xmax = g.geom.xmin + dx * (cols - 1);
        g.geom.ymax = gt[3] - dy * half_px;
        g.geom.ymin = g.geom.ymax - dy * (rows - 1);
    } else if (has_gt) {
        // Rotated grid: reject (Grid2D is axis aligned).
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "rotated rasters are not supported"));
    } else {
        g.geom.xmin = 0.0;
        g.geom.xmax = static_cast<double>(cols - 1);
        g.geom.ymin = 0.0;
        g.geom.ymax = static_cast<double>(rows - 1);
    }

    std::vector<double> buf(static_cast<size_t>(cols));
    for (int gdal_row = 0; gdal_row < rows; ++gdal_row) {
        if ((gdal_row & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(gdal_row) / double(rows), "gdal_grid_load");
        }
        if (GDALRasterIO(band, GF_Read, 0, gdal_row, cols, 1, buf.data(), cols, 1,
                         GDT_Float64, 0, 0) != CE_None) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               "GDAL raster read failed"));
        }
        const uint64_t dst_row = g.geom.rows - 1u - static_cast<uint64_t>(gdal_row);
        for (int c = 0; c < cols; ++c) {
            double v = buf[static_cast<size_t>(c)];
            if (!std::isfinite(v) ||
                (has_nodata && (nodata_is_nan
                                    ? std::isnan(v)
                                    : std::abs(v - nodata) <= nodata_tol))) {
                v = kNoDataValue;
            }
            g.z[static_cast<size_t>(dst_row) * static_cast<size_t>(cols) +
                static_cast<size_t>(c)] = v;
        }
    }

    // CRS: exact text first from projection ref (WKT1), then PAM GetSpatialRef.
    std::string crs;
    const char* proj_ref = GDALGetProjectionRef(ds);
    if (proj_ref && proj_ref[0] != '\0') {
        crs = proj_wkt2_from_wkt(proj_ref);
        if (crs_source_out && !crs.empty()) *crs_source_out = "embedded";
    }
    if (crs.empty()) {
        const OGRSpatialReference* srs = GDALDataset::FromHandle(ds)->GetSpatialRef();
        if (srs) {
            char* wkt = nullptr;
            if (srs->exportToWkt(&wkt) == OGRERR_NONE && wkt) {
                crs = proj_wkt2_from_wkt(wkt);
                CPLFree(wkt);
                if (crs_source_out && !crs.empty()) *crs_source_out = "embedded";
            }
        }
    }
    g.crs_wkt = crs;

    // Nodata count check.
    bool any_valid = false;
    for (const double v : g.z) {
        if (!core::is_nodata(v)) { any_valid = true; break; }
    }
    g.recompute_extents();
    if (!any_valid) {
        return core::unexpected(make_error(ErrorCode::AllNoDataGrid,
                                           "grid contains only NoData nodes"));
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
}
#endif  // GS_IO_HAS_GDAL

// =============================================================================
//  Native writers for formats without GDAL create support
// =============================================================================

double grid_valid_zmin(const Grid2D& g) {
    double lo = std::numeric_limits<double>::infinity();
    for (double v : g.z) {
        if (core::is_nodata(v) || !std::isfinite(v)) continue;
        if (v < lo) lo = v;
    }
    return std::isfinite(lo) ? lo : 0.0;
}

double grid_valid_zmax(const Grid2D& g) {
    double hi = -std::numeric_limits<double>::infinity();
    for (double v : g.z) {
        if (core::is_nodata(v) || !std::isfinite(v)) continue;
        if (v > hi) hi = v;
    }
    return std::isfinite(hi) ? hi : 0.0;
}

double effective_zmin(const Grid2D& g, const GridSaveOptions& options) {
    if (options.use_stored_extents && std::isfinite(g.zmin) && !core::is_nodata(g.zmin)) {
        return g.zmin;
    }
    return grid_valid_zmin(g);
}

double effective_zmax(const Grid2D& g, const GridSaveOptions& options) {
    if (options.use_stored_extents && std::isfinite(g.zmax) && !core::is_nodata(g.zmax)) {
        return g.zmax;
    }
    return grid_valid_zmax(g);
}

double choose_gxf_dummy(const Grid2D& grid) {
    // Avoid candidates like -999999 whose string representation has valid
    // numbers (e.g. -9999) as a prefix — GDAL's GXF parser uses prefix matching
    // on #DUMMY strings!
    const std::array<double, 5> candidates = {-1.0e32, -1.0e37, 1.0e32, -9.9999e20, -9999.0};
    for (double cand : candidates) {
        const double tol = std::max(1.0, std::abs(cand) * 1.0e-5);
        bool collides = false;
        for (double v : grid.z) {
            if (core::is_nodata(v) || !std::isfinite(v)) continue;
            if (std::abs(v - cand) <= tol) {
                collides = true;
                break;
            }
        }
        if (!collides) return cand;
    }
    const double lo = grid_valid_zmin(grid);
    return lo - std::max(1000.0, std::abs(lo) * 10.0 + 1000.0);
}

bool grid_has_valid_node(const Grid2D& g) {
    for (double v : g.z) {
        if (!core::is_nodata(v) && std::isfinite(v)) return true;
    }
    return false;
}

std::string fmt_double(double v, int precision = 17) {
    if (v == 0.0) v = 0.0;  // normalize -0
    // 17 significant digits + sign, point and exponent always fit in 64
    // bytes, so std::to_chars cannot fail here (and, unlike snprintf, it
    // never consults LC_NUMERIC).
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof(buf), v,
                             std::chars_format::general, precision);
    if (res.ec != std::errc()) {
        res = std::to_chars(buf, buf + sizeof(buf), v);  // shortest round-trip
    }
    return std::string(buf, res.ptr);
}

// printf("%.<precision>E") / printf("%.<precision>f") in the "C" locale,
// whatever LC_NUMERIC is set to: std::to_chars always writes '.'. The
// exponent marker is upper-cased to match the 'E' conversions it replaces.
std::string fmt_c_locale(double v, std::chars_format fmt, int precision) {
    char buf[400];  // fixed notation of 1e308 needs ~310 characters
    const auto res = std::to_chars(buf, buf + sizeof(buf), v, fmt, precision);
    if (res.ec != std::errc()) return std::string();
    std::string s(buf, res.ptr);
    if (fmt == std::chars_format::scientific) {
        for (char& c : s) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return s;
}

// --- VTK legacy rectilinear grid ---------------------------------------------
Result<void> write_vtk(const Grid2D& grid, const fs::path& path, JobContext& job) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open VTK file for writing",
                                           path_str(path)));
    }
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;
    out << "# vtk DataFile Version 3.0\n";
    out << "Gridding Studio grid export\n";
    out << "ASCII\n";
    out << "DATASET RECTILINEAR_GRID\n";
    out << "DIMENSIONS " << cols << " " << rows << " 1\n";
    out << "X_COORDINATES " << cols << " double\n";
    for (uint64_t c = 0; c < cols; ++c) {
        out << fmt_double(grid.geom.x_at(c), 17) << (c + 1 < cols ? " " : "\n");
    }
    out << "Y_COORDINATES " << rows << " double\n";
    for (uint64_t r = 0; r < rows; ++r) {
        out << fmt_double(grid.geom.y_at(r), 17) << (r + 1 < rows ? " " : "\n");
    }
    out << "Z_COORDINATES 1 double\n0\n";
    out << "POINT_DATA " << (rows * cols) << "\n";
    out << "SCALARS z double 1\n";
    out << "LOOKUP_TABLE default\n";
    for (uint64_t r = 0; r < rows; ++r) {
        if ((r & 255) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r) / double(rows), "gdal_grid_save");
        }
        for (uint64_t c = 0; c < cols; ++c) {
            double v = grid.at(r, c);
            if (core::is_nodata(v) || !std::isfinite(v)) v = 0.0;
            out << fmt_double(v, 17) << (c + 1 < cols ? " " : "\n");
        }
    }
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "VTK write failed", path_str(path)));
    }
    return ok_result();
}

// --- Binary STL terrain mesh -------------------------------------------------
void append_f32_le(std::vector<uint8_t>& out, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    out.push_back(static_cast<uint8_t>(bits & 0xFF));
    out.push_back(static_cast<uint8_t>((bits >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((bits >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((bits >> 24) & 0xFF));
}

Result<void> write_stl(const Grid2D& grid, const fs::path& path, JobContext& job) {
    if (grid.geom.rows < 2 || grid.geom.cols < 2) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "STL export requires at least 2x2 nodes"));
    }
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;
    const uint64_t quads = (rows - 1) * (cols - 1);
    if (quads > (UINT32_MAX / 2)) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "STL export exceeds triangle count limit"));
    }
    auto sample = [&](uint64_t r, uint64_t c) -> double {
        double v = grid.at(r, c);
        if (core::is_nodata(v) || !std::isfinite(v)) v = 0.0;
        return v;
    };

    std::vector<uint8_t> bytes;
    bytes.reserve(84 + static_cast<size_t>(quads) * 2 * 50);
    const char header[80] = "Gridding Studio STL terrain export";
    bytes.insert(bytes.end(), header, header + 80);

    auto push_u32_le = [&](uint32_t v) {
        bytes.push_back(static_cast<uint8_t>(v & 0xFF));
        bytes.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        bytes.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        bytes.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    };
    push_u32_le(static_cast<uint32_t>(quads * 2));

    struct Vec3 { double x, y, z; };
    auto emit_tri = [&](const Vec3& a, const Vec3& b, const Vec3& c) {
        // normal = (b-a) x (c-a)
        const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z};
        const Vec3 v{c.x - a.x, c.y - a.y, c.z - a.z};
        Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        const double len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (len > 0.0) { n.x /= len; n.y /= len; n.z /= len; }
        append_f32_le(bytes, static_cast<float>(n.x));
        append_f32_le(bytes, static_cast<float>(n.y));
        append_f32_le(bytes, static_cast<float>(n.z));
        for (const Vec3& p : {a, b, c}) {
            append_f32_le(bytes, static_cast<float>(p.x));
            append_f32_le(bytes, static_cast<float>(p.y));
            append_f32_le(bytes, static_cast<float>(p.z));
        }
        bytes.push_back(0);
        bytes.push_back(0);
    };

    for (uint64_t r = 0; r + 1 < rows; ++r) {
        if ((r & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r) / double(rows), "gdal_grid_save");
        }
        for (uint64_t c = 0; c + 1 < cols; ++c) {
            const Vec3 p00{grid.geom.x_at(c), grid.geom.y_at(r), sample(r, c)};
            const Vec3 p10{grid.geom.x_at(c + 1), grid.geom.y_at(r), sample(r, c + 1)};
            const Vec3 p11{grid.geom.x_at(c + 1), grid.geom.y_at(r + 1), sample(r + 1, c + 1)};
            const Vec3 p01{grid.geom.x_at(c), grid.geom.y_at(r + 1), sample(r + 1, c)};
            emit_tri(p00, p10, p11);
            emit_tri(p00, p11, p01);
        }
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open STL file for writing",
                                           path_str(path)));
    }
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "STL write failed", path_str(path)));
    }
    return ok_result();
}

// --- GXF (Geosoft Grid eXchange Format) --------------------------------------
Result<void> write_gxf(const Grid2D& grid, const fs::path& path,
                       const GridSaveOptions& options, JobContext& job) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open GXF file for writing",
                                           path_str(path)));
    }
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;
    const double dx = grid.geom.dx();
    const double dy = grid.geom.dy();
    const double dummy_val = choose_gxf_dummy(grid);
    const std::string dummy_str = fmt_double(dummy_val, 15);
    const double zmin = effective_zmin(grid, options);
    const double zmax = effective_zmax(grid, options);

    const char* nl = "\n";
    out << "#TITL" << nl << "Gridding Studio export" << nl;
    out << "#POIN" << nl << cols << nl;
    out << "#ROWS" << nl << rows << nl;
    // GXF origin is the center of the first pixel: SENSE 1 = LL_RIGHT (row 0
    // is the bottom row, left to right).
    out << "#XORI" << nl << fmt_double(grid.geom.xmin, 15) << nl;
    out << "#YORI" << nl << fmt_double(grid.geom.ymin, 15) << nl;
    out << "#PTSE" << nl << fmt_double(dx, 15) << nl;
    out << "#RWSE" << nl << fmt_double(dy, 15) << nl;
    out << "#SENSE" << nl << "1" << nl;
    out << "#DUMMY" << nl << dummy_str << nl;
    out << "#ZMIN" << nl << fmt_double(zmin, 15) << nl;
    out << "#ZMAX" << nl << fmt_double(zmax, 15) << nl;

    if (!grid.crs_wkt.empty()) {
#if GS_IO_HAS_GDAL
        OGRSpatialReference srs;
        if (srs.SetFromUserInput(grid.crs_wkt.c_str()) == OGRERR_NONE) {
            const char* raw_name = srs.GetName();
            std::string crs_name = (raw_name && raw_name[0] != '\0')
                                       ? std::string(raw_name)
                                       : std::string("Gridding Studio CRS");
            const char* raw_datum = srs.GetAttrValue("DATUM");
            std::string datum_name = (raw_datum && raw_datum[0] != '\0')
                                         ? std::string(raw_datum)
                                         : std::string("WGS 84");
            OGRErr err_a = OGRERR_NONE;
            OGRErr err_rf = OGRERR_NONE;
            double semi_major = srs.GetSemiMajor(&err_a);
            double inv_flat = srs.GetInvFlattening(&err_rf);
            if (err_a != OGRERR_NONE || semi_major <= 0.0) semi_major = 6378137.0;
            double ecc = 0.0;
            if (err_rf == OGRERR_NONE && inv_flat > 0.0) {
                const double f = 1.0 / inv_flat;
                ecc = std::sqrt(std::max(0.0, 2.0 * f - f * f));
            }
            const double pm = srs.GetPrimeMeridian();

            if (srs.IsProjected()) {
                const char* unit_name = nullptr;
                const double unit_factor = srs.GetLinearUnits(&unit_name);
                std::string ulabel = (unit_name && unit_name[0] != '\0')
                                         ? std::string(unit_name)
                                         : std::string("m");
                if (iequals(ulabel, "metre") || iequals(ulabel, "meter")) ulabel = "m";
                out << "#UNIT_LENGTH" << nl << ulabel << "," << fmt_double(unit_factor, 15) << nl;

                const char* proj_c = srs.GetAttrValue("PROJECTION");
                const std::string proj = proj_c ? std::string(proj_c) : std::string();
                std::string method_line;
                if (iequals(proj, SRS_PT_TRANSVERSE_MERCATOR)) {
                    const double lat0 = srs.GetNormProjParm(SRS_PP_LATITUDE_OF_ORIGIN, 0.0);
                    const double lon0 = srs.GetNormProjParm(SRS_PP_CENTRAL_MERIDIAN, 0.0);
                    const double k0 = srs.GetNormProjParm(SRS_PP_SCALE_FACTOR, 1.0);
                    const double x0 = srs.GetNormProjParm(SRS_PP_FALSE_EASTING, 0.0);
                    const double y0 = srs.GetNormProjParm(SRS_PP_FALSE_NORTHING, 0.0);
                    method_line = "\"Transverse Mercator\"," + fmt_double(lat0, 15) + "," +
                                  fmt_double(lon0, 15) + "," + fmt_double(k0, 15) + "," +
                                  fmt_double(x0, 15) + "," + fmt_double(y0, 15);
                } else if (iequals(proj, SRS_PT_LAMBERT_CONFORMAL_CONIC_2SP)) {
                    const double sp1 = srs.GetNormProjParm(SRS_PP_STANDARD_PARALLEL_1, 0.0);
                    const double sp2 = srs.GetNormProjParm(SRS_PP_STANDARD_PARALLEL_2, 0.0);
                    const double lat0 = srs.GetNormProjParm(SRS_PP_LATITUDE_OF_ORIGIN, 0.0);
                    const double lon0 = srs.GetNormProjParm(SRS_PP_CENTRAL_MERIDIAN, 0.0);
                    const double x0 = srs.GetNormProjParm(SRS_PP_FALSE_EASTING, 0.0);
                    const double y0 = srs.GetNormProjParm(SRS_PP_FALSE_NORTHING, 0.0);
                    method_line = "\"Lambert Conic Conformal (2SP)\"," + fmt_double(sp1, 15) + "," +
                                  fmt_double(sp2, 15) + "," + fmt_double(lat0, 15) + "," +
                                  fmt_double(lon0, 15) + "," + fmt_double(x0, 15) + "," +
                                  fmt_double(y0, 15);
                } else if (iequals(proj, SRS_PT_ALBERS_CONIC_EQUAL_AREA)) {
                    const double sp1 = srs.GetNormProjParm(SRS_PP_STANDARD_PARALLEL_1, 0.0);
                    const double sp2 = srs.GetNormProjParm(SRS_PP_STANDARD_PARALLEL_2, 0.0);
                    const double lat0 = srs.GetNormProjParm(SRS_PP_LATITUDE_OF_CENTER, 0.0);
                    const double lon0 = srs.GetNormProjParm(SRS_PP_LONGITUDE_OF_CENTER, 0.0);
                    const double x0 = srs.GetNormProjParm(SRS_PP_FALSE_EASTING, 0.0);
                    const double y0 = srs.GetNormProjParm(SRS_PP_FALSE_NORTHING, 0.0);
                    method_line = "\"Albers Conic Equal Area\"," + fmt_double(sp1, 15) + "," +
                                  fmt_double(sp2, 15) + "," + fmt_double(lat0, 15) + "," +
                                  fmt_double(lon0, 15) + "," + fmt_double(x0, 15) + "," +
                                  fmt_double(y0, 15);
                } else if (iequals(proj, SRS_PT_MERCATOR_1SP)) {
                    const double lat0 = srs.GetNormProjParm(SRS_PP_LATITUDE_OF_ORIGIN, 0.0);
                    const double lon0 = srs.GetNormProjParm(SRS_PP_CENTRAL_MERIDIAN, 0.0);
                    const double k0 = srs.GetNormProjParm(SRS_PP_SCALE_FACTOR, 1.0);
                    const double x0 = srs.GetNormProjParm(SRS_PP_FALSE_EASTING, 0.0);
                    const double y0 = srs.GetNormProjParm(SRS_PP_FALSE_NORTHING, 0.0);
                    method_line = "\"Mercator (1SP)\"," + fmt_double(lat0, 15) + "," +
                                  fmt_double(lon0, 15) + "," + fmt_double(k0, 15) + "," +
                                  fmt_double(x0, 15) + "," + fmt_double(y0, 15);
                } else if (iequals(proj, SRS_PT_POLAR_STEREOGRAPHIC)) {
                    const double lat_ts = srs.GetNormProjParm(SRS_PP_LATITUDE_OF_ORIGIN, 90.0);
                    const double lon0 = srs.GetNormProjParm(SRS_PP_CENTRAL_MERIDIAN, 0.0);
                    const double k0 = srs.GetNormProjParm(SRS_PP_SCALE_FACTOR, 1.0);
                    const double x0 = srs.GetNormProjParm(SRS_PP_FALSE_EASTING, 0.0);
                    const double y0 = srs.GetNormProjParm(SRS_PP_FALSE_NORTHING, 0.0);
                    method_line = "\"Polar Stereographic\"," + fmt_double(lat_ts, 15) + "," +
                                  fmt_double(lon0, 15) + "," + fmt_double(k0, 15) + "," +
                                  fmt_double(x0, 15) + "," + fmt_double(y0, 15);
                } else if (!proj.empty()) {
                    method_line = "\"" + proj + "\"";
                }
                if (!method_line.empty()) {
                    out << "#MAP_PROJECTION" << nl;
                    out << "\"" << crs_name << "\"" << nl;
                    out << "\"" << datum_name << "\"," << fmt_double(semi_major, 15) << ","
                        << fmt_double(ecc, 15) << "," << fmt_double(pm, 15) << nl;
                    out << method_line << nl;
                }
            } else if (srs.IsGeographic()) {
                out << "#MAP_PROJECTION" << nl;
                out << "\"" << crs_name << "\"" << nl;
                out << "\"" << datum_name << "\"," << fmt_double(semi_major, 15) << ","
                    << fmt_double(ecc, 15) << "," << fmt_double(pm, 15) << nl;
                out << "\"Geographic\"" << nl;
            }
        }
#endif
    }
    out << "#GRID" << nl;

    // GXF data is row-major from the bottom row (with SENSE 1) matching the
    // Grid2D row order directly.
    for (uint64_t r = 0; r < rows; ++r) {
        if ((r & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r) / double(rows), "gdal_grid_save");
        }
        for (uint64_t c = 0; c < cols; ++c) {
            double v = grid.at(r, c);
            if (core::is_nodata(v) || !std::isfinite(v)) {
                out << dummy_str;
            } else {
                out << fmt_double(v, 15);
            }
            out << (c + 1 < cols ? " " : "\n");
        }
    }
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "GXF write failed", path_str(path)));
    }
    return ok_result();
}

// --- USGS ASCII DEM -----------------------------------------------------------
// Writes a standard 1024-byte logical-record USGS ASCII DEM (Type A header +
// Type B profiles ordered south-to-north) with valid projected/geographic CRS
// and unit codes. Readable natively by GDAL USGSDEM and our fallback reader.
Result<void> write_usgs_dem(const Grid2D& grid, const fs::path& path,
                            const GridSaveOptions& options, JobContext& job) {
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;
    if (cols > 100000 || rows > 100000) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "DEM dimensions too large"));
    }
    const double dx = grid.geom.dx();
    const double dy = grid.geom.dy();

    // Determine geographic vs projected CRS and optional UTM zone.
    bool is_geographic = false;
    int utm_zone = 0;
    if (!grid.crs_wkt.empty()) {
#if GS_IO_HAS_GDAL
        OGRSpatialReference srs;
        if (srs.SetFromUserInput(grid.crs_wkt.c_str()) == OGRERR_NONE) {
            if (srs.IsGeographic()) {
                is_geographic = true;
            } else {
                int north = 1;
                const int z = srs.GetUTMZone(&north);
                if (z > 0) utm_zone = north ? z : -z;
            }
        }
#else
        const std::string low = lower_ascii(grid.crs_wkt);
        if (low.find("projcrs") == std::string::npos &&
            low.find("projcs") == std::string::npos &&
            (low.find("geogcrs") != std::string::npos ||
             low.find("geogcs") != std::string::npos ||
             low.find("epsg:4326") != std::string::npos)) {
            is_geographic = true;
        }
#endif
    }

    // Only multiply coordinates/spacing by 3600.0 when geographic (arc-seconds).
    const double coord_scale = is_geographic ? 3600.0 : 1.0;
    const int planimetric_sys = is_geographic ? 0 : 1;  // 0=Geographic, 1=UTM/projected
    const int horiz_unit = is_geographic ? 3 : 2;       // 3=arc-seconds, 2=meters
    const int vert_unit = 2;                            // 2=meters

    const double actual_zmin = grid_valid_zmin(grid);
    const double actual_zmax = grid_valid_zmax(grid);
    const double hdr_zmin = effective_zmin(grid, options);
    const double hdr_zmax = effective_zmax(grid, options);

    // Choose elevation datum offset and vertical resolution so int16 values
    // never clip while preserving fractional precision where possible.
    double z_offset = 0.0;
    if (std::max(std::abs(actual_zmin), std::abs(actual_zmax)) > 30000.0) {
        z_offset = std::round(0.5 * (actual_zmin + actual_zmax));
    }
    const double max_rel = std::max(std::abs(actual_zmin - z_offset),
                                    std::abs(actual_zmax - z_offset));
    double z_res = 1.0;
    if (max_rel <= 300.0) z_res = 0.01;
    else if (max_rel <= 3000.0) z_res = 0.1;
    else if (max_rel <= 30000.0) z_res = 1.0;
    else z_res = max_rel / 30000.0;

    // Fixed-width numeric fields. std::to_chars rather than snprintf: printf
    // honours LC_NUMERIC and would write "1,5E+02" under a comma-decimal
    // locale, which no DEM reader (including ours) accepts.
    auto fmt_d24 = [](double v) -> std::string {
        std::string s = fmt_c_locale((v == 0.0) ? 0.0 : v, std::chars_format::scientific, 15);
        if (s.size() > 24) s = s.substr(0, 24);
        if (s.size() < 24) s.insert(s.begin(), 24 - s.size(), ' ');
        return s;
    };
    auto fmt_e12 = [](double v) -> std::string {
        if (v >= 0.0 && v < 1.0e5) {
            std::string s = fmt_c_locale((v == 0.0) ? 0.0 : v, std::chars_format::fixed, 6);
            if (s.size() < 12) s.insert(s.begin(), 12 - s.size(), ' ');
            if (s.size() == 12) return s;
        }
        std::string s = fmt_c_locale((v == 0.0) ? 0.0 : v, std::chars_format::scientific, 4);
        if (s.size() > 12) s = s.substr(0, 12);
        if (s.size() < 12) s.insert(s.begin(), 12 - s.size(), ' ');
        return s;
    };

    // Standard 1024-byte Type A header record.
    std::string hdr(1024, ' ');
    auto put = [&](size_t offset, const std::string& text, size_t width) {
        if (offset + width > hdr.size()) return;
        std::string t = text.substr(0, width);
        hdr.replace(offset, t.size(), t);
    };
    auto put_int = [&](size_t offset, int v, size_t width) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d", v);
        std::string s(buf);
        if (s.size() > width) s = s.substr(0, width);
        std::string padded(width - s.size(), ' ');
        put(offset, padded + s, width);
    };

    put(0, "GriddingStudio", 40);             // Quadrangle / file name
    put_int(144, 1, 6);                       // DEM level code = 1
    put_int(150, 1, 6);                       // Elevation pattern = 1 (regular)
    put_int(156, planimetric_sys, 6);         // 0=Geographic, 1=UTM/projected
    put_int(162, utm_zone, 6);                // UTM zone (0 if geographic/local)
    put_int(528, horiz_unit, 6);              // 3=arc-seconds, 2=meters
    put_int(534, vert_unit, 6);               // 2=meters
    put_int(540, 4, 6);                       // Number of polygon sides = 4

    // Corners SW, NW, NE, SE (24 chars each at 546..737).
    const double x_west = grid.geom.xmin * coord_scale;
    const double x_east = grid.geom.xmax * coord_scale;
    const double y_south = grid.geom.ymin * coord_scale;
    const double y_north = grid.geom.ymax * coord_scale;
    put(546, fmt_d24(x_west), 24);
    put(570, fmt_d24(y_south), 24);
    put(594, fmt_d24(x_west), 24);
    put(618, fmt_d24(y_north), 24);
    put(642, fmt_d24(x_east), 24);
    put(666, fmt_d24(y_north), 24);
    put(690, fmt_d24(x_east), 24);
    put(714, fmt_d24(y_south), 24);

    // Standard 24-char zmin/zmax/rotation at 738/762/786, accuracy at 810,
    // spatial resolutions X/Y/Z at 816/828/840.
    put(738, fmt_d24(hdr_zmin), 24);
    put(762, fmt_d24(hdr_zmax), 24);
    put(786, fmt_d24(0.0), 24);               // Counterclockwise rotation = 0.0
    put_int(810, 0, 6);                       // Elevation accuracy code
    put(816, fmt_e12(dx * coord_scale), 12);  // X resolution
    put(828, fmt_e12(dy * coord_scale), 12);  // Y resolution
    put(840, fmt_e12(z_res), 12);             // Z resolution
    put_int(852, 1, 6);                       // Number of rows of profiles = 1
    put_int(858, static_cast<int>(cols), 6);  // Number of columns of profiles
    put(876, "2026", 4);                      // Year
    put(890, " 3", 2);                        // Horizontal datum: 3 = WGS84

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open DEM file for writing",
                                           path_str(path)));
    }
    out.write(hdr.data(), static_cast<std::streamsize>(hdr.size()));

    // Type B profile records starting directly at offset 1024. Each profile
    // occupies one or more 1024-byte logical records (144-byte fixed header +
    // up to 146 6-char elevations in first block, up to 170 per continuation
    // block), ordered south-to-north (row 0 .. row rows-1).
    for (uint64_t c = 0; c < cols; ++c) {
        if ((c & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(c) / double(cols), "gdal_grid_save");
        }
        double col_min = std::numeric_limits<double>::infinity();
        double col_max = -std::numeric_limits<double>::infinity();
        for (uint64_t r = 0; r < rows; ++r) {
            const double v = grid.at(r, c);
            if (core::is_nodata(v) || !std::isfinite(v)) continue;
            if (v < col_min) col_min = v;
            if (v > col_max) col_max = v;
        }
        if (!std::isfinite(col_min)) { col_min = actual_zmin; col_max = actual_zmax; }

        std::string blk;
        blk.reserve(1024);
        char hbuf[32];
        std::snprintf(hbuf, sizeof(hbuf), "%6d%6d%6d%6d",
                      1, static_cast<int>(c + 1), static_cast<int>(rows), 1);
        blk += hbuf;                                            // 24 bytes
        blk += fmt_d24(grid.geom.x_at(c) * coord_scale);        // 24 bytes (X start)
        blk += fmt_d24(y_south);                                // 24 bytes (Y start, south)
        blk += fmt_d24(z_offset);                               // 24 bytes (local datum)
        blk += fmt_d24(col_min);                                // 24 bytes (profile min)
        blk += fmt_d24(col_max);                                // 24 bytes (profile max)

        uint64_t r = 0;
        size_t slots_in_block = 146;  // 144 + 146*6 = 1020 <= 1024
        while (r < rows) {
            size_t count = 0;
            while (r < rows && count < slots_in_block) {
                const double v = grid.at(r, c);
                int iv = -32767;
                if (!core::is_nodata(v) && std::isfinite(v)) {
                    const long long scaled = std::llround((v - z_offset) / z_res);
                    iv = static_cast<int>(std::clamp<long long>(scaled, -32766LL, 32766LL));
                }
                char ebuf[16];
                std::snprintf(ebuf, sizeof(ebuf), "%6d", iv);
                blk.append(ebuf, 6);
                ++r;
                ++count;
            }
            if (blk.size() < 1024) blk.append(1024 - blk.size(), ' ');
            out.write(blk.data(), 1024);
            blk.clear();
            slots_in_block = 170;  // 170*6 = 1020 <= 1024
        }
    }
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "DEM write failed", path_str(path)));
    }
    return ok_result();
}

// --- Arc/Info Binary Grid (ADF coverage directory) ---------------------------
void write_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void write_be64_double(std::vector<uint8_t>& out, double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, 8);
    for (int i = 7; i >= 0; --i) {
        out.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));
    }
}

Result<void> write_adf_coverage(const Grid2D& grid, const fs::path& cover_dir,
                                const GridSaveOptions& options, JobContext& job) {
    std::error_code ec;
    fs::create_directories(cover_dir, ec);
    if (ec) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot create ADF coverage directory",
                                           path_str(cover_dir)));
    }
    const uint64_t cols = grid.geom.cols;
    const uint64_t rows = grid.geom.rows;
    if (cols > 100000 || rows > 100000) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "ADF dimensions too large"));
    }
    const double dx = grid.geom.dx();
    const double dy = grid.geom.dy();

    // Choose block dimensions so block_shorts = bx * by * 2 <= 65535 (no uint16 overflow).
    uint64_t bx = cols;
    uint64_t by = rows;
    if (cols * rows > 16384ULL) {
        bx = std::min<uint64_t>(cols, 128ULL);
        by = std::min<uint64_t>(rows, 128ULL);
    }
    const uint64_t blocks_x = (cols + bx - 1ULL) / bx;
    const uint64_t blocks_y = (rows + by - 1ULL) / by;
    const uint64_t total_blocks = blocks_x * blocks_y;
    const uint32_t block_bytes = static_cast<uint32_t>(bx * by * 4ULL);
    const uint16_t block_shorts = static_cast<uint16_t>(block_bytes / 2u);

    // hdr.adf (308 bytes, big-endian): cell type 2 (float), block sizes.
    {
        std::vector<uint8_t> hdr(308, 0);
        auto put_be32 = [&](size_t off, uint32_t v) {
            hdr[off] = static_cast<uint8_t>((v >> 24) & 0xFF);
            hdr[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFF);
            hdr[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFF);
            hdr[off + 3] = static_cast<uint8_t>(v & 0xFF);
        };
        auto put_be_double = [&](size_t off, double d) {
            uint64_t bits = 0;
            std::memcpy(&bits, &d, 8);
            for (int i = 0; i < 8; ++i) {
                hdr[off + static_cast<size_t>(i)] =
                    static_cast<uint8_t>((bits >> ((7 - i) * 8)) & 0xFF);
            }
        };
        // hdr.adf magic: "GRID1.2\0" at offset 0..7 (required by GDAL AIG driver).
        std::memcpy(hdr.data(), "GRID1.2\0", 8);
        put_be32(16, 2);                              // nCellType = AIG_CELLTYPE_FLOAT
        put_be32(20, 0);                              // bCompressed: 0 = uncompressed float tiles
        put_be32(288, static_cast<uint32_t>(blocks_x));  // nBlocksPerRow
        put_be32(292, static_cast<uint32_t>(blocks_y));  // nBlocksPerColumn
        put_be32(296, static_cast<uint32_t>(bx));        // nBlockXSize
        put_be32(304, static_cast<uint32_t>(by));        // nBlockYSize
        put_be_double(256, dx);
        put_be_double(264, dy);
        std::ofstream o(cover_dir / "hdr.adf", std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(hdr.data()),
                static_cast<std::streamsize>(hdr.size()));
    }
    // dblbnd.adf: 4 big-endian doubles LLX, LLY, URX, URY.
    {
        std::vector<uint8_t> bnd;
        write_be64_double(bnd, grid.geom.xmin - dx * 0.5);
        write_be64_double(bnd, grid.geom.ymin - dy * 0.5);
        write_be64_double(bnd, grid.geom.xmax + dx * 0.5);
        write_be64_double(bnd, grid.geom.ymax + dy * 0.5);
        std::ofstream o(cover_dir / "dblbnd.adf", std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(bnd.data()),
                static_cast<std::streamsize>(bnd.size()));
    }
    // sta.adf: 4 big-endian doubles min, max, mean, stddev.
    {
        double lo = 0, hi = 0, sum = 0, sq = 0;
        uint64_t n = 0;
        for (double v : grid.z) {
            if (core::is_nodata(v) || !std::isfinite(v)) continue;
            if (n == 0 || v < lo) lo = v;
            if (n == 0 || v > hi) hi = v;
            sum += v;
            sq += v * v;
            ++n;
        }
        if (options.use_stored_extents) {
            lo = effective_zmin(grid, options);
            hi = effective_zmax(grid, options);
        }
        const double mean = n ? sum / double(n) : 0.0;
        const double var = n > 1 ? std::max(0.0, sq / double(n) - mean * mean) : 0.0;
        std::vector<uint8_t> sta;
        write_be64_double(sta, lo);
        write_be64_double(sta, hi);
        write_be64_double(sta, mean);
        write_be64_double(sta, std::sqrt(var));
        std::ofstream o(cover_dir / "sta.adf", std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(sta.data()),
                static_cast<std::streamsize>(sta.size()));
    }
    // w001001.adf & w001001x.adf: 100-byte AIG headers + tiled blocks.
    {
        const uint64_t tile_record_bytes = 2ULL + static_cast<uint64_t>(block_bytes);
        const uint64_t file_bytes = 100ULL + total_blocks * tile_record_bytes;
        const uint32_t file_shorts = static_cast<uint32_t>(file_bytes / 2ULL);

        std::ofstream dat_out(cover_dir / "w001001.adf", std::ios::binary | std::ios::trunc);
        if (!dat_out) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "cannot write ADF tile file",
                                               path_str(cover_dir / "w001001.adf")));
        }
        std::vector<uint8_t> hdr(100, 0);
        hdr[0] = 0x00; hdr[1] = 0x00; hdr[2] = 0x27;
        hdr[3] = 0x0A; hdr[4] = 0xFF; hdr[5] = 0xFF;
        hdr[24] = static_cast<uint8_t>((file_shorts >> 24) & 0xFF);
        hdr[25] = static_cast<uint8_t>((file_shorts >> 16) & 0xFF);
        hdr[26] = static_cast<uint8_t>((file_shorts >> 8) & 0xFF);
        hdr[27] = static_cast<uint8_t>(file_shorts & 0xFF);
        dat_out.write(reinterpret_cast<const char*>(hdr.data()), 100);

        std::vector<uint8_t> idx(100, 0);
        idx[0] = 0x00; idx[1] = 0x00; idx[2] = 0x27;
        idx[3] = 0x0A; idx[4] = 0xFF; idx[5] = 0xFF;
        const uint32_t idx_shorts = static_cast<uint32_t>((100ULL + total_blocks * 8ULL) / 2ULL);
        idx[24] = static_cast<uint8_t>((idx_shorts >> 24) & 0xFF);
        idx[25] = static_cast<uint8_t>((idx_shorts >> 16) & 0xFF);
        idx[26] = static_cast<uint8_t>((idx_shorts >> 8) & 0xFF);
        idx[27] = static_cast<uint8_t>(idx_shorts & 0xFF);
        idx.reserve(static_cast<size_t>(100ULL + total_blocks * 8ULL));

        std::vector<uint8_t> tile_buf;
        tile_buf.resize(static_cast<size_t>(tile_record_bytes));
        tile_buf[0] = static_cast<uint8_t>((block_shorts >> 8) & 0xFF);
        tile_buf[1] = static_cast<uint8_t>(block_shorts & 0xFF);

        uint64_t cur_byte_off = 100ULL;
        for (uint64_t ty = 0; ty < blocks_y; ++ty) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(ty) / double(blocks_y), "gdal_grid_save");
            for (uint64_t tx = 0; tx < blocks_x; ++tx) {
                write_be32(idx, static_cast<uint32_t>(cur_byte_off / 2ULL));
                write_be32(idx, static_cast<uint32_t>(block_shorts));
                size_t pos = 2;
                for (uint64_t ly = 0; ly < by; ++ly) {
                    const uint64_t gdal_row = ty * by + ly;
                    for (uint64_t lx = 0; lx < bx; ++lx) {
                        const uint64_t c = tx * bx + lx;
                        float f = -3.4028234e38f;
                        if (gdal_row < rows && c < cols) {
                            const uint64_t src = rows - 1ULL - gdal_row;
                            const double v = grid.at(src, c);
                            if (!core::is_nodata(v) && std::isfinite(v)) {
                                f = static_cast<float>(v);
                            }
                        }
                        uint32_t bits = 0;
                        std::memcpy(&bits, &f, 4);
                        tile_buf[pos++] = static_cast<uint8_t>((bits >> 24) & 0xFF);
                        tile_buf[pos++] = static_cast<uint8_t>((bits >> 16) & 0xFF);
                        tile_buf[pos++] = static_cast<uint8_t>((bits >> 8) & 0xFF);
                        tile_buf[pos++] = static_cast<uint8_t>(bits & 0xFF);
                    }
                }
                dat_out.write(reinterpret_cast<const char*>(tile_buf.data()),
                              static_cast<std::streamsize>(tile_buf.size()));
                cur_byte_off += tile_record_bytes;
            }
        }
        dat_out.flush();
        if (!dat_out) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "ADF tile write failed",
                                               path_str(cover_dir / "w001001.adf")));
        }

        std::ofstream idx_out(cover_dir / "w001001x.adf", std::ios::binary | std::ios::trunc);
        idx_out.write(reinterpret_cast<const char*>(idx.data()),
                      static_cast<std::streamsize>(idx.size()));
        idx_out.flush();
        if (!idx_out) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "ADF index write failed",
                                               path_str(cover_dir / "w001001x.adf")));
        }
    }
    // prj.adf: ESRI WKT1 when a CRS is present.
    if (!grid.crs_wkt.empty()) {
        std::string esri = proj_esri_wkt_from_wkt(proj_wkt2_from_wkt(grid.crs_wkt));
        if (!esri.empty()) {
            std::ofstream o(cover_dir / "prj.adf", std::ios::binary | std::ios::trunc);
            o << esri << "\n";
        }
    }
    return ok_result();
}

// --- HDF5 (float64 dataset "z" with geotransform attributes) -----------------
Result<void> write_hdf5(const Grid2D& grid, const fs::path& path, JobContext& job) {
#if GS_IO_HAS_HDF5
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;

    // Store row 0 at top (ymax) to match the standard GIS/HDF raster order.
    std::vector<double> buf(static_cast<size_t>(rows) * static_cast<size_t>(cols));
    for (uint64_t r = 0; r < rows; ++r) {
        if ((r & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r) / double(rows), "gdal_grid_save");
        }
        const uint64_t src = rows - 1 - r;
        for (uint64_t c = 0; c < cols; ++c) {
            double v = grid.at(src, c);
            if (core::is_nodata(v) || !std::isfinite(v)) v = std::numeric_limits<double>::quiet_NaN();
            buf[static_cast<size_t>(r) * cols + c] = v;
        }
    }

    const std::string h5path = path_str(path);
    hid_t f = H5Fcreate(h5path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    if (f < 0) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot create HDF5 file", h5path));
    }

    const hsize_t dims[2] = {static_cast<hsize_t>(rows), static_cast<hsize_t>(cols)};
    hid_t sp = H5Screate_simple(2, dims, nullptr);
    if (sp < 0) {
        H5Fclose(f);
        return core::unexpected(make_error(ErrorCode::OutOfMemory,
                                           "HDF5 dataspace creation failed"));
    }
    hid_t ds = H5Dcreate2(f, "z", H5T_IEEE_F64LE, sp, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    if (ds < 0) {
        H5Sclose(sp);
        H5Fclose(f);
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "HDF5 dataset creation failed"));
    }
    if (H5Dwrite(ds, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, buf.data()) < 0) {
        H5Dclose(ds);
        H5Sclose(sp);
        H5Fclose(f);
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "HDF5 dataset write failed"));
    }

    const double dx = grid.geom.dx();
    const double dy = grid.geom.dy();
    const double gt[6] = {grid.geom.xmin - dx * 0.5, dx, 0.0,
                          grid.geom.ymax + dy * 0.5, 0.0, -dy};
    const hsize_t gt_dims[1] = {6};
    hid_t gt_space = H5Screate_simple(1, gt_dims, nullptr);
    hid_t gt_attr = H5Acreate2(ds, "GeoTransform", H5T_IEEE_F64LE, gt_space,
                               H5P_DEFAULT, H5P_DEFAULT);
    if (gt_attr >= 0) {
        (void)H5Awrite(gt_attr, H5T_NATIVE_DOUBLE, gt);
        H5Aclose(gt_attr);
    }
    H5Sclose(gt_space);

    if (!grid.crs_wkt.empty()) {
        hid_t str_type = H5Tcopy(H5T_C_S1);
        H5Tset_size(str_type, grid.crs_wkt.size() + 1);
        hid_t sp_s = H5Screate(H5S_SCALAR);
        hid_t a = H5Acreate2(ds, "SpatialRef", str_type, sp_s, H5P_DEFAULT, H5P_DEFAULT);
        if (a >= 0) {
            (void)H5Awrite(a, str_type, grid.crs_wkt.c_str());
            H5Aclose(a);
        }
        H5Sclose(sp_s);
        H5Tclose(str_type);
    }

    H5Dclose(ds);
    H5Sclose(sp);
    H5Fclose(f);
    return ok_result();
#else
    (void)grid;
    (void)path;
    (void)job;
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                       "HDF5 support was not compiled in"));
#endif
}

// =============================================================================
//  GDAL-based writer
// =============================================================================

struct GdalWriteSpec {
    const char* driver{nullptr};
    const char* creation_options{nullptr}; // "KEY=VALUE;KEY2=VALUE2"
};

Result<void> write_gdal_copy(const Grid2D& grid, const fs::path& path,
                             const char* driver_name,
                             const std::string& creation_opts,
                             bool use_float32,
                             const GridSaveOptions& save_opts,
                             JobContext& job) {
#if GS_IO_HAS_GDAL
    ensure_gdal_registered();
    GDALDriverH drv = GDALGetDriverByName(driver_name);
    if (!drv) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "GDAL driver unavailable",
                                           std::string(driver_name)));
    }

    const std::string_view drv_sv(driver_name);
    const bool needs_numeric_nodata =
        (drv_sv == "EHdr" || drv_sv == "AAIGrid" || drv_sv == "ZMap" ||
         drv_sv == "ENVI" || drv_sv == "ERS");
    const double nodata_val = needs_numeric_nodata
        ? choose_numeric_nodata(grid, use_float32, (drv_sv == "ZMap") ? -99999.0 : -9999.0)
        : std::numeric_limits<double>::quiet_NaN();

    // Build creation-option list (null-terminated char**).
    std::vector<std::string> opt_storage;
    {
        size_t start = 0;
        while (start < creation_opts.size()) {
            size_t end = creation_opts.find(';', start);
            if (end == std::string::npos) end = creation_opts.size();
            std::string kv = creation_opts.substr(start, end - start);
            if (!kv.empty()) opt_storage.push_back(std::move(kv));
            start = end + 1;
        }
    }
    std::vector<char*> opt_ptrs;
    opt_ptrs.reserve(opt_storage.size() + 1);
    for (auto& s : opt_storage) opt_ptrs.push_back(s.data());
    opt_ptrs.push_back(nullptr);
    CSLConstList opts = opt_ptrs.size() > 1 ? opt_ptrs.data() : nullptr;

    const std::string out_path = path_str(path);

    // Use Create+Write when the driver supports it (gives better control of
    // DataType); otherwise CreateCopy.
    const char* create_cap = GDALGetMetadataItem(drv, GDAL_DCAP_CREATE, nullptr);
    const char* copy_cap = GDALGetMetadataItem(drv, GDAL_DCAP_CREATECOPY, nullptr);

    GDALDatasetH out = nullptr;
    if (create_cap && CSLTestBoolean(create_cap)) {
        const int rows = static_cast<int>(grid.geom.rows);
        const int cols = static_cast<int>(grid.geom.cols);
        GDALDataType dt = use_float32 ? GDT_Float32 : GDT_Float64;
        out = GDALCreate(drv, out_path.c_str(), cols, rows, 1, dt, opts);
        if (out) {
            double gt[6] = {grid.geom.xmin - grid.geom.dx() * 0.5, grid.geom.dx(), 0.0,
                            grid.geom.ymax + grid.geom.dy() * 0.5, 0.0, -grid.geom.dy()};
            GDALSetGeoTransform(out, gt);
            if (!grid.crs_wkt.empty()) {
                OGRSpatialReferenceH srs = OSRNewSpatialReference(nullptr);
                if (srs) {
                    if (OSRSetFromUserInput(srs, grid.crs_wkt.c_str()) == OGRERR_NONE) {
                        char* wkt1 = nullptr;
                        if (OSRExportToWkt(srs, &wkt1) == OGRERR_NONE && wkt1) {
                            GDALSetProjection(out, wkt1);
                            CPLFree(wkt1);
                        }
                    }
                    OSRDestroySpatialReference(srs);
                }
            }
            GDALRasterBandH out_band = GDALGetRasterBand(out, 1);
            GDALSetRasterNoDataValue(out_band, nodata_val);
            if (save_opts.use_stored_extents && drv_sv == "GTiff") {
                const std::string smin = fmt_double(effective_zmin(grid, save_opts), 17);
                const std::string smax = fmt_double(effective_zmax(grid, save_opts), 17);
                GDALSetMetadataItem(out_band, "STATISTICS_MINIMUM", smin.c_str(), nullptr);
                GDALSetMetadataItem(out_band, "STATISTICS_MAXIMUM", smax.c_str(), nullptr);
            }
            std::vector<double> row(static_cast<size_t>(cols));
            bool ok = true;
            for (int gdal_row = 0; gdal_row < rows && ok; ++gdal_row) {
                if ((gdal_row & 63) == 0) {
                    if (cancelled(job)) {
                        GDALClose(out);
                        return core::unexpected(cancelled_error().error());
                    }
                    job.report_progress(double(gdal_row) / double(rows), "gdal_grid_save");
                }
                const uint64_t src = grid.geom.rows - 1u - static_cast<uint64_t>(gdal_row);
                for (int c = 0; c < cols; ++c) {
                    double v = grid.z[static_cast<size_t>(src) * grid.geom.cols +
                                     static_cast<size_t>(c)];
                    if (core::is_nodata(v) || !std::isfinite(v)) v = nodata_val;
                    row[static_cast<size_t>(c)] = v;
                }
                if (GDALRasterIO(out_band, GF_Write, 0, gdal_row,
                                 cols, 1, row.data(), cols, 1, GDT_Float64, 0, 0) != CE_None) {
                    ok = false;
                }
            }
            GDALClose(out);
            if (ok) return ok_result();
            // fall through to CreateCopy fallback
        }
    }

    if (copy_cap && CSLTestBoolean(copy_cap)) {
        auto mem_res = make_mem_dataset(grid, use_float32 ? GDT_Float32 : GDT_Float64, nodata_val);
        if (!mem_res) return core::unexpected(mem_res.error());
        MemDataset mem = std::move(*mem_res);
        job.report_progress(0.0, "gdal_grid_save");
        out = GDALCreateCopy(drv, out_path.c_str(), mem.ds, FALSE, opts, nullptr, nullptr);
        if (out) {
            GDALClose(out);
            job.report_progress(1.0, "gdal_grid_save");
            return ok_result();
        }
    }
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                       "GDAL cannot write requested format",
                                       std::string(driver_name)));
#else
    (void)grid;
    (void)path;
    (void)driver_name;
    (void)creation_opts;
    (void)use_float32;
    (void)save_opts;
    (void)job;
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                       "GDAL support was not compiled in"));
#endif
}

// =============================================================================
//  Native writers & readers: Geosoft Binary (.grd), CPS-3, SRTM (.hgt),
//  VTK (RECTILINEAR_GRID / STRUCTURED_POINTS / STRUCTURED_GRID), STL, RAW
// =============================================================================

void put_le32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void put_le64_double(uint8_t* p, double d) noexcept {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, 8);
    for (int i = 0; i < 8; ++i) {
        p[i] = static_cast<uint8_t>((bits >> (i * 8)) & 0xFFu);
    }
}

uint32_t get_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

int32_t get_le_i32(const uint8_t* p) noexcept {
    const uint32_t u = get_le32(p);
    int32_t v = 0;
    std::memcpy(&v, &u, 4);
    return v;
}

double get_le64_double(const uint8_t* p) noexcept {
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        bits |= (static_cast<uint64_t>(p[i]) << (i * 8));
    }
    double d = 0.0;
    std::memcpy(&d, &bits, 8);
    return d;
}

float get_le32_float(const uint8_t* p) noexcept {
    const uint32_t bits = get_le32(p);
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
}

bool looks_like_geosoft_binary(const fs::path& path) {
    std::error_code ec;
    const uint64_t fsize = fs::file_size(path, ec);
    if (ec || fsize < 512u) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    uint8_t hdr[76]{};
    if (!in.read(reinterpret_cast<char*>(hdr), sizeof(hdr))) return false;
    if (std::memcmp(hdr, "DSAA", 4) == 0 || std::memcmp(hdr, "DSBB", 4) == 0 ||
        std::memcmp(hdr, "DSRB", 4) == 0) {
        return false;
    }
    const int32_t es_raw = get_le_i32(hdr + 0);
    const int32_t es = es_raw & 0x3FF;
    const int32_t ne = get_le_i32(hdr + 8);
    const int32_t nv = get_le_i32(hdr + 12);
    const int32_t kx = get_le_i32(hdr + 16);
    if ((es != 2 && es != 4 && es != 8) || (es_raw & 0x400) != 0) return false;
    if (ne <= 0 || nv <= 0 || ne > 200000 || nv > 200000) return false;
    if (kx != 1 && kx != -1) return false;
    const double de = get_le64_double(hdr + 20);
    const double dv = get_le64_double(hdr + 28);
    if (!std::isfinite(de) || !std::isfinite(dv) || de <= 0.0 || dv <= 0.0) return false;
    const uint64_t expected = 512ULL + static_cast<uint64_t>(ne) * static_cast<uint64_t>(nv) *
                                           static_cast<uint64_t>(es);
    return fsize >= expected;
}

Result<void> write_geosoft_binary(const Grid2D& grid, const fs::path& path, JobContext& job) {
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;
    if (rows > static_cast<uint64_t>(INT32_MAX) || cols > static_cast<uint64_t>(INT32_MAX)) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "Geosoft binary dimensions exceed int32 limits"));
    }
    std::array<uint8_t, 512> hdr{};
    put_le32(hdr.data() + 0, 4u);                               // es = 4 (IEEE float32)
    put_le32(hdr.data() + 4, 1u);                               // sf = 1 (signed/float)
    put_le32(hdr.data() + 8, static_cast<uint32_t>(cols));      // ne = cols
    put_le32(hdr.data() + 12, static_cast<uint32_t>(rows));     // nv = rows
    put_le32(hdr.data() + 16, 1u);                              // kx = 1 (row-major bottom-to-top)
    put_le64_double(hdr.data() + 20, grid.geom.dx());           // de
    put_le64_double(hdr.data() + 28, grid.geom.dy());           // dv
    put_le64_double(hdr.data() + 36, grid.geom.xmin);           // x0
    put_le64_double(hdr.data() + 44, grid.geom.ymin);           // y0
    put_le64_double(hdr.data() + 52, 0.0);                      // rot
    put_le64_double(hdr.data() + 60, 0.0);                      // zbase
    put_le64_double(hdr.data() + 68, 1.0);                      // zmult
    const char label[] = "Gridding Studio Geosoft Binary Grid";
    std::memcpy(hdr.data() + 76, label, sizeof(label) - 1);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open Geosoft GRD for writing", path_str(path)));
    }
    out.write(reinterpret_cast<const char*>(hdr.data()), 512);

    constexpr float kGeosoftDummyF32 = -1.0e32f;
    std::vector<float> row_buf(static_cast<size_t>(cols));
    for (uint64_t r = 0; r < rows; ++r) {
        if ((r & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r) / double(rows), "gdal_grid_save");
        }
        for (uint64_t c = 0; c < cols; ++c) {
            const double v = grid.at(r, c);
            row_buf[static_cast<size_t>(c)] =
                (core::is_nodata(v) || !std::isfinite(v)) ? kGeosoftDummyF32 : static_cast<float>(v);
        }
        out.write(reinterpret_cast<const char*>(row_buf.data()),
                  static_cast<std::streamsize>(row_buf.size() * sizeof(float)));
    }
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "Geosoft GRD write failed", path_str(path)));
    }
    return ok_result();
}

Result<Grid2D> read_geosoft_binary(const fs::path& path, JobContext& job, GridCodecReport* report) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "cannot open Geosoft GRD", path_str(path)));
    }
    std::array<uint8_t, 512> hdr{};
    if (!in.read(reinterpret_cast<char*>(hdr.data()), 512)) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "Geosoft GRD shorter than 512-byte header", path_str(path)));
    }
    const int32_t es_raw = get_le_i32(hdr.data() + 0);
    const int32_t es = es_raw & 0x3FF;
    const int32_t ne = get_le_i32(hdr.data() + 8);
    const int32_t nv = get_le_i32(hdr.data() + 12);
    const int32_t kx = get_le_i32(hdr.data() + 16);
    const double de = get_le64_double(hdr.data() + 20);
    const double dv = get_le64_double(hdr.data() + 28);
    const double x0 = get_le64_double(hdr.data() + 36);
    const double y0 = get_le64_double(hdr.data() + 44);
    const double zbase = get_le64_double(hdr.data() + 60);
    double zmult = get_le64_double(hdr.data() + 68);
    if (!std::isfinite(zmult) || zmult == 0.0) zmult = 1.0;

    if ((es_raw & 0x400) != 0) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "compressed Geosoft GRD is not supported"));
    }
    if ((es != 2 && es != 4 && es != 8) || ne <= 0 || nv <= 0 || (kx != 1 && kx != -1)) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "invalid Geosoft GRD header geometry"));
    }

    const uint64_t cols = (kx == 1) ? static_cast<uint64_t>(ne) : static_cast<uint64_t>(nv);
    const uint64_t rows = (kx == 1) ? static_cast<uint64_t>(nv) : static_cast<uint64_t>(ne);
    const double dx = (kx == 1) ? de : dv;
    const double dy = (kx == 1) ? dv : de;

    Grid2D g;
    g.geom = {rows, cols, x0, x0 + dx * double(cols - 1), y0, y0 + dy * double(rows - 1)};
    g.z.assign(static_cast<size_t>(rows) * static_cast<size_t>(cols), kNoDataValue);

    const size_t total_elems = static_cast<size_t>(ne) * static_cast<size_t>(nv);
    std::vector<uint8_t> raw(total_elems * static_cast<size_t>(es));
    if (!in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()))) {
        return core::unexpected(make_error(ErrorCode::ParseError, "truncated Geosoft GRD data"));
    }

    for (uint64_t iv = 0; iv < static_cast<uint64_t>(nv); ++iv) {
        if ((iv & 63) == 0 && cancelled(job)) return core::unexpected(cancelled_error().error());
        for (uint64_t ie = 0; ie < static_cast<uint64_t>(ne); ++ie) {
            const size_t idx = static_cast<size_t>(iv) * static_cast<size_t>(ne) + static_cast<size_t>(ie);
            const uint8_t* ptr = raw.data() + idx * static_cast<size_t>(es);
            double v = kNoDataValue;
            if (es == 4) {
                const float fv = get_le32_float(ptr);
                if (std::isfinite(fv) && fv > -1.0e31f) v = static_cast<double>(fv) / zmult + zbase;
            } else if (es == 8) {
                const double dv_val = get_le64_double(ptr);
                if (std::isfinite(dv_val) && dv_val > -1.0e31) v = dv_val / zmult + zbase;
            } else if (es == 2) {
                const int16_t sv = static_cast<int16_t>(
                    static_cast<uint16_t>(ptr[0]) | (static_cast<uint16_t>(ptr[1]) << 8));
                if (sv != -32767 && sv != -32768) v = static_cast<double>(sv) / zmult + zbase;
            }
            const uint64_t r = (kx == 1) ? iv : ie;
            const uint64_t c = (kx == 1) ? ie : iv;
            g.at(r, c) = v;
        }
    }

    g.recompute_extents();
    std::string crs_src;
    if (g.crs_wkt.empty()) {
        GridSidecarCrs side = probe_sidecars(path);
        if (!side.crs_wkt.empty()) {
            g.crs_wkt = side.crs_wkt;
            crs_src = side.source;
        }
    }
    if (report) {
        report->format = GridFormat::GeosoftBinary;
        report->rows = g.geom.rows;
        report->cols = g.geom.cols;
        report->nodata_nodes = g.nodata_count;
        report->has_crs = !g.crs_wkt.empty();
        report->crs_source = crs_src;
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
}

// --- CPS-3 ASCII Grid (FSASCI / FSLIMI / FSNROW) -----------------------------
Result<void> write_cps3(const Grid2D& grid, const fs::path& path, JobContext& job) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open CPS-3 file for writing", path_str(path)));
    }
    const uint64_t rows = grid.geom.rows;
    const uint64_t cols = grid.geom.cols;
    constexpr double kCpsNull = 1.0e30;
    out << "FSASCI 0 1 \"COMPUTED\" 0 1.000000e+30\n";
    out << "FSATTR 0 0\n";
    out << "FSLIMI " << fmt_double(grid.geom.xmin, 15) << " " << fmt_double(grid.geom.xmax, 15)
        << " " << fmt_double(grid.geom.ymin, 15) << " " << fmt_double(grid.geom.ymax, 15) << "\n";
    out << "FSNROW " << rows << " " << cols << "\n";
    out << "FSXINC " << fmt_double(grid.geom.dx(), 15) << " " << fmt_double(grid.geom.dy(), 15) << "\n";
    out << "->Gridding Studio CPS-3 ASCII grid export\n";

    // Column-major, North-to-South (top row ymax -> bottom row ymin)
    size_t on_line = 0;
    for (uint64_t c = 0; c < cols; ++c) {
        if ((c & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(c) / double(cols), "gdal_grid_save");
        }
        for (uint64_t r_top = 0; r_top < rows; ++r_top) {
            const uint64_t r = rows - 1u - r_top;
            const double v = grid.at(r, c);
            if (on_line > 0) out << " ";
            if (core::is_nodata(v) || !std::isfinite(v)) {
                out << fmt_double(kCpsNull, 15);
            } else {
                out << fmt_double(v, 15);
            }
            if (++on_line == 5) {
                out << "\n";
                on_line = 0;
            }
        }
    }
    if (on_line > 0) out << "\n";
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "CPS-3 write failed", path_str(path)));
    }
    return ok_result();
}

Result<Grid2D> read_cps3(const fs::path& path, JobContext& job, GridCodecReport* report) {
    std::string text;
    if (!read_text_file(path, text)) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "cannot open CPS-3 file", path_str(path)));
    }
    std::istringstream iss(text);
    iss.imbue(std::locale::classic());
    std::string line;
    uint64_t rows = 0, cols = 0;
    double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
    double null_val = 1.0e30;
    bool saw_fsasci = false, saw_limi = false, saw_nrow = false;
    std::vector<double> vals;

    while (std::getline(iss, line)) {
        std::string t = trim_ws(line);
        if (t.empty() || t.rfind("->", 0) == 0) continue;
        if (t.rfind("FS", 0) == 0) {
            std::istringstream ls(t);
            ls.imbue(std::locale::classic());
            std::string kw;
            ls >> kw;
            const std::string lkw = lower_ascii(kw);
            if (lkw == "fsasci") {
                saw_fsasci = true;
                // Extract last numeric token on FSASCI line as null sentinel
                std::string tok, last_num;
                while (ls >> tok) {
                    // Locale-independent (strtod honours LC_NUMERIC).
                    const core::ParsedDouble parsed = core::parse_double_prefix(tok);
                    if (parsed.ok && parsed.consumed == tok.size() && std::isfinite(parsed.value)) {
                        last_num = tok;
                    }
                }
                if (!last_num.empty()) null_val = core::c_strtod(last_num);
            } else if (lkw == "fslimi") {
                if (ls >> xmin >> xmax >> ymin >> ymax) saw_limi = true;
            } else if (lkw == "fsnrow") {
                if (ls >> rows >> cols) saw_nrow = true;
            }
            continue;
        }
        std::istringstream ls(t);
        ls.imbue(std::locale::classic());
        double v = 0.0;
        while (ls >> v) vals.push_back(v);
    }

    if (!saw_fsasci || !saw_nrow || rows == 0 || cols == 0) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "invalid CPS-3 ASCII grid header", path_str(path)));
    }
    if (vals.size() < static_cast<size_t>(rows) * static_cast<size_t>(cols)) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "truncated CPS-3 grid data", path_str(path)));
    }
    if (!saw_limi) {
        xmin = 0.0; xmax = double(cols - 1);
        ymin = 0.0; ymax = double(rows - 1);
    }

    Grid2D g;
    g.geom = {rows, cols, xmin, xmax, ymin, ymax};
    g.z.assign(static_cast<size_t>(rows) * static_cast<size_t>(cols), kNoDataValue);

    const double null_tol = std::max(1e-6, std::abs(null_val) * 1e-5);
    size_t k = 0;
    for (uint64_t c = 0; c < cols; ++c) {
        if ((c & 63) == 0 && cancelled(job)) return core::unexpected(cancelled_error().error());
        for (uint64_t r_top = 0; r_top < rows; ++r_top) {
            const double v = vals[k++];
            const uint64_t r = rows - 1u - r_top;
            if (!std::isfinite(v) || std::abs(v - null_val) <= null_tol ||
                (null_val >= 1e29 && v >= 0.99e30)) {
                g.at(r, c) = kNoDataValue;
            } else {
                g.at(r, c) = v;
            }
        }
    }

    g.recompute_extents();
    std::string crs_src;
    GridSidecarCrs side = probe_sidecars(path);
    if (!side.crs_wkt.empty()) {
        g.crs_wkt = side.crs_wkt;
        crs_src = side.source;
    }
    if (report) {
        report->format = GridFormat::Cps3;
        report->rows = g.geom.rows;
        report->cols = g.geom.cols;
        report->nodata_nodes = g.nodata_count;
        report->has_crs = !g.crs_wkt.empty();
        report->crs_source = crs_src;
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
}

// --- SRTM .hgt (16-bit big-endian signed integer, filename lat/lon) ----------
bool parse_srtm_filename_latlon(const fs::path& path, double& lat_deg, double& lon_deg) noexcept {
    const auto u8 = path.stem().u8string();
    std::string stem(u8.begin(), u8.end());
    if (stem.size() < 7) return false;
    auto is_dig = [](char c) noexcept { return c >= '0' && c <= '9'; };
    for (size_t i = 0; i + 7 <= stem.size(); ++i) {
        const char ns = stem[i];
        const char ew = stem[i + 3];
        if ((ns == 'N' || ns == 'n' || ns == 'S' || ns == 's') &&
            (ew == 'E' || ew == 'e' || ew == 'W' || ew == 'w') &&
            is_dig(stem[i + 1]) && is_dig(stem[i + 2]) &&
            is_dig(stem[i + 4]) && is_dig(stem[i + 5]) && is_dig(stem[i + 6])) {
            const int lat = (stem[i + 1] - '0') * 10 + (stem[i + 2] - '0');
            const int lon = (stem[i + 4] - '0') * 100 + (stem[i + 5] - '0') * 10 + (stem[i + 6] - '0');
            if (lat <= 90 && lon <= 180) {
                lat_deg = (ns == 'S' || ns == 's') ? -double(lat) : double(lat);
                lon_deg = (ew == 'W' || ew == 'w') ? -double(lon) : double(lon);
                return true;
            }
        }
    }
    return false;
}

Result<void> write_srtm_hgt(const Grid2D& grid, const fs::path& path, JobContext& job) {
    if (grid.geom.rows != grid.geom.cols || grid.geom.rows < 2) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "SRTM .hgt requires a square grid (e.g. 1201x1201 or 3601x3601)"));
    }
    const uint64_t n = grid.geom.rows;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "cannot open SRTM .hgt for writing", path_str(path)));
    }
    std::vector<uint8_t> row_bytes(static_cast<size_t>(n) * 2u);
    for (uint64_t r_top = 0; r_top < n; ++r_top) {
        if ((r_top & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r_top) / double(n), "gdal_grid_save");
        }
        const uint64_t r = n - 1u - r_top;
        for (uint64_t c = 0; c < n; ++c) {
            const double v = grid.at(r, c);
            int16_t iv = -32768;
            if (!core::is_nodata(v) && std::isfinite(v)) {
                const long long rounded = std::llround(v);
                iv = static_cast<int16_t>(std::clamp<long long>(rounded, -32767LL, 32767LL));
            }
            const uint16_t u = static_cast<uint16_t>(iv);
            row_bytes[static_cast<size_t>(c) * 2u + 0] = static_cast<uint8_t>((u >> 8) & 0xFFu);
            row_bytes[static_cast<size_t>(c) * 2u + 1] = static_cast<uint8_t>(u & 0xFFu);
        }
        out.write(reinterpret_cast<const char*>(row_bytes.data()),
                  static_cast<std::streamsize>(row_bytes.size()));
    }
    out.flush();
    if (!out) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "SRTM .hgt write failed", path_str(path)));
    }
    return ok_result();
}

Result<Grid2D> read_srtm_hgt(const fs::path& path, JobContext& job, GridCodecReport* report) {
    std::error_code ec;
    const uint64_t fsize = fs::file_size(path, ec);
    if (ec) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "cannot stat SRTM .hgt", path_str(path)));
    }
    if (fsize < 8u || (fsize % 2u) != 0) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "invalid SRTM .hgt file size", path_str(path)));
    }
    const uint64_t samples = fsize / 2u;
    const uint64_t n = static_cast<uint64_t>(std::llround(std::sqrt(static_cast<double>(samples))));
    if (n < 2 || n * n != samples) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "SRTM .hgt file is not a square N x N int16 grid",
                                           path_str(path)));
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "cannot open SRTM .hgt", path_str(path)));
    }

    double lat = 0.0, lon = 0.0;
    const bool has_latlon = parse_srtm_filename_latlon(path, lat, lon);

    Grid2D g;
    if (has_latlon) {
        g.geom = {n, n, lon, lon + 1.0, lat, lat + 1.0};
    } else {
        g.geom = {n, n, 0.0, double(n - 1), 0.0, double(n - 1)};
    }
    g.z.assign(static_cast<size_t>(n) * static_cast<size_t>(n), kNoDataValue);

    std::vector<uint8_t> row_bytes(static_cast<size_t>(n) * 2u);
    for (uint64_t r_top = 0; r_top < n; ++r_top) {
        if ((r_top & 63) == 0) {
            if (cancelled(job)) return core::unexpected(cancelled_error().error());
            job.report_progress(double(r_top) / double(n), "gdal_grid_load");
        }
        if (!in.read(reinterpret_cast<char*>(row_bytes.data()),
                     static_cast<std::streamsize>(row_bytes.size()))) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               "truncated SRTM .hgt payload", path_str(path)));
        }
        const uint64_t r = n - 1u - r_top;
        for (uint64_t c = 0; c < n; ++c) {
            const uint16_t u = (static_cast<uint16_t>(row_bytes[static_cast<size_t>(c) * 2u]) << 8) |
                               static_cast<uint16_t>(row_bytes[static_cast<size_t>(c) * 2u + 1]);
            const int16_t iv = static_cast<int16_t>(u);
            g.at(r, c) = (iv == -32768) ? kNoDataValue : static_cast<double>(iv);
        }
    }

    g.recompute_extents();
    std::string crs_src;
    GridSidecarCrs side = probe_sidecars(path);
    if (!side.crs_wkt.empty()) {
        g.crs_wkt = side.crs_wkt;
        crs_src = side.source;
    } else if (has_latlon) {
        g.crs_wkt = proj_wkt2_from_wkt("EPSG:4326");
        if (!g.crs_wkt.empty()) crs_src = "embedded";
    }

    if (report) {
        report->format = GridFormat::SrtmHgt;
        report->rows = g.geom.rows;
        report->cols = g.geom.cols;
        report->nodata_nodes = g.nodata_count;
        report->has_crs = !g.crs_wkt.empty();
        report->crs_source = crs_src;
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
}

// --- Native VTK Grid Reader (RECTILINEAR_GRID, STRUCTURED_POINTS, STRUCTURED_GRID)
Result<Grid2D> read_vtk(const fs::path& path, JobContext& job, GridCodecReport* report) {
    std::string text;
    if (!read_text_file(path, text)) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "cannot open VTK file", path_str(path)));
    }
    std::istringstream iss(text);
    iss.imbue(std::locale::classic());

    std::string l0, l1, l2;
    if (!std::getline(iss, l0) || !std::getline(iss, l1) || !std::getline(iss, l2)) {
        return core::unexpected(make_error(ErrorCode::ParseError, "truncated VTK header"));
    }
    if (l0.find("vtk DataFile") == std::string::npos) {
        return core::unexpected(make_error(ErrorCode::ParseError, "not a legacy VTK DataFile"));
    }
    if (!iequals(trim_ws(l2), "ASCII")) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "only ASCII legacy VTK grid files are supported"));
    }

    std::string dataset_type;
    uint64_t nx = 0, ny = 0, nz = 1;
    double ox = 0.0, oy = 0.0, oz = 0.0;
    double sx = 1.0, sy = 1.0, sz = 1.0;
    std::vector<double> xcoords, ycoords;
    std::vector<std::array<double, 3>> points;
    std::vector<double> scalars;
    uint64_t point_data_count = 0;

    std::string tok;
    while (iss >> tok) {
        const std::string low = lower_ascii(tok);
        if (low == "dataset") {
            iss >> dataset_type;
            dataset_type = lower_ascii(dataset_type);
        } else if (low == "dimensions") {
            iss >> nx >> ny >> nz;
        } else if (low == "origin") {
            iss >> ox >> oy >> oz;
        } else if (low == "spacing" || low == "aspect_ratio") {
            iss >> sx >> sy >> sz;
        } else if (low == "x_coordinates") {
            size_t n = 0; std::string dt;
            iss >> n >> dt;
            xcoords.resize(n);
            for (size_t i = 0; i < n; ++i) iss >> xcoords[i];
        } else if (low == "y_coordinates") {
            size_t n = 0; std::string dt;
            iss >> n >> dt;
            ycoords.resize(n);
            for (size_t i = 0; i < n; ++i) iss >> ycoords[i];
        } else if (low == "z_coordinates") {
            size_t n = 0; std::string dt;
            iss >> n >> dt;
            double dummy = 0.0;
            for (size_t i = 0; i < n; ++i) iss >> dummy;
        } else if (low == "points") {
            size_t n = 0; std::string dt;
            iss >> n >> dt;
            points.resize(n);
            for (size_t i = 0; i < n; ++i) iss >> points[i][0] >> points[i][1] >> points[i][2];
        } else if (low == "point_data") {
            iss >> point_data_count;
        } else if (low == "scalars") {
            std::string sname, stype;
            iss >> sname >> stype;
            // Optional numComp on the same line, then optional LOOKUP_TABLE line
            std::string rest_of_line;
            std::getline(iss, rest_of_line);
            const size_t expected = (point_data_count > 0) ? static_cast<size_t>(point_data_count)
                                                           : static_cast<size_t>(nx * ny);
            // Peek next token: if LOOKUP_TABLE, consume name
            std::streampos before_lt = iss.tellg();
            std::string maybe_lt;
            if (iss >> maybe_lt) {
                if (iequals(maybe_lt, "LOOKUP_TABLE")) {
                    std::string lt_name;
                    iss >> lt_name;
                } else {
                    iss.clear();
                    iss.seekg(before_lt);
                }
            }
            scalars.clear();
            scalars.reserve(expected);
            for (size_t i = 0; i < expected; ++i) {
                std::string vs;
                if (!(iss >> vs)) break;
                const std::string lvs = lower_ascii(vs);
                if (lvs == "nan" || lvs == "-nan" || lvs == "inf" || lvs == "-inf") {
                    scalars.push_back(kNoDataValue);
                } else {
                    scalars.push_back(core::c_strtod(vs));
                }
            }
        }
    }

    if (cancelled(job)) return core::unexpected(cancelled_error().error());
    if (nx == 0 || ny == 0) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "VTK grid missing valid DIMENSIONS"));
    }

    Grid2D g;
    g.geom.cols = nx;
    g.geom.rows = ny;
    if (dataset_type == "rectilinear_grid" && xcoords.size() == nx && ycoords.size() == ny) {
        g.geom.xmin = xcoords.front();
        g.geom.xmax = xcoords.back();
        g.geom.ymin = ycoords.front();
        g.geom.ymax = ycoords.back();
    } else if (dataset_type == "structured_points") {
        g.geom.xmin = ox;
        g.geom.xmax = ox + sx * double(nx - 1);
        g.geom.ymin = oy;
        g.geom.ymax = oy + sy * double(ny - 1);
    } else if (dataset_type == "structured_grid" && points.size() >= static_cast<size_t>(nx * ny)) {
        double xlo = points[0][0], xhi = points[0][0];
        double ylo = points[0][1], yhi = points[0][1];
        for (size_t i = 0; i < static_cast<size_t>(nx * ny); ++i) {
            xlo = std::min(xlo, points[i][0]);
            xhi = std::max(xhi, points[i][0]);
            ylo = std::min(ylo, points[i][1]);
            yhi = std::max(yhi, points[i][1]);
        }
        g.geom.xmin = xlo; g.geom.xmax = xhi;
        g.geom.ymin = ylo; g.geom.ymax = yhi;
    } else {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "unsupported VTK grid DATASET type", dataset_type));
    }

    const size_t total = static_cast<size_t>(nx * ny);
    g.z.assign(total, kNoDataValue);
    if (scalars.size() >= total) {
        for (size_t i = 0; i < total; ++i) {
            const double v = scalars[i];
            g.z[i] = (!std::isfinite(v) || core::is_nodata(v)) ? kNoDataValue : v;
        }
    } else if (dataset_type == "structured_grid" && points.size() >= total) {
        for (size_t i = 0; i < total; ++i) {
            const double v = points[i][2];
            g.z[i] = (!std::isfinite(v) || core::is_nodata(v)) ? kNoDataValue : v;
        }
    } else {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "VTK grid contains insufficient scalar/elevation data"));
    }

    g.recompute_extents();
    std::string crs_src;
    GridSidecarCrs side = probe_sidecars(path);
    if (!side.crs_wkt.empty()) {
        g.crs_wkt = side.crs_wkt;
        crs_src = side.source;
    }
    if (report) {
        report->format = GridFormat::Vtk;
        report->rows = g.geom.rows;
        report->cols = g.geom.cols;
        report->nodata_nodes = g.nodata_count;
        report->has_crs = !g.crs_wkt.empty();
        report->crs_source = crs_src;
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
}

// --- Native Binary/ASCII STL Elevation Grid Reader ---------------------------
Result<Grid2D> read_stl(const fs::path& path, JobContext& job, GridCodecReport* report) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "cannot open STL file", path_str(path)));
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    if (bytes.size() < 84) {
        return core::unexpected(make_error(ErrorCode::ParseError, "STL file too short"));
    }

    struct Tri {
        double ax, ay, az, bx, by, bz, cx, cy, cz;
    };
    std::vector<Tri> tris;

    const uint32_t bin_count = get_le32(bytes.data() + 80);
    const bool is_binary = (bytes.size() == 84ULL + static_cast<uint64_t>(bin_count) * 50ULL);
    if (is_binary) {
        tris.reserve(bin_count);
        for (uint32_t i = 0; i < bin_count; ++i) {
            const uint8_t* p = bytes.data() + 84 + static_cast<size_t>(i) * 50;
            Tri t{};
            t.ax = get_le32_float(p + 12); t.ay = get_le32_float(p + 16); t.az = get_le32_float(p + 20);
            t.bx = get_le32_float(p + 24); t.by = get_le32_float(p + 28); t.bz = get_le32_float(p + 32);
            t.cx = get_le32_float(p + 36); t.cy = get_le32_float(p + 40); t.cz = get_le32_float(p + 44);
            tris.push_back(t);
        }
    } else {
        // ASCII STL fallback
        std::string txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::istringstream iss(txt);
        iss.imbue(std::locale::classic());
        std::string tok;
        std::array<double, 9> v{};
        int vi = 0;
        while (iss >> tok) {
            if (iequals(tok, "vertex")) {
                double x = 0, y = 0, z = 0;
                if (iss >> x >> y >> z) {
                    v[vi * 3 + 0] = x; v[vi * 3 + 1] = y; v[vi * 3 + 2] = z;
                    if (++vi == 3) {
                        tris.push_back(Tri{v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]});
                        vi = 0;
                    }
                }
            }
        }
    }

    if (tris.empty()) {
        return core::unexpected(make_error(ErrorCode::ParseError, "STL file contains no triangles"));
    }
    if (cancelled(job)) return core::unexpected(cancelled_error().error());

    double xmin = tris[0].ax, xmax = tris[0].ax;
    double ymin = tris[0].ay, ymax = tris[0].ay;
    std::vector<double> xs, ys;
    xs.reserve(tris.size() * 3);
    ys.reserve(tris.size() * 3);
    for (const auto& t : tris) {
        for (const auto& [px, py] : std::array<std::pair<double, double>, 3>{
                 {{t.ax, t.ay}, {t.bx, t.by}, {t.cx, t.cy}}}) {
            xmin = std::min(xmin, px); xmax = std::max(xmax, px);
            ymin = std::min(ymin, py); ymax = std::max(ymax, py);
            xs.push_back(px); ys.push_back(py);
        }
    }

    auto unique_sorted = [](std::vector<double>& v, double tol) {
        std::sort(v.begin(), v.end());
        std::vector<double> out;
        for (double x : v) {
            if (out.empty() || std::abs(x - out.back()) > tol) out.push_back(x);
        }
        v = std::move(out);
    };
    const double xtol = std::max(1e-5, (xmax - xmin) * 1e-4);
    const double ytol = std::max(1e-5, (ymax - ymin) * 1e-4);
    unique_sorted(xs, xtol);
    unique_sorted(ys, ytol);

    auto is_uniform_axis = [](const std::vector<double>& a) -> bool {
        if (a.size() < 2) return false;
        const double step = (a.back() - a.front()) / double(a.size() - 1);
        if (!(step > 0.0)) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            const double expected = a.front() + step * double(i);
            if (std::abs(a[i] - expected) > step * 0.05) return false;
        }
        return true;
    };

    Grid2D g;
    // Fast exact reconstruction when STL vertices lie on a regular grid lattice
    if (xs.size() >= 2 && ys.size() >= 2 &&
        static_cast<uint64_t>(xs.size()) * static_cast<uint64_t>(ys.size()) <= 4'000'000ULL &&
        is_uniform_axis(xs) && is_uniform_axis(ys)) {
        const uint64_t cols = xs.size();
        const uint64_t rows = ys.size();
        const double dx = (xmax - xmin) / double(cols - 1);
        const double dy = (ymax - ymin) / double(rows - 1);
        g.geom = {rows, cols, xmin, xmax, ymin, ymax};
        std::vector<double> sum_z(static_cast<size_t>(rows * cols), 0.0);
        std::vector<uint32_t> cnt_z(static_cast<size_t>(rows * cols), 0u);
        for (const auto& t : tris) {
            for (const auto& [px, py, pz] : std::array<std::array<double, 3>, 3>{
                     {{t.ax, t.ay, t.az}, {t.bx, t.by, t.bz}, {t.cx, t.cy, t.cz}}}) {
                const long long ci = std::llround((px - xmin) / dx);
                const long long ri = std::llround((py - ymin) / dy);
                if (ci >= 0 && ci < static_cast<long long>(cols) &&
                    ri >= 0 && ri < static_cast<long long>(rows)) {
                    const size_t idx = static_cast<size_t>(ri) * static_cast<size_t>(cols) +
                                       static_cast<size_t>(ci);
                    sum_z[idx] += pz;
                    ++cnt_z[idx];
                }
            }
        }
        g.z.assign(static_cast<size_t>(rows * cols), kNoDataValue);
        for (size_t i = 0; i < g.z.size(); ++i) {
            if (cnt_z[i] > 0) g.z[i] = sum_z[i] / double(cnt_z[i]);
        }
    } else {
        // General unstructured mesh rasterization via 2D barycentric interpolation
        const double span_x = std::max(1e-9, xmax - xmin);
        const double span_y = std::max(1e-9, ymax - ymin);
        const double approx_n = std::sqrt(static_cast<double>(tris.size()) * 0.5) + 1.0;
        const uint64_t base_n = static_cast<uint64_t>(std::clamp<long long>(std::llround(approx_n), 4, 256));
        uint64_t cols = base_n;
        uint64_t rows = base_n;
        if (span_x > span_y) {
            rows = std::max<uint64_t>(2, static_cast<uint64_t>(std::llround(double(base_n) * span_y / span_x)));
        } else {
            cols = std::max<uint64_t>(2, static_cast<uint64_t>(std::llround(double(base_n) * span_x / span_y)));
        }
        g.geom = {rows, cols, xmin, xmax, ymin, ymax};
        g.z.assign(static_cast<size_t>(rows * cols), kNoDataValue);
        const double dx = g.geom.dx();
        const double dy = g.geom.dy();

        for (const auto& t : tris) {
            const double txmin = std::min({t.ax, t.bx, t.cx});
            const double txmax = std::max({t.ax, t.bx, t.cx});
            const double tymin = std::min({t.ay, t.by, t.cy});
            const double tymax = std::max({t.ay, t.by, t.cy});
            const uint64_t c0 = static_cast<uint64_t>(std::max<long long>(0, static_cast<long long>(std::floor((txmin - xmin) / dx))));
            const uint64_t c1 = std::min<uint64_t>(cols - 1, static_cast<uint64_t>(std::max<long long>(0, static_cast<long long>(std::ceil((txmax - xmin) / dx)))));
            const uint64_t r0 = static_cast<uint64_t>(std::max<long long>(0, static_cast<long long>(std::floor((tymin - ymin) / dy))));
            const uint64_t r1 = std::min<uint64_t>(rows - 1, static_cast<uint64_t>(std::max<long long>(0, static_cast<long long>(std::ceil((tymax - ymin) / dy)))));

            const double denom = (t.by - t.cy) * (t.ax - t.cx) + (t.cx - t.bx) * (t.ay - t.cy);
            if (std::abs(denom) <= 1e-18) continue;
            for (uint64_t r = r0; r <= r1; ++r) {
                const double py = g.geom.y_at(r);
                for (uint64_t c = c0; c <= c1; ++c) {
                    const double px = g.geom.x_at(c);
                    const double w0 = ((t.by - t.cy) * (px - t.cx) + (t.cx - t.bx) * (py - t.cy)) / denom;
                    const double w1 = ((t.cy - t.ay) * (px - t.cx) + (t.ax - t.cx) * (py - t.cy)) / denom;
                    const double w2 = 1.0 - w0 - w1;
                    if (w0 >= -1e-7 && w1 >= -1e-7 && w2 >= -1e-7) {
                        const double z = w0 * t.az + w1 * t.bz + w2 * t.cz;
                        double& cell = g.at(r, c);
                        if (core::is_nodata(cell) || z > cell) cell = z;
                    }
                }
            }
        }
    }

    g.recompute_extents();
    if (!grid_has_valid_node(g)) {
        return core::unexpected(make_error(ErrorCode::AllNoDataGrid,
                                           "STL mesh produced no valid elevation nodes"));
    }
    std::string crs_src;
    GridSidecarCrs side = probe_sidecars(path);
    if (!side.crs_wkt.empty()) {
        g.crs_wkt = side.crs_wkt;
        crs_src = side.source;
    }
    if (report) {
        report->format = GridFormat::Stl;
        report->rows = g.geom.rows;
        report->cols = g.geom.cols;
        report->nodata_nodes = g.nodata_count;
        report->has_crs = !g.crs_wkt.empty();
        report->crs_source = crs_src;
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
}

// --- Native RAW Companion Header & Reader ------------------------------------
void write_raw_companion_hdr(const Grid2D& grid, const fs::path& raw_path) {
    fs::path hdr_path = fs::path(path_str(raw_path) + ".hdr");
    std::ofstream out(hdr_path, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "NROWS " << grid.geom.rows << "\n";
    out << "NCOLS " << grid.geom.cols << "\n";
    out << "XMIN " << fmt_double(grid.geom.xmin, 17) << "\n";
    out << "XMAX " << fmt_double(grid.geom.xmax, 17) << "\n";
    out << "YMIN " << fmt_double(grid.geom.ymin, 17) << "\n";
    out << "YMAX " << fmt_double(grid.geom.ymax, 17) << "\n";
    out << "DATATYPE FLOAT64\n";
    out << "BYTEORDER I\n";
}

std::optional<GridGeometry> read_raw_companion_hdr(const fs::path& raw_path) {
    const std::array<fs::path, 2> candidates = {
        fs::path(path_str(raw_path) + ".hdr"),
        fs::path(replace_extension_ci(raw_path, "hdr")),
    };
    for (const auto& hp : candidates) {
        std::string txt;
        if (!read_text_file(hp, txt)) continue;
        std::istringstream iss(txt);
        iss.imbue(std::locale::classic());
        std::string k, v;
        uint64_t rows = 0, cols = 0;
        double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
        double xdim = 1.0, ydim = 1.0;
        bool has_xmin = false, has_xmax = false, has_ymin = false, has_ymax = false;
        while (iss >> k >> v) {
            const std::string lk = lower_ascii(k);
            if (lk == "nrows" || lk == "rows") rows = std::strtoull(v.c_str(), nullptr, 10);
            else if (lk == "ncols" || lk == "cols") cols = std::strtoull(v.c_str(), nullptr, 10);
            else if (lk == "xmin" || lk == "xllcenter") { xmin = core::c_strtod(v); has_xmin = true; }
            else if (lk == "xmax") { xmax = core::c_strtod(v); has_xmax = true; }
            else if (lk == "ymin" || lk == "yllcenter") { ymin = core::c_strtod(v); has_ymin = true; }
            else if (lk == "ymax") { ymax = core::c_strtod(v); has_ymax = true; }
            else if (lk == "xdim" || lk == "cellsize") xdim = core::c_strtod(v);
            else if (lk == "ydim") ydim = core::c_strtod(v);
        }
        if (rows > 0 && cols > 0) {
            if (!has_xmin) xmin = 0.0;
            if (!has_ymin) ymin = 0.0;
            if (!has_xmax) xmax = xmin + xdim * double(cols - 1);
            if (!has_ymax) ymax = ymin + ydim * double(rows - 1);
            return GridGeometry{rows, cols, xmin, xmax, ymin, ymax};
        }
    }
    return std::nullopt;
}

// =============================================================================
//  Format dispatch tables
// =============================================================================

struct FormatInfo {
    GridFormat format;
    const char* name;
    const char* ext;
};

constexpr std::array<FormatInfo, 20> kFormatTable{{
    {GridFormat::Auto,          "auto",           ""},
    {GridFormat::GeoTiff,       "geotiff",        "tif"},
    {GridFormat::NetCdf,        "netcdf",         "nc"},
    {GridFormat::Hdf5,          "hdf5",           "h5"},
    {GridFormat::UsgsDem,       "usgsdem",        "dem"},
    {GridFormat::EsriAscii,     "esri_ascii",     "asc"},
    {GridFormat::EsriFloat,     "esri_float",     "flt"},
    {GridFormat::EsriGrid,      "esri_grid",      "adf"},
    {GridFormat::Bil,           "bil",            "bil"},
    {GridFormat::Bip,           "bip",            "bip"},
    {GridFormat::Bsq,           "bsq",            "bsq"},
    {GridFormat::Ers,           "ers",            "ers"},
    {GridFormat::Gxf,           "gxf",            "gxf"},
    {GridFormat::ZMap,          "zmap",           "zmap"},
    {GridFormat::Vtk,           "vtk",            "vtk"},
    {GridFormat::Stl,           "stl",            "stl"},
    {GridFormat::Raw,           "raw",            "raw"},
    {GridFormat::GeosoftBinary, "geosoft_binary", "grd"},
    {GridFormat::Cps3,          "cps3",           "cps"},
    {GridFormat::SrtmHgt,       "srtm_hgt",       "hgt"},
}};

} // namespace

// =============================================================================
//  Public API
// =============================================================================

void ensure_gdal_registered() {
#if GS_IO_HAS_GDAL
    std::call_once(g_gdal_once, [] {
        CPLSetErrorHandler(silence_gdal_error_handler);
        GDALAllRegister();
    });
#endif
}

const char* grid_format_name(GridFormat format) noexcept {
    for (const auto& e : kFormatTable) {
        if (e.format == format) return e.name;
    }
    return "unknown";
}

const char* grid_format_extension(GridFormat format) noexcept {
    for (const auto& e : kFormatTable) {
        if (e.format == format) return e.ext;
    }
    return "";
}

std::optional<GridFormat> parse_grid_format(std::string_view name) noexcept {
    std::string n = lower_ascii(name);
    // strip leading dot
    while (!n.empty() && n.front() == '.') n.erase(n.begin());
    if (n.empty()) return std::nullopt;

    struct Alias { const char* alias; GridFormat fmt; };
    static constexpr Alias aliases[] = {
        {"auto", GridFormat::Auto},
        {"geotiff", GridFormat::GeoTiff}, {"tif", GridFormat::GeoTiff},
        {"tiff", GridFormat::GeoTiff}, {"gtiff", GridFormat::GeoTiff},
        {"netcdf", GridFormat::NetCdf}, {"nc", GridFormat::NetCdf},
        {"cf", GridFormat::NetCdf},
        {"hdf5", GridFormat::Hdf5}, {"hdf", GridFormat::Hdf5},
        {"h5", GridFormat::Hdf5},
        {"usgsdem", GridFormat::UsgsDem}, {"usgs_dem", GridFormat::UsgsDem},
        {"usgs dem", GridFormat::UsgsDem}, {"dem", GridFormat::UsgsDem},
        {"cded", GridFormat::UsgsDem},
        {"esri_ascii", GridFormat::EsriAscii}, {"esri ascii", GridFormat::EsriAscii},
        {"aaigrid", GridFormat::EsriAscii}, {"aai", GridFormat::EsriAscii},
        {"asc", GridFormat::EsriAscii}, {"ascii", GridFormat::EsriAscii},
        {"esri_float", GridFormat::EsriFloat}, {"esri float", GridFormat::EsriFloat},
        {"ehdr", GridFormat::EsriFloat}, {"float", GridFormat::EsriFloat},
        {"flt", GridFormat::EsriFloat},
        {"esri_grid", GridFormat::EsriGrid}, {"esri grid", GridFormat::EsriGrid},
        {"aig", GridFormat::EsriGrid}, {"adf", GridFormat::EsriGrid},
        {"arcinfo", GridFormat::EsriGrid},
        {"bil", GridFormat::Bil}, {"esri bil", GridFormat::Bil},
        {"bip", GridFormat::Bip}, {"esri bip", GridFormat::Bip},
        {"bsq", GridFormat::Bsq}, {"esri bsq", GridFormat::Bsq},
        {"envi", GridFormat::Bsq},
        {"ers", GridFormat::Ers}, {"ermapper", GridFormat::Ers},
        {"gxf", GridFormat::Gxf}, {"geosoft", GridFormat::Gxf},
        {"geosoft_binary", GridFormat::GeosoftBinary},
        {"geosoft binary", GridFormat::GeosoftBinary},
        {"geosoft_grd", GridFormat::GeosoftBinary},
        {"geosoft-grd", GridFormat::GeosoftBinary},
        {"gsgrd", GridFormat::GeosoftBinary},
        {"cps3", GridFormat::Cps3}, {"cps-3", GridFormat::Cps3},
        {"cps_3", GridFormat::Cps3}, {"cps", GridFormat::Cps3},
        {"srtm", GridFormat::SrtmHgt}, {"srtm_hgt", GridFormat::SrtmHgt},
        {"srtmhgt", GridFormat::SrtmHgt}, {"srtm-hgt", GridFormat::SrtmHgt},
        {"hgt", GridFormat::SrtmHgt},
        {"zmap", GridFormat::ZMap}, {"zmap plus", GridFormat::ZMap},
        {"vtk", GridFormat::Vtk}, {"legacy vtk", GridFormat::Vtk},
        {"stl", GridFormat::Stl},
        {"raw", GridFormat::Raw}, {"binary", GridFormat::Raw},
    };
    for (const auto& a : aliases) {
        if (n == a.alias) return a.fmt;
    }
    return std::nullopt;
}

std::optional<GridFormat> grid_format_from_path(const fs::path& path) noexcept {
    const auto u8 = path.extension().u8string();
    std::string ext(u8.begin(), u8.end());
    if (!ext.empty() && ext[0] == '.') ext.erase(ext.begin());
    if (ext.empty()) {
        // ADF coverage directory has no extension.
        std::error_code ec;
        if (fs::is_directory(path, ec)) return GridFormat::EsriGrid;
        return std::nullopt;
    }
    return parse_grid_format(ext);
}

bool grid_format_preserves_double(GridFormat format) noexcept {
    switch (format) {
        case GridFormat::GeoTiff:
        case GridFormat::NetCdf:
        case GridFormat::Hdf5:
        case GridFormat::ZMap:
        case GridFormat::Vtk:
        case GridFormat::Raw:
        case GridFormat::Cps3:
            return true;
        default:
            return false;
    }
}

bool grid_format_requires_uniform_cells(GridFormat format) noexcept {
    return format == GridFormat::EsriAscii || format == GridFormat::EsriFloat;
}

GridSidecarCrs find_sidecar_crs(const fs::path& raster_path) {
    return probe_sidecars(raster_path);
}

Result<GridFormat> detect_grid_format(const fs::path& path) {
    if (auto f = grid_format_from_path(path)) return *f;

    // Fallback: sniff magic bytes.
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "file not found", path_str(path)));
    }
    char magic[8] = {0};
    in.read(magic, 8);
    const std::streamsize got = in.gcount();
    if (got >= 4) {
        if (std::memcmp(magic, "\x89HDF", 4) == 0) return GridFormat::Hdf5;
        if (std::memcmp(magic, "CDF", 3) == 0) return GridFormat::NetCdf;
        if (magic[0] == 'I' && magic[1] == 'I' && magic[2] == 42) return GridFormat::GeoTiff;
        if (magic[0] == 'M' && magic[1] == 'M' && magic[3] == 42) return GridFormat::GeoTiff;
        if (got >= 6 && std::memcmp(magic, "FSASCI", 6) == 0) return GridFormat::Cps3;
        if (std::memcmp(magic, "DSAA", 4) == 0 || std::memcmp(magic, "DSBB", 4) == 0 ||
            std::memcmp(magic, "DSRB", 4) == 0) {
            return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                               "Surfer GRD is handled by the surfer_grd codec",
                                               path_str(path)));
        }
        if (looks_like_geosoft_binary(path)) return GridFormat::GeosoftBinary;
    }
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                       "cannot determine grid format",
                                       path_str(path)));
}

// =============================================================================
//  Load
// =============================================================================

namespace {

Result<Grid2D> load_gdal(const fs::path& path, GridFormat format, JobContext& job,
                         GridCodecReport* report) {
    // Native readers for formats without GDAL drivers or with specialized semantics.
    if (format == GridFormat::GeosoftBinary) return read_geosoft_binary(path, job, report);
    if (format == GridFormat::Cps3)          return read_cps3(path, job, report);
    if (format == GridFormat::SrtmHgt)       return read_srtm_hgt(path, job, report);
    if (format == GridFormat::Vtk)           return read_vtk(path, job, report);
    if (format == GridFormat::Stl)           return read_stl(path, job, report);
    if (format == GridFormat::Raw) {
        if (auto geom = read_raw_companion_hdr(path)) {
            return load_raw_grid(path, *geom, job, report);
        }
        std::error_code ec;
        const uint64_t fsize = fs::file_size(path, ec);
        if (!ec && fsize >= 8u && (fsize % 8u) == 0) {
            const uint64_t n = fsize / 8u;
            const uint64_t side = static_cast<uint64_t>(std::llround(std::sqrt(static_cast<double>(n))));
            if (side > 0 && side * side == n) {
                GridGeometry geom{side, side, 0.0, double(side - 1), 0.0, double(side - 1)};
                return load_raw_grid(path, geom, job, report);
            }
        }
        return core::unexpected(make_error(
            ErrorCode::InvalidArgument,
            "RAW grid requires a companion .hdr file or explicit geometry via load_raw_grid()",
            path_str(path)));
    }

    (void)job;
    std::string p = path_str(path);

    // For ADF coverage directories, pass the directory itself.
    if (format == GridFormat::EsriGrid) {
        std::error_code ec;
        if (fs::is_regular_file(path, ec) && ends_with_ci(p, ".adf")) {
            // Point at the coverage directory.
            fs::path cover = path.parent_path();
            if (!cover.empty()) p = path_str(cover);
        }
    }

#if GS_IO_HAS_GDAL
    ensure_gdal_registered();
    DatasetCloser dc;
    if (format == GridFormat::Hdf5) {
        dc.ds = GDALOpenEx(p.c_str(), GDAL_OF_RASTER | GDAL_OF_VERBOSE_ERROR,
                           nullptr, nullptr, nullptr);
    } else {
        const char* allowed[] = {driver_name_for(format), nullptr};
        const char** papsz = allowed[0] ? allowed : nullptr;
        dc.ds = GDALOpenEx(p.c_str(), GDAL_OF_RASTER | GDAL_OF_VERBOSE_ERROR,
                           papsz, nullptr, nullptr);
        if (!dc.ds && papsz) {
            dc.ds = GDALOpenEx(p.c_str(), GDAL_OF_RASTER | GDAL_OF_VERBOSE_ERROR,
                               nullptr, nullptr, nullptr);
        }
    }

    // If GDAL opened a multi-subdataset container (e.g. HDF5 / NetCDF) with 0
    // direct raster bands, query SUBDATASETS and open the first raster subdataset.
    if (dc.ds && GDALGetRasterCount(dc.ds) == 0) {
        CSLConstList subdatasets = GDALGetMetadata(dc.ds, "SUBDATASETS");
        std::string first_sub;
        std::string preferred_sub;
        if (subdatasets) {
            for (int i = 0; subdatasets[i] != nullptr; ++i) {
                std::string_view entry(subdatasets[i]);
                const size_t eq = entry.find('=');
                if (eq == std::string_view::npos) continue;
                const std::string_view key = entry.substr(0, eq);
                if (!ends_with_ci(key, "_NAME")) continue;
                const std::string val(entry.substr(eq + 1));
                if (first_sub.empty()) first_sub = val;
                if (preferred_sub.empty() &&
                    (ends_with_ci(val, "//z") || ends_with_ci(val, "/z") || ends_with_ci(val, ":z"))) {
                    preferred_sub = val;
                }
            }
        }
        const std::string chosen_sub = !preferred_sub.empty() ? preferred_sub : first_sub;
        if (!chosen_sub.empty()) {
            GDALDatasetH sub_ds = GDALOpenEx(chosen_sub.c_str(),
                                             GDAL_OF_RASTER | GDAL_OF_VERBOSE_ERROR,
                                             nullptr, nullptr, nullptr);
            if (sub_ds) {
                GDALClose(dc.ds);
                dc.ds = sub_ds;
            }
        }
    }

    // GW-ADAPT: a USGS DEM written by write_usgs_dem (name field
    // "GriddingStudio") keeps the grid's own origin, which need not lie on the
    // spacing lattice. GDAL's USGSDEM driver snaps the extent to that lattice:
    // GDAL 3.8 returns an extra row/column with shifted values, GDAL 3.12 only
    // nodata. Such files are read by the native reader below (exact round
    // trip); GDAL still supplies the CRS and is the fallback if that fails.
    const bool gs_written_dem = format == GridFormat::UsgsDem && [&] {
        std::ifstream f(path, std::ios::binary);
        char name[14] = {};
        return f.read(name, sizeof(name)) && std::memcmp(name, "GriddingStudio", sizeof(name)) == 0;
    }();
    const auto gdal_crs = [&]() -> std::string {
        if (!dc.ds) return {};
        const char* ref = GDALGetProjectionRef(dc.ds);
        return (ref && ref[0] != '\0') ? proj_wkt2_from_wkt(ref) : std::string{};
    };
    if (dc.ds && !gs_written_dem) {
        std::string crs_source;
        auto g = read_gdal_dataset(dc.ds, job, &crs_source);
        if (g.has_value()) {
            // Sidecar CRS propagation when the raster had no embedded CRS.
            if (g->crs_wkt.empty()) {
                GridSidecarCrs side = probe_sidecars(path);
                if (!side.crs_wkt.empty()) {
                    g->crs_wkt = side.crs_wkt;
                    crs_source = side.source;
                }
            }

            if (report) {
                report->format = format;
                report->rows = g->geom.rows;
                report->cols = g->geom.cols;
                report->nodata_nodes = g->nodata_count;
                report->has_crs = !g->crs_wkt.empty();
                report->crs_source = crs_source;
            }
            return g;
        }
        if (format != GridFormat::EsriGrid && format != GridFormat::Gxf &&
            format != GridFormat::UsgsDem) {
            return g;
        }
    }
#endif  // GS_IO_HAS_GDAL

    // Native fallback readers for ADF coverage directories, GXF, and USGS DEM
    if (format == GridFormat::EsriGrid) {
        const fs::path cdir = fs::is_directory(path) ? path : path.parent_path();
        std::ifstream fhdr(cdir / "hdr.adf", std::ios::binary);
        std::ifstream fbnd(cdir / "dblbnd.adf", std::ios::binary);
        std::ifstream fdat(cdir / "w001001.adf", std::ios::binary);
        std::ifstream fidx(cdir / "w001001x.adf", std::ios::binary);
        if (fhdr && fbnd && fdat) {
            std::vector<uint8_t> hdr(308, 0), bnd(32, 0);
            fhdr.read(reinterpret_cast<char*>(hdr.data()), 308);
            fbnd.read(reinterpret_cast<char*>(bnd.data()), 32);
            auto rd_be32 = [](const uint8_t* q) -> uint32_t {
                return (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) |
                       (uint32_t(q[2]) << 8) | uint32_t(q[3]);
            };
            auto rd_be64 = [](const uint8_t* q) -> double {
                uint64_t bits = 0;
                for (int k = 0; k < 8; ++k) bits = (bits << 8) | uint64_t(q[k]);
                double d = 0.0;
                std::memcpy(&d, &bits, 8);
                return d;
            };
            const uint32_t blocks_x = std::max(1u, rd_be32(hdr.data() + 288));
            const uint32_t blocks_y = std::max(1u, rd_be32(hdr.data() + 292));
            const uint32_t bx = rd_be32(hdr.data() + 296);
            const uint32_t by = rd_be32(hdr.data() + 304);
            const double dx = rd_be64(hdr.data() + 256);
            const double dy = rd_be64(hdr.data() + 264);
            const double llx = rd_be64(bnd.data() + 0);
            const double lly = rd_be64(bnd.data() + 8);
            const double urx = rd_be64(bnd.data() + 16);
            const double ury = rd_be64(bnd.data() + 24);
            const uint64_t cols = (dx > 0.0)
                ? static_cast<uint64_t>(std::llround((urx - llx) / dx))
                : static_cast<uint64_t>(bx) * blocks_x;
            const uint64_t rows = (dy > 0.0)
                ? static_cast<uint64_t>(std::llround((ury - lly) / dy))
                : static_cast<uint64_t>(by) * blocks_y;
            if (cols > 0 && rows > 0 && bx > 0 && by > 0) {
                Grid2D g;
                g.geom = {rows, cols, llx + 0.5 * dx, urx - 0.5 * dx, lly + 0.5 * dy, ury - 0.5 * dy};
                g.z.assign(static_cast<size_t>(rows) * static_cast<size_t>(cols), kNoDataValue);
                const uint64_t tile_stride = 2ULL + static_cast<uint64_t>(bx) * by * 4ULL;
                for (uint64_t ty = 0; ty < blocks_y; ++ty) {
                    for (uint64_t tx = 0; tx < blocks_x; ++tx) {
                        uint64_t byte_off = 100ULL + (ty * blocks_x + tx) * tile_stride;
                        if (fidx) {
                            fidx.seekg(static_cast<std::streamoff>(100ULL + (ty * blocks_x + tx) * 8ULL),
                                       std::ios::beg);
                            uint8_t ib[8]{};
                            if (fidx.read(reinterpret_cast<char*>(ib), 8)) {
                                byte_off = static_cast<uint64_t>(rd_be32(ib)) * 2ULL;
                            }
                        }
                        fdat.seekg(static_cast<std::streamoff>(byte_off + 2ULL), std::ios::beg);
                        for (uint64_t ly = 0; ly < by; ++ly) {
                            const uint64_t gr = ty * by + ly;
                            for (uint64_t lx = 0; lx < bx; ++lx) {
                                uint8_t fb[4]{};
                                fdat.read(reinterpret_cast<char*>(fb), 4);
                                const uint64_t c = tx * bx + lx;
                                if (gr < rows && c < cols) {
                                    uint32_t bits = rd_be32(fb);
                                    float fv = 0.0f;
                                    std::memcpy(&fv, &bits, 4);
                                    const uint64_t dst_r = rows - 1ULL - gr;
                                    g.at(dst_r, c) = (std::fabs(fv) > 1e37f || !std::isfinite(fv))
                                                         ? kNoDataValue
                                                         : static_cast<double>(fv);
                                }
                            }
                        }
                    }
                }
                g.recompute_extents();
                std::string prj_txt;
                if (read_text_file(cdir / "prj.adf", prj_txt)) {
                    g.crs_wkt = proj_wkt2_from_wkt(prj_txt);
                }
                if (report) {
                    report->format = format;
                    report->rows = g.geom.rows;
                    report->cols = g.geom.cols;
                    report->nodata_nodes = g.nodata_count;
                    report->has_crs = !g.crs_wkt.empty();
                }
                return g;
            }
        }
    } else if (format == GridFormat::Gxf) {
        std::string txt;
        if (read_text_file(path, txt)) {
            std::istringstream iss(txt);
            std::string line, tag;
            uint64_t rows = 0, cols = 0;
            double x0 = 0.0, y0 = 0.0, dx = 1.0, dy = 1.0, dummy = -1e12;
            std::vector<double> vals;
            bool in_grid = false;
            while (std::getline(iss, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.empty()) continue;
                if (line[0] == '#') {
                    tag = lower_ascii(line);
                    if (tag.rfind("#grid", 0) == 0) in_grid = true;
                    continue;
                }
                if (in_grid) {
                    std::istringstream ls(line);
                    ls.imbue(std::locale::classic());
                    double v = 0.0;
                    while (ls >> v) vals.push_back(v);
                } else if (tag.rfind("#poin", 0) == 0) cols = std::strtoull(line.c_str(), nullptr, 10);
                else if (tag.rfind("#rows", 0) == 0) rows = std::strtoull(line.c_str(), nullptr, 10);
                else if (tag.rfind("#xori", 0) == 0) x0 = core::c_strtod(line);
                else if (tag.rfind("#yori", 0) == 0) y0 = core::c_strtod(line);
                else if (tag.rfind("#ptse", 0) == 0) dx = core::c_strtod(line);
                else if (tag.rfind("#rwse", 0) == 0) dy = core::c_strtod(line);
                else if (tag.rfind("#dumm", 0) == 0) dummy = core::c_strtod(line);
            }
            // rows*cols must not overflow (a 2^32 x 2^32 header used to wrap
            // to 0 and pass the size check) and must be backed by parsed values.
            GridGeometry gxf_geom{rows, cols, x0, x0 + dx * double(cols > 0 ? cols - 1 : 0),
                                  y0, y0 + dy * double(rows > 0 ? rows - 1 : 0)};
            const auto gxf_nodes = gxf_geom.checked_node_count();
            if (rows > 0 && cols > 0 &&
                (!gxf_nodes || !detail::plausible_count(*gxf_nodes, 1, vals.size()))) {
                return core::unexpected(make_error(ErrorCode::ParseError,
                                                   "GXF #ROWS x #POINTS exceeds the grid values present",
                                                   path_str(path)));
            }
            if (rows > 0 && cols > 0 &&
                (!std::isfinite(dx) || !std::isfinite(dy) || !gxf_geom.is_valid())) {
                return core::unexpected(make_error(ErrorCode::ParseError,
                                                   "invalid GXF grid geometry (origin/spacing)",
                                                   path_str(path)));
            }
            if (rows > 0 && cols > 0 && gxf_nodes && vals.size() >= *gxf_nodes) {
                Grid2D g;
                g.geom = gxf_geom;
                g.z.resize(static_cast<size_t>(*gxf_nodes));
                for (size_t i = 0; i < g.z.size(); ++i) {
                    const double v = vals[i];
                    g.z[i] = (!std::isfinite(v) || std::fabs(v - dummy) <= std::max(1e-6, std::fabs(dummy) * 1e-6))
                                 ? kNoDataValue
                                 : v;
                }
                g.recompute_extents();
                if (g.crs_wkt.empty()) {
                    GridSidecarCrs side = probe_sidecars(path);
                    if (!side.crs_wkt.empty()) g.crs_wkt = side.crs_wkt;
                }
                if (report) {
                    report->format = format;
                    report->rows = g.geom.rows;
                    report->cols = g.geom.cols;
                    report->nodata_nodes = g.nodata_count;
                    report->has_crs = !g.crs_wkt.empty();
                }
                return g;
            }
        }
    } else if (format == GridFormat::UsgsDem) {
        std::string raw;
        if (read_text_file(path, raw) && raw.size() >= 1024) {
            const auto rd_double = [&](size_t off, size_t len) -> double {
                if (off + len > raw.size()) return 0.0;
                std::string s = raw.substr(off, len);
                for (char& ch : s) if (ch == 'D' || ch == 'd') ch = 'e';
                return core::c_strtod(s);
            };
            const auto rd_int = [&](size_t off, size_t len) -> int {
                if (off + len > raw.size()) return 0;
                // atoi semantics (leading blanks, optional sign, digits) but
                // with defined behaviour on overflow: 0.
                const char* b = raw.data() + off;
                const char* e = b + len;
                while (b < e && (*b == ' ' || *b == '\t')) ++b;
                if (b < e && *b == '+') ++b;
                int v = 0;
                const auto res = gs::core::from_chars(b, e, v);
                return res.ec == std::errc() ? v : 0;
            };
            const int planimetric_sys = rd_int(156, 6);
            const int horiz_unit = rd_int(528, 6);
            const bool is_geo = (planimetric_sys == 0 || horiz_unit == 3);
            const double coord_div = is_geo ? 3600.0 : 1.0;
            const double xmin = rd_double(546, 24) / coord_div;
            const double ymin = rd_double(570, 24) / coord_div;
            const double xmax = rd_double(642, 24) / coord_div;
            const double ymax = rd_double(618, 24) / coord_div;
            double z_res = rd_double(840, 12);
            if (!(z_res > 0.0)) z_res = 1.0;
            const int n_cols = rd_int(858, 6);
            if (n_cols > 0) {
                uint64_t n_rows = 0;
                std::vector<std::vector<double>> col_vals(static_cast<size_t>(n_cols));
                bool ok_read = true;
                size_t blk_off = 1024;
                for (int c = 0; c < n_cols; ++c) {
                    if (blk_off + 144 > raw.size()) { ok_read = false; break; }
                    const int m_pts = rd_int(blk_off + 12, 6);
                    const double zoff = rd_double(blk_off + 72, 24);
                    if (m_pts <= 0) { ok_read = false; break; }
                    // Each elevation takes a 6-char field: never allocate more
                    // points than the remaining file can hold.
                    if (!detail::plausible_count(static_cast<uint64_t>(m_pts), 6,
                                                 raw.size() - blk_off)) {
                        ok_read = false;
                        break;
                    }
                    if (n_rows == 0) n_rows = static_cast<uint64_t>(m_pts);
                    col_vals[static_cast<size_t>(c)].resize(static_cast<size_t>(m_pts), kNoDataValue);
                    int r = 0;
                    size_t pos_in_blk = 144;
                    size_t slots = 146;
                    while (r < m_pts) {
                        if (blk_off + 1024 > raw.size() && blk_off + pos_in_blk + 6 > raw.size()) {
                            ok_read = false;
                            break;
                        }
                        size_t k = 0;
                        while (r < m_pts && k < slots) {
                            const int iv = rd_int(blk_off + pos_in_blk, 6);
                            col_vals[static_cast<size_t>(c)][static_cast<size_t>(r)] =
                                (iv <= -32767) ? kNoDataValue : (zoff + static_cast<double>(iv) * z_res);
                            pos_in_blk += 6;
                            ++r;
                            ++k;
                        }
                        blk_off += 1024;
                        pos_in_blk = 0;
                        slots = 170;
                    }
                    if (!ok_read) break;
                }
                if (ok_read && n_rows > 0) {
                    Grid2D g;
                    g.geom = {n_rows, static_cast<uint64_t>(n_cols), xmin, xmax, ymin, ymax};
                    g.z.assign(static_cast<size_t>(n_rows) * static_cast<size_t>(n_cols), kNoDataValue);
                    for (uint64_t c = 0; c < static_cast<uint64_t>(n_cols); ++c) {
                        const auto& cv = col_vals[static_cast<size_t>(c)];
                        for (uint64_t r = 0; r < n_rows && r < cv.size(); ++r) {
                            g.at(r, c) = cv[static_cast<size_t>(r)];
                        }
                    }
                    g.recompute_extents();
                    GridSidecarCrs side = probe_sidecars(path);
                    if (!side.crs_wkt.empty()) g.crs_wkt = side.crs_wkt;
#if GS_IO_HAS_GDAL
                    // GW-ADAPT: the UTM zone of the A record, as GDAL reads it.
                    if (g.crs_wkt.empty()) g.crs_wkt = gdal_crs();
#endif
                    if (report) {
                        report->format = format;
                        report->rows = g.geom.rows;
                        report->cols = g.geom.cols;
                        report->nodata_nodes = g.nodata_count;
                        report->has_crs = !g.crs_wkt.empty();
                    }
                    return g;
                }
            }
        }
#if GS_IO_HAS_GDAL
        // GW-ADAPT: native read of a Workbench-written DEM failed: use GDAL.
        if (gs_written_dem && dc.ds) return read_gdal_dataset(dc.ds, job);
#endif
    }
#if !GS_IO_HAS_GDAL
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                       "GDAL support was not compiled in", p));
#else
    return core::unexpected(make_error(ErrorCode::ParseError,
                                       "GDAL failed to open grid file", p));
#endif
}

} // namespace

// Forward-declared helper implemented after dispatch tables (needs FormatInfo).

Result<Grid2D> load_grid(const fs::path& path, JobContext& job, GridCodecReport* report) try {
    if (cancelled(job)) return core::unexpected(cancelled_error().error());
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "grid file not found", path_str(path)));
    }

    GridFormat fmt = GridFormat::Auto;
    if (auto f = grid_format_from_path(path)) {
        fmt = *f;
    } else if (auto det = detect_grid_format(path); det.has_value()) {
        fmt = *det;
    } else {
        // Unrecognised extension: sniff content via GDAL.
        std::string p = path_str(path);
#if GS_IO_HAS_GDAL
        ensure_gdal_registered();
        GDALDatasetH probe = GDALOpenEx(p.c_str(), GDAL_OF_RASTER, nullptr, nullptr, nullptr);
        if (probe) {
            std::string crs_src;
            auto g = read_gdal_dataset(probe, job, &crs_src);
            GDALClose(probe);
            if (!g) return g;
            if (g->crs_wkt.empty()) {
                GridSidecarCrs side = probe_sidecars(path);
                if (!side.crs_wkt.empty()) {
                    g->crs_wkt = side.crs_wkt;
                    crs_src = side.source;
                }
            }
            if (report) {
                report->format = GridFormat::Auto;
                report->rows = g->geom.rows;
                report->cols = g->geom.cols;
                report->nodata_nodes = g->nodata_count;
                report->has_crs = !g->crs_wkt.empty();
                report->crs_source = crs_src;
            }
            return g;
        }
#endif
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "unrecognised grid format", p));
    }

    return load_gdal(path, fmt, job, report);
} GS_IO_CATCH_ALLOC("load_grid")

Result<Grid2D> load_grid_as(const fs::path& path, GridFormat format, JobContext& job,
                            GridCodecReport* report) try {
    if (cancelled(job)) return core::unexpected(cancelled_error().error());
    if (format == GridFormat::Auto) return load_grid(path, job, report);
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "grid file not found", path_str(path)));
    }
    return load_gdal(path, format, job, report);
} GS_IO_CATCH_ALLOC("load_grid_as")

Result<Grid2D> load_raw_grid(const fs::path& path, const GridGeometry& geom,
                             JobContext& job, GridCodecReport* report) try {
    if (cancelled(job)) return core::unexpected(cancelled_error().error());
    if (geom.rows == 0 || geom.cols == 0) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "RAW grid geometry must have non-zero rows and cols"));
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::unexpected(make_error(ErrorCode::FileNotFound,
                                           "RAW grid file not found", path_str(path)));
    }
    const auto total_opt = geom.checked_node_count();
    const std::uint64_t file_bytes = detail::stream_remaining_bytes(in);
    if (!total_opt || !detail::plausible_count(*total_opt, sizeof(double), file_bytes)) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "RAW grid file shorter than rows*cols*8 bytes",
                                           path_str(path)));
    }
    const size_t total = static_cast<size_t>(*total_opt);
    std::vector<double> buf(total);
    if (!in.read(reinterpret_cast<char*>(buf.data()),
                 static_cast<std::streamsize>(total * sizeof(double)))) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "RAW grid file shorter than rows*cols*8 bytes",
                                           path_str(path)));
    }
    Grid2D g;
    g.geom = geom;
    g.z.resize(total);
    for (size_t i = 0; i < total; ++i) {
        const double v = buf[i];
        g.z[i] = (!std::isfinite(v) || core::is_nodata(v)) ? kNoDataValue : v;
    }
    g.recompute_extents();
    std::string crs_src;
    GridSidecarCrs side = probe_sidecars(path);
    if (!side.crs_wkt.empty()) {
        g.crs_wkt = side.crs_wkt;
        crs_src = side.source;
    }
    if (report) {
        report->format = GridFormat::Raw;
        report->rows = g.geom.rows;
        report->cols = g.geom.cols;
        report->nodata_nodes = g.nodata_count;
        report->has_crs = !g.crs_wkt.empty();
        report->crs_source = crs_src;
    }
    job.report_progress(1.0, "gdal_grid_load");
    return g;
} GS_IO_CATCH_ALLOC("load_raw_grid")

// =============================================================================
//  Save
// =============================================================================

Result<void> save_grid(const Grid2D& grid, const fs::path& path, GridFormat format,
                       JobContext& job, const GridSaveOptions& options,
                       GridCodecReport* report) {
    if (cancelled(job)) return cancelled_error();

    if (format == GridFormat::Auto) {
        auto f = grid_format_from_path(path);
        if (!f) {
            return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                               "cannot determine format from path",
                                               path_str(path)));
        }
        format = *f;
    }

    // Validate grid structure.
    if (!grid.has_consistent_size() || grid.geom.rows == 0 || grid.geom.cols == 0) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "grid geometry and data size mismatch"));
    }
    if (!grid_has_valid_node(grid)) {
        return core::unexpected(make_error(ErrorCode::AllNoDataGrid,
                                           "grid contains only NoData nodes"));
    }

    GridCodecReport local_report;
    local_report.format = format;
    local_report.rows = grid.geom.rows;
    local_report.cols = grid.geom.cols;
    local_report.has_crs = !grid.crs_wkt.empty();

    // Non-uniform cell warning for ASC / FLT.
    if (grid_format_requires_uniform_cells(format)) {
        const double dx = grid.geom.dx();
        const double dy = grid.geom.dy();
        const double maxd = std::max(std::abs(dx), std::abs(dy));
        const bool non_uniform =
            maxd > 0.0 && std::abs(dx - dy) / maxd > options.uniform_tolerance;
        if (non_uniform) {
            const std::string msg =
                std::string(grid_format_name(format)) +
                " export requires uniform cells; dx=" + fmt_double(dx) +
                " dy=" + fmt_double(dy) + " (dx != dy)";
            if (options.warn_non_uniform) {
                local_report.warnings.push_back({"NonUniformCells", msg});
            }
            if (options.strict_uniform) {
                if (report) *report = local_report;
                return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                                   "non-uniform grid cells", msg));
            }
        }
    }

    std::error_code ec;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
        if (ec) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "cannot create output directory",
                                               path_str(path)));
        }
    }

    // Ensure no stale .aux.xml from a previous GDAL write lingers; our own
    // sidecars are authoritative.
    remove_pam_sidecar(path, "aux.xml");

    Result<void> res = ok_result();

    switch (format) {
        case GridFormat::GeoTiff: {
            std::string opts;
            if (options.deflate_level > 0) {
                opts += "COMPRESS=DEFLATE;PREDICTOR=3;ZLEVEL=" +
                        std::to_string(options.deflate_level);
            } else {
                opts += "COMPRESS=NONE";
            }
            if (options.tiled) opts += ";TILED=YES";
            res = write_gdal_copy(grid, path, "GTiff", opts, false, options, job);
            break;
        }
        case GridFormat::NetCdf: {
            std::string opts = "FORMAT=NC4C";
            if (options.deflate_level > 0) {
                opts += ";COMPRESS=DEFLATE;ZLEVEL=" + std::to_string(options.deflate_level);
            }
            res = write_gdal_copy(grid, path, "netCDF", opts, false, options, job);
            // netCDF writer may fail with NC4C depending on build; fall back.
            if (!res) {
                res = write_gdal_copy(grid, path, "netCDF", "FORMAT=CLASSIC", false, options, job);
            }
            break;
        }
        case GridFormat::Hdf5:
            res = write_hdf5(grid, path, job);
            break;
        case GridFormat::UsgsDem:
            res = write_usgs_dem(grid, path, options, job);
            break;
        case GridFormat::EsriAscii: {
            std::string opts = "FORCE_CELLSIZE=TRUE";
            res = write_gdal_copy(grid, path, "AAIGrid", opts, false, options, job);
            break;
        }
        case GridFormat::EsriFloat: {
            std::string opts = "PIXELTYPE=FLOAT";
            res = write_gdal_copy(grid, path, "EHdr", opts, true, options, job);
            break;
        }
        case GridFormat::EsriGrid:
            res = write_adf_coverage(grid, path, options, job);
            break;
        case GridFormat::Bil:
            res = write_gdal_copy(grid, path, "EHdr", "PIXELTYPE=FLOAT", true, options, job);
            break;
        case GridFormat::Bip:
            res = write_gdal_copy(grid, path, "ENVI", "INTERLEAVE=BIP", true, options, job);
            break;
        case GridFormat::Bsq:
            res = write_gdal_copy(grid, path, "ENVI", "INTERLEAVE=BSQ", true, options, job);
            break;
        case GridFormat::Ers:
            res = write_gdal_copy(grid, path, "ERS", "", true, options, job);
            break;
        case GridFormat::Gxf:
            res = write_gxf(grid, path, options, job);
            break;
        case GridFormat::ZMap:
            res = write_gdal_copy(grid, path, "ZMap", "", false, options, job);
            break;
        case GridFormat::Vtk:
            res = write_vtk(grid, path, job);
            break;
        case GridFormat::Stl:
            res = write_stl(grid, path, job);
            break;
        case GridFormat::GeosoftBinary:
            res = write_geosoft_binary(grid, path, job);
            break;
        case GridFormat::Cps3:
            res = write_cps3(grid, path, job);
            break;
        case GridFormat::SrtmHgt:
            res = write_srtm_hgt(grid, path, job);
            break;
        case GridFormat::Raw: {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out) {
                res = core::unexpected(make_error(ErrorCode::InvalidArgument,
                                                  "cannot open RAW file for writing",
                                                  path_str(path)));
                break;
            }
            // Row-major bottom-to-top float64 little-endian.
            std::vector<double> buf(grid.z.size());
            for (size_t i = 0; i < grid.z.size(); ++i) {
                double v = grid.z[i];
                if (core::is_nodata(v) || !std::isfinite(v)) {
                    v = std::numeric_limits<double>::quiet_NaN();
                }
                buf[i] = v;
            }
            out.write(reinterpret_cast<const char*>(buf.data()),
                      static_cast<std::streamsize>(buf.size() * sizeof(double)));
            if (!out) {
                res = core::unexpected(make_error(ErrorCode::InvalidArgument,
                                                  "RAW write failed", path_str(path)));
            } else {
                write_raw_companion_hdr(grid, path);
            }
            break;
        }
        case GridFormat::Auto:
            res = core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                              "unresolved format"));
            break;
    }
    if (!res) {
        if (report) *report = local_report;
        return res;
    }

    // Propagate CRS sidecars.
    if (!grid.crs_wkt.empty()) {
        auto sr = write_crs_sidecars(grid, path, options);
        if (!sr) {
            if (report) *report = local_report;
            return sr;
        }
    }

    // For ADF, if crs is present the prj.adf is written inside the coverage
    // directory by write_adf_coverage; still write the split sidecars next to
    // the directory path as requested for consistency.

    if (report) *report = local_report;
    job.report_progress(1.0, "gdal_grid_save");
    return ok_result();
}

Result<void> save_grid(const Grid2D& grid, const fs::path& path, JobContext& job,
                       const GridSaveOptions& options, GridCodecReport* report) {
    return save_grid(grid, path, GridFormat::Auto, job, options, report);
}

}  // namespace gs::io
