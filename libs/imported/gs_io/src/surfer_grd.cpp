// =============================================================================
//  gs_io/surfer_grd.cpp — Native Surfer 6 (ASCII "DSAA" / Binary "DSBB") and
//  Surfer 7 (Binary TLV float64 + "FLTI"/"FLTA" fault traces) .GRD codec.
//  Task T-023 (WS-03, Milestone M1).
// =============================================================================

#include "surfer_grd.hpp"

#include "gs_io_internal.hpp"

#include "../../gs_crs/src/sidecars.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <system_error>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include "gs/core/charconv.hpp"

namespace gs::io {
namespace {

constexpr uint32_t kTagDSRB = 0x42525344u; // "DSRB"
constexpr uint32_t kTagGRID = 0x44495247u; // "GRID"
constexpr uint32_t kTagDATA = 0x41544144u; // "DATA"
constexpr uint32_t kTagFLTI = 0x49544C46u; // "FLTI"
constexpr uint32_t kTagFLTA = 0x41544C46u; // "FLTA"

constexpr double kSurfer6BlankTol = 1.0e+33; // float32 rounding around 1.70141e+38

template <typename T>
T read_le(const uint8_t* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

template <typename T>
void append_le(std::vector<uint8_t>& out, T v) {
    const auto old = out.size();
    out.resize(old + sizeof(T));
    std::memcpy(out.data() + old, &v, sizeof(T));
}

bool is_blank_f64(double v, double file_blank) noexcept {
    if (!std::isfinite(v)) return true;
    if (v == file_blank) return true;
    if (std::isfinite(file_blank) && file_blank != 0.0) {
        if (std::abs(v - file_blank) <= std::abs(file_blank) * 1.0e-6) return true;
    }
    return false;
}

bool is_blank_f32(float v) noexcept {
    if (!std::isfinite(v)) return true;
    return std::abs(static_cast<double>(v) - static_cast<double>(kSurfer6BlankF32)) <= kSurfer6BlankTol;
}

std::filesystem::path utf8_path(std::string_view p) {
    return std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(p.data()), p.size()));
}

void load_surfer_sidecar_crs(const std::filesystem::path& grd_path, core::Grid2D& grid) {
    if (!grid.crs_wkt.empty()) return;
    std::filesystem::path p_full_gsr2 = grd_path;
    p_full_gsr2 += ".gsr2";
    std::filesystem::path p_stem_gsr2 = grd_path;
    p_stem_gsr2.replace_extension(".gsr2");
    std::filesystem::path p_prj = grd_path;
    p_prj.replace_extension(".prj");
    std::filesystem::path p_aux = grd_path;
    p_aux += ".aux.xml";

    const std::array<std::filesystem::path, 4> candidates = {
        p_full_gsr2, p_stem_gsr2, p_prj, p_aux
    };
    for (const auto& cand : candidates) {
        std::error_code ec;
        if (!std::filesystem::exists(cand, ec)) continue;
        auto sc = crs::read_sidecar(cand);
        if (sc && !sc->crs_wkt2.empty()) {
            grid.crs_wkt = sc->crs_wkt2;
            return;
        }
    }
}

core::Result<void> write_surfer_sidecar_crs(const core::Grid2D& grid,
                                            const std::filesystem::path& grd_path,
                                            const SurferGrdSaveOptions& options) {
    if (grid.crs_wkt.empty()) return core::ok_result();
    if (!options.write_gsr2 && !options.write_prj && !options.write_aux_xml) {
        return core::ok_result();
    }
    auto sc = crs::parse_wkt(grid.crs_wkt);
    if (!sc) return core::ok_result();

    if (options.write_gsr2) {
        std::filesystem::path p_gsr2 = grd_path;
        p_gsr2.replace_extension(".gsr2");
        if (auto r = crs::write_sidecar(p_gsr2, *sc); !r) return r;
    }
    if (options.write_prj) {
        std::filesystem::path p_prj = grd_path;
        p_prj.replace_extension(".prj");
        auto r = crs::write_sidecar(p_prj, *sc);
        if (!r && r.error().code != core::ErrorCode::UnsupportedFormat) return r;
    }
    if (options.write_aux_xml) {
        std::filesystem::path p_aux = grd_path;
        p_aux += ".aux.xml";
        if (auto r = crs::write_sidecar(p_aux, *sc); !r) return r;
    }
    return core::ok_result();
}

core::Result<std::vector<uint8_t>> read_file_bytes(std::string_view path) {
    std::ifstream ifs(utf8_path(path), std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::make_error(core::ErrorCode::FileNotFound,
                                "Unable to open GRD file for reading", std::string(path));
    }
    const auto sz = ifs.tellg();
    if (sz < 0) {
        return core::make_error(core::ErrorCode::ParseError, "Failed to determine file size", std::string(path));
    }
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    if (sz > 0 && !ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
        return core::make_error(core::ErrorCode::ParseError, "Failed reading GRD file bytes", std::string(path));
    }
    return buf;
}

struct AsciiScanner {
    const char* cur;
    const char* end;

