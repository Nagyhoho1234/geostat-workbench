// =============================================================================
//  tests/gs_io/test_review_io_hardening.cpp — regression tests for the
//  review-fixes input hardening of gs_io:
//    * Surfer 7 duplicate GRID/DATA sections, invalid geometry, 8-byte FLTI
//    * Surfer 6 ASCII header counts not backed by data
//    * GXF rows*cols overflow
//    * plausible_count() guard on BLN / SYLK / GSB / GSB2 / PLY counts
//    * .gproj ZIP per-entry size cap
//    * unique temp names and atomic save_surfer_grd
//  Every malformed input is tiny and must yield an error Result — never a
//  crash, a hang or a multi-GB allocation.
// =============================================================================

#include "bln_codec.hpp"
#include "gdal_grids.hpp"
#include "gs_io_internal.hpp"
#include "project_io.hpp"
#include "surfer_grd.hpp"
#include "tabular_text.hpp"
#include "vector_codecs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <vector>
#include <system_error>

using namespace gs::core;
using namespace gs::io;

namespace {

namespace fs = std::filesystem;

fs::path make_temp_dir(const char* tag) {
    static std::atomic<uint64_t> seq{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path p = fs::temp_directory_path() /
                 (std::string("gs_review_") + tag + "_" + std::to_string(stamp) + "_" +
                  std::to_string(++seq));
    fs::create_directories(p);
    return p;
}

void write_bytes(const fs::path& p, const std::vector<uint8_t>& bytes) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void write_text(const fs::path& p, const std::string& s) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs << s;
}

template <typename T>
void put(std::vector<uint8_t>& out, T v) {
    const auto old = out.size();
    out.resize(old + sizeof(T));
    std::memcpy(out.data() + old, &v, sizeof(T));
}

void put_str(std::vector<uint8_t>& out, const char* s, size_t n) {
    out.insert(out.end(), s, s + n);
}

constexpr uint32_t kDSRB = 0x42525344u;
constexpr uint32_t kGRID = 0x44495247u;
constexpr uint32_t kDATA = 0x41544144u;
constexpr uint32_t kFLTI = 0x49544C46u;
constexpr uint32_t kFLTA = 0x41544C46u;

void put_dsrb(std::vector<uint8_t>& b) {
    put<uint32_t>(b, kDSRB);
    put<uint32_t>(b, 4);
    put<int32_t>(b, 1);
}

void put_grid(std::vector<uint8_t>& b, int32_t rows, int32_t cols, double dx = 1.0, double dy = 1.0) {
    put<uint32_t>(b, kGRID);
    put<uint32_t>(b, 72);
    put<int32_t>(b, rows);
    put<int32_t>(b, cols);
    put<double>(b, 0.0);   // xll
    put<double>(b, 0.0);   // yll
    put<double>(b, dx);
    put<double>(b, dy);
    put<double>(b, 0.0);   // zmin
    put<double>(b, 1.0);   // zmax
    put<double>(b, 0.0);   // rotation
    put<double>(b, kNoDataValue);
}

void put_data(std::vector<uint8_t>& b, uint32_t n_nodes) {
    put<uint32_t>(b, kDATA);
    put<uint32_t>(b, n_nodes * 8u);
    for (uint32_t i = 0; i < n_nodes; ++i) put<double>(b, double(i));
}

Result<Grid2D> parse_bytes(const std::vector<uint8_t>& b) {
    JobContext job;
    return parse_surfer_grd(std::span<const uint8_t>(b.data(), b.size()), job);
}

} // namespace

TEST_CASE("review: plausible_count guards counts against remaining bytes", "[review][io][guard]") {
    using detail::plausible_count;
    REQUIRE(plausible_count(10, 8, 80));
    REQUIRE_FALSE(plausible_count(11, 8, 80));
    REQUIRE(plausible_count(0, 8, 0));
    REQUIRE(plausible_count(5, 0, 5));                       // elem 0 treated as 1
    REQUIRE_FALSE(plausible_count(UINT64_MAX, 8, UINT64_MAX)); // hard cap
    REQUIRE_FALSE(plausible_count(100, 1, 1000, 99));
}