    void skip_ws() noexcept {
        while (cur < end && (*cur == ' ' || *cur == '\t' || *cur == '\r' || *cur == '\n')) ++cur;
    }

    bool next_token(std::string_view& tok) noexcept {
        skip_ws();
        if (cur >= end) return false;
        const char* start = cur;
        while (cur < end && !(*cur == ' ' || *cur == '\t' || *cur == '\r' || *cur == '\n')) ++cur;
        tok = std::string_view(start, static_cast<size_t>(cur - start));
        return true;
    }

    bool next_int(int64_t& out) noexcept {
        std::string_view tok;
        if (!next_token(tok)) return false;
        const auto res = gs::core::from_chars(tok.data(), tok.data() + tok.size(), out);
        return res.ec == std::errc{} && res.ptr == tok.data() + tok.size();
    }

    bool next_double(double& out) noexcept {
        std::string_view tok;
        if (!next_token(tok)) return false;
        const auto res = gs::core::from_chars(tok.data(), tok.data() + tok.size(), out);
        return res.ec == std::errc{} && res.ptr == tok.data() + tok.size();
    }
};

std::string format_double_c(double v) {
    std::array<char, 64> buf{};
    auto res = std::to_chars(buf.data(), buf.data() + buf.size(), v, std::chars_format::general, 17);
    if (res.ec != std::errc{}) return "0";
    return std::string(buf.data(), static_cast<size_t>(res.ptr - buf.data()));
}

core::Result<void> validate_grid_for_save(const core::Grid2D& grid, SurferGrdFormat fmt) {
    if (!grid.geom.is_valid() || !grid.has_consistent_size()) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Grid geometry or Z array size is invalid");
    }
    if (fmt == SurferGrdFormat::Surfer6Ascii || fmt == SurferGrdFormat::Surfer6Binary) {
        if (grid.geom.cols > 32767 || grid.geom.rows > 32767) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Surfer 6 GRD dimensions cannot exceed 32767");
        }
    } else {
        if (grid.geom.cols > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) ||
            grid.geom.rows > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Surfer 7 GRD dimensions cannot exceed INT32_MAX");
        }
    }
    bool any_valid = false;
    for (double v : grid.z) {
        if (!core::is_nodata(v) && std::isfinite(v)) {
            any_valid = true;
            break;
        }
    }
    if (!any_valid) {
        return core::make_error(core::ErrorCode::AllNoDataGrid,
                                "Cannot save a grid whose nodes are all NoData");
    }
    return core::ok_result();
}

void compute_finite_extents(const core::Grid2D& grid, double& out_zmin, double& out_zmax) noexcept {
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    for (double v : grid.z) {
        if (!core::is_nodata(v) && std::isfinite(v)) {
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
    }
    if (std::isfinite(lo) && std::isfinite(hi)) {
        out_zmin = lo;
        out_zmax = hi;
    } else {
        out_zmin = 0.0;
        out_zmax = 0.0;
    }
}

// Final structural validation shared by every parser: the geometry must be
// valid (rows/cols > 0, finite ordered extents) and z must hold exactly
// rows*cols nodes, so Grid2D::at() (unchecked) can never read out of bounds.
core::Result<core::Grid2D> finalize_loaded_grid(core::Grid2D&& g, core::JobContext& job,
                                                const char* stage) {
    if (!g.geom.is_valid()) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid grid geometry in GRD file", stage);
    }
    // GridGeometry::is_valid() only orders the extents; Surfer 6 headers are
    // free-form numbers ("inf", "-inf", 1e999) and +/-inf passes xmax >= xmin.
    // Infinite extents give an infinite / NaN node spacing downstream.
    if (!std::isfinite(g.geom.xmin) || !std::isfinite(g.geom.xmax) ||
        !std::isfinite(g.geom.ymin) || !std::isfinite(g.geom.ymax)) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Non-finite grid extents in GRD file", stage);
    }
    if (!g.has_consistent_size()) {
        return core::make_error(core::ErrorCode::ParseError,
                                "GRD node count does not match the grid dimensions", stage);
    }
    g.recompute_extents();
    if (g.nodata_count == g.geom.node_count()) {
        return core::make_error(core::ErrorCode::AllNoDataGrid, "Loaded grid contains only NoData");
    }
    job.report_progress(1.0, stage);
    return std::move(g);
}

core::Result<core::Grid2D> parse_s6_ascii(std::span<const uint8_t> bytes, core::JobContext& job) {
    AsciiScanner sc{reinterpret_cast<const char*>(bytes.data()),
                    reinterpret_cast<const char*>(bytes.data() + bytes.size())};
    std::string_view magic;
    if (!sc.next_token(magic) || magic != "DSAA") {
        return core::make_error(core::ErrorCode::ParseError, "Invalid Surfer 6 ASCII header");
    }
    int64_t nx = 0, ny = 0;
    double xmin = 0, xmax = 0, ymin = 0, ymax = 0, zmin = 0, zmax = 0;
    if (!sc.next_int(nx) || !sc.next_int(ny) ||
        !sc.next_double(xmin) || !sc.next_double(xmax) ||
        !sc.next_double(ymin) || !sc.next_double(ymax) ||
        !sc.next_double(zmin) || !sc.next_double(zmax)) {
        return core::make_error(core::ErrorCode::ParseError, "Truncated Surfer 6 ASCII header");
    }
    if (nx <= 0 || ny <= 0 || xmax < xmin || ymax < ymin) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid Surfer 6 ASCII geometry");
    }
    core::Grid2D g;
    g.geom.cols = static_cast<uint64_t>(nx);
    g.geom.rows = static_cast<uint64_t>(ny);
    g.geom.xmin = xmin;
    g.geom.xmax = xmax;
    g.geom.ymin = ymin;
    g.geom.ymax = ymax;
    const auto count_opt = g.geom.checked_node_count();
    if (!count_opt) {
        return core::make_error(core::ErrorCode::OutOfMemory, "Grid node count overflow");
    }
    // Every node needs at least one character plus a separator (the last one
    // may omit it): reject header counts the remaining text cannot back
    // before allocating rows*cols doubles.
    const auto remaining = static_cast<uint64_t>(sc.end - sc.cur);
    if (!detail::plausible_count(*count_opt, 2, remaining + 1)) {
        return core::make_error(core::ErrorCode::ParseError,
                                "Surfer 6 ASCII header declares more nodes than the file contains");
    }
    g.z.resize(static_cast<size_t>(*count_opt));
    for (uint64_t r = 0; r < g.geom.rows; ++r) {
        if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        for (uint64_t c = 0; c < g.geom.cols; ++c) {
            double v = 0.0;
            if (!sc.next_double(v)) {
                return core::make_error(core::ErrorCode::ParseError, "Unexpected EOF in Surfer 6 ASCII data");
            }
            g.at(r, c) = is_blank_f64(v, core::kNoDataValue) ? core::kNoDataValue : v;
        }
        if ((r & 63u) == 0) job.report_progress(double(r) / double(g.geom.rows), "parse_s6_ascii");
    }
    return finalize_loaded_grid(std::move(g), job, "parse_s6_ascii");
}

core::Result<core::Grid2D> parse_s6_binary(std::span<const uint8_t> bytes, core::JobContext& job) {
    if (bytes.size() < 56) {
        return core::make_error(core::ErrorCode::ParseError, "Truncated Surfer 6 binary header");
    }
    const int16_t nx = read_le<int16_t>(bytes.data() + 4);
    const int16_t ny = read_le<int16_t>(bytes.data() + 6);
    const double xmin = read_le<double>(bytes.data() + 8);
    const double xmax = read_le<double>(bytes.data() + 16);
    const double ymin = read_le<double>(bytes.data() + 24);
    const double ymax = read_le<double>(bytes.data() + 32);
    if (nx <= 0 || ny <= 0 || xmax < xmin || ymax < ymin) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid Surfer 6 binary geometry");
    }
    const uint64_t n = static_cast<uint64_t>(nx) * static_cast<uint64_t>(ny);
    if (bytes.size() < 56 + n * sizeof(float)) {
        return core::make_error(core::ErrorCode::ParseError, "Truncated Surfer 6 binary DATA");
    }
    core::Grid2D g;
    g.geom.cols = static_cast<uint64_t>(nx);
    g.geom.rows = static_cast<uint64_t>(ny);
    g.geom.xmin = xmin;
    g.geom.xmax = xmax;
    g.geom.ymin = ymin;
    g.geom.ymax = ymax;
    g.z.resize(static_cast<size_t>(n));

    const uint8_t* p = bytes.data() + 56;
    for (uint64_t i = 0; i < n; ++i) {
        if ((i & 65535u) == 0 && job.is_cancelled()) {
            return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        }
        const float f = read_le<float>(p + i * sizeof(float));
        g.z[static_cast<size_t>(i)] = is_blank_f32(f) ? core::kNoDataValue : static_cast<double>(f);
    }
    return finalize_loaded_grid(std::move(g), job, "parse_s6_binary");
}