TEST_CASE("review: Surfer 7 rejects duplicate GRID / DATA sections", "[review][io][surfer]") {
    // Baseline: a valid 2x2 grid parses.
    {
        std::vector<uint8_t> b;
        put_dsrb(b);
        put_grid(b, 2, 2);
        put_data(b, 4);
        auto r = parse_bytes(b);
        REQUIRE(r.has_value());
        REQUIRE(r->has_consistent_size());
    }
    // Second GRID after DATA enlarging the grid (z buffer would be too small).
    {
        std::vector<uint8_t> b;
        put_dsrb(b);
        put_grid(b, 2, 2);
        put_data(b, 4);
        put_grid(b, 1000, 1000);
        auto r = parse_bytes(b);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    // Duplicate DATA.
    {
        std::vector<uint8_t> b;
        put_dsrb(b);
        put_grid(b, 2, 2);
        put_data(b, 4);
        put_data(b, 4);
        auto r = parse_bytes(b);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    // Duplicate GRID before DATA.
    {
        std::vector<uint8_t> b;
        put_dsrb(b);
        put_grid(b, 2, 2);
        put_grid(b, 2, 2);
        put_data(b, 4);
        REQUIRE_FALSE(parse_bytes(b).has_value());
    }
}

TEST_CASE("review: Surfer 7 rejects non-finite GRID geometry", "[review][io][surfer]") {
    std::vector<uint8_t> b;
    put_dsrb(b);
    put_grid(b, 2, 2, std::numeric_limits<double>::quiet_NaN(), 1.0);
    put_data(b, 4);
    auto r = parse_bytes(b);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::ParseError);
}

TEST_CASE("review: Surfer 7 accepts the 8-byte (spec) FLTI layout", "[review][io][surfer]") {
    std::vector<uint8_t> b;
    put_dsrb(b);
    put_grid(b, 2, 2);
    put_data(b, 4);
    put<uint32_t>(b, kFLTI);
    put<uint32_t>(b, 8);
    put<int32_t>(b, 1);  // traces
    put<int32_t>(b, 2);  // vertices
    put<uint32_t>(b, kFLTA);
    put<uint32_t>(b, 8 + 2 * 16);
    put<int32_t>(b, 0);  // first
    put<int32_t>(b, 2);  // count
    put<double>(b, 0.0); put<double>(b, 0.0);
    put<double>(b, 1.0); put<double>(b, 1.0);
    auto r = parse_bytes(b);
    REQUIRE(r.has_value());
    REQUIRE(r->faults.size() == 1);
    REQUIRE(r->faults[0].vertices.size() == 2);

    // inspect_surfer_grd agrees on the counts.
    const fs::path dir = make_temp_dir("flti8");
    const fs::path p = dir / "f.grd";
    write_bytes(p, b);
    JobContext job;
    const std::string ps = p.string();
    auto info = inspect_surfer_grd(ps, job);
    REQUIRE(info.has_value());
    REQUIRE(info->fault_count == 1);
    REQUIRE(info->fault_vertex_count == 2);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("review: Surfer 6 ASCII header counts must be backed by data", "[review][io][surfer]") {
    const std::string huge = "DSAA\n100000 100000\n0 1\n0 1\n0 1\n1 2 3 4\n";
    std::vector<uint8_t> b(huge.begin(), huge.end());
    auto r = parse_bytes(b);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::ParseError);

    const std::string nan_extent = "DSAA\n2 2\n0 nan\n0 1\n0 1\n1 2 3 4\n";
    std::vector<uint8_t> b2(nan_extent.begin(), nan_extent.end());
    REQUIRE_FALSE(parse_bytes(b2).has_value());

    const std::string ok = "DSAA\n2 2\n0 1\n0 1\n1 4\n1 2 3 4\n";
    std::vector<uint8_t> b3(ok.begin(), ok.end());
    auto r3 = parse_bytes(b3);
    REQUIRE(r3.has_value());
    REQUIRE(r3->z.size() == 4);
}

TEST_CASE("review: save_surfer_grd replaces atomically and leaves no temp files",
          "[review][io][surfer][atomic]") {
    const fs::path dir = make_temp_dir("atomic_grd");
    const fs::path p = dir / "g.grd";
    Grid2D g;
    g.geom = GridGeometry{2, 2, 0.0, 1.0, 0.0, 1.0};
    g.z = {1.0, 2.0, 3.0, 4.0};
    JobContext job;
    const std::string ps = p.string();
    REQUIRE(save_surfer_grd(g, ps, SurferGrdFormat::Surfer7Binary, job).has_value());
    g.z = {5.0, 6.0, 7.0, 8.0};
    REQUIRE(save_surfer_grd(g, ps, SurferGrdFormat::Surfer7Binary, job).has_value());
    auto back = load_surfer_grd(ps, job);
    REQUIRE(back.has_value());
    REQUIRE(back->z[0] == 5.0);
    for (const auto& entry : fs::directory_iterator(dir)) {
        INFO(entry.path().string());
        REQUIRE(entry.path().filename().string().find(".~") == std::string::npos);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("review: unique temp paths are short and differ per call", "[review][io][atomic]") {
    const fs::path dest = fs::temp_directory_path() / "x.gproj";
    const fs::path a = detail::make_unique_temp_path(dest);
    const fs::path b = detail::make_unique_temp_path(dest);
    REQUIRE(a != b);
    REQUIRE(a.string().find("x.gproj.~") != std::string::npos);
    // Short suffix: ".~" + 8 hex digits.
    REQUIRE(a.filename().string().size() == std::string("x.gproj").size() + 10);
    REQUIRE(a.parent_path() == dest.parent_path());
}

TEST_CASE("review: GXF rows*cols overflow is rejected", "[review][io][gxf]") {
    const fs::path dir = make_temp_dir("gxf_ovf");
    const fs::path p = dir / "ovf.gxf";
    // 2^32 x 2^32 wraps to 0 in 64-bit arithmetic.
    write_text(p, "#POINTS\n4294967296\n#ROWS\n4294967296\n#GRID\n1 2 3 4\n");
    JobContext job;
    auto r = load_grid_as(p, GridFormat::Gxf, job);
    // GDAL may reject it first; either way the result must not be a grid whose
    // node count disagrees with its buffer.
    if (r.has_value()) {
        REQUIRE(r->has_consistent_size());
        REQUIRE(r->z.size() <= 4);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("review: BLN vertex count beyond file size is a ParseError", "[review][io][bln]") {
    auto r = parse_bln("2000000000,1\n1,2\n");
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::ParseError);

    auto ok = parse_bln("2,1\n0,0\n1,1");
    REQUIRE(ok.has_value());
    REQUIRE(ok->objects.size() == 1);
}

TEST_CASE("review: SYLK with absurd Y/X coordinates is rejected", "[review][io][sylk]") {
    // Y/X are capped at 6 digits by the parser; 999999 x 999999 ~ 1e12 cells.
    auto r = parse_sylk("ID;P\nC;Y999999;X999999;K1\nE\n");
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::ParseError);

    auto ok = parse_sylk("ID;P\nC;Y1;X1;K1\nC;Y2;X2;K2\nE\n");
    REQUIRE(ok.has_value());
}

TEST_CASE("review: GSB / GSB2 counts beyond file size are rejected", "[review][io][gsb]") {
    const fs::path dir = make_temp_dir("gsb");
    {
        std::vector<uint8_t> b;
        put_str(b, "GSB2", 4);
        put<uint32_t>(b, 1);           // feature count
        put<uint8_t>(b, 1);            // kind
        put<uint8_t>(b, 0);            // has z
        put<uint32_t>(b, 0xFFFFFFFFu); // id length
        const fs::path p = dir / "bad_id.gsb";
        write_bytes(p, b);
        auto r = read_vector_file(p, VectorFormat::Gsb);
        REQUIRE_FALSE(r.has_value());
    }
    {
        std::vector<uint8_t> b;
        put_str(b, "GSB2", 4);
        put<uint32_t>(b, 1);
        put<uint8_t>(b, 1);
        put<uint8_t>(b, 1);
        put<uint32_t>(b, 0);           // id length
        put<uint32_t>(b, 0xFFFFFFFFu); // vertex count
        const fs::path p = dir / "bad_nv.gsb";
        write_bytes(p, b);
        auto r = read_vector_file(p, VectorFormat::Gsb);
        REQUIRE_FALSE(r.has_value());
    }
    {
        std::vector<uint8_t> b;
        put_str(b, "GSB\0", 4);
        put<uint32_t>(b, 1);           // version
        put<uint32_t>(b, 1);           // count
        for (int i = 0; i < 4; ++i) put<double>(b, 0.0);
        put<int32_t>(b, 3);            // polyline
        for (int i = 0; i < 4; ++i) put<double>(b, 0.0);
        put<uint32_t>(b, 0);           // idlen
        put<uint32_t>(b, 0);           // layerlen
        put<uint32_t>(b, 0);           // parts
        put<uint32_t>(b, 0xFFFFFFFFu); // points
        const fs::path p = dir / "bad_pts.gsb";
        write_bytes(p, b);
        auto r = read_vector_file(p, VectorFormat::Gsb);
        REQUIRE_FALSE(r.has_value());
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("review: PLY element counts and list lengths are validated", "[review][io][ply]") {
    const fs::path dir = make_temp_dir("ply");
    {
        const fs::path p = dir / "huge_ascii.ply";
        write_text(p, "ply\nformat ascii 1.0\nelement vertex 18446744073709551615\n"
                      "property float x\nproperty float y\nproperty float z\nend_header\n0 0 0\n");
        auto r = read_vector_file(p, VectorFormat::Ply);
        REQUIRE_FALSE(r.has_value());
    }
    {
        // ASCII list claiming a billion items with no data: must not spin.
        const fs::path p = dir / "huge_list.ply";
        write_text(p, "ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\n"
                      "property float y\nproperty float z\nproperty list uchar float extra\n"
                      "end_header\n0 0 0 1000000000\n");
        auto r = read_vector_file(p, VectorFormat::Ply);
        REQUIRE_FALSE(r.has_value());
    }
    {
        // Binary: one vertex, then a truncated unknown element with list
        // lengths larger than the remaining payload. Parsing stops at the
        // unknown element and keeps the vertex.
        std::vector<uint8_t> b;
        const std::string hdr =
            "ply\nformat binary_little_endian 1.0\nelement vertex 1\nproperty float x\n"
            "property float y\nproperty float z\nelement junk 3\n"
            "property list uchar int idx\nend_header\n";
        put_str(b, hdr.data(), hdr.size());
        put<float>(b, 1.0f); put<float>(b, 2.0f); put<float>(b, 3.0f);
        put<uint8_t>(b, 255); put<uint8_t>(b, 255); put<uint8_t>(b, 255);
        const fs::path p = dir / "trunc_unknown.ply";
        write_bytes(p, b);
        auto r = read_vector_file(p, VectorFormat::Ply);
        REQUIRE(r.has_value());
        REQUIRE(r->features.size() == 1);
    }
    {
        // Binary with a huge unknown-element count: rejected up front.
        std::vector<uint8_t> b;
        const std::string hdr =
            "ply\nformat binary_little_endian 1.0\nelement junk 4000000000\n"
            "property uchar v\nend_header\n";
        put_str(b, hdr.data(), hdr.size());
        put<uint8_t>(b, 1);
        const fs::path p = dir / "huge_unknown.ply";
        write_bytes(p, b);
        auto r = read_vector_file(p, VectorFormat::Ply);
        REQUIRE_FALSE(r.has_value());
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

#if defined(GS_IO_HAS_LIBZIP) && GS_IO_HAS_LIBZIP
TEST_CASE("review: .gproj entries above the per-entry cap are refused", "[review][io][project]") {
    const fs::path dir = make_temp_dir("zipcap");
    const fs::path proj = dir / "cap.gproj";
    ProjectDoc doc;
    doc.scene = nlohmann::json{{"payload", std::string(4096, 'x')}};
    REQUIRE(save_project(doc, proj, ProjectSaveOptions{.backup_before_save = false}).has_value());
    REQUIRE(load_project(proj).has_value());

    struct CapRestore {
        ~CapRestore() { detail::set_zip_entry_byte_cap(detail::kDefaultZipEntryByteCap); }
    } restore;
    detail::set_zip_entry_byte_cap(64);
    auto r = load_project(proj);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::OutOfMemory);

    std::error_code ec;
    fs::remove_all(dir, ec);
}
#endif