core::Result<core::Grid2D> parse_s7_binary(std::span<const uint8_t> bytes, core::JobContext& job) {
    size_t pos = 0;
    bool has_dsrb = false, has_grid = false, has_data = false;
    bool has_flti = false, has_flta = false;
    int32_t flt_traces = 0, flt_verts = 0;
    double file_blank = core::kNoDataValue;

    core::Grid2D g;
    std::vector<uint8_t> flta_payload;

    while (pos + 8 <= bytes.size()) {
        if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        const uint32_t tag = read_le<uint32_t>(bytes.data() + pos);
        const uint32_t sz = read_le<uint32_t>(bytes.data() + pos + 4);
        pos += 8;
        if (pos + sz > bytes.size()) {
            return core::make_error(core::ErrorCode::ParseError, "Surfer 7 section exceeds buffer");
        }
        const uint8_t* payload = bytes.data() + pos;
        pos += sz;

        if (tag == kTagDSRB) {
            if (has_dsrb) return core::make_error(core::ErrorCode::ParseError, "Duplicate Surfer 7 DSRB section");
            if (sz < 4) return core::make_error(core::ErrorCode::ParseError, "Invalid DSRB section");
            const int32_t ver = read_le<int32_t>(payload);
            if (ver != 1 && ver != 2) {
                return core::make_error(core::ErrorCode::UnsupportedFormat, "Unsupported Surfer 7 version");
            }
            has_dsrb = true;
        } else if (tag == kTagGRID) {
            // A second GRID (e.g. after DATA) would change rows/cols without
            // resizing z, leaving a grid whose dimensions exceed its buffer.
            if (has_grid) return core::make_error(core::ErrorCode::ParseError, "Duplicate Surfer 7 GRID section");
            if (sz < 72) return core::make_error(core::ErrorCode::ParseError, "Invalid GRID section");
            const int32_t nrow = read_le<int32_t>(payload + 0);
            const int32_t ncol = read_le<int32_t>(payload + 4);
            const double xll = read_le<double>(payload + 8);
            const double yll = read_le<double>(payload + 16);
            const double dx = read_le<double>(payload + 24);
            const double dy = read_le<double>(payload + 32);
            const double rotation = read_le<double>(payload + 56);
            file_blank = read_le<double>(payload + 64);
            if (nrow <= 0 || ncol <= 0 || !std::isfinite(xll) || !std::isfinite(yll) ||
                !std::isfinite(dx) || !std::isfinite(dy) || dx < 0.0 || dy < 0.0) {
                return core::make_error(core::ErrorCode::ParseError, "Invalid Surfer 7 GRID geometry");
            }
            if (rotation != 0.0) {
                return core::make_error(core::ErrorCode::UnsupportedFormat, "Rotated Surfer 7 grids are unsupported");
            }
            g.geom.rows = static_cast<uint64_t>(nrow);
            g.geom.cols = static_cast<uint64_t>(ncol);
            g.geom.xmin = xll;
            g.geom.ymin = yll;
            g.geom.xmax = xll + dx * double(ncol > 1 ? ncol - 1 : 0);
            g.geom.ymax = yll + dy * double(nrow > 1 ? nrow - 1 : 0);
            if (!g.geom.is_valid()) {
                return core::make_error(core::ErrorCode::ParseError, "Invalid Surfer 7 GRID geometry");
            }
            has_grid = true;
        } else if (tag == kTagDATA) {
            if (!has_grid) return core::make_error(core::ErrorCode::ParseError, "DATA section before GRID");
            if (has_data) return core::make_error(core::ErrorCode::ParseError, "Duplicate Surfer 7 DATA section");
            const auto n_opt = g.geom.checked_node_count();
            if (!n_opt || sz != (*n_opt) * sizeof(double)) {
                return core::make_error(core::ErrorCode::ParseError, "Surfer 7 DATA size mismatch");
            }
            g.z.resize(static_cast<size_t>(*n_opt));
            for (uint64_t i = 0; i < *n_opt; ++i) {
                const double v = read_le<double>(payload + i * sizeof(double));
                g.z[static_cast<size_t>(i)] = is_blank_f64(v, file_blank) ? core::kNoDataValue : v;
            }
            has_data = true;
        } else if (tag == kTagFLTI) {
            // Golden Software's Surfer 7 spec defines the Fault Info section as
            // two int32 values (nTraces, nVertices) = 8 bytes. Our writer emits
            // 16 bytes (two extra int32s); only the first 8 are read, so both
            // layouts are accepted (inspect_surfer_grd already accepted 8).
            if (has_flti) return core::make_error(core::ErrorCode::ParseError, "Duplicate Surfer 7 FLTI section");
            if (sz < 8) return core::make_error(core::ErrorCode::ParseError, "Invalid FLTI section");
            flt_traces = read_le<int32_t>(payload + 0);
            flt_verts = read_le<int32_t>(payload + 4);
            if (flt_traces < 0 || flt_verts < 0) {
                return core::make_error(core::ErrorCode::ParseError, "Negative FLTI counts");
            }
            has_flti = true;
        } else if (tag == kTagFLTA) {
            if (has_flta) return core::make_error(core::ErrorCode::ParseError, "Duplicate Surfer 7 FLTA section");
            flta_payload.assign(payload, payload + sz);
            has_flta = true;
        }
    }

    if (!has_dsrb || !has_grid || !has_data) {
        return core::make_error(core::ErrorCode::ParseError, "Missing required Surfer 7 sections (DSRB/GRID/DATA)");
    }

    if (has_flti && flt_traces > 0) {
        const uint64_t desc_bytes_u64 = static_cast<uint64_t>(flt_traces) * 8ULL;
        const uint64_t vert_bytes_u64 = static_cast<uint64_t>(flt_verts) * 16ULL;
        if (desc_bytes_u64 > flta_payload.size() ||
            vert_bytes_u64 > flta_payload.size() - desc_bytes_u64) {
            return core::make_error(core::ErrorCode::ParseError, "Truncated FLTA fault section");
        }
        const uint8_t* desc_ptr = flta_payload.data();
        const uint8_t* vert_ptr = flta_payload.data() + static_cast<size_t>(desc_bytes_u64);
        g.faults.reserve(static_cast<size_t>(flt_traces));
        for (int32_t t = 0; t < flt_traces; ++t) {
            const int32_t i_first = read_le<int32_t>(desc_ptr + size_t(t) * 8u);
            const int32_t n_pts = read_le<int32_t>(desc_ptr + size_t(t) * 8u + 4u);
            if (n_pts < 0 || i_first < 0 ||
                static_cast<int64_t>(i_first) + static_cast<int64_t>(n_pts) >
                    static_cast<int64_t>(flt_verts)) {
                return core::make_error(core::ErrorCode::ParseError, "Invalid FLTA trace index range");
            }
            core::FaultTrace tr;
            tr.vertices.reserve(static_cast<size_t>(n_pts));
            for (int32_t k = 0; k < n_pts; ++k) {
                const size_t off = static_cast<size_t>(i_first + k) * 16u;
                tr.vertices.push_back(core::Point2D{read_le<double>(vert_ptr + off),
                                                    read_le<double>(vert_ptr + off + 8u)});
            }
            if (tr.vertices.size() > 2) {
                const auto& a = tr.vertices.front();
                const auto& b = tr.vertices.back();
                tr.closed = (a.x == b.x && a.y == b.y);
            }
            g.faults.push_back(std::move(tr));
        }
    }

    return finalize_loaded_grid(std::move(g), job, "parse_s7_binary");
}

} // namespace

std::optional<SurferGrdKind> detect_surfer_grd(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() < 4) return std::nullopt;
    if (std::memcmp(bytes.data(), "DSAA", 4) == 0) return SurferGrdKind::Surfer6Ascii;
    if (std::memcmp(bytes.data(), "DSBB", 4) == 0) return SurferGrdKind::Surfer6Binary;
    if (read_le<uint32_t>(bytes.data()) == kTagDSRB) return SurferGrdKind::Surfer7Binary;
    return std::nullopt;
}

core::Result<SurferGrdInfo> inspect_surfer_grd(std::string_view path, core::JobContext& job) try {
    if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
    std::ifstream ifs(utf8_path(path), std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::make_error(core::ErrorCode::FileNotFound,
                                "Unable to open GRD file for inspection", std::string(path));
    }
    const std::streamoff raw_sz = ifs.tellg();
    if (raw_sz < 4) {
        return core::make_error(core::ErrorCode::UnsupportedFormat, "Unrecognized GRD signature");
    }
    const uint64_t file_size = static_cast<uint64_t>(raw_sz);
    ifs.seekg(0, std::ios::beg);

    std::array<uint8_t, 4> magic{};
    if (!ifs.read(reinterpret_cast<char*>(magic.data()), 4)) {
        return core::make_error(core::ErrorCode::ParseError, "Failed reading GRD header magic");
    }
    auto kind = detect_surfer_grd(magic);
    if (!kind) return core::make_error(core::ErrorCode::UnsupportedFormat, "Unrecognized GRD signature");

    SurferGrdInfo info;
    info.kind = *kind;

    if (*kind == SurferGrdKind::Surfer6Ascii) {
        // Read only the leading header bytes (never load the full ASCII grid).
        const size_t head_len = static_cast<size_t>(std::min<uint64_t>(file_size, 512ULL));
        std::vector<uint8_t> head(head_len);
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head_len))) {
            return core::make_error(core::ErrorCode::ParseError, "Failed reading Surfer 6 ASCII header");
        }
        AsciiScanner sc{reinterpret_cast<const char*>(head.data()),
                        reinterpret_cast<const char*>(head.data() + head.size())};
        std::string_view hdr_magic;
        int64_t nx = 0, ny = 0;
        if (!sc.next_token(hdr_magic) || !sc.next_int(nx) || !sc.next_int(ny) || nx <= 0 || ny <= 0) {
            return core::make_error(core::ErrorCode::ParseError, "Invalid Surfer 6 ASCII header");
        }
        info.cols = static_cast<uint64_t>(nx);
        info.rows = static_cast<uint64_t>(ny);
        return info;
    }
    if (*kind == SurferGrdKind::Surfer6Binary) {
        if (file_size < 56ULL) {
            return core::make_error(core::ErrorCode::ParseError, "Truncated DSBB header");
        }
        std::array<uint8_t, 56> hdr{};
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(hdr.data()), 56)) {
            return core::make_error(core::ErrorCode::ParseError, "Failed reading DSBB header");
        }
        const int16_t nx = read_le<int16_t>(hdr.data() + 4);
        const int16_t ny = read_le<int16_t>(hdr.data() + 6);
        if (nx <= 0 || ny <= 0) {
            return core::make_error(core::ErrorCode::ParseError, "Invalid DSBB dimensions");
        }
        info.cols = static_cast<uint64_t>(nx);
        info.rows = static_cast<uint64_t>(ny);
        return info;
    }
    // Surfer 7 TLV section walk via stream seeks (never allocates or reads DATA payload).
    ifs.seekg(0, std::ios::beg);
    uint64_t pos = 0;
    while (pos + 8ULL <= file_size) {
        if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
        std::array<uint8_t, 8> hdr{};
        if (!ifs.read(reinterpret_cast<char*>(hdr.data()), 8)) {
            return core::make_error(core::ErrorCode::ParseError, "Failed reading S7 section header");
        }
        const uint32_t tag = read_le<uint32_t>(hdr.data());
        const uint32_t sz = read_le<uint32_t>(hdr.data() + 4);
        pos += 8ULL;
        if (static_cast<uint64_t>(sz) > file_size - pos) {
            return core::make_error(core::ErrorCode::ParseError, "Truncated S7 section");
        }
        uint64_t consumed = 0;
        if (tag == kTagDSRB && sz >= 4) {
            std::array<uint8_t, 4> buf{};
            if (!ifs.read(reinterpret_cast<char*>(buf.data()), 4)) {
                return core::make_error(core::ErrorCode::ParseError, "Failed reading DSRB section");
            }
            info.version = read_le<int32_t>(buf.data());
            consumed = 4;
        } else if (tag == kTagGRID && sz >= 8) {
            std::array<uint8_t, 8> buf{};
            if (!ifs.read(reinterpret_cast<char*>(buf.data()), 8)) {
                return core::make_error(core::ErrorCode::ParseError, "Failed reading GRID section");
            }
            info.rows = static_cast<uint64_t>(read_le<int32_t>(buf.data()));
            info.cols = static_cast<uint64_t>(read_le<int32_t>(buf.data() + 4));
            consumed = 8;
        } else if (tag == kTagFLTI && sz >= 8) {
            std::array<uint8_t, 8> buf{};
            if (!ifs.read(reinterpret_cast<char*>(buf.data()), 8)) {
                return core::make_error(core::ErrorCode::ParseError, "Failed reading FLTI section");
            }
            info.fault_count = static_cast<uint32_t>(read_le<int32_t>(buf.data()));
            info.fault_vertex_count = static_cast<uint32_t>(read_le<int32_t>(buf.data() + 4));
            consumed = 8;
        }
        const uint64_t skip = static_cast<uint64_t>(sz) - consumed;
        if (skip > 0) {
            ifs.seekg(static_cast<std::streamoff>(skip), std::ios::cur);
            if (!ifs) {
                return core::make_error(core::ErrorCode::ParseError, "Failed seeking past S7 section");
            }
        }
        pos += static_cast<uint64_t>(sz);
    }
    return info;
} GS_IO_CATCH_ALLOC("inspect_surfer_grd")

core::Result<core::Grid2D> parse_surfer_grd(std::span<const uint8_t> bytes, core::JobContext& job) try {
    auto kind = detect_surfer_grd(bytes);
    if (!kind) return core::make_error(core::ErrorCode::UnsupportedFormat, "Unrecognized Surfer GRD signature");
    switch (*kind) {
        case SurferGrdKind::Surfer6Ascii:  return parse_s6_ascii(bytes, job);
        case SurferGrdKind::Surfer6Binary: return parse_s6_binary(bytes, job);
        case SurferGrdKind::Surfer7Binary: return parse_s7_binary(bytes, job);
    }
    return core::make_error(core::ErrorCode::UnsupportedFormat, "Unsupported GRD kind");
} GS_IO_CATCH_ALLOC("parse_surfer_grd")

core::Result<core::Grid2D> load_surfer_grd(std::string_view path, core::JobContext& job) try {
    auto bytes_res = read_file_bytes(path);
    if (!bytes_res) return bytes_res.error();
    auto grid_res = parse_surfer_grd(*bytes_res, job);
    if (!grid_res) return grid_res.error();
    load_surfer_sidecar_crs(utf8_path(path), *grid_res);
    return grid_res;
} GS_IO_CATCH_ALLOC("load_surfer_grd")

core::Result<std::vector<uint8_t>> serialize_surfer_grd(
    const core::Grid2D& grid, SurferGrdFormat format, core::JobContext& job,
    SurferGrdSaveOptions options) {
    if (format == SurferGrdFormat::Auto) format = SurferGrdFormat::Surfer7Binary;
    if (auto v = validate_grid_for_save(grid, format); !v) return v.error();
    if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");

    double zmin = 0.0, zmax = 0.0;
    compute_finite_extents(grid, zmin, zmax);

    if (format == SurferGrdFormat::Surfer6Ascii) {
        std::string txt;
        txt.reserve(static_cast<size_t>(grid.geom.node_count()) * 14u + 128u);
        txt += "DSAA\n";
        txt += std::to_string(grid.geom.cols) + " " + std::to_string(grid.geom.rows) + "\n";
        txt += format_double_c(grid.geom.xmin) + " " + format_double_c(grid.geom.xmax) + "\n";
        txt += format_double_c(grid.geom.ymin) + " " + format_double_c(grid.geom.ymax) + "\n";
        txt += format_double_c(zmin) + " " + format_double_c(zmax) + "\n";
        for (uint64_t r = 0; r < grid.geom.rows; ++r) {
            if (job.is_cancelled()) return core::make_error(core::ErrorCode::Cancelled, "Cancelled");
            for (uint64_t c = 0; c < grid.geom.cols; ++c) {
                if (c > 0) txt.push_back(' ');
                const double v = grid.at(r, c);
                if (core::is_nodata(v) || !std::isfinite(v)) txt += kSurfer6BlankText;
                else txt += format_double_c(v);
            }
            txt.push_back('\n');
        }
        std::vector<uint8_t> out(txt.size());
        std::memcpy(out.data(), txt.data(), txt.size());
        job.report_progress(1.0, "serialize_s6_ascii");
        return out;
    }

    if (format == SurferGrdFormat::Surfer6Binary) {
        const uint64_t n = grid.geom.node_count();
        std::vector<uint8_t> out;
        out.reserve(56u + static_cast<size_t>(n) * sizeof(float));
        out.insert(out.end(), {'D', 'S', 'B', 'B'});
        append_le<int16_t>(out, static_cast<int16_t>(grid.geom.cols));
        append_le<int16_t>(out, static_cast<int16_t>(grid.geom.rows));
        append_le<double>(out, grid.geom.xmin);
        append_le<double>(out, grid.geom.xmax);
        append_le<double>(out, grid.geom.ymin);
        append_le<double>(out, grid.geom.ymax);
        append_le<double>(out, zmin);
        append_le<double>(out, zmax);
        for (uint64_t i = 0; i < n; ++i) {
            const double v = grid.z[static_cast<size_t>(i)];
            const float f = (core::is_nodata(v) || !std::isfinite(v))
                                ? kSurfer6BlankF32
                                : static_cast<float>(v);
            append_le<float>(out, f);
        }
        job.report_progress(1.0, "serialize_s6_binary");
        return out;
    }

    // Surfer 7 Binary TLV
    const uint64_t n = grid.geom.node_count();
    const uint64_t data_bytes_u64 = n * sizeof(double);
    if (data_bytes_u64 > std::numeric_limits<uint32_t>::max()) {
        return core::make_error(core::ErrorCode::InvalidArgument, "Surfer 7 DATA section exceeds 4 GB TLV limit");
    }

    std::vector<uint8_t> out;
    out.reserve(128u + static_cast<size_t>(data_bytes_u64));

    // DSRB
    append_le<uint32_t>(out, kTagDSRB);
    append_le<uint32_t>(out, 4u);
    append_le<int32_t>(out, 1);

    // GRID (72 bytes)
    append_le<uint32_t>(out, kTagGRID);
    append_le<uint32_t>(out, 72u);
    append_le<int32_t>(out, static_cast<int32_t>(grid.geom.rows));
    append_le<int32_t>(out, static_cast<int32_t>(grid.geom.cols));
    append_le<double>(out, grid.geom.xmin);
    append_le<double>(out, grid.geom.ymin);
    append_le<double>(out, grid.geom.dx());
    append_le<double>(out, grid.geom.dy());
    append_le<double>(out, zmin);
    append_le<double>(out, zmax);
    append_le<double>(out, 0.0); // rotation
    append_le<double>(out, core::kNoDataValue);

    // DATA
    append_le<uint32_t>(out, kTagDATA);
    append_le<uint32_t>(out, static_cast<uint32_t>(data_bytes_u64));
    for (uint64_t i = 0; i < n; ++i) {
        const double v = grid.z[static_cast<size_t>(i)];
        append_le<double>(out, (core::is_nodata(v) || !std::isfinite(v)) ? core::kNoDataValue : v);
    }

    // Optional FLTI + FLTA
    if (options.write_faults && !grid.faults.empty()) {
        struct TraceDesc { int32_t first; int32_t count; };
        std::vector<TraceDesc> descs;
        std::vector<core::Point2D> all_verts;
        descs.reserve(grid.faults.size());

        for (const auto& tr : grid.faults) {
            const int32_t first = static_cast<int32_t>(all_verts.size());
            int32_t cnt = static_cast<int32_t>(tr.vertices.size());
            all_verts.insert(all_verts.end(), tr.vertices.begin(), tr.vertices.end());
            if (tr.closed && tr.vertices.size() >= 2) {
                const auto& a = tr.vertices.front();
                const auto& b = tr.vertices.back();
                if (a.x != b.x || a.y != b.y) {
                    all_verts.push_back(a);
                    ++cnt;
                }
            }
            descs.push_back(TraceDesc{first, cnt});
        }
        const uint64_t flta_bytes_u64 =
            static_cast<uint64_t>(descs.size()) * 8ULL +
            static_cast<uint64_t>(all_verts.size()) * 16ULL;
        if (descs.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()) ||
            all_verts.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()) ||
            flta_bytes_u64 > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
            return core::make_error(core::ErrorCode::InvalidArgument,
                                    "Surfer 7 FLTA fault section exceeds 32-bit TLV size limit");
        }
        const uint32_t flta_bytes = static_cast<uint32_t>(flta_bytes_u64);
        append_le<uint32_t>(out, kTagFLTI);
        append_le<uint32_t>(out, 16u);
        append_le<int32_t>(out, static_cast<int32_t>(descs.size()));
        append_le<int32_t>(out, static_cast<int32_t>(all_verts.size()));
        append_le<int32_t>(out, static_cast<int32_t>(flta_bytes));
        append_le<int32_t>(out, 0);

        append_le<uint32_t>(out, kTagFLTA);
        append_le<uint32_t>(out, flta_bytes);
        for (const auto& d : descs) {
            append_le<int32_t>(out, d.first);
            append_le<int32_t>(out, d.count);
        }
        for (const auto& pt : all_verts) {
            append_le<double>(out, pt.x);
            append_le<double>(out, pt.y);
        }
    }

    job.report_progress(1.0, "serialize_s7_binary");
    return out;
}

core::Result<void> save_surfer_grd(const core::Grid2D& grid, std::string_view path,
                                   SurferGrdFormat format, core::JobContext& job,
                                   SurferGrdSaveOptions options) {
    auto bytes_res = serialize_surfer_grd(grid, format, job, options);
    if (!bytes_res) return bytes_res.error();
    const std::filesystem::path grd_path = utf8_path(path);
    // Write to a unique temp file in the same directory (flushed to disk),
    // then atomically replace the destination, so a failed/interrupted save
    // never leaves a truncated .grd behind (the previous file stays intact).
    // If another program keeps the destination open in a way that forbids
    // replacing it but still allows writing (viewers, GIS packages), the grid
    // is overwritten in place instead, as a plain save always did.
    detail::AtomicWriteOptions write_options;
    write_options.allow_in_place_fallback = true;
    const detail::AtomicWriteOutcome w =
        detail::atomic_write_file(grd_path, *bytes_res, write_options);
    switch (w.failed) {
        case detail::AtomicWriteStage::Ok:
            break;
        case detail::AtomicWriteStage::OpenTemp:
            return core::make_error(core::ErrorCode::FileNotFound,
                                    "Unable to open GRD file for writing",
                                    std::string(path) + ": " + w.detail());
        case detail::AtomicWriteStage::WriteTemp:
            return core::make_error(core::ErrorCode::ParseError, "Failed writing GRD bytes",
                                    std::string(path) + ": " + w.detail());
        case detail::AtomicWriteStage::Replace:
            return core::make_error(core::ErrorCode::FileNotFound,
                                    w.dest_locked
                                        ? "Unable to replace GRD file: it is open in another program"
                                        : "Unable to replace GRD file",
                                    std::string(path) + ": " + w.detail());
    }
    if (auto sr = write_surfer_sidecar_crs(grid, grd_path, options); !sr) {
        return sr;
    }
    return core::ok_result();
}

} // namespace gs::io
